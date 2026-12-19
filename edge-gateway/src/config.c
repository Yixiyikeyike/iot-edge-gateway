/*
 * config.c —— 配置文件解析与热加载
 *
 * 配置文件格式：最简单的 key = value（类似 ini，但不分 section）
 *   - 以 # 开头的是注释
 *   - 空行忽略
 *   - 值两边的空格会被去掉
 *
 * 为什么不用现成的库（libconfig / inih）？
 *   这个项目的配置项只有二十来行，手写解析器 100 行以内就能覆盖，
 *   也能展示"词法处理 + 容错"的细节，代码量和可读性都比较合适。
 *
 * 热加载：收到 SIGHUP 时调用 config_reload()，重新读文件并整体替换配置。
 *   替换动作在锁内完成，保证其它线程不会读到"一半新一半旧"的配置。
 */
#include "gw.h"

gw_config_t     g_cfg;
pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_cfg_path[256] = "/etc/gateway.conf";

void config_lock(void)   { pthread_mutex_lock(&g_cfg_lock); }
void config_unlock(void) { pthread_mutex_unlock(&g_cfg_lock); }

/* 去掉字符串首尾空白，返回新的起始指针 */
static char *trim(char *s)
{
    if (s == NULL) {
        return NULL;
    }
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
                       end[-1] == '\r' || end[-1] == '\n')) {
        end--;
    }
    *end = '\0';
    return s;
}

/* 给配置结构体填默认值：即使配置文件缺项，程序也能跑起来 */
static void config_defaults(gw_config_t *c)
{
    memset(c, 0, sizeof(*c));

    safe_strcpy(c->broker_uri,   sizeof(c->broker_uri),   "tcp://127.0.0.1:1883");
    safe_strcpy(c->client_id,    sizeof(c->client_id),    "gw-vexpress-01");
    c->username[0] = '\0';
    c->password[0] = '\0';

    safe_strcpy(c->topic_sensor, sizeof(c->topic_sensor), "sensor/+/data");
    safe_strcpy(c->topic_cmd,    sizeof(c->topic_cmd),    "cmd/actuator");
    safe_strcpy(c->topic_upload, sizeof(c->topic_upload), "gw/telemetry");
    safe_strcpy(c->topic_ack,    sizeof(c->topic_ack),    "gw/ack");
    safe_strcpy(c->topic_alarm,  sizeof(c->topic_alarm),  "gw/alarm");

    safe_strcpy(c->db_path, sizeof(c->db_path), "/data/gateway.db");
    c->retain_hours = 24;
    c->max_rows     = GW_MAX_ROWS_DEFAULT;

    c->temp_max       = 35.0;
    c->humi_max       = 80.0;
    c->alarm_cooldown = 30;
    c->device_timeout_seconds = 15;   /* 15 秒没数据就算设备离线 */

    c->gpio_mode   = 0;     /* 默认模拟模式，避免没有真实 GPIO 时出错 */
    c->gpio_buzzer = 513;
    c->gpio_servo  = 514;
    c->gpio_led    = 512;

    c->sample_interval_ms = 5000;
    c->status_port        = 8080;
    c->log_level          = LOG_INFO;
    safe_strcpy(c->log_path, sizeof(c->log_path), "/var/log/gateway.log");
}

