/*
 * status_srv.c —— 带 epoll + 固定线程池的 TCP 状态服务
 *
 * 用途：不依赖 MQTT/服务器也能查看网关状态，方便调试与演示。
 *   PC 上： curl http://10.0.2.15:8080/
 *
 * 架构（Reactor + worker pool）：
 *
 *   epoll 线程（Reactor）
 *     ├─ 监听 socket：accept4 非阻塞接入
 *     ├─ 每个客户端 socket：非阻塞 read，凑够完整 HTTP 头后入任务队列
 *     ├─ eventfd：worker 完成 JSON 后唤醒 Reactor 发响应
 *     └─ 连接表：读写缓冲、状态、最后活跃时间
 *
 *   worker 线程池（固定 2 个）
 *     └─ 只负责调用 status_build_json() 生成 HTTP 响应
 *        不碰 socket/fd，避免连接已关闭、fd 被复用时发生竞态
 *
 * 重要约束：
 *   1. 只有 Reactor 线程可以 accept/read/send/close 客户端 fd；
 *   2. worker 与 Reactor 之间只通过有界队列传递“任务/结果”；
 *   3. 连接使用 generation 编号，worker 的结果只投递给同一代连接；
 *   4. 非阻塞 send 可能只发一半，剩余部分由 EPOLLOUT 继续发；
 *   5. 忽略 SIGPIPE：send 使用 MSG_NOSIGNAL，客户端断开不能把进程带走。
 */
#define _GNU_SOURCE

#include "gw.h"

#include <sys/socket.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <cjson/cJSON.h>

/* ---------------- 常量 ---------------- */
#define ALARM_HOLD_SECONDS      10
#define STATUS_MAX_CONNS        64      /* 同时保持的连接数上限 */
#define STATUS_WORKER_COUNT     2       /* 固定 worker 线程数（QEMU a15 是 2 核） */
#define STATUS_TASK_QUEUE_CAP   128     /* 任务队列有界，满了直接关闭连接 */
#define STATUS_RESULT_QUEUE_CAP 256     /* 结果队列：连接反复关闭/复用也可能残留旧结果 */
#define STATUS_READ_BUF_SIZE    2048    /* HTTP 请求头缓冲 */
#define STATUS_JSON_MAX         65536   /* 256 个设备的 JSON 约 40KB */
#define STATUS_IDLE_TIMEOUT     30      /* 30 秒没动静就关闭连接 */
#define STATUS_EPOLL_TIMEOUT_MS 1000

/* epoll_event.data.u32 的特殊值；连接下标从 0 开始，不会冲突 */
#define STATUS_FD_LISTEN        UINT32_MAX
#define STATUS_FD_EVENTFD       (UINT32_MAX - 1U)

/* ---------------- 类型 ---------------- */
typedef enum {
    CONN_FREE = 0,
    CONN_READING,      /* 正在收 HTTP 请求头 */
    CONN_WAITING,      /* 已交给 worker，等 JSON 结果 */
    CONN_WRITING       /* 正在把响应写回客户端 */
} conn_state_t;

typedef struct {
    int           fd;
    int           in_use;
    uint32_t      gen;          /* 防止旧任务的结果投给复用的连接槽 */
    conn_state_t  state;
    char          read_buf[STATUS_READ_BUF_SIZE];
    size_t        read_len;
    char         *write_buf;    /* 完整 HTTP 响应（堆） */
    size_t        write_len;
    size_t        write_off;
    time_t        last_active;
} status_conn_t;

typedef struct {
    int      conn_id;
    uint32_t gen;
} status_task_t;

typedef struct {
    int      conn_id;
    uint32_t gen;
    char    *resp;              /* 完整 HTTP 响应（堆） */
    size_t   len;
} status_result_t;

/* ---------------- 全局状态 ---------------- */
static pthread_t    g_tid;
static volatile int g_status_running = 0;
static int          g_listen_fd      = -1;
static int          g_epfd           = -1;
static int          g_efd            = -1;

