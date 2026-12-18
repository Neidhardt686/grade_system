/* sqlite_api.c - 通过 GetProcAddress 绑定 winsqlite3.dll
 *
 * 为什么不用 sqlite3.h + sqlite3.lib：
 *   本机没有 SQLite 开发包，且交付要求"零外部依赖"。
 *   Windows 10 起 System32 里自带 winsqlite3.dll（完整 SQLite），
 *   运行时解析符号即可，编译期不需要任何第三方头文件或库。
 */
#include "sqlite_api.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

/* ---------- 函数指针表 ---------- */
static HMODULE hmod = NULL;
static char g_version[32] = "unknown";

#define DECL(ret, name, params) static ret (*p_##name) params = NULL;

DECL(int,         sqlite3_open_v2, (const char *, sqlite3 **, int, const char *))
DECL(int,         sqlite3_close, (sqlite3 *))
DECL(const char *, sqlite3_errmsg, (sqlite3 *))
DECL(int,         sqlite3_errcode, (sqlite3 *))
DECL(int,         sqlite3_exec, (sqlite3 *, const char *, void *, void *, char **))
DECL(int,         sqlite3_prepare_v2, (sqlite3 *, const char *, int, sqlite3_stmt **, const char **))
DECL(int,         sqlite3_step, (sqlite3_stmt *))
DECL(int,         sqlite3_reset, (sqlite3_stmt *))
DECL(int,         sqlite3_finalize, (sqlite3_stmt *))
DECL(int,         sqlite3_clear_bindings, (sqlite3_stmt *))
DECL(int,         sqlite3_bind_text, (sqlite3_stmt *, int, const char *, int, void (*)(void *)))
DECL(int,         sqlite3_bind_int64, (sqlite3_stmt *, int, long long))
DECL(int,         sqlite3_bind_double, (sqlite3_stmt *, int, double))
DECL(int,         sqlite3_bind_null, (sqlite3_stmt *, int))
DECL(int,         sqlite3_column_int, (sqlite3_stmt *, int))
DECL(long long,   sqlite3_column_int64, (sqlite3_stmt *, int))
DECL(double,      sqlite3_column_double, (sqlite3_stmt *, int))
DECL(const unsigned char *, sqlite3_column_text, (sqlite3_stmt *, int))
DECL(int,         sqlite3_column_type, (sqlite3_stmt *, int))
DECL(int,         sqlite3_column_count, (sqlite3_stmt *))
DECL(long long,   sqlite3_last_insert_rowid, (sqlite3 *))
DECL(int,         sqlite3_changes, (sqlite3 *))
DECL(const char *, sqlite3_libversion, (void))
DECL(void,        sqlite3_free, (void *))

/* 用 memcpy 而非 *(FARPROC*)&p_fn 赋值：后者违反 strict-aliasing，
 * -O2 下编译器可能把函数指针读成陈旧值。 */
