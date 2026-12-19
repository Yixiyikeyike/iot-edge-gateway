/*
 * collector.c —— 本地采集线程（模拟"串口/本地传感器"这条输入通路）
 *
 * 项目里有两条数据来源：
 *   1. 远端设备经 MQTT 上报（STM32/ESP32 -> broker -> 网关订阅）
 *   2. 网关本地接的传感器（这里用"读文件"模拟，真实项目换成读串口）
 *
 * 本文件实现第 2 条，同时提供输入模拟能力：
 *   只要往 /tmp/sensor_in.txt 写一行 "温度,湿度"，
 *   采集线程下一轮就会读到，走和真实传感器完全相同的处理链路。
 *
 * 换成真实串口时，只要把 read_sensor_file() 换成
 * open("/dev/ttyS0") + termios 配置 + read() 读一行，其余逻辑不变。
 */
#include "gw.h"
#include <cjson/cJSON.h>

static pthread_t    g_tid;
static volatile int g_collector_running = 0;

/* 随机游走的基准值 */
static double g_sim_temp = 25.0;
static double g_sim_humi = 60.0;

/*
 * 读取模拟输入文件，格式："温度,湿度" 或 "温度,湿度,设备名"
 * 只取最后一行（等价于"最新一次采样"）
 */
static int read_sensor_file(measurement_t *m)
{
    FILE *fp = fopen("/tmp/sensor_in.txt", "r");
    if (fp == NULL) {
        return -1;
    }

    char line[128];
    char last[128] = {0};

    while (fgets(line, sizeof(line), fp) != NULL) {
        safe_strcpy(last, sizeof(last), line);
    }
    fclose(fp);

    if (last[0] == '\0') {
        return -1;
    }

    double temp = 0.0, humi = 0.0;
    char   dev[GW_MAX_DEVICE_LEN] = "local-sim";

    int n = sscanf(last, "%lf,%lf,%31s", &temp, &humi, dev);
    if (n < 2) {
        LOGW("模拟输入文件格式错误，应为 温度,湿度[,设备名]：%s", last);
        return -1;
    }

    m->ts   = time(NULL);
    m->temp = temp;
    m->humi = humi;
    safe_strcpy(m->device, sizeof(m->device), dev);
    return 0;
}

/* 没有输入文件时用随机游走生成数据 */
static void gen_simulated(measurement_t *m)
{
    static unsigned int seed = 0;

    if (seed == 0) {
        seed = (unsigned int)(time(NULL) ^ (unsigned long)pthread_self());
    }

    g_sim_temp += ((double)(rand_r(&seed) % 100) / 100.0 - 0.5);
    g_sim_humi += ((double)(rand_r(&seed) % 100) / 100.0 - 0.5) * 4.0;

    if (g_sim_temp < 15.0) { g_sim_temp = 15.0; }
    if (g_sim_temp > 45.0) { g_sim_temp = 45.0; }
    if (g_sim_humi < 20.0) { g_sim_humi = 20.0; }
    if (g_sim_humi > 95.0) { g_sim_humi = 95.0; }

    m->ts   = time(NULL);
    m->temp = g_sim_temp;
    m->humi = g_sim_humi;
    safe_strcpy(m->device, sizeof(m->device), "local-sim");
}

/* 把一条数据转发到 MQTT upload 主题 */
static void publish_measurement(const measurement_t *m)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device", m->device);
    cJSON_AddNumberToObject(root, "temp",   m->temp);
    cJSON_AddNumberToObject(root, "humi",   m->humi);
    cJSON_AddNumberToObject(root, "ts",     (double)m->ts);
    cJSON_AddStringToObject(root, "source", "local");

    char *text = cJSON_PrintUnformatted(root);
    if (text != NULL) {
        mqtt_publish(NULL, text, 0, 0);     /* topic 为 NULL 表示用 upload 主题 */
        cJSON_free(text);
    }
    cJSON_Delete(root);
}

static void *collector_thread(void *arg)
{
    (void)arg;

    LOGI("采集线程启动（本地模拟源）");

    while (g_collector_running) {
        hb_mark(HB_COLLECTOR);

        measurement_t m;
        memset(&m, 0, sizeof(m));

        if (read_sensor_file(&m) != 0) {
            gen_simulated(&m);
        }

        /* 更新该设备的最新值（告警线程与状态服务使用） */
        device_update(&m);

        /* 入队，交给存储线程落盘 */
        meas_queue_push(&m);

        /* 转发给服务器 */
        publish_measurement(&m);

        LOGD("采集：%s 温度=%.1f 湿度=%.1f", m.device, m.temp, m.humi);

        /* 把周期拆成 100ms 小片，保证能及时响应退出信号 */
        config_lock();
        int interval = g_cfg.sample_interval_ms;
        config_unlock();

        if (interval < 200) {
            interval = 200;
        }

        int slept = 0;
        while (slept < interval && g_collector_running) {
            usleep(100 * 1000);
            slept += 100;
        }
    }

    LOGI("采集线程退出");
    return NULL;
}

int collector_start(void)
{
    g_collector_running = 1;
    if (pthread_create(&g_tid, NULL, collector_thread, NULL) != 0) {
        LOGE("创建采集线程失败: %s", strerror(errno));
        g_collector_running = 0;
        return -1;
    }
    return 0;
}

void collector_stop(void)
{
    if (!g_collector_running) {
        return;
    }
    g_collector_running = 0;
    pthread_join(g_tid, NULL);
    LOGI("采集模块已停止");
}