static status_conn_t g_conns[STATUS_MAX_CONNS];

/* 任务队列：Reactor -> worker */
static status_task_t g_tasks[STATUS_TASK_QUEUE_CAP];
static int           g_task_head = 0;
static int           g_task_tail = 0;
static int           g_task_count = 0;
static pthread_mutex_t g_task_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_task_cond = PTHREAD_COND_INITIALIZER;
static int             g_pool_stop = 0;

/* 结果队列：worker -> Reactor */
static status_result_t g_results[STATUS_RESULT_QUEUE_CAP];
static int             g_res_head = 0;
static int             g_res_tail = 0;
static int             g_res_count = 0;
static pthread_mutex_t g_res_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_t g_workers[STATUS_WORKER_COUNT];

/* 供状态 JSON 展示的统计量（多线程读，必须用原子操作） */
static atomic_int    g_active_conns = 0;
static atomic_ullong g_requests     = 0;
static atomic_ullong g_res_drops    = 0;

/* ---------------- JSON 生成 ---------------- */

/* 读 /proc/self/status 的 VmRSS（KB），压测时监控内存是否持续上涨 */
static long read_rss_kb(void)
{
    FILE *fp = fopen("/proc/self/status", "r");
    if (fp == NULL) {
        return -1;
    }
    char line[256];
    long kb = -1;
    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            sscanf(line + 6, "%ld", &kb);
            break;
        }
    }
    fclose(fp);
    return kb;
}

/*
 * 生成状态 JSON。
 * 这个函数会被多个 worker 并发调用，因此：
 *   - 不能使用 static 临时缓冲区；
 *   - 共享状态都走现有模块的锁/快照接口；
 *   - cJSON 每次创建独立的树。
 */
void status_build_json(char *buf, size_t size)
{
    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "gateway", GW_VERSION);
    cJSON_AddNumberToObject(root, "uptime", (double)(time(NULL) - g_start_time));
    cJSON_AddBoolToObject(root, "mqtt_connected", mqtt_is_connected() ? 1 : 0);
    cJSON_AddNumberToObject(root, "rss_kb", (double)read_rss_kb());

    int timeout_s;
    config_lock();
    timeout_s = g_cfg.device_timeout_seconds;
    config_unlock();

    /* ---- 设备列表 ---- */
    cJSON *devices = cJSON_CreateArray();
    const int n = device_count();
    time_t    now = time(NULL);

    for (int i = 0; i < n; i++) {
        gw_device_t dev;
        if (device_snapshot(i, &dev) != 0) {
            continue;
        }

        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "id", dev.id);
        cJSON_AddBoolToObject(item, "online",
                              device_is_online(&dev, timeout_s) ? 1 : 0);
        cJSON_AddNumberToObject(item, "last_seen_ago",
                                dev.last_seen ? (double)(now - dev.last_seen) : -1);

        if (dev.has_data) {
            cJSON_AddNumberToObject(item, "temp", dev.last.temp);
            cJSON_AddNumberToObject(item, "humi", dev.last.humi);
            cJSON_AddNumberToObject(item, "ts",   (double)dev.last.ts);
        } else {
            cJSON_AddNullToObject(item, "temp");
            cJSON_AddNullToObject(item, "humi");
            cJSON_AddNullToObject(item, "ts");
        }

        int alarm_active = (dev.last_alarm != 0
                            && (now - dev.last_alarm) <= ALARM_HOLD_SECONDS);
        cJSON_AddBoolToObject(item, "alarm_active", alarm_active ? 1 : 0);
        cJSON_AddNumberToObject(item, "last_alarm_ts",
                                dev.last_alarm ? (double)dev.last_alarm : 0);

        cJSON_AddItemToArray(devices, item);
    }
    cJSON_AddItemToObject(root, "devices", devices);
    cJSON_AddNumberToObject(root, "device_count", n);

    /* ---- 网关本体的执行器 ---- */
    char act[128];
    actuator_state_json(act, sizeof(act));
    cJSON *act_obj = cJSON_Parse(act);
    if (act_obj != NULL) {
        cJSON_AddItemToObject(root, "actuators", act_obj);
    }

    cJSON_AddNumberToObject(root, "queue",  meas_queue_length());
    cJSON_AddNumberToObject(root, "alarms", alarm_count());
    cJSON_AddNumberToObject(root, "rx_total",    (double)device_rx_total());
    cJSON_AddNumberToObject(root, "queue_drops", (double)meas_queue_drops());

    /* ---- 状态服务自身统计（用于验证线程池在工作） ---- */
    cJSON *svc = cJSON_CreateObject();
    cJSON_AddStringToObject(svc, "mode", "epoll+thread_pool");
    cJSON_AddNumberToObject(svc, "workers", STATUS_WORKER_COUNT);
    cJSON_AddNumberToObject(svc, "max_connections", STATUS_MAX_CONNS);
    cJSON_AddNumberToObject(svc, "active_connections",
                            (double)atomic_load_explicit(&g_active_conns,
                                                         memory_order_relaxed));
    cJSON_AddNumberToObject(svc, "requests",
                            (double)atomic_load_explicit(&g_requests,
                                                         memory_order_relaxed));
    cJSON_AddNumberToObject(svc, "result_queue_drops",
                            (double)atomic_load_explicit(&g_res_drops,
                                                         memory_order_relaxed));
    cJSON_AddItemToObject(root, "status_service", svc);

    /* ---- 线程心跳年龄 ---- */
    cJSON *hb = cJSON_CreateObject();
    for (int i = 0; i < GW_HEARTBEAT_NUM; i++) {
        time_t last_hb = hb_last(i);
        cJSON_AddNumberToObject(hb, hb_name(i),
                                last_hb ? (double)(now - last_hb) : -1);
    }
    cJSON_AddItemToObject(root, "heartbeat_age", hb);

    char *text = cJSON_PrintUnformatted(root);
    if (text != NULL) {
        safe_strcpy(buf, size, text);
        cJSON_free(text);
    } else {
        safe_strcpy(buf, size, "{}");
    }
    cJSON_Delete(root);
}

