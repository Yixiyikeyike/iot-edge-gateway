/*
 * mqtt_client.c —— MQTT 客户端（paho.mqtt.c）
 *
 * 网关与外界的所有交互都走 MQTT，本模块负责：
 *   1. 连接 broker，断线自动重连
 *   2. 订阅两个主题：
 *        sensor/+/data  —— 远端设备上报的温湿度
 *        cmd/actuator   —— 上位机下发的控制指令
 *   3. 消息到达时解析 JSON 并分发
 *
 * 线程说明：
 *   paho 的 MQTTClient 是"同步 API + 回调"模型。调用 MQTTClient_setCallbacks
 *   之后，库内部会创建自己的网络线程，msgarrvd 回调在该线程执行，
 *   所以不需要我们再开线程收消息。
 *   但连接/重连需要重试，所以额外开一个"连接守护线程"。
 *   两个线程共享 g_client，用 g_client_lock 保护，避免 publish 与 connect 并发。
 */
#include "gw.h"
#include <MQTTClient.h>
#include <cjson/cJSON.h>
#include <stdatomic.h>

static MQTTClient      g_client    = NULL;
static atomic_int      g_connected = 0;   /* 状态服务线程池会并发读取 */
static volatile int    g_mqtt_running = 0;
static pthread_t       g_tid;
static pthread_mutex_t g_client_lock = PTHREAD_MUTEX_INITIALIZER;

int mqtt_is_connected(void)
{
    return g_connected;
}

/* ---------- 发布 ---------- */

int mqtt_publish(const char *topic, const char *json, int qos, int retain)
{
    if (json == NULL) {
        return -1;
    }
    if (!g_connected || g_client == NULL) {
        LOGD("MQTT 未连接，丢弃一条发布");
        return -1;
    }

    /* topic 为 NULL 时用配置里的 upload 主题 */
    char tpc[128];
    if (topic != NULL && topic[0] != '\0') {
        safe_strcpy(tpc, sizeof(tpc), topic);
    } else {
        config_lock();
        safe_strcpy(tpc, sizeof(tpc), g_cfg.topic_upload);
        config_unlock();
    }

    MQTTClient_message msg = MQTTClient_message_initializer;
    msg.payload    = (void *)json;
    msg.payloadlen = (int)strlen(json);
    msg.qos        = qos;
    msg.retained   = retain;

    MQTTClient_deliveryToken dt;
    int rc;

    pthread_mutex_lock(&g_client_lock);
    rc = MQTTClient_publishMessage(g_client, tpc, &msg, &dt);
    pthread_mutex_unlock(&g_client_lock);

    if (rc != MQTTCLIENT_SUCCESS) {
        LOGW("发布到 %s 失败，错误码 %d", tpc, rc);
        return -1;
    }

    /*
     * 注意：这里绝对不能在 msgarrvd 回调里调用 MQTTClient_waitForCompletion！
     *
     * 原因：msgarrvd 运行在 paho 自己的网络线程上，而 waitForCompletion
     * 需要等待 broker 的 PUBACK，PUBACK 恰恰要由同一个网络线程来读取。
     * 于是在回调里等待 = 等自己，会阻塞到超时（2 秒），期间的其它消息
     * 全部得不到处理，表现为"发几条指令后网关就不响应了"。
     *
     * 正确做法：QoS>0 时只把消息交给 paho 的发送队列就返回，
     * 由库自己负责重传与确认。
     */
    return 0;
}

/* ---------- 消息处理 ---------- */

