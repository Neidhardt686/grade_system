/* router.c - 路由表与统一鉴权
 *
 * 权限不写在业务函数里，而是在这里前置拦截：
 *   1. 路由声明所需角色，未登录一律跳登录页；
 *   2. 角色不匹配返回 403，不依赖界面是否显示该菜单；
 *   3. 所有 POST 强制校验 CSRF 令牌（登录接口除外，此时还没有会话）。
 */
#include "router.h"
#include "appctx.h"
#include "views.h"
#include "session.h"
#include "strbuf.h"
#include "ui_css.h"

#include <stdio.h>
#include <string.h>

#define ROLE_ANY     0
#define ROLE_STUDENT 1
#define ROLE_TEACHER 2
#define ROLE_ADMIN   3

typedef struct {
    const char *method;
    const char *pattern;
    handler_fn  fn;
    int         role;
} route_def;

static const route_def ROUTES[] = {
    { "GET",  "/",                      handle_root,                 ROLE_ANY },
    /* 样式与脚本走独立静态路由，浏览器缓存后页面只剩结构 */
    { "GET",  "/assets/app.css",        handle_asset_css,            ROLE_ANY },
    { "GET",  "/assets/app.js",         handle_asset_js,             ROLE_ANY },
    { "GET",  "/login",                 handle_login_page,           ROLE_ANY },
    { "POST", "/login",                 handle_login_submit,         ROLE_ANY },
    { "GET",  "/logout",                handle_logout,               ROLE_ANY },

    { "GET",  "/student",               handle_student_grades,       ROLE_STUDENT },
    { "GET",  "/student/stats",         handle_student_stats,        ROLE_STUDENT },
    { "GET",  "/student/profile",       handle_student_profile,      ROLE_STUDENT },
    { "POST", "/student/profile",       handle_student_profile_save, ROLE_STUDENT },

    { "GET",  "/teacher",               handle_teacher_courses,      ROLE_TEACHER },
    { "GET",  "/teacher/search",        handle_teacher_search,       ROLE_TEACHER },
    { "GET",  "/teacher/profile",       handle_teacher_profile,      ROLE_TEACHER },
    { "POST", "/teacher/profile",       handle_teacher_profile_save, ROLE_TEACHER },
    { "GET",  "/teacher/course/:cid",   handle_teacher_grade_form,   ROLE_TEACHER },
    { "POST", "/teacher/course/:cid",   handle_teacher_grade_save,   ROLE_TEACHER },
    { "GET",  "/teacher/stats/:cid",    handle_teacher_stats,        ROLE_TEACHER },
    /* Excel 导入：上传 → 预览 → 确认三步，都是教师本人课程 */
    { "GET",  "/teacher/import/:cid",          handle_teacher_import,          ROLE_TEACHER },
    { "POST", "/teacher/import/:cid",          handle_teacher_import_upload,   ROLE_TEACHER },
    { "POST", "/teacher/import/:cid/apply",    handle_teacher_import_apply,    ROLE_TEACHER },
    { "GET",  "/teacher/import/:cid/template", handle_teacher_import_template, ROLE_TEACHER },

    { "GET",  "/admin",                 handle_admin_home,           ROLE_ADMIN },
    { "GET",  "/admin/users",           handle_admin_users,          ROLE_ADMIN },
    { "POST", "/admin/users/create",    handle_admin_user_create,    ROLE_ADMIN },
    { "POST", "/admin/users/delete",    handle_admin_user_delete,    ROLE_ADMIN },
    { "POST", "/admin/users/reset",     handle_admin_user_reset,     ROLE_ADMIN },
    { "GET",  "/admin/classes",         handle_admin_classes,        ROLE_ADMIN },
    { "POST", "/admin/classes/create",  handle_admin_class_create,   ROLE_ADMIN },
    { "GET",  "/admin/classes/:id",     handle_admin_class_detail,   ROLE_ADMIN },
    { "POST", "/admin/classes/:id/students", handle_admin_class_student_create, ROLE_ADMIN },
    { "GET",  "/admin/courses",         handle_admin_courses,        ROLE_ADMIN },
    { "POST", "/admin/courses/create",  handle_admin_course_create,  ROLE_ADMIN },
    { "POST", "/admin/courses/delete",  handle_admin_course_delete,  ROLE_ADMIN },
    { "GET",  "/admin/students",        handle_admin_students,       ROLE_ADMIN },
    { "GET",  "/admin/logs",            handle_admin_logs,           ROLE_ADMIN },
    { "GET",  "/admin/config",          handle_admin_config,         ROLE_ADMIN },
    { "POST", "/admin/config/toggle",   handle_admin_config_toggle,  ROLE_ADMIN },
    { "POST", "/admin/config/backup",   handle_admin_config_backup,  ROLE_ADMIN }
};

static const app_ctx *g_app = NULL;

void router_init(const app_ctx *app)
{
    g_app = app;
}