/* ---------------- 工具函数 ---------------- */

static void set_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

/* 找到 HTTP 请求头结束位置 "\r\n\r\n"，返回其后的偏移，找不到返回 -1 */
static int find_header_end(const char *buf, size_t len)
{
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' &&
            buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            return (int)(i + 4);
        }
    }
    return -1;
}

/* 生成完整 HTTP 响应；body 可以是 JSON 或简单错误文本 */
static char *make_response(int code, const char *reason,
                           const char *body, size_t body_len,
                           size_t *out_len)
{
    char header[256];
    int hlen = snprintf(header, sizeof(header),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: application/json; charset=utf-8\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n"
                        "\r\n",
                        code, reason, body_len);
    if (hlen <= 0 || (size_t)hlen >= sizeof(header)) {
        return NULL;
    }

    char *resp = (char *)malloc((size_t)hlen + body_len + 1);
    if (resp == NULL) {
        return NULL;
    }
    memcpy(resp, header, (size_t)hlen);
    memcpy(resp + hlen, body, body_len);
    resp[hlen + body_len] = '\0';
    if (out_len != NULL) {
        *out_len = (size_t)hlen + body_len;
    }
    return resp;
}

/* ---------------- 连接表操作（仅 Reactor 线程调用） ---------------- */

static void conn_set_events(int idx, uint32_t events)
{
    if (idx < 0 || idx >= STATUS_MAX_CONNS || !g_conns[idx].in_use) {
        return;
    }
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.u32 = (uint32_t)idx;
    if (epoll_ctl(g_epfd, EPOLL_CTL_MOD, g_conns[idx].fd, &ev) != 0) {
        LOGD("状态服务 epoll_ctl(MOD, fd=%d) 失败: %s",
             g_conns[idx].fd, strerror(errno));
    }
}

