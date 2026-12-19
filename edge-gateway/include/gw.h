/*
 * gw.h —— 边缘网关公共头文件（多设备版）
 *
 * 与单设备版相比的变化：
 *   1. 新增“设备注册表”：每个远端 MCU 一份独立状态（最新值、最后活跃、告警冷却、阈值）
 *   2. 配置结构里增加“按设备覆盖的阈值”和“设备离线超时”
 *   3. 队列只负责传输数据；“最新值”改由设备注册表维护
 *
 * 设计原则：
 *   - 每个模块只暴露 start/stop 两个接口，内部细节对外不可见
 *   - 线程之间只通过“队列 + 互斥锁”或“加锁的共享变量”通信，不共享裸指针
 */
#ifndef GW_H
#define GW_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

/* ---------- 常量 ---------- */

#define GW_VERSION          "2.0.0"
#define GW_MAX_DEVICE_LEN   32
#define GW_QUEUE_CAPACITY   256     /* 采集队列容量，满了就丢最旧的 */
#define GW_MAX_ROWS_DEFAULT 5000    /* 数据库最多保留多少条记录 */
#define GW_HEARTBEAT_NUM    5       /* 被监控的线程数量 */

/*
 * 最多同时接入多少个远端设备。
 * 用固定数组而不是动态分配：设备数有上限，内存可控、无碎片，
 * 查找就是几十次字符串比较，微秒级，不需要哈希表。
 */
#define GW_MAX_DEVICES      256

/* 配置文件里最多能写多少个“按设备覆盖”的阈值 */
#define GW_MAX_DEV_CFG      32

/* 线程编号：用于心跳监控，排查“某个线程卡死” */
enum {
    HB_STORAGE = 0,   /* 存储线程 */
    HB_COLLECTOR,     /* 采集线程 */
    HB_ALARM,         /* 告警线程 */
    HB_STATUS,        /* 状态服务线程 */
    HB_MAIN,          /* 主线程 */
};

/* ---------- 采集数据 ---------- */

/* 一条传感器数据 */
typedef struct {
    time_t ts;                       /* 采集时间（epoch 秒） */
    char   device[GW_MAX_DEVICE_LEN];/* 设备名，如 stm32-01 */
    double temp;                     /* 温度 ℃ */
    double humi;                     /* 湿度 % */
} measurement_t;

/* ---------- 设备注册表 ---------- */

/* 一个设备的运行时状态（由 device.c 统一管理） */
typedef struct {
    char          id[GW_MAX_DEVICE_LEN];
    measurement_t last;        /* 该设备最新一条数据 */
    time_t        last_seen;   /* 最后一次收到数据的时间（服务器时间） */
    time_t        last_alarm;  /* 该设备上次告警时间（用于冷却） */
    int           has_data;    /* 是否已有数据 */
    int           drops;       /* 因队列满被丢弃的条数（调试用） */
} gw_device_t;

/* 配置文件里“按设备覆盖”的阈值；0 表示不覆盖，沿用全局值 */
typedef struct {
    char   id[GW_MAX_DEVICE_LEN];
    double temp_max;
    double humi_max;
} gw_device_cfg_t;

void device_init(void);

/* 更新（或自动注册）一个设备，返回 0 成功，-1 表示设备表已满 */
int  device_update(const measurement_t *m);

/* 累计成功进入设备表的遥测条数（压测/监控用） */
uint64_t device_rx_total(void);

int  device_count(void);

/* 按索引拷贝一份快照，避免调用者长时间持锁；0 成功 */
int  device_snapshot(int index, gw_device_t *out);

/* 按设备名查询；0 成功，-1 不存在 */
int  device_get(const char *id, gw_device_t *out);

/* 记录“该设备刚告警”，用于冷却判断 */
void device_mark_alarm(const char *id);

/* 根据最后活跃时间判断在线 */
int  device_is_online(const gw_device_t *d, int timeout_seconds);

/* 取该设备实际生效的阈值（先查按设备配置，再回落全局） */
double device_temp_max(const gw_device_t *d);
double device_humi_max(const gw_device_t *d);

/* ---------- 配置 ---------- */

/*
 * 全局配置。所有线程都会读它，SIGHUP 触发重载时会写它，
 * 因此约定：读写配置必须持有 g_cfg_lock（见 config.c）。
 */