/* 上位机指令：{"device":"buzzer","value":1} */
static void handle_command(const char *payload, int len)
{
    cJSON *root = cJSON_ParseWithLength(payload, len);
    if (root == NULL) {
        LOGW("控制指令不是合法 JSON，已忽略");
        return;
    }

    cJSON *jdev = cJSON_GetObjectItem(root, "device");
    cJSON *jval = cJSON_GetObjectItem(root, "value");

    if (!cJSON_IsString(jdev) || !cJSON_IsNumber(jval)) {
        LOGW("控制指令缺少 device/value 字段，已忽略");
        cJSON_Delete(root);
        return;
    }

    const char *device = jdev->valuestring;
    int         value  = (int)jval->valuedouble;

    int result = actuator_apply(device, value);

    /* 回执 */
    cJSON *ack = cJSON_CreateObject();
    cJSON_AddStringToObject(ack, "device", device);
    cJSON_AddNumberToObject(ack, "value",  value);
    cJSON_AddStringToObject(ack, "result", result == 0 ? "ok" : "error");
    cJSON_AddNumberToObject(ack, "ts",     (double)time(NULL));

    char *text = cJSON_PrintUnformatted(ack);
    if (text != NULL) {
        char tpc[128];
        config_lock();
        safe_strcpy(tpc, sizeof(tpc), g_cfg.topic_ack);
        config_unlock();
        mqtt_publish(tpc, text, 1, 0);
        cJSON_free(text);
    }
    cJSON_Delete(ack);
    cJSON_Delete(root);
}

/* 传感器上报：{"device":"stm32-01","temp":25.3,"humi":60.1} */
static void handle_sensor(const char *payload, int len)
{
    cJSON *root = cJSON_ParseWithLength(payload, len);
    if (root == NULL) {
        LOGW("传感器数据不是合法 JSON，已忽略");
        return;
    }

    cJSON *jdev  = cJSON_GetObjectItem(root, "device");
    cJSON *jtemp = cJSON_GetObjectItem(root, "temp");
    cJSON *jhumi = cJSON_GetObjectItem(root, "humi");

    if (!cJSON_IsString(jdev) || !cJSON_IsNumber(jtemp) || !cJSON_IsNumber(jhumi)) {
        LOGW("传感器数据缺少 device/temp/humi 字段，已忽略");
        cJSON_Delete(root);
        return;
    }

    measurement_t m;
    memset(&m, 0, sizeof(m));
    m.ts   = time(NULL);
    m.temp = jtemp->valuedouble;
    m.humi = jhumi->valuedouble;
    safe_strcpy(m.device, sizeof(m.device), jdev->valuestring);

    LOGI("收到上报：%s 温度=%.1f 湿度=%.1f", m.device, m.temp, m.humi);

    /* 1) 更新该设备的最新值（告警线程使用；设备第一次出现会自动注册） */
    device_update(&m);

    /* 2) 入队，交给存储线程 */
    meas_queue_push(&m);

    /* 3) 转发给服务器 */
    cJSON *fwd = cJSON_CreateObject();
    cJSON_AddStringToObject(fwd, "device", m.device);
    cJSON_AddNumberToObject(fwd, "temp",   m.temp);
    cJSON_AddNumberToObject(fwd, "humi",   m.humi);
    cJSON_AddNumberToObject(fwd, "ts",     (double)m.ts);
    cJSON_AddNumberToObject(fwd, "gw_ts",  (double)time(NULL));
    cJSON_AddStringToObject(fwd, "source", "mqtt");

    char *text = cJSON_PrintUnformatted(fwd);
    if (text != NULL) {
        mqtt_publish(NULL, text, 0, 0);
        cJSON_free(text);
    }
    cJSON_Delete(fwd);
    cJSON_Delete(root);
}

/* paho 消息回调：运行在 paho 自己的网络线程里 */
static int on_message(void *context, char *topic_name, int topic_len,
                      MQTTClient_message *message)
{
    (void)context;
    (void)topic_len;

    char topic[128];
    safe_strcpy(topic, sizeof(topic), topic_name);

    char tpc_cmd[128];
    config_lock();
    safe_strcpy(tpc_cmd, sizeof(tpc_cmd), g_cfg.topic_cmd);
    config_unlock();

    LOGD("收到 MQTT 消息：主题=%s 长度=%d", topic, message->payloadlen);

    if (strcmp(topic, tpc_cmd) == 0) {
        handle_command((const char *)message->payload, message->payloadlen);
    } else {
        handle_sensor((const char *)message->payload, message->payloadlen);
    }

    MQTTClient_freeMessage(&message);
    MQTTClient_free(topic_name);
    return 1;
}

static void on_connlost(void *context, char *cause)
{
    (void)context;
    g_connected = 0;
    LOGW("MQTT 连接断开：%s（将自动重连）", cause ? cause : "未知原因");
}