#define RESOLVE(name)                                                    \
    do {                                                                 \
        FARPROC fp = GetProcAddress(hmod, #name);                        \
        if (!fp) {                                                       \
            fprintf(stderr, "[sqlite] 缺少导出函数: %s\n", #name);       \
            goto fail;                                                   \
        }                                                                \
        memcpy(&p_##name, &fp, sizeof(fp));                              \
    } while (0)

int sq_init(void)
{
    if (hmod) return 0;

    hmod = LoadLibraryA("winsqlite3.dll");
    if (!hmod) {
        char path[MAX_PATH];
        UINT n = GetSystemDirectoryA(path, MAX_PATH);
        if (n > 0 && n + 20 < MAX_PATH) {
            strcat(path, "\\winsqlite3.dll");
            hmod = LoadLibraryA(path);
        }
    }
    if (!hmod) {
        fprintf(stderr, "[sqlite] 无法加载 winsqlite3.dll（需要 Windows 10 及以上）\n");
        return -1;
    }

    RESOLVE(sqlite3_open_v2);
    RESOLVE(sqlite3_close);
    RESOLVE(sqlite3_errmsg);
    RESOLVE(sqlite3_errcode);
    RESOLVE(sqlite3_exec);
    RESOLVE(sqlite3_prepare_v2);
    RESOLVE(sqlite3_step);
    RESOLVE(sqlite3_reset);
    RESOLVE(sqlite3_finalize);
    RESOLVE(sqlite3_clear_bindings);
    RESOLVE(sqlite3_bind_text);
    RESOLVE(sqlite3_bind_int64);
    RESOLVE(sqlite3_bind_double);
    RESOLVE(sqlite3_bind_null);
    RESOLVE(sqlite3_column_int);
    RESOLVE(sqlite3_column_int64);
    RESOLVE(sqlite3_column_double);
    RESOLVE(sqlite3_column_text);
    RESOLVE(sqlite3_column_type);
    RESOLVE(sqlite3_column_count);
    RESOLVE(sqlite3_last_insert_rowid);
    RESOLVE(sqlite3_changes);
    RESOLVE(sqlite3_libversion);
    RESOLVE(sqlite3_free);

    if (p_sqlite3_libversion) {
        snprintf(g_version, sizeof(g_version), "%s", p_sqlite3_libversion());
    }
    return 0;

fail:
    FreeLibrary(hmod);
    hmod = NULL;
    return -1;
}

const char *sq_version(void) { return g_version; }

int sq_open(const char *path, sqlite3 **out_db)
{
    /* flags: READWRITE(2) | CREATE(4)。不启用 URI：
     * 路径是 UTF-8 且可能含中文，URI 解析没有必要且有额外风险。 */
    int rc = p_sqlite3_open_v2(path, out_db, 2 | 4, NULL);
    if (rc != 0 && out_db && *out_db) {
        fprintf(stderr, "[sqlite] open 失败: %s\n", p_sqlite3_errmsg(*out_db));
    }
    return rc;
}

int sq_close(sqlite3 *db) { return db ? p_sqlite3_close(db) : 0; }
const char *sq_errmsg(sqlite3 *db) { return db ? p_sqlite3_errmsg(db) : "no db"; }
int sq_errcode(sqlite3 *db) { return db ? p_sqlite3_errcode(db) : -1; }

int sq_exec(sqlite3 *db, const char *sql)
{
    return p_sqlite3_exec(db, sql, NULL, NULL, NULL);
}

int sq_exec_err(sqlite3 *db, const char *sql, char *errbuf, size_t errlen)
{
    char *err = NULL;
    int rc = p_sqlite3_exec(db, sql, NULL, NULL, &err);
    if (rc != 0 && errbuf && errlen > 0) {
        snprintf(errbuf, errlen, "%s", err ? err : "unknown error");
    }
    if (err) p_sqlite3_free(err);
    return rc;
}

int sq_prepare(sqlite3 *db, const char *sql, sqlite3_stmt **out_stmt)
{
    return p_sqlite3_prepare_v2(db, sql, -1, out_stmt, NULL);
}

int sq_step(sqlite3_stmt *stmt) { return p_sqlite3_step(stmt); }
int sq_reset(sqlite3_stmt *stmt) { return p_sqlite3_reset(stmt); }
int sq_finalize(sqlite3_stmt *stmt) { return stmt ? p_sqlite3_finalize(stmt) : 0; }
int sq_clear_bindings(sqlite3_stmt *stmt) { return p_sqlite3_clear_bindings(stmt); }

int sq_bind_text(sqlite3_stmt *stmt, int idx, const char *text)
{
    if (!text) return p_sqlite3_bind_null(stmt, idx);
    return p_sqlite3_bind_text(stmt, idx, text, -1, (void (*)(void *))(-1));
}

int sq_bind_int(sqlite3_stmt *stmt, int idx, long long v)
{
    return p_sqlite3_bind_int64(stmt, idx, v);
}

int sq_bind_double(sqlite3_stmt *stmt, int idx, double v)
{
    return p_sqlite3_bind_double(stmt, idx, v);
}

int sq_bind_null(sqlite3_stmt *stmt, int idx)
{
    return p_sqlite3_bind_null(stmt, idx);
}

int sq_col_int(sqlite3_stmt *stmt, int col) { return p_sqlite3_column_int(stmt, col); }
long long sq_col_int64(sqlite3_stmt *stmt, int col) { return p_sqlite3_column_int64(stmt, col); }
double sq_col_double(sqlite3_stmt *stmt, int col) { return p_sqlite3_column_double(stmt, col); }

const char *sq_col_text(sqlite3_stmt *stmt, int col)
{
    const unsigned char *t = p_sqlite3_column_text(stmt, col);
    return t ? (const char *)t : "";
}

int sq_col_isnull(sqlite3_stmt *stmt, int col) { return p_sqlite3_column_type(stmt, col) == 5; }
int sq_col_count(sqlite3_stmt *stmt) { return p_sqlite3_column_count(stmt); }

long long sq_last_insert_id(sqlite3 *db) { return p_sqlite3_last_insert_rowid(db); }
int sq_changes(sqlite3 *db) { return p_sqlite3_changes(db); }