static void conn_close(int idx)
{
    if (idx < 0 || idx >= STATUS_MAX_CONNS || !g_conns[idx].in_use) {
        return;
    }

    status_conn_t *c = &g_conns[idx];
    if (c->fd >= 0) {
        epoll_ctl(g_epfd, EPOLL_CTL_DEL, c->fd, NULL);
        close(c->fd);
    }
    free(c->write_buf);
    c->write_buf = NULL;
    c->write_len = 0;
    c->write_off = 0;
    c->read_len = 0;
    c->fd = -1;
    c->in_use = 0;
    c->state = CONN_FREE;

    atomic_fetch_sub_explicit(&g_active_conns, 1, memory_order_relaxed);
}

/* 非阻塞写：写不完就等 EPOLLOUT，写完关闭连接 */
static void conn_try_write(int idx)
{
    status_conn_t *c = &g_conns[idx];

    while (c->write_off < c->write_len) {
        ssize_t n = send(c->fd, c->write_buf + c->write_off,
                         c->write_len - c->write_off, MSG_NOSIGNAL);
        if (n > 0) {
            c->write_off += (size_t)n;
            c->last_active = time(NULL);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            conn_set_events(idx, EPOLLOUT);    /* 等下一次可写 */
            return;
        } else {
            conn_close(idx);
            return;
        }
    }

    /* 响应已全部发完；本服务使用 Connection: close */
    conn_close(idx);
}

/* 非阻塞读：可能收到半个请求，凑够请求头后再交给线程池 */
static void conn_handle_read(int idx)
{
    status_conn_t *c = &g_conns[idx];

    if (c->state != CONN_READING) {
        return;
    }

    for (;;) {
        if (c->read_len >= sizeof(c->read_buf)) {
            /* 请求头超过缓冲还没有结束，按坏请求处理 */
            conn_close(idx);
            return;
        }

        ssize_t n = recv(c->fd, c->read_buf + c->read_len,
                         sizeof(c->read_buf) - c->read_len, 0);
        if (n > 0) {
            c->read_len += (size_t)n;
            c->last_active = time(NULL);

            if (find_header_end(c->read_buf, c->read_len) >= 0) {
                /* 请求已完整；停止读事件，等待 worker 生成 JSON */
                c->state = CONN_WAITING;
                conn_set_events(idx, 0);

                pthread_mutex_lock(&g_task_lock);
                int ok = 0;
                if (g_task_count < STATUS_TASK_QUEUE_CAP) {
                    g_tasks[g_task_tail].conn_id = idx;
                    g_tasks[g_task_tail].gen = c->gen;
                    g_task_tail = (g_task_tail + 1) % STATUS_TASK_QUEUE_CAP;
                    g_task_count++;
                    atomic_fetch_add_explicit(&g_requests, 1,
                                              memory_order_relaxed);
                    pthread_cond_signal(&g_task_cond);
                    ok = 1;
                }
                pthread_mutex_unlock(&g_task_lock);

                if (!ok) {
                    conn_close(idx);       /* 队列满：直接关闭，避免内存失控 */
                }
                return;
            }
        } else if (n == 0) {
            conn_close(idx);
            return;
        } else if (errno == EINTR) {
            continue;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            return;                        /* 等下一次 EPOLLIN */
        } else {
            conn_close(idx);
            return;
        }
    }
}

static void conn_handle_event(int idx, uint32_t events)
{
    if (idx < 0 || idx >= STATUS_MAX_CONNS || !g_conns[idx].in_use) {
        return;
    }

    /* 对端关闭/出错：直接回收连接 */
    if (events & (EPOLLERR | EPOLLHUP)) {
        conn_close(idx);
        return;
    }

    if (g_conns[idx].state == CONN_READING && (events & EPOLLIN)) {
        conn_handle_read(idx);
    } else if (g_conns[idx].state == CONN_WRITING && (events & EPOLLOUT)) {
        conn_try_write(idx);
    }
}