static void on_delivered(void *context, MQTTClient_deliveryToken dt)
{
    (void)context;
    LOGD("消息投递完成 token=%d", dt);
}

/* ---------- 连接管理 ---------- */

static int mqtt_connect_once(void)
{
    char uri[128], cid[64], user[32], pass[32];
    char t_sensor[128], t_cmd[128];

    config_lock();
    safe_strcpy(uri,      sizeof(uri),      g_cfg.broker_uri);
    safe_strcpy(cid,      sizeof(cid),      g_cfg.client_id);
    safe_strcpy(user,     sizeof(user),     g_cfg.username);
    safe_strcpy(pass,     sizeof(pass),     g_cfg.password);
    safe_strcpy(t_sensor, sizeof(t_sensor), g_cfg.topic_sensor);
    safe_strcpy(t_cmd,    sizeof(t_cmd),    g_cfg.topic_cmd);
    config_unlock();

    pthread_mutex_lock(&g_client_lock);

    if (g_client == NULL) {
        int rc = MQTTClient_create(&g_client, uri, cid,
                                   MQTTCLIENT_PERSISTENCE_NONE, NULL);
        if (rc != MQTTCLIENT_SUCCESS) {
            pthread_mutex_unlock(&g_client_lock);
            LOGE("创建 MQTT 客户端失败，错误码 %d", rc);
            return -1;
        }
        MQTTClient_setCallbacks(g_client, NULL, on_connlost, on_message, on_delivered);
    }

    MQTTClient_connectOptions opts = MQTTClient_connectOptions_initializer;
    opts.keepAliveInterval = 30;     /* 30 秒心跳 */
    opts.cleansession      = 0;      /* 保留会话，重连后不丢离线消息 */
    opts.connectTimeout    = 5;

    if (user[0] != '\0') {
        opts.username = user;
        opts.password = pass;
    }

    int rc = MQTTClient_connect(g_client, &opts);
    if (rc != MQTTCLIENT_SUCCESS) {
        pthread_mutex_unlock(&g_client_lock);
        LOGW("连接 broker %s 失败，错误码 %d，1 秒后重试", uri, rc);
        return -1;
    }

    rc = MQTTClient_subscribe(g_client, t_sensor, 1);
    if (rc == MQTTCLIENT_SUCCESS) {
        LOGI("已订阅：%s", t_sensor);
    } else {
        LOGW("订阅 %s 失败，错误码 %d", t_sensor, rc);
    }

    rc = MQTTClient_subscribe(g_client, t_cmd, 1);
    if (rc == MQTTCLIENT_SUCCESS) {
        LOGI("已订阅：%s", t_cmd);
    } else {
        LOGW("订阅 %s 失败，错误码 %d", t_cmd, rc);
    }

    pthread_mutex_unlock(&g_client_lock);

    g_connected = 1;
    LOGI("MQTT 连接成功：%s（client_id=%s）", uri, cid);
    return 0;
}

/* 连接守护线程 */
static void *mqtt_thread(void *arg)
{
    (void)arg;

    while (g_mqtt_running) {
        if (!g_connected) {
            mqtt_connect_once();
        }
        sleep(1);
    }
    return NULL;
}

int mqtt_start(void)
{
    g_mqtt_running = 1;
    if (pthread_create(&g_tid, NULL, mqtt_thread, NULL) != 0) {
        LOGE("创建 MQTT 线程失败: %s", strerror(errno));
        g_mqtt_running = 0;
        return -1;
    }
    return 0;
}

void mqtt_stop(void)
{
    if (!g_mqtt_running) {
        return;
    }
    g_mqtt_running = 0;
    pthread_join(g_tid, NULL);

    pthread_mutex_lock(&g_client_lock);
    if (g_client != NULL) {
        if (g_connected) {
            MQTTClient_disconnect(g_client, 1000);
        }
        MQTTClient_destroy(&g_client);
        g_client = NULL;
    }
    g_connected = 0;
    pthread_mutex_unlock(&g_client_lock);

    LOGI("MQTT 模块已停止");
}
