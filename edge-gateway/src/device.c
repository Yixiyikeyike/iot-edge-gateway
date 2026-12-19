/*
 * device.c —— 设备注册表（多设备支持的核心）
 *
 * 单设备版本里，“最新一条数据”是一个全局变量 g_latest；
 * 接入多个 MCU 后，每个设备都要有自己的一份状态，否则 A、B 的数据会互相覆盖。
 *
 * 本模块维护一张固定大小的表：
 *   设备名 → { 最新数据、最后活跃时间、上次告警时间 }
 *
 * 为什么用固定数组而不是链表/哈希表？
 *   1. 设备数量有上限（GW_MAX_DEVICES），固定数组内存可控、不会碎片化；
 *   2. 查找是线性比较，几十个设备也就微秒级；
 *   3. 嵌入式环境里“静态分配优先”是惯例，避免 malloc 失败的处理分支。
 *
 * 线程安全：
 *   设备表会被 MQTT 回调线程（写入）、告警线程（读+写告警时间）、
 *   状态服务线程（读）同时访问，所以全部操作都在一把互斥锁内完成。
 */
#include "gw.h"

static gw_device_t     g_devices[GW_MAX_DEVICES];
static int             g_device_count = 0;
static uint64_t        g_rx_total = 0;      /* 累计成功进入设备表的遥测条数 */
static pthread_mutex_t g_dev_lock = PTHREAD_MUTEX_INITIALIZER;

/* 调用者必须持锁 */
static int find_index_locked(const char *id)
{
    for (int i = 0; i < g_device_count; i++) {
        if (strcmp(g_devices[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

void device_init(void)
{
    pthread_mutex_lock(&g_dev_lock);
    memset(g_devices, 0, sizeof(g_devices));
    g_device_count = 0;
    pthread_mutex_unlock(&g_dev_lock);
}

int device_update(const measurement_t *m)
{
    if (m == NULL || m->device[0] == '\0') {
        return -1;
    }

    int  is_new = 0;
    int  full   = 0;
    char new_id[GW_MAX_DEVICE_LEN];

    pthread_mutex_lock(&g_dev_lock);

    int idx = find_index_locked(m->device);

    if (idx < 0) {
        if (g_device_count >= GW_MAX_DEVICES) {
            full = 1;
        } else {
            idx = g_device_count++;
            memset(&g_devices[idx], 0, sizeof(g_devices[idx]));
            safe_strcpy(g_devices[idx].id, sizeof(g_devices[idx].id), m->device);
            safe_strcpy(new_id, sizeof(new_id), m->device);
            is_new = 1;
        }
    }

    if (!full) {
        g_devices[idx].last      = *m;
        g_devices[idx].last_seen = time(NULL);
        g_devices[idx].has_data  = 1;
        g_rx_total++;
    }

    int count_now = g_device_count;
    pthread_mutex_unlock(&g_dev_lock);

    /* 日志放在锁外，避免持锁做 I/O */
    if (full) {
        LOGW("设备表已满（上限 %d），丢弃来自 %s 的数据", GW_MAX_DEVICES, m->device);
        return -1;
    }
    if (is_new) {
        LOGI("新设备接入：%s（当前共 %d 个设备）", new_id, count_now);
    }
    return 0;
}

int device_count(void)
{
    int n;
    pthread_mutex_lock(&g_dev_lock);
    n = g_device_count;
    pthread_mutex_unlock(&g_dev_lock);
    return n;
}

uint64_t device_rx_total(void)
{
    uint64_t n;
    pthread_mutex_lock(&g_dev_lock);
    n = g_rx_total;
    pthread_mutex_unlock(&g_dev_lock);
    return n;
}

int device_snapshot(int index, gw_device_t *out)
{
    int rc = -1;

    if (out == NULL) {
        return -1;
    }

    pthread_mutex_lock(&g_dev_lock);
    if (index >= 0 && index < g_device_count) {
        *out = g_devices[index];
        rc = 0;
    }
    pthread_mutex_unlock(&g_dev_lock);
    return rc;
}

int device_get(const char *id, gw_device_t *out)
{
    int rc = -1;

    if (id == NULL || out == NULL) {
        return -1;
    }

    pthread_mutex_lock(&g_dev_lock);
    int idx = find_index_locked(id);
    if (idx >= 0) {
        *out = g_devices[idx];
        rc = 0;
    }
    pthread_mutex_unlock(&g_dev_lock);
    return rc;
}

void device_mark_alarm(const char *id)
{
    if (id == NULL) {
        return;
    }

    pthread_mutex_lock(&g_dev_lock);
    int idx = find_index_locked(id);
    if (idx >= 0) {
        g_devices[idx].last_alarm = time(NULL);
    }
    pthread_mutex_unlock(&g_dev_lock);
}

int device_is_online(const gw_device_t *d, int timeout_seconds)
{
    if (d == NULL || d->last_seen == 0 || timeout_seconds <= 0) {
        return 0;
    }
    return (time(NULL) - d->last_seen) <= timeout_seconds ? 1 : 0;
}

/*
 * 取该设备实际生效的阈值：
 *   先找配置文件里的“按设备覆盖”，找不到就用全局默认值。
 * 这样大多数设备共用一套阈值，个别设备（比如冷库）可以单独放宽。
 */
static void lookup_threshold(const char *id, double *temp_max, double *humi_max)
{
    double t = 0.0, h = 0.0;

    config_lock();
    for (int i = 0; i < g_cfg.dev_cfg_count; i++) {
        if (strcmp(g_cfg.dev_cfg[i].id, id) == 0) {
            t = g_cfg.dev_cfg[i].temp_max;
            h = g_cfg.dev_cfg[i].humi_max;
            break;
        }
    }
    if (t <= 0.0) {
        t = g_cfg.temp_max;
    }
    if (h <= 0.0) {
        h = g_cfg.humi_max;
    }
    config_unlock();

    if (temp_max != NULL) *temp_max = t;
    if (humi_max != NULL) *humi_max = h;
}

double device_temp_max(const gw_device_t *d)
{
    double t = 0.0;
    if (d == NULL) {
        return 0.0;
    }
    lookup_threshold(d->id, &t, NULL);
    return t;
}

double device_humi_max(const gw_device_t *d)
{
    double h = 0.0;
    if (d == NULL) {
        return 0.0;
    }
    lookup_threshold(d->id, NULL, &h);
    return h;
}