/* 解析一个 key=value 到结构体；未知 key 只告警不报错 */
static void config_set(gw_config_t *c, const char *key, const char *val)
{
    if (strcmp(key, "broker_uri") == 0)        safe_strcpy(c->broker_uri, sizeof(c->broker_uri), val);
    else if (strcmp(key, "client_id") == 0)    safe_strcpy(c->client_id, sizeof(c->client_id), val);
    else if (strcmp(key, "username") == 0)     safe_strcpy(c->username, sizeof(c->username), val);
    else if (strcmp(key, "password") == 0)     safe_strcpy(c->password, sizeof(c->password), val);
    else if (strcmp(key, "topic_sensor") == 0) safe_strcpy(c->topic_sensor, sizeof(c->topic_sensor), val);
    else if (strcmp(key, "topic_cmd") == 0)    safe_strcpy(c->topic_cmd, sizeof(c->topic_cmd), val);
    else if (strcmp(key, "topic_upload") == 0) safe_strcpy(c->topic_upload, sizeof(c->topic_upload), val);
    else if (strcmp(key, "topic_ack") == 0)    safe_strcpy(c->topic_ack, sizeof(c->topic_ack), val);
    else if (strcmp(key, "topic_alarm") == 0)  safe_strcpy(c->topic_alarm, sizeof(c->topic_alarm), val);
    else if (strcmp(key, "db_path") == 0)      safe_strcpy(c->db_path, sizeof(c->db_path), val);
    else if (strcmp(key, "retain_hours") == 0) c->retain_hours = atoi(val);
    else if (strcmp(key, "max_rows") == 0)     c->max_rows = atoi(val);
    else if (strcmp(key, "temp_max") == 0)     c->temp_max = atof(val);
    else if (strcmp(key, "humi_max") == 0)     c->humi_max = atof(val);
    else if (strcmp(key, "alarm_cooldown") == 0) c->alarm_cooldown = atoi(val);
    else if (strcmp(key, "gpio_mode") == 0)    c->gpio_mode = atoi(val);
    else if (strcmp(key, "gpio_buzzer") == 0)  c->gpio_buzzer = atoi(val);
    else if (strcmp(key, "gpio_servo") == 0)   c->gpio_servo = atoi(val);
    else if (strcmp(key, "gpio_led") == 0)     c->gpio_led = atoi(val);
    else if (strcmp(key, "sample_interval_ms") == 0) c->sample_interval_ms = atoi(val);
    else if (strcmp(key, "status_port") == 0)  c->status_port = atoi(val);
    else if (strcmp(key, "device_timeout_seconds") == 0) c->device_timeout_seconds = atoi(val);
    else if (strncmp(key, "device.", 7) == 0) {
        /*
         * 按设备覆盖阈值，格式：device.<设备名>.<字段> = 值
         * 例如：device.stm32-01.temp_max = 40
         * 这样大多数设备共用全局阈值，个别设备（冷库/机房）可以单独设置。
         */
        char spec[128];
        safe_strcpy(spec, sizeof(spec), key + 7);

        char *dot = strrchr(spec, '.');
        if (dot == NULL || dot == spec || dot[1] == '\0') {
            LOGW("按设备配置格式错误（应为 device.<设备名>.<字段>）：%s", key);
        } else {
            *dot = '\0';
            const char *dev_id = spec;
            const char *field  = dot + 1;

            int idx = -1;
            for (int i = 0; i < c->dev_cfg_count; i++) {
                if (strcmp(c->dev_cfg[i].id, dev_id) == 0) {
                    idx = i;
                    break;
                }
            }
            if (idx < 0) {
                if (c->dev_cfg_count >= GW_MAX_DEV_CFG) {
                    LOGW("按设备配置超过上限 %d，忽略：%s", GW_MAX_DEV_CFG, key);
                    return;
                }
                idx = c->dev_cfg_count++;
                memset(&c->dev_cfg[idx], 0, sizeof(c->dev_cfg[idx]));
                safe_strcpy(c->dev_cfg[idx].id, sizeof(c->dev_cfg[idx].id), dev_id);
            }

            if (strcmp(field, "temp_max") == 0) {
                c->dev_cfg[idx].temp_max = atof(val);
            } else if (strcmp(field, "humi_max") == 0) {
                c->dev_cfg[idx].humi_max = atof(val);
            } else {
                LOGW("未知的设备级配置字段：%s", field);
            }
        }
    }
    else if (strcmp(key, "log_level") == 0)    c->log_level = atoi(val);
    else if (strcmp(key, "log_path") == 0)     safe_strcpy(c->log_path, sizeof(c->log_path), val);
    else {
        LOGW("配置文件中有未知配置项: %s = %s（已忽略）", key, val);
    }
}

/* 真正读文件的函数：解析到调用者传入的结构体 */
static int config_parse_file(const char *path, gw_config_t *out)
{
    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        LOGE("打开配置文件失败 %s: %s", path, strerror(errno));
        return -1;
    }

    config_defaults(out);

    char line[512];
    int  line_no = 0;

    while (fgets(line, sizeof(line), fp) != NULL) {
        line_no++;

        char *p = trim(line);
        if (*p == '\0' || *p == '#') {
            continue;               /* 空行与注释 */
        }

        char *eq = strchr(p, '=');
        if (eq == NULL) {
            LOGW("配置文件第 %d 行缺少 '='，已跳过: %s", line_no, p);
            continue;
        }

        *eq = '\0';
        char *key = trim(p);
        char *val = trim(eq + 1);

        if (*key == '\0') {
            LOGW("配置文件第 %d 行 key 为空，已跳过", line_no);
            continue;
        }

        config_set(out, key, val);
    }

    fclose(fp);
    return 0;
}

