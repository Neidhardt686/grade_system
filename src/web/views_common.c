/* views_common.c - 页面骨架、样式、通用组件
 *
 * 视觉方案的落地点：
 *   1. 样式与脚本集中在这里输出（/assets/app.css、/assets/app.js），
 *      页面本身只输出结构，改配色不必翻遍所有视图文件；
 *   2. 外壳（侧栏 + 顶栏 + 页头）只此一处，三个角色共用，
 *      保证"同一个系统"而不是三套界面；
 *   3. 组件函数（徽章、数据卡、提示条）统一语义，颜色不在视图里写死。
 */
#include "views.h"
#include "strbuf.h"
#include "xstr.h"
#include "ui_css.h"

#include <stdio.h>
#include <string.h>

static const char *ROLE_LABEL(const char *role)
{
    if (strcmp(role, SESS_ROLE_STUDENT) == 0) return "学生";
    if (strcmp(role, SESS_ROLE_TEACHER) == 0) return "教师";
    if (strcmp(role, SESS_ROLE_ADMIN) == 0) return "管理员";
    return "访客";
}

/* ---- 导航表 ---- */
typedef struct {
    const char *href;
    const char *label;
} nav_def;

static const nav_def NAV_STUDENT[] = {
    { "/student",         "我的成绩" },
    { "/student/stats",   "学业分析" },
    { "/student/profile", "个人中心" }
};

static const nav_def NAV_TEACHER[] = {
    { "/teacher",         "任教课程" },
    { "/teacher/search",  "成绩检索" },
    { "/teacher/profile", "个人中心" }
};

static const nav_def NAV_ADMIN[] = {
    { "/admin",           "总览" },
    { "/admin/users",     "账号管理" },
    { "/admin/classes",   "班级管理" },
    { "/admin/courses",   "课程管理" },
    { "/admin/students",  "学生名册" },
    { "/admin/logs",      "操作日志" },
    { "/admin/config",    "系统设置" }
};

static const nav_def *nav_of(const char *role, int *count)
{
    if (strcmp(role, SESS_ROLE_STUDENT) == 0) {
        *count = (int)(sizeof(NAV_STUDENT) / sizeof(NAV_STUDENT[0]));
        return NAV_STUDENT;
    }
    if (strcmp(role, SESS_ROLE_TEACHER) == 0) {
        *count = (int)(sizeof(NAV_TEACHER) / sizeof(NAV_TEACHER[0]));
        return NAV_TEACHER;
    }
    if (strcmp(role, SESS_ROLE_ADMIN) == 0) {
        *count = (int)(sizeof(NAV_ADMIN) / sizeof(NAV_ADMIN[0]));
        return NAV_ADMIN;
    }
    *count = 0;
    return NULL;
}

/* 取名字的第一个字符做头像。中文是 3 字节，按 UTF-8 前导位切，
 * 不能按字节截，否则会切出半个汉字变成乱码方块。 */
static void avatar_initial(char *out, size_t cap, const char *name)
{
    size_t n = 1, len;

    out[0] = '\0';
    if (!name || !name[0]) return;

    len = strlen(name);
    if ((unsigned char)name[0] >= 0xF0)      n = 4;
    else if ((unsigned char)name[0] >= 0xE0) n = 3;
    else if ((unsigned char)name[0] >= 0xC0) n = 2;
    if (n > len) n = len;
    if (n >= cap) n = cap - 1;

    memcpy(out, name, n);
    out[n] = '\0';
}

static void brand_mark(strbuf *sb)
{
    sb_add(sb,
        "<svg viewBox='0 0 32 32' fill='none' aria-hidden='true'>"
        "<rect x='7' y='3.5' width='19' height='25' rx='2.5' stroke='currentColor' stroke-width='2'/>"
        "<path d='M12 10h9M12 15h9M12 20h6' stroke='currentColor' stroke-width='2' stroke-linecap='round'/>"
        "<path d='M3 9h4M3 16h4M3 23h4' stroke='currentColor' stroke-width='2' stroke-linecap='round'/>"
        "</svg>");
}

