/*
 * storage.c —— SQLite 存储模块（滚动窗口）
 *
 * 设计要点：
 *   1. 数据库连接只被存储线程独占使用，从根上避免多线程锁竞争。
 *   2. 写入用预处理语句 + 批量事务：攒够 10 条才 commit，
 *      避免每条都刷盘导致吞吐下降。
 *   3. 滚动窗口用两条 DELETE 实现：按时间保留 N 小时、按条数保留最新 M 条，
 *      保证数据库体积有上界。
 */
#include "gw.h"
#include <sqlite3.h>
#include <sys/stat.h>

static sqlite3         *g_db             = NULL;
static pthread_t        g_tid;
static volatile int     g_storage_running = 0;
static long             g_row_count      = 0;
static pthread_mutex_t  g_count_lock     = PTHREAD_MUTEX_INITIALIZER;
static volatile int     g_cleanup_req    = 0;

#define BATCH_SIZE 10   /* 攒够 10 条提交一次 */

/* 递归创建目录（等价于 mkdir -p） */
static void ensure_dir(const char *path)
{
    char tmp[256];
    safe_strcpy(tmp, sizeof(tmp), path);

    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                LOGE("创建目录 %s 失败: %s", tmp, strerror(errno));
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        LOGE("创建目录 %s 失败: %s", tmp, strerror(errno));
    }
}