int config_load(const char *path)
{
    gw_config_t tmp;

    if (path != NULL && path[0] != '\0') {
        safe_strcpy(g_cfg_path, sizeof(g_cfg_path), path);
    }

    if (config_parse_file(g_cfg_path, &tmp) != 0) {
        return -1;
    }

    config_lock();
    g_cfg = tmp;
    config_unlock();

    log_set_level(tmp.log_level);
    LOGI("配置加载完成: %s", g_cfg_path);
    return 0;
}

/*
 * 热加载：SIGHUP 触发。
 * 注意：db_path 这类"已经打开的资源"改配置不会立即生效，
 * 需要重启进程；这里只更新内存中的配置，并在日志里说明。
 */
int config_reload(void)
{
    gw_config_t tmp;

    if (config_parse_file(g_cfg_path, &tmp) != 0) {
        LOGW("配置重载失败，继续使用旧配置");
        return -1;
    }

    config_lock();
    /*
     * 保留“重启才生效”的字段，避免其它线程误以为资源换了：
     *   db_path     —— SQLite 连接已经打开
     *   log_path    —— 日志文件已经 fopen
     *   status_port —— socket 已经 bind
     * 这样 g_cfg 永远等于“当前真正生效的状态”，配置不会说谎。
     */
    safe_strcpy(tmp.db_path, sizeof(tmp.db_path), g_cfg.db_path);
    safe_strcpy(tmp.log_path, sizeof(tmp.log_path), g_cfg.log_path);
    tmp.status_port = g_cfg.status_port;

    g_cfg = tmp;
    config_unlock();

    log_set_level(tmp.log_level);
    LOGI("配置已热重载（阈值/周期/设备超时立即生效；db_path/log_path/status_port 需重启）");
    return 0;
}

void config_dump(void)
{
    config_lock();

    LOGI("================ 当前配置 ================");
    LOGI("MQTT   : %s  client_id=%s", g_cfg.broker_uri, g_cfg.client_id);
    LOGI("主题   : sensor=%s cmd=%s", g_cfg.topic_sensor, g_cfg.topic_cmd);
    LOGI("       : upload=%s ack=%s alarm=%s",
         g_cfg.topic_upload, g_cfg.topic_ack, g_cfg.topic_alarm);
    LOGI("数据库 : %s  保留 %d 小时 / 最多 %d 行",
         g_cfg.db_path, g_cfg.retain_hours, g_cfg.max_rows);
    LOGI("告警   : 温度>%.1f℃ 或 湿度>%.1f%%  冷却 %d 秒",
         g_cfg.temp_max, g_cfg.humi_max, g_cfg.alarm_cooldown);
    LOGI("设备   : 离线判定 %d 秒；按设备覆盖阈值 %d 条",
         g_cfg.device_timeout_seconds, g_cfg.dev_cfg_count);
    for (int i = 0; i < g_cfg.dev_cfg_count; i++) {
        LOGI("         %-12s 温度>%.1f 湿度>%.1f",
             g_cfg.dev_cfg[i].id,
             g_cfg.dev_cfg[i].temp_max > 0 ? g_cfg.dev_cfg[i].temp_max : g_cfg.temp_max,
             g_cfg.dev_cfg[i].humi_max > 0 ? g_cfg.dev_cfg[i].humi_max : g_cfg.humi_max);
    }
    LOGI("GPIO   : mode=%s buzzer=%d servo=%d led=%d",
         g_cfg.gpio_mode == 1 ? "sysfs" : "sim",
         g_cfg.gpio_buzzer, g_cfg.gpio_servo, g_cfg.gpio_led);
    LOGI("采集   : 周期 %d ms   状态服务端口 %d   日志级别 %d",
         g_cfg.sample_interval_ms, g_cfg.status_port, g_cfg.log_level);
    LOGI("==========================================");

    config_unlock();
}