static int role_matches(int want, const char *role)
{
    if (want == ROLE_STUDENT) return strcmp(role, SESS_ROLE_STUDENT) == 0;
    if (want == ROLE_TEACHER) return strcmp(role, SESS_ROLE_TEACHER) == 0;
    if (want == ROLE_ADMIN)   return strcmp(role, SESS_ROLE_ADMIN) == 0;
    return 1;
}

/* 逐段匹配，':' 开头的段作为参数捕获 */
static int route_match(const char *pat, const char *path, http_request *req)
{
    const char *p = pat;
    const char *s = path;

    for (;;) {
        const char *pe, *se;
        size_t plen, slen;

        while (*p == '/') p++;
        while (*s == '/') s++;

        if (*p == '\0' && *s == '\0') return 1;
        if (*p == '\0' || *s == '\0') return 0;

        pe = strchr(p, '/');
        plen = pe ? (size_t)(pe - p) : strlen(p);
        se = strchr(s, '/');
        slen = se ? (size_t)(se - s) : strlen(s);

        if (p[0] == ':') {
            size_t nl = plen - 1;
            if (req->nparams >= HTTP_MAX_PARAMS) return 0;
            if (nl >= sizeof(req->pname[0])) return 0;
            if (slen >= sizeof(req->pval[0])) return 0;
            memcpy(req->pname[req->nparams], p + 1, nl);
            req->pname[req->nparams][nl] = '\0';
            memcpy(req->pval[req->nparams], s, slen);
            req->pval[req->nparams][slen] = '\0';
            req->nparams++;
        } else {
            if (plen != slen || strncmp(p, s, plen) != 0) return 0;
        }

        p += plen;
        s += slen;
    }
}

static void error_page(http_response *res, int status, const char *title, const char *hint)
{
    strbuf sb;

    /* 错误页也复用同一套设计令牌，避免"正常页面一个新样子、
     * 出错时退回另一个样子"的割裂感。 */
    sb_init(&sb);
    sb_add(&sb, "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
                "<meta name='viewport' content='width=device-width,initial-scale=1'>"
                "<meta name='color-scheme' content='light dark'><title>");
    sb_addesc(&sb, title);
    sb_add(&sb, " · 成绩册</title>"
                "<link rel='stylesheet' href='/assets/app.css?v=" UI_ASSET_VERSION "'>"
                "<script src='/assets/app.js?v=" UI_ASSET_VERSION "' defer></script>"
                "</head><body><div class='errpage'><div class='errbox'><div class='code'>");
    sb_addint(&sb, status);
    sb_add(&sb, "</div><h1>");
    sb_addesc(&sb, title);
    sb_add(&sb, "</h1><p>");
    sb_addesc(&sb, hint);
    sb_add(&sb, "</p><a class='btn ghost' href='/'>返回首页</a></div></div></body></html>");
    http_res_html(res, status, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void app_dispatch(http_request *req, http_response *res)
{
    size_t i;
    session_user su;
    int is_post;

    if (!g_app) {
        http_res_text(res, 500, "500 服务未初始化");
        return;
    }

    memset(&su, 0, sizeof(su));

    /* 浏览器自动请求，直接放过，避免日志噪音 */
    if (strcmp(req->path, "/favicon.ico") == 0) {
        res->status = 204;
        return;
    }

    is_post = (strcmp(req->method, "POST") == 0);

    for (i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        const route_def *r = &ROUTES[i];

        if (strcmp(r->method, req->method) != 0) continue;
        req->nparams = 0;
        if (!route_match(r->pattern, req->path, req)) continue;

        /* 需要登录的路由 */
        if (r->role != ROLE_ANY) {
            if (!session_load(g_app->db, req->sid, &su)) {
                http_res_redirect(res, "/login");
                return;
            }
            if (!role_matches(r->role, su.role)) {
                char hint[600];
                snprintf(hint, sizeof(hint),
                         "当前登录角色无权访问 %s。请使用相应身份的账号登录。", req->path);
                error_page(res, 403, "没有访问权限", hint);
                return;
            }
        } else if (req->sid[0]) {
            /* 公开路由也尝试加载会话，便于页面显示当前用户 */
            session_load(g_app->db, req->sid, &su);
        }

        /* POST 统一校验 CSRF，登录请求除外 */
        if (is_post && strcmp(req->path, "/login") != 0) {
            char token[80];
            if (!su.valid) {
                http_res_redirect(res, "/login");
                return;
            }
            token[0] = '\0';
            http_form_field(req, "csrf", token, sizeof(token));
            if (!session_check_csrf(&su, token)) {
                error_page(res, 403, "请求已失效",
                           "页面停留过久或表单来源不明，请返回上一页刷新后重新提交。");
                return;
            }
        }

        r->fn(g_app, &su, req, res);
        return;
    }

    if (is_post) {
        error_page(res, 404, "页面不存在", "该地址不接受提交操作。");
    } else {
        error_page(res, 404, "页面不存在", "你访问的地址不存在，请从首页重新进入。");
    }
}
