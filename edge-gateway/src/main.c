/*
 * main.c —— 网关主程序
 *
 * 整体结构：
 *   主线程负责"初始化和生命周期管理"，把具体工作分给几个工作线程：
 *
 *     storage 线程   —— 从队列取数据，写 SQLite，做滚动清理
 *     collector 线程 —— 本地周期采集（模拟串口传感器）
 *     alarm 线程     —— 阈值告警 + 线程看门狗
 *     status 线程    —— TCP 状态服务
 *     mqtt 线程      —— 维护 MQTT 连接（收消息在 paho 内部线程）
 *
 * 主线程自己只做两件事：
 *   1. 等信号（SIGINT/SIGTERM 退出，SIGHUP 热加载配置）
 *   2. 打心跳，供看门狗检查
 *
 * 退出顺序很重要：先停生产者（collector/mqtt），再停消费者（storage），
 * 最后关数据库，避免"数据还在队列里就把数据库关掉"。
 */
#include "gw.h"
#include <getopt.h>

volatile sig_atomic_t g_running    = 1;
time_t                g_start_time = 0;

/* 信号处理里只允许做"最简单的赋值"，不能调用 printf/free 这类非异步安全函数 */
static volatile sig_atomic_t g_reload_req = 0;

static void signal_handler(int sig)
{
    if (sig == SIGHUP) {
        g_reload_req = 1;       /* 热加载请求，交给主循环处理 */
    } else {
        g_running = 0;          /* SIGINT / SIGTERM：请求退出 */
    }
}

static void install_signals(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);

    sigaction(SIGINT,  &sa, NULL);   /* Ctrl+C */
    sigaction(SIGTERM, &sa, NULL);   /* kill 默认信号 */
    sigaction(SIGHUP,  &sa, NULL);   /* kill -HUP 触发配置重载 */

    /* 网络写失败时不要因为 SIGPIPE 把进程杀掉 */
    signal(SIGPIPE, SIG_IGN);
}

static void usage(const char *prog)
{
    printf("用法: %s [-c 配置文件] [-v]\n", prog);
    printf("  -c  指定配置文件，默认 /etc/gateway.conf\n");
    printf("  -v  显示版本\n");
    printf("  -h  显示帮助\n");
}

int main(int argc, char *argv[])
{
    const char *cfg_path = "/etc/gateway.conf";
    int opt;

    while ((opt = getopt(argc, argv, "c:vh")) != -1) {
        switch (opt) {
        case 'c': cfg_path = optarg; break;
        case 'v': printf("边缘网关 v%s\n", GW_VERSION); return 0;
        case 'h': usage(argv[0]); return 0;
        default:  usage(argv[0]); return 1;
        }
    }

    g_start_time = time(NULL);

    /* ---------- 1. 日志与配置 ---------- */
    /* 日志路径先写死一个，等配置加载后再按配置切换 */
    log_init("/var/log/gateway.log", LOG_INFO);

    if (config_load(cfg_path) != 0) {
        /* 配置加载失败也继续跑，用内置默认值，保证"能起来"优先 */
        LOGW("配置加载失败，使用内置默认配置继续运行");
    }

    /* 按配置重新初始化日志（路径、级别可能变） */
    {
        char log_path[128];
        int  level;
        config_lock();
        safe_strcpy(log_path, sizeof(log_path), g_cfg.log_path);
        level = g_cfg.log_level;
        config_unlock();

        log_close();
        log_init(log_path, level);
    }

    LOGI("================ 边缘网关 v%s 启动 ================", GW_VERSION);
    config_dump();

    install_signals();

    /* ---------- 2. 初始化各模块 ---------- */
    if (meas_queue_init() != 0) {
        LOGE("初始化采集队列失败");
        return 1;
    }

    /* 设备注册表：多设备场景下每个 MCU 一份独立状态 */
    device_init();

    /* 存储最先启动：保证后面的数据有地方落 */
    if (storage_start() != 0) {
        LOGE("存储模块启动失败，退出");
        return 1;
    }

    if (actuator_start() != 0) {
        LOGW("执行器初始化失败，控制功能可能不可用");
    }

    if (mqtt_start() != 0) {
        LOGE("MQTT 模块启动失败");
        /* MQTT 失败不直接退出：本地采集/存储/告警仍然可用 */
    }

    if (collector_start() != 0) {
        LOGE("采集模块启动失败");
    }

    if (alarm_start() != 0) {
        LOGE("告警模块启动失败");
    }

    if (status_srv_start() != 0) {
        LOGW("状态服务启动失败，不影响主流程");
    }

    LOGI("网关已进入运行状态，等待数据...（SIGHUP 重载配置，Ctrl+C 退出）");

    /* ---------- 3. 主循环：等信号 ---------- */
    while (g_running) {
        hb_mark(HB_MAIN);

        if (g_reload_req) {
            g_reload_req = 0;
            config_reload();
        }

        sleep(1);
    }

    /* ---------- 4. 优雅退出 ---------- */
    LOGI("收到退出信号，开始停止各模块...");

    /* 顺序：先停生产者，再停消费者，最后关数据库 */
    status_srv_stop();     /* 不再对外提供状态查询 */
    alarm_stop();          /* 停告警，不再写蜂鸣器 */
    collector_stop();      /* 停本地采集 */
    mqtt_stop();           /* 停 MQTT（不再有新数据进队列） */
    storage_stop();        /* 队列里剩余数据会被写完后关闭数据库 */
    actuator_stop();       /* 执行器归零 */
    meas_queue_destroy();

    LOGI("================ 网关已退出（运行 %ld 秒）================",
         (long)(time(NULL) - g_start_time));
    log_close();
    return 0;
}
