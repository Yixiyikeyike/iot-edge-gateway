/*
 * log.c —— 日志模块
 *
 * 为什么自己写而不是用 syslog？
 *   1. 嵌入式设备上未必跑 syslogd，自己写文件最可控
 *   2. 需要带毫秒级时间戳，方便排查"线程卡在哪一步"
 *   3. 日志级别可以在运行期调整（配置热加载时会用到）
 *
 * 线程安全：用一把互斥锁保护文件写入，避免多线程交叉输出把日志写乱。
 */
#include "gw.h"

static FILE           *g_log_fp    = NULL;
static int             g_log_level = LOG_INFO;
static pthread_mutex_t g_log_lock  = PTHREAD_MUTEX_INITIALIZER;

/* 日志级别的字符串表示 */
static const char *level_name(int level)
{
    switch (level) {
    case LOG_DEBUG: return "DEBUG";
    case LOG_INFO:  return "INFO ";
    case LOG_WARN:  return "WARN ";
    case LOG_ERROR: return "ERROR";
    default:        return "?????";
    }
}

int log_init(const char *path, int level)
{
    g_log_level = level;

    if (path != NULL && path[0] != '\0') {
        /* 以追加方式打开，进程重启后日志会累积而不是覆盖 */
        g_log_fp = fopen(path, "a");
        if (g_log_fp == NULL) {
            /* 打不开日志文件不算致命错误，退化为只输出到终端 */
            fprintf(stderr, "[log] 无法打开日志文件 %s: %s，改为只输出到终端\n",
                    path, strerror(errno));
        }
    }
    return 0;
}

void log_set_level(int level)
{
    pthread_mutex_lock(&g_log_lock);
    g_log_level = level;
    pthread_mutex_unlock(&g_log_lock);
}

void log_msg(int level, const char *fmt, ...)
{
    /* 先做一次无锁的级别判断，避免高频 DEBUG 日志去抢锁 */
    if (level < g_log_level) {
        return;
    }

    /* 取带毫秒的时间戳：排查时序问题时毫秒很重要 */
    struct timespec ts;
    struct tm       tm_buf;
    char            time_str[32];

    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm_buf);
    strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &tm_buf);

    pthread_mutex_lock(&g_log_lock);

    /* 输出格式：[时间.毫秒][级别][线程ID] 内容 */
    fprintf(stderr, "[%s.%03ld][%s][%lu] ", time_str, ts.tv_nsec / 1000000,
            level_name(level), (unsigned long)pthread_self());

    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);

    if (g_log_fp != NULL) {
        fprintf(g_log_fp, "[%s.%03ld][%s][%lu] ", time_str, ts.tv_nsec / 1000000,
                level_name(level), (unsigned long)pthread_self());
        va_start(ap, fmt);
        vfprintf(g_log_fp, fmt, ap);
        va_end(ap);
        fputc('\n', g_log_fp);
        fflush(g_log_fp);   /* 嵌入式场景下崩溃前也要保证日志落盘 */
    }

    pthread_mutex_unlock(&g_log_lock);
}

void log_close(void)
{
    pthread_mutex_lock(&g_log_lock);
    if (g_log_fp != NULL) {
        fclose(g_log_fp);
        g_log_fp = NULL;
    }
    pthread_mutex_unlock(&g_log_lock);
}

/* ---------- 时间工具 ---------- */

void now_string(char *buf, size_t size)
{
    struct timespec ts;
    struct tm       tm_buf;

    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm_buf);
    strftime(buf, size, "%Y-%m-%d %H:%M:%S", &tm_buf);
}

void safe_strcpy(char *dst, size_t size, const char *src)
{
    if (size == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    strncpy(dst, src, size - 1);
    dst[size - 1] = '\0';
}

/* ---------- 心跳 ---------- *
 * 每个工作线程在循环末尾调用 hb_mark()，watchdog（告警线程里）周期性检查
 * 各线程上次心跳距今多久，超时说明该线程可能卡死，立刻打日志。
 */
static time_t          g_hb_time[GW_HEARTBEAT_NUM];
static pthread_mutex_t g_hb_lock = PTHREAD_MUTEX_INITIALIZER;

static const char *g_hb_names[GW_HEARTBEAT_NUM] = {
    "storage", "collector", "alarm", "status", "main"
};

void hb_mark(int id)
{
    if (id < 0 || id >= GW_HEARTBEAT_NUM) {
        return;
    }
    pthread_mutex_lock(&g_hb_lock);
    g_hb_time[id] = time(NULL);
    pthread_mutex_unlock(&g_hb_lock);
}

time_t hb_last(int id)
{
    time_t t;

    if (id < 0 || id >= GW_HEARTBEAT_NUM) {
        return 0;
    }
    pthread_mutex_lock(&g_hb_lock);
    t = g_hb_time[id];
    pthread_mutex_unlock(&g_hb_lock);
    return t;
}

const char *hb_name(int id)
{
    if (id < 0 || id >= GW_HEARTBEAT_NUM) {
        return "unknown";
    }
    return g_hb_names[id];
}