static void side_nav(strbuf *sb, const session_user *u, const char *active_tab)
{
    int n = 0, i;
    const nav_def *items = nav_of(u->role, &n);

    sb_add(sb, "<div class='navgroup'>导航</div>");
    for (i = 0; i < n; i++) {
        char num[8];
        int on = active_tab && strcmp(items[i].href, active_tab) == 0;

        snprintf(num, sizeof(num), "%02d", i + 1);
        sb_add(sb, "<a class='navitem");
        if (on) sb_add(sb, " on");
        sb_add(sb, "' href='");
        sb_addesc_attr(sb, items[i].href);
        sb_add(sb, "'");
        if (on) sb_add(sb, " aria-current='page'");
        sb_add(sb, "><span class='navnum'>");
        sb_add(sb, num);
        sb_add(sb, "</span>");
        sb_addesc(sb, items[i].label);
        sb_add(sb, "</a>");
    }
}

static void side_foot(strbuf *sb)
{
    sb_add(sb,
        "<div class='sidefoot'>"
        "<div class='seg' role='group' aria-label='配色'>"
        "<button type='button' data-set-theme='light' aria-pressed='true'>浅色</button>"
        "<button type='button' data-set-theme='dark' aria-pressed='false'>深色</button>"
        "</div>"
        "<div class='sidelinks'>"
        "<a class='linkbtn' href='/logout'>退出登录</a>"
        "<span class='linkbtn' style='cursor:default'>本机运行</span>"
        "</div></div>");
}

static void topbar(strbuf *sb, const char *title, const session_user *u)
{
    char initial[8];

    avatar_initial(initial, sizeof(initial), u->real_name);

    sb_add(sb, "<div class='topbar'>"
               "<button class='iconbtn' type='button' id='menubtn' aria-label='打开导航'>"
               "<span aria-hidden='true'>&#9776;</span></button>"
               "<div class='crumb'>");
    sb_addesc(sb, ROLE_LABEL(u->role));
    sb_add(sb, "<span aria-hidden='true'>/</span><b>");
    sb_addesc(sb, title);
    sb_add(sb, "</b></div>");

    sb_add(sb, "<div class='userchip'><span class='avatar' aria-hidden='true'>");
    sb_addesc(sb, initial);
    sb_add(sb, "</span><span class='uname'><b>");
    sb_addesc(sb, u->real_name);
    sb_add(sb, "</b><span>");
    sb_addesc(sb, u->username);
    sb_add(sb, "</span></span></div></div>");
}

/* 自动推导"上一级"：学生在子页回成绩页，教师回课程列表，
 * 管理员各模块页回总览（总览是管理端的枢纽页）。
 * 角色首页自身不显示返回条——它上面就是顶部导航。
 * 层级更深的详情页（课程录入、成绩统计、班级详情）由调用方用
 * view_doc_begin_nav 显式指定，避免"猜层级"猜错。 */
static const char *auto_back(const session_user *u, const char *active_tab)
{
    if (!u || !u->valid || !active_tab) return NULL;

    if (strcmp(u->role, SESS_ROLE_STUDENT) == 0) {
        return strcmp(active_tab, "/student") == 0 ? NULL : "/student";
    }
    if (strcmp(u->role, SESS_ROLE_TEACHER) == 0) {
        return strcmp(active_tab, "/teacher") == 0 ? NULL : "/teacher";
    }
    if (strcmp(u->role, SESS_ROLE_ADMIN) == 0) {
        return strcmp(active_tab, "/admin") == 0 ? NULL : "/admin";
    }
    return NULL;
}

static const char *auto_back_label(const char *href)
{
    if (!href) return NULL;
    if (strcmp(href, "/student") == 0) return "我的成绩";
    if (strcmp(href, "/teacher") == 0) return "任教课程";
    if (strcmp(href, "/admin") == 0) return "总览";
    if (strcmp(href, "/admin/classes") == 0) return "班级管理";
    if (strcmp(href, "/admin/users") == 0) return "账号管理";
    return NULL;
}

