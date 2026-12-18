/* views_auth.c - 登录 / 登出 / 首页跳转 */
#include "views.h"
#include "appctx.h"
#include "db.h"
#include "strbuf.h"
#include "xstr.h"
#include "ui_css.h"

#include <windows.h>
#include <stdio.h>
#include <string.h>

static const char *home_for_role(const char *role)
{
    if (strcmp(role, SESS_ROLE_STUDENT) == 0) return "/student";
    if (strcmp(role, SESS_ROLE_TEACHER) == 0) return "/teacher";
    if (strcmp(role, SESS_ROLE_ADMIN) == 0)   return "/admin";
    return "/login";
}

/* 演示账号：登录页一键填入。生产环境把这一段删掉即可，
 * 它只是让第一次打开的人不用回文档里找账号。 */
typedef struct {
    const char *label;
    const char *user;
    const char *pass;
} demo_account;

static const demo_account DEMO[] = {
    { "管理员", "admin",    "admin123" },
    { "教师",   "T2001",    "123456"   },
    { "学生",   "20210101", "123456"   }
};

static void render_login(strbuf *sb, const char *error, const char *notice,
                         const char *username)
{
    size_t i;

    sb_add(sb, "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
               "<meta name='viewport' content='width=device-width,initial-scale=1'>"
               "<meta name='color-scheme' content='light dark'>"
               "<title>登录 · 成绩册</title>"
               "<link rel='stylesheet' href='/assets/app.css?v=" UI_ASSET_VERSION "'>"
               "<script src='/assets/app.js?v=" UI_ASSET_VERSION "' defer></script>"
               "</head><body><div class='login'>");

    /* ---- 左：说明区。登录页承担"这是什么系统"的第一印象，
     * 所以不用居中一个小白卡，而是把三个角色能做什么直接铺开。 ---- */
    sb_add(sb, "<div class='login__art'>");
    sb_add(sb, "<div class='stamp'>本机运行 · 数据不出网</div>");

    sb_add(sb, "<div class='brand' style='padding:0'>"
               "<svg viewBox='0 0 32 32' fill='none' aria-hidden='true'>"
               "<rect x='7' y='3.5' width='19' height='25' rx='2.5' stroke='currentColor' stroke-width='2'/>"
               "<path d='M12 10h9M12 15h9M12 20h6' stroke='currentColor' stroke-width='2' stroke-linecap='round'/>"
               "<path d='M3 9h4M3 16h4M3 23h4' stroke='currentColor' stroke-width='2' stroke-linecap='round'/>"
               "</svg><div><div class='brandname'>成绩册</div>"
               "<div class='brandsub'>Grade Book</div></div></div>");

    sb_add(sb, "<h1>每一分，<br>都算得清。</h1>");
    sb_add(sb, "<p class='login__lead'>学生查成绩与排名，教师录成绩与做统计，"
               "管理员管账号、班级、课程与备份。三个角色，一套系统。</p>");

    sb_add(sb, "<div class='login__facts'>");
    sb_add(sb, "<div class='fact'><b>学生</b><span>各科成绩、课程均分对照、"
               "绩点与班级排名，一眼看到差距</span></div>");
    sb_add(sb, "<div class='fact'><b>教师</b><span>手填或整表导入 Excel，"
               "自动算总评、分数段分布与总排名</span></div>");
    sb_add(sb, "<div class='fact'><b>管理员</b><span>账号、班级、课程与选课，"
               "操作留痕、一键备份数据库</span></div>");
    sb_add(sb, "</div>");

    sb_add(sb, "<div class='seg' style='max-width:196px;margin-top:auto'>"
               "<button type='button' data-set-theme='light' aria-pressed='true'>浅色</button>"
               "<button type='button' data-set-theme='dark' aria-pressed='false'>深色</button>"
               "</div>");
    sb_add(sb, "</div>");

    /* ---- 右：表单区 ---- */
    sb_add(sb, "<div class='login__panel'><div class='login__form'>");
    sb_add(sb, "<div><h2>登录</h2>"
               "<div class='sub muted' style='font-size:12.5px;margin-top:4px'>"
               "学生用学号，教师用工号，管理员用账号</div></div>");

    if (error && error[0]) {
        view_alert(sb, 2, error);
    } else if (notice && notice[0]) {
        /* 改密码等操作完成后会带 ?ok= 回到这里，没有这条提示，
         * 用户会以为点击没生效。 */
        view_alert(sb, 1, notice);
    }

    sb_add(sb, "<form id='loginform' method='post' action='/login' autocomplete='off'>");
    sb_add(sb, "<div class='f'><label for='u'>账号</label>"
               "<input class='input' id='u' name='username' type='text' value='");
    sb_addesc_attr(sb, username ? username : "");
    sb_add(sb, "' required maxlength='64' autofocus placeholder='学号 / 工号 / 管理员账号'></div>");
    sb_add(sb, "<div class='f'><label for='p'>密码</label>"
               "<input class='input' id='p' name='password' type='password' required "
               "maxlength='128' placeholder='请输入密码'></div>");
    sb_add(sb, "<button class='btn' type='submit' style='width:100%;margin-top:2px'>登 录</button>");
    sb_add(sb, "</form>");

    sb_add(sb, "<div class='demo'><div class='t'>演示账号 · 点一下自动填入</div>");

    for (i = 0; i < sizeof(DEMO) / sizeof(DEMO[0]); i++) {
        sb_add(sb, "<button type='button' data-user='");
        sb_addesc_attr(sb, DEMO[i].user);
        sb_add(sb, "' data-pass='");
        sb_addesc_attr(sb, DEMO[i].pass);
        sb_add(sb, "'><b>");
        sb_addesc(sb, DEMO[i].label);
        sb_add(sb, "</b>");
        sb_addesc(sb, DEMO[i].user);
        sb_add(sb, "<em>");
        sb_addesc(sb, DEMO[i].pass);
        sb_add(sb, "</em></button>");
    }

    sb_add(sb, "</div>");
    sb_add(sb, "</div></div></div></body></html>");
}

