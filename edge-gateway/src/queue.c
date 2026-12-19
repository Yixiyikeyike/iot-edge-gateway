/*
 * queue.c —— 采集数据队列
 *
 * 这是一个典型的「生产者-消费者」模型：
 *   生产者：MQTT 回调线程（收到远端设备上报）、采集线程（本地周期采样）
 *   消费者：存储线程（写 SQLite）
 *
 * 用「环形缓冲区 + 互斥锁 + 条件变量」实现：
 *   - 队列满时丢弃最旧的一条，保证“新数据优先”，不会把生产者永久阻塞
 *   - 消费者没有数据时睡在条件变量上，不占 CPU
 *
 * 注意：本文件只负责“传输”，不负责“保存最新值”。
 *       多设备下的“每个设备最新一条”由 device.c 的注册表维护。
 */
#include "gw.h"

static measurement_t   g_queue[GW_QUEUE_CAPACITY];
static int             g_head  = 0;    /* 下一个要读的位置 */
static int             g_tail  = 0;    /* 下一个要写的位置 */
static int             g_count = 0;
static pthread_mutex_t g_q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_q_cond = PTHREAD_COND_INITIALIZER;
static uint64_t        g_drop_total = 0;   /* 累计丢弃条数（队列满时丢最旧） */

int meas_queue_init(void)
{
    pthread_mutex_lock(&g_q_lock);
    g_head = g_tail = g_count = 0;
    pthread_mutex_unlock(&g_q_lock);
    return 0;
}

void meas_queue_destroy(void)
{
    pthread_mutex_destroy(&g_q_lock);
    pthread_cond_destroy(&g_q_cond);
}

int meas_queue_push(const measurement_t *m)
{
    int dropped = 0;

    if (m == NULL) {
        return -1;
    }

    pthread_mutex_lock(&g_q_lock);

    if (g_count == GW_QUEUE_CAPACITY) {
        /* 队列满：丢掉最旧的一条，腾出位置 */
        g_head = (g_head + 1) % GW_QUEUE_CAPACITY;
        g_count--;
        g_drop_total++;
        dropped = 1;
    }

    g_queue[g_tail] = *m;                       /* 结构体拷贝，天然是值传递 */
    g_tail = (g_tail + 1) % GW_QUEUE_CAPACITY;
    g_count++;

    pthread_cond_signal(&g_q_cond);             /* 唤醒可能在等的存储线程 */
    pthread_mutex_unlock(&g_q_lock);

    if (dropped) {
        LOGW("采集队列已满，丢弃最旧的一条数据（容量 %d）", GW_QUEUE_CAPACITY);
        return -1;
    }
    return 0;
}

int meas_queue_pop(measurement_t *out, int timeout_ms)
{
    if (out == NULL) {
        return -1;
    }

    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    deadline.tv_sec  += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec  += 1;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&g_q_lock);

    while (g_count == 0) {
        /* 用带超时的等待，这样线程收到退出请求时能及时醒来 */
        int rc = pthread_cond_timedwait(&g_q_cond, &g_q_lock, &deadline);
        if (rc == ETIMEDOUT) {
            pthread_mutex_unlock(&g_q_lock);
            return -1;
        }
    }

    *out = g_queue[g_head];
    g_head = (g_head + 1) % GW_QUEUE_CAPACITY;
    g_count--;

    pthread_mutex_unlock(&g_q_lock);
    return 0;
}

int meas_queue_length(void)
{
    int n;
    pthread_mutex_lock(&g_q_lock);
    n = g_count;
    pthread_mutex_unlock(&g_q_lock);
    return n;
}

uint64_t meas_queue_drops(void)
{
    uint64_t n;
    pthread_mutex_lock(&g_q_lock);
    n = g_drop_total;
    pthread_mutex_unlock(&g_q_lock);
    return n;
}