/* back_href 为 NULL 时不渲染返回条（顶级页面）。 */
void view_doc_begin_nav(strbuf *sb, const char *title, const session_user *u,
                        const char *active_tab, const char *back_href,
                        const char *back_label)
{
    sb_add(sb, "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
               "<meta name='viewport' content='width=device-width,initial-scale=1'>"
               "<meta name='color-scheme' content='light dark'>"
               "<title>");
    sb_addesc(sb, title);
    sb_add(sb, " · 成绩册</title>"
               "<link rel='stylesheet' href='/assets/app.css?v=" UI_ASSET_VERSION "'>"
               "<script src='/assets/app.js?v=" UI_ASSET_VERSION "' defer></script>"
               "</head><body><div class='shell'>");

    /* 侧栏 */
    sb_add(sb, "<aside class='side' id='side'><div class='brand'>");
    brand_mark(sb);
    sb_add(sb, "<div><div class='brandname'>成绩册</div>"
               "<div class='brandsub'>Grade Book</div></div></div>");

    if (u && u->valid) {
        sb_add(sb, "<div class='rolechip'>身份 <b>");
        sb_addesc(sb, ROLE_LABEL(u->role));
        sb_add(sb, "</b></div>");
        side_nav(sb, u, active_tab);
    }
    side_foot(sb);
    sb_add(sb, "</aside>");

    /* 主区 */
    sb_add(sb, "<div class='main'>");
    if (u && u->valid) {
        topbar(sb, title, u);
    }
    sb_add(sb, "<div class='content'>");

    if (back_href && back_href[0]) {
        sb_add(sb, "<div class='backbar'><a class='backbtn' href='");
        sb_addesc_attr(sb, back_href);
        sb_add(sb, "'>&larr; 返回");
        if (back_label && back_label[0]) {
            sb_add(sb, " ");
            sb_addesc(sb, back_label);
        }
        sb_add(sb, "</a></div>");
    }

    /* 页头：标题 + 身份上下文。大标题用衬线，和正文形成层级，
     * 用户在三米外也能看出"这一页是什么"。 */
    sb_add(sb, "<div class='pagehead'><div><h1>");
    sb_addesc(sb, title);
    sb_add(sb, "</h1><div class='sub'>");
    if (u && u->valid) {
        sb_addesc(sb, ROLE_LABEL(u->role));
        sb_add(sb, " · <b>");
        sb_addesc(sb, u->username);
        sb_add(sb, "</b>");
    } else {
        sb_add(sb, "请先登录");
    }
    sb_add(sb, "</div></div></div>");
}

void view_doc_begin(strbuf *sb, const char *title, const session_user *u,
                    const char *active_tab)
{
    const char *back = auto_back(u, active_tab);
    view_doc_begin_nav(sb, title, u, active_tab, back, auto_back_label(back));
}

void view_doc_end(strbuf *sb)
{
    sb_add(sb, "<div class='footnote'><span>成绩册 · 学生成绩管理系统</span>"
               "<span>数据保存在本机 SQLite 文件，不上传网络</span></div>"
               "</div></div></div></body></html>");
}

void view_alert(strbuf *sb, int kind, const char *msg)
{
    const char *cls = kind == 2 ? "a-err" : (kind == 1 ? "a-ok" : "a-info");
    sb_add(sb, "<div class='alert ");
    sb_add(sb, cls);
    sb_add(sb, "' role='");
    sb_add(sb, kind == 2 ? "alert" : "status");
    sb_add(sb, "'>");
    sb_addesc(sb, msg);
    sb_add(sb, "</div>");
}

void view_hidden_csrf(strbuf *sb, const char *token)
{
    sb_add(sb, "<input type='hidden' name='csrf' value='");
    sb_addesc_attr(sb, token ? token : "");
    sb_add(sb, "'>");
}