/* ---------------- 线程池 ---------------- */

static void *status_worker_thread(void *arg)
{
    (void)arg;

    /* 每个 worker 复用一块 JSON 缓冲，减少大块 malloc/free */
    char *json = (char *)malloc(STATUS_JSON_MAX);

    for (;;) {
        pthread_mutex_lock(&g_task_lock);
        while (g_task_count == 0 && !g_pool_stop) {
            pthread_cond_wait(&g_task_cond, &g_task_lock);
        }
        if (g_task_count == 0 && g_pool_stop) {
            pthread_mutex_unlock(&g_task_lock);
            break;
        }

        status_task_t task = g_tasks[g_task_head];
        g_task_head = (g_task_head + 1) % STATUS_TASK_QUEUE_CAP;
        g_task_count--;
        pthread_mutex_unlock(&g_task_lock);

        char *resp = NULL;
        size_t len = 0;

        if (json != NULL) {
            status_build_json(json, STATUS_JSON_MAX);
            resp = make_response(200, "OK", json, strlen(json), &len);
        }
        if (resp == NULL) {
            const char *err = "{\"ok\":false,\"error\":\"out of memory\"}";
            resp = make_response(500, "Internal Server Error",
                                 err, strlen(err), &len);
        }
        if (resp == NULL) {
            continue;   /* 极端情况：连接会由 idle 超时回收 */
        }

        int pushed = 0;
        pthread_mutex_lock(&g_res_lock);
        if (g_res_count < STATUS_RESULT_QUEUE_CAP) {
            g_results[g_res_tail].conn_id = task.conn_id;
            g_results[g_res_tail].gen = task.gen;
            g_results[g_res_tail].resp = resp;
            g_results[g_res_tail].len = len;
            g_res_tail = (g_res_tail + 1) % STATUS_RESULT_QUEUE_CAP;
            g_res_count++;
            pushed = 1;
        }
        pthread_mutex_unlock(&g_res_lock);

        if (pushed) {
            /* 唤醒 Reactor 线程去发送 */
            uint64_t one = 1;
            ssize_t n = write(g_efd, &one, sizeof(one));
            (void)n;
        } else {
            atomic_fetch_add_explicit(&g_res_drops, 1, memory_order_relaxed);
            free(resp);
        }
    }

    free(json);
    return NULL;
}

static int result_pop(status_result_t *out)
{
    int ok = 0;
    pthread_mutex_lock(&g_res_lock);
    if (g_res_count > 0) {
        *out = g_results[g_res_head];
        g_res_head = (g_res_head + 1) % STATUS_RESULT_QUEUE_CAP;
        g_res_count--;
        ok = 1;
    }
    pthread_mutex_unlock(&g_res_lock);
    return ok;
}

/* Reactor：把 worker 完成的结果投递给对应连接 */
static void process_results(void)
{
    status_result_t res;

    while (result_pop(&res)) {
        int idx = res.conn_id;
        if (idx < 0 || idx >= STATUS_MAX_CONNS ||
            !g_conns[idx].in_use ||
            g_conns[idx].state != CONN_WAITING ||
            g_conns[idx].gen != res.gen) {
            free(res.resp);       /* 连接已关闭或已被新连接复用 */
            continue;
        }

        status_conn_t *c = &g_conns[idx];
        free(c->write_buf);
        c->write_buf = res.resp;
        c->write_len = res.len;
        c->write_off = 0;
        c->state = CONN_WRITING;
        c->last_active = time(NULL);
        conn_set_events(idx, EPOLLOUT);

        /* 先尝试直接发送，减少一次 epoll 往返延迟 */
        conn_try_write(idx);
    }
}

/* ---------------- Reactor ---------------- */