typedef struct {
    /* MQTT 连接参数 */
    char broker_uri[128];      /* 形如 tcp://127.0.0.1:1883 */
    char client_id[64];
    char username[32];
    char password[32];

    /* MQTT 主题 */
    char topic_sensor[128];    /* 订阅：传感器上报，支持通配符 sensor/+/data */
    char topic_cmd[128];       /* 订阅：上位机下发指令 */
    char topic_upload[128];    /* 发布：转发给服务器的遥测数据 */
    char topic_ack[128];       /* 发布：指令执行回执 */
    char topic_alarm[128];     /* 发布：告警事件 */

    /* 存储 */
    char db_path[128];         /* SQLite 数据库文件路径 */
    int  retain_hours;         /* 滚动窗口：只保留最近 N 小时的数据 */
    int  max_rows;             /* 滚动窗口：最多保留 N 条记录 */

    /* 告警（全局默认值，可被按设备配置覆盖） */
    double temp_max;           /* 温度上限（摄氏度） */
    double humi_max;           /* 湿度上限（百分比） */
    int    alarm_cooldown;     /* 同一设备告警的最小间隔（秒） */
    int    device_timeout_seconds; /* 超过这么久没数据就认为设备离线 */

    /* 按设备覆盖的阈值 */
    gw_device_cfg_t dev_cfg[GW_MAX_DEV_CFG];
    int             dev_cfg_count;

    /* 执行器（GPIO） */
    int  gpio_mode;            /* 0 = 模拟（写状态文件），1 = 真 GPIO（sysfs） */
    int  gpio_buzzer;          /* 蜂鸣器 GPIO 编号 */
    int  gpio_servo;           /* 舵机 GPIO 编号 */
    int  gpio_led;             /* 状态灯 GPIO 编号 */

    /* 其它 */
    int  sample_interval_ms;   /* 本地采集周期（毫秒） */
    int  status_port;          /* TCP 状态服务端口，0 表示关闭 */
    int  log_level;            /* 0=DEBUG 1=INFO 2=WARN 3=ERROR */
    char log_path[128];
} gw_config_t;

extern gw_config_t  g_cfg;
extern pthread_mutex_t g_cfg_lock;

void config_lock(void);
void config_unlock(void);

int  config_load(const char *path);
int  config_reload(void);
void config_dump(void);

/* ---------- 采集队列 ---------- */

int  meas_queue_init(void);
void meas_queue_destroy(void);
/* 入队；队列满时丢弃最旧的一条并返回 -1（同时记录日志） */
int  meas_queue_push(const measurement_t *m);
/* 出队；超时返回 -1，成功返回 0 */
int  meas_queue_pop(measurement_t *out, int timeout_ms);
int  meas_queue_length(void);
/* 累计因队列满被丢弃的条数（压测/监控用） */
uint64_t meas_queue_drops(void);

/* ---------- 日志 ---------- */

enum { LOG_DEBUG = 0, LOG_INFO, LOG_WARN, LOG_ERROR };

int  log_init(const char *path, int level);
void log_set_level(int level);
void log_msg(int level, const char *fmt, ...);
void log_close(void);

#define LOGD(...) log_msg(LOG_DEBUG, __VA_ARGS__)
#define LOGI(...) log_msg(LOG_INFO,  __VA_ARGS__)
#define LOGW(...) log_msg(LOG_WARN,  __VA_ARGS__)
#define LOGE(...) log_msg(LOG_ERROR, __VA_ARGS__)

/* ---------- 心跳（watchdog 用） ---------- */

void     hb_mark(int id);
time_t   hb_last(int id);
const char *hb_name(int id);

/* ---------- 各模块 ---------- */

int  storage_start(void);
void storage_stop(void);
int  storage_count(void);
int  storage_cleanup(void);

int  collector_start(void);
void collector_stop(void);

int  alarm_start(void);
void alarm_stop(void);
int  alarm_count(void);

int  mqtt_start(void);
void mqtt_stop(void);
int  mqtt_is_connected(void);
int  mqtt_publish(const char *topic, const char *json, int qos, int retain);

int  actuator_start(void);
void actuator_stop(void);
int  actuator_apply(const char *device, int value);
void actuator_state_json(char *buf, size_t size);

int  status_srv_start(void);
void status_srv_stop(void);
void status_build_json(char *buf, size_t size);

/* ---------- 全局运行标志 ---------- */

extern volatile sig_atomic_t g_running;
extern time_t                g_start_time;

void now_string(char *buf, size_t size);
void safe_strcpy(char *dst, size_t size, const char *src);

#endif /* GW_H */
