/*
 * actuator.c —— 执行器（GPIO 输出）模块
 *
 * 对应项目里的"下行控制"：上位机通过 MQTT 发指令 → 网关解析 → 写 GPIO。
 *
 * 这里做了两种模式，方便在没有真实硬件时调试：
 *   gpio_mode = 0（模拟）：把执行器状态写到 /tmp/actuator_state.json，
 *                          用 `cat` 就能看到"灯/蜂鸣器/舵机"当前状态
 *   gpio_mode = 1（真实）：通过 sysfs 操作 /sys/class/gpio，
 *                          这是嵌入式 Linux 上最通用的 GPIO 控制方式
 *
 * 设计思路：为什么不直接在 MQTT 回调里写 GPIO？
 *   因为以后要换成 I2C 扩展芯片、或者要加"执行结果上报"，
 *   把"执行动作"收敛成一个模块，回调只负责解析协议，职责更清晰。
 */
#include "gw.h"
#include <cjson/cJSON.h>

/* 当前执行器状态：0/1 表示开关，servo 存角度（0~180） */
static struct {
    int buzzer;    /* 蜂鸣器：1 响 */
    int servo;     /* 舵机：0~180 度 */
    int led;       /* 状态灯：1 亮 */
} g_state;

static pthread_mutex_t g_act_lock = PTHREAD_MUTEX_INITIALIZER;

/* ---------- GPIO sysfs 辅助函数 ---------- */

/* 导出 GPIO：往 /sys/class/gpio/export 写编号即可 */
static int gpio_export(int gpio)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d", gpio);

    /* 已经导出过就不用重复写（重复写会返回 busy） */
    if (access(path, F_OK) == 0) {
        return 0;
    }

    int fd = open("/sys/class/gpio/export", O_WRONLY);
    if (fd < 0) {
        LOGW("导出 GPIO%d 失败: %s（可能内核未启用 CONFIG_GPIO_SYSFS）", gpio, strerror(errno));
        return -1;
    }
    char buf[16];
    int  len = snprintf(buf, sizeof(buf), "%d", gpio);
    if (write(fd, buf, len) != len) {
        LOGW("写 export 失败 GPIO%d: %s", gpio, strerror(errno));
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* 设置方向为输出 */
static int gpio_direction_out(int gpio)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", gpio);

    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        return -1;
    }
    if (write(fd, "out", 3) != 3) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* 写电平：1 高，0 低 */
static int gpio_write(int gpio, int value)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", gpio);

    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        return -1;
    }
    /* 只写一个字符 '0' 或 '1' */
    if (write(fd, value ? "1" : "0", 1) != 1) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

/* 把状态写到模拟文件，方便 cat 查看 */
static void sim_write_state(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "buzzer", g_state.buzzer);
    cJSON_AddNumberToObject(root, "servo",  g_state.servo);
    cJSON_AddNumberToObject(root, "led",    g_state.led);

    char *text = cJSON_PrintUnformatted(root);
    if (text != NULL) {
        int fd = open("/tmp/actuator_state.json", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            if (write(fd, text, strlen(text)) < 0) {
                LOGW("写模拟状态文件失败: %s", strerror(errno));
            }
            close(fd);
        }
        cJSON_free(text);
    }
    cJSON_Delete(root);
}

/* 根据配置把某个执行器的电平真正写下去 */
static void output_one(const char *name, int gpio, int level)
{
    int mode;
    config_lock();
    mode = g_cfg.gpio_mode;
    config_unlock();

    if (mode == 1) {
        if (gpio_export(gpio) == 0) {
            gpio_direction_out(gpio);
            if (gpio_write(gpio, level) != 0) {
                LOGW("写 GPIO%d（%s）失败: %s", gpio, name, strerror(errno));
            }
        }
    }
    /* 模拟模式不操作硬件，只更新文件，最后统一写一次 */
}

int actuator_start(void)
{
    memset(&g_state, 0, sizeof(g_state));

    /* 上电先把所有输出置为低，避免舵机/蜂鸣器乱动 */
    config_lock();
    int gpio_buzzer = g_cfg.gpio_buzzer;
    int gpio_servo  = g_cfg.gpio_servo;
    int gpio_led    = g_cfg.gpio_led;
    int mode        = g_cfg.gpio_mode;
    config_unlock();

    output_one("buzzer", gpio_buzzer, 0);
    output_one("servo",  gpio_servo,  0);
    output_one("led",    gpio_led,    0);

    sim_write_state();
    LOGI("执行器就绪（模式：%s，buzzer=%d servo=%d led=%d）",
         mode == 1 ? "sysfs" : "模拟", gpio_buzzer, gpio_servo, gpio_led);
    return 0;
}

void actuator_stop(void)
{
    /* 退出前把输出归零，这是嵌入式设备的良好习惯 */
    config_lock();
    int gpio_buzzer = g_cfg.gpio_buzzer;
    int gpio_servo  = g_cfg.gpio_servo;
    int gpio_led    = g_cfg.gpio_led;
    config_unlock();

    output_one("buzzer", gpio_buzzer, 0);
    output_one("servo",  gpio_servo,  0);
    output_one("led",    gpio_led,    0);

    pthread_mutex_lock(&g_act_lock);
    g_state.buzzer = g_state.servo = g_state.led = 0;
    pthread_mutex_unlock(&g_act_lock);
    sim_write_state();
    LOGI("执行器已复位");
}

/*
 * 执行一条控制指令
 *   device: "buzzer" / "servo" / "led"
 *   value : buzzer、led 取 0/1；servo 取 0~180
 * 返回 0 成功，-1 参数错误
 */
int actuator_apply(const char *device, int value)
{
    if (device == NULL) {
        return -1;
    }

    config_lock();
    int gpio_buzzer = g_cfg.gpio_buzzer;
    int gpio_servo  = g_cfg.gpio_servo;
    int gpio_led    = g_cfg.gpio_led;
    config_unlock();

    pthread_mutex_lock(&g_act_lock);

    if (strcmp(device, "buzzer") == 0) {
        g_state.buzzer = value ? 1 : 0;
        output_one("buzzer", gpio_buzzer, g_state.buzzer);
        LOGI("执行指令：蜂鸣器 -> %s", g_state.buzzer ? "响" : "停");

    } else if (strcmp(device, "led") == 0) {
        g_state.led = value ? 1 : 0;
        output_one("led", gpio_led, g_state.led);
        LOGI("执行指令：状态灯 -> %s", g_state.led ? "亮" : "灭");

    } else if (strcmp(device, "servo") == 0) {
        /* 这里用 GPIO 只能模拟"开/关"，真实舵机需要 PWM；
         * 所以保留角度值用于显示，电平按"角度是否大于 0"来给。 */
        if (value < 0)   { value = 0; }
        if (value > 180) { value = 180; }
        g_state.servo = value;
        output_one("servo", gpio_servo, value > 0 ? 1 : 0);
        LOGI("执行指令：舵机 -> %d 度（GPIO 输出 %d）", value, value > 0 ? 1 : 0);

    } else {
        pthread_mutex_unlock(&g_act_lock);
        LOGW("未知的执行器: %s", device);
        return -1;
    }

    pthread_mutex_unlock(&g_act_lock);
    sim_write_state();      /* 模拟模式下更新状态文件 */
    return 0;
}

void actuator_state_json(char *buf, size_t size)
{
    pthread_mutex_lock(&g_act_lock);
    snprintf(buf, size, "{\"buzzer\":%d,\"servo\":%d,\"led\":%d}",
             g_state.buzzer, g_state.servo, g_state.led);
    pthread_mutex_unlock(&g_act_lock);
}