void view_stat_card(strbuf *sb, const char *label, const char *value, const char *hint)
{
    sb_add(sb, "<div class='kpi'><div class='l'>");
    sb_addesc(sb, label);
    sb_add(sb, "</div><div class='v'>");
    sb_addesc(sb, value);
    sb_add(sb, "</div><div class='h'>");
    sb_addesc(sb, hint ? hint : "");
    sb_add(sb, "</div></div>");
}

void view_stat_card_unit(strbuf *sb, const char *label, const char *value,
                         const char *unit, const char *hint)
{
    sb_add(sb, "<div class='kpi'><div class='l'>");
    sb_addesc(sb, label);
    sb_add(sb, "</div><div class='v'>");
    sb_addesc(sb, value);
    if (unit && unit[0]) {
        sb_add(sb, "<small>");
        sb_addesc(sb, unit);
        sb_add(sb, "</small>");
    }
    sb_add(sb, "</div><div class='h'>");
    sb_addesc(sb, hint ? hint : "");
    sb_add(sb, "</div></div>");
}

void view_flash_from_query(strbuf *sb, http_request *req)
{
    char msg[512];
    char err[512];

    if (http_form_field(req, "ok", msg, sizeof(msg)) && msg[0]) {
        view_alert(sb, 1, msg);
    }
    if (http_form_field(req, "err", err, sizeof(err)) && err[0]) {
        view_alert(sb, 2, err);
    }
}

/* ---- 成绩状态与成绩类型 ----
 * 状态回答的是"这门课过没过"，不是"这条记录是不是正考"。
 * 之前把 attempt 直接当状态显示，导致 50 分（补考后仍不及格）也显示"正常"，
 * 学生和教师都会误读。 */
void view_score_status(strbuf *sb, int has_score, double total)
{
    if (!has_score) {
        sb_add(sb, "<span class='badge b-info'>未录入</span>");
        return;
    }
    if (total < 60.0) {
        sb_add(sb, "<span class='badge b-bad'>不正常</span>");
        return;
    }
    sb_add(sb, "<span class='badge b-ok'>正常</span>");
}

const char *view_attempt_label(const char *attempt)
{
    if (!attempt || !attempt[0]) return "—";
    if (strcmp(attempt, "正常") == 0) return "正考";
    if (strcmp(attempt, "补考") == 0) return "补考";
    if (strcmp(attempt, "重修") == 0) return "重修";
    return attempt;
}

void view_attempt_cell(strbuf *sb, const char *attempt)
{
    sb_add(sb, "<td>");
    if (!attempt || !attempt[0]) {
        sb_add(sb, "<span class='muted'>—</span>");
    } else if (strcmp(attempt, "正常") == 0) {
        sb_add(sb, "正考");
    } else if (strcmp(attempt, "补考") == 0) {
        sb_add(sb, "<span class='badge b-warn'>补考</span>");
    } else if (strcmp(attempt, "重修") == 0) {
        sb_add(sb, "<span class='badge b-info'>重修</span>");
    } else {
        sb_addesc(sb, attempt);
    }
    sb_add(sb, "</td>");
}

/* ---- 静态资源 ----
 * 样式与脚本独立成文件而不是塞进每个页面：一次缓存，之后每个页面
 * 只传结构。这是单文件 exe 也能享受的"前端资源缓存"。 */
static void res_asset(http_response *res, const char *ctype, const char *body)
{
    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type), "%s", ctype);
    sb_clear(&res->body);
    sb_add(&res->body, body);
    http_res_header(res, "Cache-Control: public, max-age=86400");
}

void handle_asset_css(const app_ctx *app, const session_user *u,
                      http_request *req, http_response *res)
{
    (void)app;
    (void)u;
    (void)req;
    res_asset(res, "text/css; charset=utf-8", ui_css());
}

void handle_asset_js(const app_ctx *app, const session_user *u,
                     http_request *req, http_response *res)
{
    (void)app;
    (void)u;
    (void)req;
    res_asset(res, "text/javascript; charset=utf-8", ui_js());
}
