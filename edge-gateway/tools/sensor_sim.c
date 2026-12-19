/*
 * sensor_sim.c —— 模拟 STM32/ESP32 上报温湿度
 *
 * 作用：在没有单片机和传感器的情况下，产生"上行数据"，
 *       让网关的 采集→存储→转发 链路能完整跑起来。
 *
 * 用法：
 *   ./sensor_sim                          # 默认 127.0.0.1:1883，设备 stm32-01，每 3 秒一次
 *   ./sensor_sim -H 10.0.2.15 -d esp32-01 -i 2
 *   ./sensor_sim -t 40 -u 20              # 指定基准温度/湿度，方便触发告警
 *
 * 设计说明：这里用同步 API（MQTTClient_*），结构最直观；
 *           真实设备端一般也是"采集一次 → publish 一次"的节奏。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <MQTTClient.h>
#include <cjson/cJSON.h>

static volatile int g_running = 1;

static void on_sig(int sig)
{
    (void)sig;
    g_running = 0;
}

int main(int argc, char *argv[])
{
    /* 行缓冲：输出重定向到文件时也能实时看到，方便测试脚本 tail */
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char *host     = "127.0.0.1";
    int         port     = 1883;
    const char *device   = "stm32-01";
    int         interval = 3;           /* 秒 */
    double      base_temp = 25.0;
    double      base_humi = 60.0;
    int         opt;

    while ((opt = getopt(argc, argv, "H:p:d:i:t:u:h")) != -1) {
        switch (opt) {
        case 'H': host = optarg; break;
        case 'p': port = atoi(optarg); break;
        case 'd': device = optarg; break;
        case 'i': interval = atoi(optarg); break;
        case 't': base_temp = atof(optarg); break;
        case 'u': base_humi = atof(optarg); break;
        default:
            printf("用法: %s [-H 主机] [-p 端口] [-d 设备名] [-i 间隔秒] [-t 基准温度] [-u 基准湿度]\n", argv[0]);
            return 1;
        }
    }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    char uri[128];
    snprintf(uri, sizeof(uri), "tcp://%s:%d", host, port);

    /*
     * client_id 必须每个设备唯一。
     * 如果多个模拟设备用同一个 id 连 broker，后连上的会把先连上的顶掉，
     * 表现为“设备轮流掉线/轮流在线”，非常难排查。
     */
    char client_id[64];
    snprintf(client_id, sizeof(client_id), "sensor-sim-%s", device);

    MQTTClient client;
    int rc = MQTTClient_create(&client, uri, client_id, MQTTCLIENT_PERSISTENCE_NONE, NULL);
    if (rc != MQTTCLIENT_SUCCESS) {
        fprintf(stderr, "创建 MQTT 客户端失败: %d\n", rc);
        return 1;
    }

    MQTTClient_connectOptions opts = MQTTClient_connectOptions_initializer;
    opts.keepAliveInterval = 20;
    opts.connectTimeout    = 5;

    rc = MQTTClient_connect(client, &opts);
    if (rc != MQTTCLIENT_SUCCESS) {
        fprintf(stderr, "连接 %s 失败: %d（请确认 mosquitto 已启动）\n", uri, rc);
        MQTTClient_destroy(&client);
        return 1;
    }

    char topic[128];
    snprintf(topic, sizeof(topic), "sensor/%s/data", device);

    printf("模拟设备 %s 已连接 %s，每 %d 秒上报一次，主题 %s\n",
           device, uri, interval, topic);

    unsigned int seed = (unsigned int)time(NULL);
    double temp = base_temp;
    double humi = base_humi;

    while (g_running) {
        /* 在基准值附近做小幅随机波动，看起来像真实传感器 */
        temp = base_temp + ((double)(rand_r(&seed) % 100) / 100.0 - 0.5) * 2.0;
        humi = base_humi + ((double)(rand_r(&seed) % 100) / 100.0 - 0.5) * 8.0;

        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "device", device);
        cJSON_AddNumberToObject(root, "temp", temp);
        cJSON_AddNumberToObject(root, "humi", humi);
        cJSON_AddNumberToObject(root, "ts",   (double)time(NULL));

        char *text = cJSON_PrintUnformatted(root);
        if (text != NULL) {
            MQTTClient_message msg = MQTTClient_message_initializer;
            msg.payload    = text;
            msg.payloadlen = (int)strlen(text);
            msg.qos        = 0;

            MQTTClient_deliveryToken dt;
            if (MQTTClient_publishMessage(client, topic, &msg, &dt) == MQTTCLIENT_SUCCESS) {
                printf("已发送: %s\n", text);
            } else {
                printf("发送失败\n");
            }
            cJSON_free(text);
        }
        cJSON_Delete(root);

        /* 睡眠期间也要能响应 Ctrl+C */
        for (int i = 0; i < interval * 10 && g_running; i++) {
            usleep(100 * 1000);
        }
    }

    MQTTClient_disconnect(client, 1000);
    MQTTClient_destroy(&client);
    printf("模拟设备退出\n");
    return 0;
}
