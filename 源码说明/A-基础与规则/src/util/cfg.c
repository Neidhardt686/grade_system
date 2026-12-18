/* cfg.c */
#include "cfg.h"
#include "appdir.h"
#include "xstr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_INI                                     \
    "# 学生成绩管理系统 配置文件\n"                     \
    "# 修改后重启程序生效\n"                            \
    "\n"                                                \
    "# 监听端口。若启动时提示端口被占用，改成 8081 等\n" \
    "port=8080\n"                                       \
    "\n"                                                \
    "# 数据库文件（相对程序目录）\n"                    \
    "db=grade.db\n"                                     \
    "\n"                                                \
    "# 登录状态保持时长（小时）\n"                      \
    "session_hours=8\n"                                 \
    "\n"                                                \
    "# 密码散列迭代次数。调高更安全但登录更慢，不要低于 10000\n" \
    "pbkdf2_iters=100000\n"

static void write_default(const char *path)
{
    wchar_t wpath[APPDIR_MAX];
    FILE *f;

    if (app_wpath(path, wpath, APPDIR_MAX) != 0) return;
    f = _wfopen(wpath, L"wb");
    if (!f) {
        fprintf(stderr, "[cfg] 无法写入默认配置: %s\n", path);
        return;
    }
    fwrite(DEFAULT_INI, 1, strlen(DEFAULT_INI), f);
    fclose(f);
    printf("[cfg] 已生成默认配置: %s\n", path);
}

int cfg_load(config_t *out)
{
    char path[512];
    char line[512];
    wchar_t wpath[APPDIR_MAX];
    FILE *f;

    out->port = 8080;
    snprintf(out->db_rel, sizeof(out->db_rel), "grade.db");
    out->session_hours = 8;
    out->pbkdf2_iters = 100000;

    if (app_path("config.ini", path, sizeof(path)) != 0) return -1;

    if (app_wpath(path, wpath, APPDIR_MAX) != 0) return -1;
    f = _wfopen(wpath, L"rb");
    if (!f) {
        write_default(path);
        f = _wfopen(wpath, L"rb");
        if (!f) return -1;
    }

    while (fgets(line, sizeof(line), f)) {
        char key[512], val[512];
        char *eq;

        str_trim(line);
        if (line[0] == '#' || line[0] == ';' || line[0] == '\0') continue;

        eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        snprintf(key, sizeof(key), "%s", line);
        snprintf(val, sizeof(val), "%s", eq + 1);
        str_trim(key);
        str_trim(val);

        if (str_ieq(key, "port")) {
            long p = parse_id(val);
            if (p > 0 && p < 65536) out->port = (int)p;
        } else if (str_ieq(key, "db")) {
            if (val[0] && strlen(val) < sizeof(out->db_rel)) {
                snprintf(out->db_rel, sizeof(out->db_rel), "%s", val);
            }
        } else if (str_ieq(key, "session_hours")) {
            long h = parse_id(val);
            if (h > 0 && h <= 720) out->session_hours = (int)h;
        } else if (str_ieq(key, "pbkdf2_iters")) {
            long n = parse_id(val);
            if (n >= 10000 && n <= 2000000) out->pbkdf2_iters = (int)n;
        }
    }
    fclose(f);
    return 0;
}

void cfg_dump(const config_t *c)
{
    printf("[cfg] 端口=%d  数据库=%s  会话=%d小时  迭代=%d\n",
           c->port, c->db_rel, c->session_hours, c->pbkdf2_iters);
}