/* 建表：不存在就创建，并给时间字段建索引（按时间查询/清理会用到） */
static int storage_init_schema(void)
{
    const char *sql =
        "CREATE TABLE IF NOT EXISTS telemetry ("
        "  id     INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  ts     INTEGER NOT NULL,"
        "  device TEXT    NOT NULL,"
        "  temp   REAL,"
        "  humi   REAL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_telemetry_ts ON telemetry(ts);"
        /* 多设备后最常见的查询是“某设备最近 N 条”，复合索引能让它走索引而不是全表扫 */
        "CREATE INDEX IF NOT EXISTS idx_telemetry_device_ts ON telemetry(device, ts);";

    char *err = NULL;
    if (sqlite3_exec(g_db, sql, NULL, NULL, &err) != SQLITE_OK) {
        LOGE("建表失败: %s", err ? err : "unknown");
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

/* 统计当前行数并更新缓存（状态服务读缓存，不直接查库） */
static void storage_refresh_count(void)
{
    sqlite3_stmt *st = NULL;

    if (sqlite3_prepare_v2(g_db, "SELECT COUNT(*) FROM telemetry;", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            pthread_mutex_lock(&g_count_lock);
            g_row_count = (long)sqlite3_column_int64(st, 0);
            pthread_mutex_unlock(&g_count_lock);
        }
        sqlite3_finalize(st);
    }
}

/* 执行一次滚动清理；非存储线程调用时只置标志，由存储线程执行 SQL */
int storage_cleanup(void)
{
    if (pthread_self() != g_tid) {
        g_cleanup_req = 1;
        return 0;
    }

    int retain = 0, max_rows = 0;
    config_lock();
    retain   = g_cfg.retain_hours;
    max_rows = g_cfg.max_rows;
    config_unlock();

    if (retain <= 0)   { retain   = 24; }
    if (max_rows <= 0) { max_rows = GW_MAX_ROWS_DEFAULT; }

    char sql[256];
    int  deleted = 0;

    /* a) 按时间删除过期数据 */
    snprintf(sql, sizeof(sql),
             "DELETE FROM telemetry WHERE ts < (strftime('%%s','now') - %d);",
             retain * 3600);
    if (sqlite3_exec(g_db, sql, NULL, NULL, NULL) == SQLITE_OK) {
        deleted += sqlite3_changes(g_db);
    }

    /* b) 按条数删除过旧数据 */
    snprintf(sql, sizeof(sql),
             "DELETE FROM telemetry WHERE id NOT IN "
             "(SELECT id FROM telemetry ORDER BY id DESC LIMIT %d);",
             max_rows);
    if (sqlite3_exec(g_db, sql, NULL, NULL, NULL) == SQLITE_OK) {
        deleted += sqlite3_changes(g_db);
    }

    if (deleted > 0) {
        LOGI("滚动清理：删除 %d 条旧数据（保留 %d 小时 / %d 条）", deleted, retain, max_rows);
    }
    storage_refresh_count();
    return deleted;
}

/* 插入一条数据，内部维持批量事务 */
static int storage_insert(const measurement_t *m)
{
    static sqlite3_stmt *st = NULL;
    static int           pending = 0;

    if (st == NULL) {
        if (sqlite3_prepare_v2(g_db,
                "INSERT INTO telemetry(ts, device, temp, humi) VALUES(?,?,?,?);",
                -1, &st, NULL) != SQLITE_OK) {
            LOGE("预处理插入语句失败: %s", sqlite3_errmsg(g_db));
            return -1;
        }
        sqlite3_exec(g_db, "BEGIN;", NULL, NULL, NULL);
    }

    sqlite3_bind_int64(st, 1, (sqlite3_int64)m->ts);
    sqlite3_bind_text (st, 2, m->device, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(st, 3, m->temp);
    sqlite3_bind_double(st, 4, m->humi);

    if (sqlite3_step(st) != SQLITE_DONE) {
        LOGE("插入数据失败: %s", sqlite3_errmsg(g_db));
        sqlite3_reset(st);
        return -1;
    }
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);

    if (++pending >= BATCH_SIZE) {
        sqlite3_exec(g_db, "COMMIT;", NULL, NULL, NULL);
        sqlite3_exec(g_db, "BEGIN;", NULL, NULL, NULL);
        pending = 0;
        pthread_mutex_lock(&g_count_lock);
        g_row_count += BATCH_SIZE;
        pthread_mutex_unlock(&g_count_lock);
    }
    return 0;
}

/* 存储线程主体 */
static void *storage_thread(void *arg)
{
    (void)arg;

    measurement_t m;
    time_t        last_cleanup = time(NULL);
    time_t        last_stat    = 0;

    LOGI("存储线程启动");

    while (g_storage_running) {
        hb_mark(HB_STORAGE);

        if (meas_queue_pop(&m, 500) == 0) {
            storage_insert(&m);
        }

        time_t now = time(NULL);
        if (now - last_cleanup >= 30 || g_cleanup_req) {
            g_cleanup_req = 0;
            storage_cleanup();
            last_cleanup = now;
        }

        if (now - last_stat >= 10) {
            storage_refresh_count();
            last_stat = now;
        }
    }

    sqlite3_exec(g_db, "COMMIT;", NULL, NULL, NULL);
    LOGI("存储线程退出");
    return NULL;
}

int storage_start(void)
{
    char db_path[128];

    config_lock();
    safe_strcpy(db_path, sizeof(db_path), g_cfg.db_path);
    config_unlock();

    /* 首次运行时数据库所在目录可能不存在 */
    char dir[128];
    safe_strcpy(dir, sizeof(dir), db_path);
    char *slash = strrchr(dir, '/');
    if (slash != NULL) {
        *slash = '\0';
        if (dir[0] != '\0') {
            ensure_dir(dir);
        }
    }

    if (sqlite3_open(db_path, &g_db) != SQLITE_OK) {
        LOGE("打开数据库 %s 失败: %s", db_path, sqlite3_errmsg(g_db));
        return -1;
    }

    /* WAL 模式：读写不互相阻塞；synchronous=NORMAL 兼顾性能与安全 */
    sqlite3_exec(g_db, "PRAGMA journal_mode=WAL;", NULL, NULL, NULL);
    sqlite3_exec(g_db, "PRAGMA synchronous=NORMAL;", NULL, NULL, NULL);

    if (storage_init_schema() != 0) {
        return -1;
    }
    storage_refresh_count();

    g_storage_running = 1;
    if (pthread_create(&g_tid, NULL, storage_thread, NULL) != 0) {
        LOGE("创建存储线程失败: %s", strerror(errno));
        g_storage_running = 0;
        return -1;
    }

    LOGI("存储模块就绪: %s（当前 %ld 条记录）", db_path, g_row_count);
    return 0;
}

void storage_stop(void)
{
    if (!g_storage_running) {
        return;
    }
    g_storage_running = 0;
    pthread_join(g_tid, NULL);

    if (g_db != NULL) {
        sqlite3_close(g_db);
        g_db = NULL;
    }
    LOGI("存储模块已停止");
}

int storage_count(void)
{
    long n;
    pthread_mutex_lock(&g_count_lock);
    n = g_row_count;
    pthread_mutex_unlock(&g_count_lock);
    return (int)n;
}