static void accept_connections(void)
{
    for (;;) {
        struct sockaddr_in addr;
        socklen_t addr_len = sizeof(addr);

        int fd = accept4(g_listen_fd, (struct sockaddr *)&addr, &addr_len,
                         SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            LOGE("状态服务 accept 失败: %s", strerror(errno));
            break;
        }

        int idx = -1;
        for (int i = 0; i < STATUS_MAX_CONNS; i++) {
            if (!g_conns[i].in_use) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            close(fd);
            LOGW("状态服务连接数已满（上限 %d），拒绝新连接", STATUS_MAX_CONNS);
            continue;
        }

        status_conn_t *c = &g_conns[idx];
        memset(c, 0, sizeof(*c));
        c->fd = fd;
        c->in_use = 1;
        c->gen++;
        c->state = CONN_READING;
        c->read_len = 0;
        c->write_buf = NULL;
        c->write_len = 0;
        c->write_off = 0;
        c->last_active = time(NULL);
        atomic_fetch_add_explicit(&g_active_conns, 1, memory_order_relaxed);

        struct epoll_event ev;
        memset(&ev, 0, sizeof(ev));
        ev.events = EPOLLIN;
        ev.data.u32 = (uint32_t)idx;
        if (epoll_ctl(g_epfd, EPOLL_CTL_ADD, fd, &ev) != 0) {
            LOGE("状态服务 epoll_ctl(ADD, fd=%d) 失败: %s", fd, strerror(errno));
            conn_close(idx);
            continue;
        }
    }
}

static void sweep_idle(time_t now)
{
    for (int i = 0; i < STATUS_MAX_CONNS; i++) {
        if (g_conns[i].in_use &&
            (now - g_conns[i].last_active) > STATUS_IDLE_TIMEOUT) {
            conn_close(i);
        }
    }
}

static void drain_eventfd(void)
{
    uint64_t v;
    for (;;) {
        ssize_t n = read(g_efd, &v, sizeof(v));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            break;
        }
    }
}

static void *status_thread(void *arg)
{
    (void)arg;

    struct epoll_event events[64];
    time_t last_sweep = time(NULL);

    while (g_status_running) {
        hb_mark(HB_STATUS);

        int n = epoll_wait(g_epfd, events, (int)(sizeof(events) / sizeof(events[0])),
                           STATUS_EPOLL_TIMEOUT_MS);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            LOGE("状态服务 epoll_wait 失败: %s", strerror(errno));
            break;
        }

        for (int i = 0; i < n; i++) {
            uint32_t id = events[i].data.u32;
            if (id == STATUS_FD_LISTEN) {
                accept_connections();
            } else if (id == STATUS_FD_EVENTFD) {
                drain_eventfd();
                process_results();
            } else if (id < STATUS_MAX_CONNS) {
                conn_handle_event((int)id, events[i].events);
            }
        }

        time_t now = time(NULL);
        if (now != last_sweep) {
            last_sweep = now;
            sweep_idle(now);
        }
    }

    LOGI("状态服务线程退出");
    return NULL;
}

/* ---------------- 启动 / 停止 ---------------- */

