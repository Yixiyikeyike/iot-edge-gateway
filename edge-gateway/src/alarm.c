/*
 * alarm.c —— 告警模块 + 线程看门狗（多设备版）
 *
 * 与单设备版的区别：
 *   - 阈值判断要对“每个设备”分别做（遍历设备注册表）
 *   - 冷却时间也是“每个设备一份”：A 设备报警后，不能把 B 设备的告警一起吞掉
 *   - 每个设备可以有自己的阈值（配置文件里按设备覆盖，否则用全局默认）
 *
 * 看门狗仍然是“线程级”的：检查 5 个工作线程的心跳。
 * 设备离线判断是另一回事，由状态服务根据 last_seen 计算。
 */
#include "gw.h"
#include <cjson/cJSON.h>
#include <stdatomic.h>

static pthread_t    g_tid;
static volatile int g_alarm_running = 0;
static atomic_int   g_alarm_total   = 0;   /* 累计告警次数（所有设备合计，状态服务多线程读） */
static time_t       g_buzzer_off    = 0;   /* 0 表示蜂鸣器没在响 */

#define HB_TIMEOUT 15   /* 心跳超过 15 秒没更新就认为线程卡住 */

int alarm_count(void)
{
    return atomic_load_explicit(&g_alarm_total, memory_order_relaxed);
}

/* 触发一次告警：蜂鸣器 + MQTT 上报（payload 里带设备名） */
static void trigger_alarm(const char *type, const gw_device_t *dev,
                          double limit, double value)
{
    char time_str[32];
    now_string(time_str, sizeof(time_str));

    LOGW("【告警】%s！设备=%s 当前=%.1f 阈值=%.1f 时间=%s",
         type, dev->id, value, limit, time_str);

    /* 1) 本地动作：蜂鸣器响 2 秒（蜂鸣器在网关本体上，不分设备） */
    if (actuator_apply("buzzer", 1) == 0) {
        g_buzzer_off = time(NULL) + 2;
    }

    /* 2) 上报：带 device 字段，服务器/上位机按设备归类 */
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type",   type);
    cJSON_AddStringToObject(root, "device", dev->id);
    cJSON_AddNumberToObject(root, "value",  value);
    cJSON_AddNumberToObject(root, "limit",  limit);
    cJSON_AddNumberToObject(root, "ts",     (double)dev->last.ts);
    cJSON_AddStringToObject(root, "time",   time_str);

    char *text = cJSON_PrintUnformatted(root);
    if (text != NULL) {
        char tpc[128];
        config_lock();
        safe_strcpy(tpc, sizeof(tpc), g_cfg.topic_alarm);
        config_unlock();

        mqtt_publish(tpc, text, 1, 0);      /* QoS1，告警不能丢 */
        cJSON_free(text);
    }
    cJSON_Delete(root);

    /* 3) 记录“该设备刚告警”，用于它自己的冷却判断 */
    device_mark_alarm(dev->id);

    atomic_fetch_add_explicit(&g_alarm_total, 1, memory_order_relaxed);
}

/* 遍历所有设备，逐个判断阈值 */
static void check_threshold(void)
{
    int    cooldown;
    config_lock();
    cooldown = g_cfg.alarm_cooldown;
    config_unlock();

    if (cooldown <= 0) {
        cooldown = 30;
    }

    const int n = device_count();
    time_t    now = time(NULL);

    for (int i = 0; i < n; i++) {
        gw_device_t dev;

        if (device_snapshot(i, &dev) != 0 || !dev.has_data) {
            continue;
        }

        /* 该设备自己的冷却窗口 */
        if (now - dev.last_alarm < cooldown) {
            continue;
        }

        double temp_max = device_temp_max(&dev);
        double humi_max = device_humi_max(&dev);

        if (dev.last.temp > temp_max) {
            trigger_alarm("temp_high", &dev, temp_max, dev.last.temp);
        } else if (dev.last.humi > humi_max) {
            trigger_alarm("humi_high", &dev, humi_max, dev.last.humi);
        }
    }
}

/* 看门狗：检查其它线程心跳 */
static void check_watchdog(void)
{
    time_t now = time(NULL);

    for (int id = 0; id < GW_HEARTBEAT_NUM; id++) {
        if (id == HB_ALARM) {
            continue;       /* 不检查自己 */
        }
        time_t last = hb_last(id);
        if (last != 0 && (now - last) > HB_TIMEOUT) {
            LOGW("看门狗：线程 [%s] 已 %ld 秒没有心跳，可能卡死！",
                 hb_name(id), (long)(now - last));
        }
    }
}

static void *alarm_thread(void *arg)
{
    (void)arg;
    time_t last_wd = 0;

    config_lock();
    double tmax = g_cfg.temp_max;
    double hmax = g_cfg.humi_max;
    config_unlock();

    LOGI("告警线程启动（全局阈值：温度 %.1f℃，湿度 %.1f%%；支持按设备覆盖）",
         tmax, hmax);

    while (g_alarm_running) {
        hb_mark(HB_ALARM);

        check_threshold();

        /* 蜂鸣器到点自动关闭 */
        if (g_buzzer_off != 0 && time(NULL) >= g_buzzer_off) {
            actuator_apply("buzzer", 0);
            g_buzzer_off = 0;
        }

        /* 看门狗每 5 秒跑一次 */
        time_t now = time(NULL);
        if (now - last_wd >= 5) {
            check_watchdog();
            last_wd = now;
        }

        usleep(500 * 1000);     /* 500ms 一轮 */
    }

    LOGI("告警线程退出（累计告警 %d 次）",
         atomic_load_explicit(&g_alarm_total, memory_order_relaxed));
    return NULL;
}

int alarm_start(void)
{
    atomic_store_explicit(&g_alarm_total, 0, memory_order_relaxed);
    g_buzzer_off    = 0;
    g_alarm_running = 1;

    if (pthread_create(&g_tid, NULL, alarm_thread, NULL) != 0) {
        LOGE("创建告警线程失败: %s", strerror(errno));
        g_alarm_running = 0;
        return -1;
    }
    return 0;
}

void alarm_stop(void)
{
    if (!g_alarm_running) {
        return;
    }
    g_alarm_running = 0;
    pthread_join(g_tid, NULL);
    LOGI("告警模块已停止");
}
