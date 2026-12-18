/* main.c - 程序入口
 *
 * 启动流程：
 *   1. 控制台切到 UTF-8，否则中文提示在 cmd 里是乱码
 *   2. 读配置（首次运行生成 config.ini）
 *   3. 加载系统自带 SQLite
 *   4. 打开/创建数据库，建表，写默认配置
 *   5. 空库时灌入演示数据
 *   6. 启动 HTTP 服务（仅绑定 127.0.0.1）
 */
#include "appctx.h"
#include "cfg.h"
#include "db.h"
#include "pwhash.h"
#include "rng.h"
#include "router.h"
#include "sqlite_api.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

/* 忘记管理员密码时的救援入口：把 admin 重置为一个随机密码并打印出来。
 * 只在本地命令行下可用，因为它需要能打开数据库文件的人才有意义。 */
static int reset_admin_password(sqlite3 *db, int iters)
{
    static const char CS[] = "abcdefghijkmnpqrstuvwxyz23456789";
    unsigned char raw[12];
    char pw[13];
    char salt[PWHASH_SALT_HEX];
    char hash[PWHASH_HASH_HEX];
    sqlite3_stmt *st = NULL;
    int i;

    if (rng_bytes(raw, sizeof(raw)) != 0) {
        fprintf(stderr, "随机数生成失败\n");
        return -1;
    }
    for (i = 0; i < 12; i++) pw[i] = CS[raw[i] % (sizeof(CS) - 1)];
    pw[12] = '\0';

    if (pwhash_create(pw, iters, salt, sizeof(salt), hash, sizeof(hash)) != 0) {
        fprintf(stderr, "密码散列计算失败\n");
        return -1;
    }

    if (sq_prepare(db, "UPDATE users SET password_hash=?,pw_salt=?,pw_iters=? "
                       "WHERE username='admin'", &st) != 0) return -1;
    sq_bind_text(st, 1, hash);
    sq_bind_text(st, 2, salt);
    sq_bind_int(st, 3, iters);
    sq_step(st);
    sq_finalize(st);

    if (sq_changes(db) == 0) {
        fprintf(stderr, "未找到用户名为 admin 的账号，无法重置\n");
        return -1;
    }

    /* 让所有已登录会话失效 */
    sq_exec(db, "DELETE FROM sessions");

    printf("\n");
    printf("  管理员密码已重置\n");
    printf("  账号：admin\n");
    printf("  新密码：%s\n", pw);
    printf("  请登录后立即修改，并妥善记录\n\n");
    return 0;
}

static DWORD WINAPI open_browser_thread(LPVOID param)
{
    char url[64];
    int port = (int)(INT_PTR)param;

    Sleep(900);
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/", port);
    ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
    return 0;
}

static void print_banner(const config_t *cfg)
{
    printf("\n");
    printf("  ============================================================\n");
    printf("     学生成绩管理系统  (C11 / WinSock / SQLite)\n");
    printf("  ============================================================\n");
    printf("   访问地址 : http://127.0.0.1:%d/\n", cfg->port);
    printf("   数据库   : %s\n", cfg->db_rel);
    printf("   停止运行 : 在本窗口按 Ctrl+C\n");
    printf("  ------------------------------------------------------------\n");
    printf("   演示账号\n");
    printf("     管理员  admin      / admin123\n");
    printf("     教师    T2001      / 123456\n");
    printf("     学生    20210101   / 123456\n");
    printf("  ------------------------------------------------------------\n");
    printf("   首次使用请立即修改管理员密码\n");
    printf("  ============================================================\n\n");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    config_t cfg;
    sqlite3 *db = NULL;
    app_ctx app;

    SetConsoleOutputCP(65001);
    SetConsoleCP(65001);
    SetConsoleTitleW(L"学生成绩管理系统");

    printf("[启动] 正在初始化...\n");

    if (cfg_load(&cfg) != 0) {
        fprintf(stderr, "[启动] 读取配置失败，请检查目录写入权限\n");
        system("pause");
        return 1;
    }
    cfg_dump(&cfg);

    if (sq_init() != 0) {
        fprintf(stderr, "[启动] 无法加载 SQLite（winsqlite3.dll），"
                        "需要 Windows 10 及以上系统\n");
        system("pause");
        return 1;
    }
    printf("[启动] SQLite 版本 %s（系统自带）\n", sq_version());

    if (db_open(&cfg, &db) != 0) {
        fprintf(stderr, "[启动] 打开数据库失败：%s\n", cfg.db_rel);
        system("pause");
        return 1;
    }
    if (db_init_schema(db) != 0) {
        fprintf(stderr, "[启动] 初始化数据表失败\n");
        sq_close(db);
        system("pause");
        return 1;
    }
    db_init_config(db);

    if (db_is_empty(db)) {
        printf("[启动] 检测到空数据库，正在生成演示数据...\n");
        printf("       需要计算 %d 个账号的密码散列，约需数秒，请稍候\n", 34);
        fflush(stdout);
        if (db_seed_demo(db, &cfg) != 0) {
            fprintf(stderr, "[启动] 生成演示数据失败\n");
            sq_close(db);
            system("pause");
            return 1;
        }
        printf("[启动] 演示数据生成完毕\n");
    }

    if (argc > 1 && strcmp(argv[1], "--reset-admin") == 0) {
        int rc = reset_admin_password(db, cfg.pbkdf2_iters);
        sq_close(db);
        system("pause");
        return rc == 0 ? 0 : 1;
    }

    app.db = db;
    app.cfg = cfg;
    router_init(&app);

    print_banner(&cfg);

    CreateThread(NULL, 0, open_browser_thread, (LPVOID)(INT_PTR)cfg.port, 0, NULL);

    if (http_serve("127.0.0.1", cfg.port, app_dispatch) != 0) {
        fprintf(stderr, "[启动] 服务启动失败。若端口被占用，请修改 config.ini 中的 port\n");
        sq_close(db);
        system("pause");
        return 1;
    }

    sq_close(db);
    return 0;
}