int status_srv_start(void)
{
    int port;

    config_lock();
    port = g_cfg.status_port;
    config_unlock();

    if (port <= 0) {
        LOGI("状态服务未启用（status_port = 0）");
        return 0;
    }

    /* 清空上一轮残留状态，允许 stop 后再 start */
    memset(g_conns, 0, sizeof(g_conns));
    g_task_head = g_task_tail = g_task_count = 0;
    g_res_head = g_res_tail = g_res_count = 0;
    g_pool_stop = 0;
    atomic_store_explicit(&g_active_conns, 0, memory_order_relaxed);
    atomic_store_explicit(&g_requests, 0, memory_order_relaxed);
    atomic_store_explicit(&g_res_drops, 0, memory_order_relaxed);

    g_epfd = epoll_create1(EPOLL_CLOEXEC);
    if (g_epfd < 0) {
        LOGE("状态服务 epoll_create1 失败: %s", strerror(errno));
        return -1;
    }

    g_efd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (g_efd < 0) {
        LOGE("状态服务 eventfd 失败: %s", strerror(errno));
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) {
        LOGE("创建 socket 失败: %s", strerror(errno));
        close(g_efd);
        close(g_epfd);
        g_efd = -1;
        g_epfd = -1;
        return -1;
    }
    set_nonblocking(g_listen_fd);

    int on = 1;
    setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons((uint16_t)port);

    if (bind(g_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        LOGE("绑定端口 %d 失败: %s", port, strerror(errno));
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    if (listen(g_listen_fd, 128) != 0) {
        LOGE("listen 失败: %s", strerror(errno));
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    /* 监听 fd 和 eventfd 加入 epoll */
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.u32 = STATUS_FD_LISTEN;
    if (epoll_ctl(g_epfd, EPOLL_CTL_ADD, g_listen_fd, &ev) != 0) {
        LOGE("状态服务添加 listen fd 失败: %s", strerror(errno));
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.u32 = STATUS_FD_EVENTFD;
    if (epoll_ctl(g_epfd, EPOLL_CTL_ADD, g_efd, &ev) != 0) {
        LOGE("状态服务添加 eventfd 失败: %s", strerror(errno));
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    /* 先起 worker 线程池，再起 Reactor */
    int created = 0;
    for (int i = 0; i < STATUS_WORKER_COUNT; i++) {
        if (pthread_create(&g_workers[i], NULL, status_worker_thread, NULL) != 0) {
            LOGE("创建状态服务 worker %d 失败: %s", i, strerror(errno));
            break;
        }
        created++;
    }
    if (created != STATUS_WORKER_COUNT) {
        pthread_mutex_lock(&g_task_lock);
        g_pool_stop = 1;
        pthread_cond_broadcast(&g_task_cond);
        pthread_mutex_unlock(&g_task_lock);
        for (int i = 0; i < created; i++) {
            pthread_join(g_workers[i], NULL);
        }
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    g_status_running = 1;
    if (pthread_create(&g_tid, NULL, status_thread, NULL) != 0) {
        LOGE("创建状态服务线程失败: %s", strerror(errno));
        g_status_running = 0;
        pthread_mutex_lock(&g_task_lock);
        g_pool_stop = 1;
        pthread_cond_broadcast(&g_task_cond);
        pthread_mutex_unlock(&g_task_lock);
        for (int i = 0; i < STATUS_WORKER_COUNT; i++) {
            pthread_join(g_workers[i], NULL);
        }
        close(g_listen_fd);
        g_listen_fd = -1;
        close(g_efd);
        g_efd = -1;
        close(g_epfd);
        g_epfd = -1;
        return -1;
    }

    LOGI("状态服务已启动：http://0.0.0.0:%d/（epoll + %d worker 线程，最多 %d 连接）",
         port, STATUS_WORKER_COUNT, STATUS_MAX_CONNS);
    return 0;
}

void status_srv_stop(void)
{
    if (!g_status_running) {
        return;
    }

    g_status_running = 0;
    pthread_join(g_tid, NULL);          /* 等 Reactor 退出（最多 1 秒） */

    /* 通知 worker 退出；它们会把已入队的任务处理完 */
    pthread_mutex_lock(&g_task_lock);
    g_pool_stop = 1;
    pthread_cond_broadcast(&g_task_cond);
    pthread_mutex_unlock(&g_task_lock);
    for (int i = 0; i < STATUS_WORKER_COUNT; i++) {
        pthread_join(g_workers[i], NULL);
    }

    /* 关闭剩余连接并释放堆内存 */
    for (int i = 0; i < STATUS_MAX_CONNS; i++) {
        conn_close(i);
    }

    /* 清理 worker 在退出前投递但 Reactor 已不再处理的结果 */
    status_result_t res;
    while (result_pop(&res)) {
        free(res.resp);
    }

    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    if (g_efd >= 0) {
        close(g_efd);
        g_efd = -1;
    }
    if (g_epfd >= 0) {
        close(g_epfd);
        g_epfd = -1;
    }

    LOGI("状态服务已停止（epoll + 线程池）");
}
