/*
 * status_srv.c —— 简易 TCP 状态服务（多设备版）
 *
 * 用途：不依赖 MQTT/服务器也能查看网关状态，方便调试与演示。
 *   PC 上： curl http://10.0.2.15:8080/
 *
 * 多设备后，返回的 JSON 从“一个 last”变成 devices 数组：
 *   {"gateway":"2.0.0","uptime":42,"mqtt":{"connected":true},
 *    "device_count":2,
 *    "devices":[{"id":"stm32-01","online":true,"last_seen_ago":0,
 *                "temp":25.3,"humi":60.1,"ts":...,"alarm_active":false}, ...],
 *    "actuators":{"buzzer":0,"servo":0},
 *    "queue":0,"alarms":3,
 *    "heartbeat_age":{...}}
 *
 * 为什么用裸 socket 写？
 *   1. 覆盖 TCP socket 编程（socket/bind/listen/accept/send）
 *   2. 演示“阻塞调用要能优雅退出”：accept 用 select + 超时
 */
#include "gw.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/select.h>
#include <cjson/cJSON.h>

static pthread_t    g_tid;
static volatile int g_status_running = 0;
static int          g_listen_fd      = -1;

/* 告警“活跃”保持时间：让界面上的告警状态停留一会儿，避免一闪而过 */
#define ALARM_HOLD_SECONDS 10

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
    /* 压测/监控用：累计处理条数、队列丢弃条数 */
    cJSON_AddNumberToObject(root, "rx_total",    (double)device_rx_total());
    cJSON_AddNumberToObject(root, "queue_drops", (double)meas_queue_drops());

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

/* 处理一个客户端：读请求（忽略内容），回 JSON，关闭 */
static void handle_client(int fd)
{
    char req[512];

    /* 带超时的读：客户端连上但不发数据时不能把线程卡死 */
    struct timeval tv = { 2, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    ssize_t n = recv(fd, req, sizeof(req) - 1, 0);
    if (n > 0) {
        req[n] = '\0';
        LOGD("状态服务收到请求：%s", req);
    }

    /* 多设备时 JSON 会长；256 个设备约 40KB，缓冲区给足 */
    static char json[65536];
    status_build_json(json, sizeof(json));

    static char resp[66000];
    int len = snprintf(resp, sizeof(resp),
                       "HTTP/1.1 200 OK\r\n"
                       "Content-Type: application/json; charset=utf-8\r\n"
                       "Content-Length: %zu\r\n"
                       "Connection: close\r\n\r\n"
                       "%s",
                       strlen(json), json);

    if (send(fd, resp, len, 0) < 0) {
        LOGD("发送状态响应失败: %s", strerror(errno));
    }
    close(fd);
}

static void *status_thread(void *arg)
{
    (void)arg;

    while (g_status_running) {
        hb_mark(HB_STATUS);

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(g_listen_fd, &rfds);

        struct timeval tv = { 0, 500 * 1000 };
        int ret = select(g_listen_fd + 1, &rfds, NULL, NULL, &tv);

        if (ret > 0 && FD_ISSET(g_listen_fd, &rfds)) {
            struct sockaddr_in addr;
            socklen_t addr_len = sizeof(addr);
            int fd = accept(g_listen_fd, (struct sockaddr *)&addr, &addr_len);
            if (fd >= 0) {
                LOGD("状态服务：来自 %s 的连接", inet_ntoa(addr.sin_addr));
                handle_client(fd);
            }
        }
    }

    LOGI("状态服务线程退出");
    return NULL;
}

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

    g_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen_fd < 0) {
        LOGE("创建 socket 失败: %s", strerror(errno));
        return -1;
    }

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
        return -1;
    }

    if (listen(g_listen_fd, 4) != 0) {
        LOGE("listen 失败: %s", strerror(errno));
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }

    g_status_running = 1;
    if (pthread_create(&g_tid, NULL, status_thread, NULL) != 0) {
        LOGE("创建状态服务线程失败: %s", strerror(errno));
        g_status_running = 0;
        close(g_listen_fd);
        g_listen_fd = -1;
        return -1;
    }

    LOGI("状态服务已启动：http://0.0.0.0:%d/", port);
    return 0;
}

void status_srv_stop(void)
{
    if (!g_status_running) {
        return;
    }
    g_status_running = 0;
    pthread_join(g_tid, NULL);

    if (g_listen_fd >= 0) {
        close(g_listen_fd);
        g_listen_fd = -1;
    }
    LOGI("状态服务已停止");
}
