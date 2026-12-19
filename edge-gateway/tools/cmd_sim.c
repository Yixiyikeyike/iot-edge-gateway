/*
 * cmd_sim.c —— 模拟 Qt 上位机下发控制指令
 *
 * 用法：
 *   ./cmd_sim -d buzzer -v 1      # 让蜂鸣器响
 *   ./cmd_sim -d buzzer -v 0      # 停
 *   ./cmd_sim -d servo  -v 90     # 舵机转到 90 度
 *   ./cmd_sim -d led    -v 1      # 点亮状态灯
 *
 * 对应网关侧的 cmd/actuator 主题，网关收到后会：
 *   解析 JSON → 写 GPIO（或模拟状态文件）→ 回执到 gw/ack
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <MQTTClient.h>
#include <cjson/cJSON.h>

int main(int argc, char *argv[])
{
    /* 行缓冲，保证输出能实时显示 */
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char *host   = "127.0.0.1";
    int         port   = 1883;
    const char *device = "buzzer";
    int         value  = 1;
    int         opt;

    while ((opt = getopt(argc, argv, "H:p:d:v:h")) != -1) {
        switch (opt) {
        case 'H': host = optarg; break;
        case 'p': port = atoi(optarg); break;
        case 'd': device = optarg; break;
        case 'v': value = atoi(optarg); break;
        default:
            printf("用法: %s [-H 主机] [-p 端口] [-d 执行器] [-v 值]\n"
                   "  执行器: buzzer(0/1)  servo(0~180)  led(0/1)\n", argv[0]);
            return 1;
        }
    }

    char uri[128];
    snprintf(uri, sizeof(uri), "tcp://%s:%d", host, port);

    MQTTClient client;
    if (MQTTClient_create(&client, uri, "cmd-sim",
                          MQTTCLIENT_PERSISTENCE_NONE, NULL) != MQTTCLIENT_SUCCESS) {
        fprintf(stderr, "创建客户端失败\n");
        return 1;
    }

    MQTTClient_connectOptions opts = MQTTClient_connectOptions_initializer;
    opts.keepAliveInterval = 20;
    opts.connectTimeout    = 5;

    if (MQTTClient_connect(client, &opts) != MQTTCLIENT_SUCCESS) {
        fprintf(stderr, "连接 %s 失败（mosquitto 起了吗？）\n", uri);
        MQTTClient_destroy(&client);
        return 1;
    }

    /* 组装指令 JSON */
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device", device);
    cJSON_AddNumberToObject(root, "value", value);

    char *text = cJSON_PrintUnformatted(root);
    printf("下发指令: 主题=cmd/actuator 内容=%s\n", text);

    MQTTClient_message msg = MQTTClient_message_initializer;
    msg.payload    = text;
    msg.payloadlen = (int)strlen(text);
    msg.qos        = 1;         /* 指令用 QoS1，确保送达 */

    MQTTClient_deliveryToken dt;
    int rc = MQTTClient_publishMessage(client, "cmd/actuator", &msg, &dt);
    if (rc == MQTTCLIENT_SUCCESS) {
        MQTTClient_waitForCompletion(client, dt, 2000);
        printf("指令已发送\n");
    } else {
        printf("发送失败: %d\n", rc);
    }

    cJSON_free(text);
    cJSON_Delete(root);

    MQTTClient_disconnect(client, 1000);
    MQTTClient_destroy(&client);
    return rc == MQTTCLIENT_SUCCESS ? 0 : 1;
}