void handle_login_page(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res)
{
    strbuf sb;
    char err[256];
    char ok[256];

    (void)app;
    if (u && u->valid) {
        http_res_redirect(res, home_for_role(u->role));
        return;
    }

    err[0] = '\0';
    ok[0] = '\0';
    http_form_field(req, "err", err, sizeof(err));
    http_form_field(req, "ok", ok, sizeof(ok));

    sb_init(&sb);
    render_login(&sb, err, ok, "");
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_login_submit(const app_ctx *app, const session_user *u,
                         http_request *req, http_response *res)
{
    char username[128];
    char password[256];
    char sid[96];
    char csrf[96];
    session_user su;
    strbuf sb;
    const char *err = NULL;

    (void)u;

    if (!http_form_field(req, "username", username, sizeof(username))) username[0] = '\0';
    if (!http_form_field(req, "password", password, sizeof(password))) password[0] = '\0';
    str_trim(username);

    if (!username[0] || !password[0]) {
        err = "请输入账号和密码";
    } else {
        int rc = session_login(app->db, username, password, app->cfg.session_hours,
                               sid, sizeof(sid), csrf, sizeof(csrf));
        if (rc == 1) {
            char cookie[256];
            db_audit(app->db, 0, username, "登录", "", "登录成功", req->ip);
            snprintf(cookie, sizeof(cookie),
                     "sid=%s; Path=/; HttpOnly; SameSite=Lax; Max-Age=%d",
                     sid, app->cfg.session_hours * 3600);
            http_res_cookie(res, cookie);

            if (session_load(app->db, sid, &su)) {
                http_res_redirect(res, home_for_role(su.role));
                return;
            }
            http_res_redirect(res, "/login");
            return;
        }

        /* 登录失败放慢响应，抑制暴力猜测 */
        Sleep(400);
        db_audit(app->db, 0, username, "登录失败", "", "用户名或密码错误", req->ip);
        if (rc == -2) {
            err = "该账号已被停用，请联系管理员";
        } else if (rc == 0) {
            err = "账号或密码错误";
        } else {
            err = "系统繁忙，请稍后重试";
        }
    }

    sb_init(&sb);
    render_login(&sb, err, "", username);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_logout(const app_ctx *app, const session_user *u,
                   http_request *req, http_response *res)
{
    (void)u;
    if (req->sid[0]) {
        session_destroy(app->db, req->sid);
    }
    http_res_cookie(res, "sid=; Path=/; HttpOnly; SameSite=Lax; Max-Age=0");
    http_res_redirect(res, "/login");
}

void handle_root(const app_ctx *app, const session_user *u,
                 http_request *req, http_response *res)
{
    (void)app;
    (void)req;
    if (u && u->valid) {
        http_res_redirect(res, home_for_role(u->role));
    } else {
        http_res_redirect(res, "/login");
    }
}
