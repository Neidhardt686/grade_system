/* views.h - 页面渲染与请求处理函数声明
 *
 * 约定：每个 handle_xxx 同时承担"取数据 + 渲染"，因为它只是一个
 * 单进程应用，拆成 service + view 两层在这里只会增加无谓的间接。
 * 权限校验不在这些函数里做，而是由 router 统一前置拦截。
 */
#ifndef GS_VIEWS_H
#define GS_VIEWS_H

#include "appctx.h"
#include "http.h"
#include "session.h"
#include "sqlite_api.h"

typedef void (*handler_fn)(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res);

/* ---- 公共布局 (views_common.c) ---- */
void view_doc_begin(strbuf *sb, const char *title, const session_user *u,
                    const char *active_tab);
/* 带显式"返回上一级"的版本：back_href 为空则不显示返回条。
 * 详情页（课程录入、成绩统计、班级详情）必须用这个，别让用户按浏览器后退。 */
void view_doc_begin_nav(strbuf *sb, const char *title, const session_user *u,
                        const char *active_tab, const char *back_href,
                        const char *back_label);
void view_doc_end(strbuf *sb);
void view_alert(strbuf *sb, int kind, const char *msg);   /* 0 提示 1 成功 2 错误 */
void view_hidden_csrf(strbuf *sb, const char *token);
void view_stat_card(strbuf *sb, const char *label, const char *value, const char *hint);
/* 带单位的版本：大数字 + 小号单位同一行（"30 人" 不再折成两行），
 * 脚注只写口径说明。 */
void view_stat_card_unit(strbuf *sb, const char *label, const char *value,
                         const char *unit, const char *hint);

/* 成绩状态徽章：总评 < 60 判为"不正常"，未录入单独显示。
 * 学生端与教师端必须共用这一处判定，否则同一个 50 分会出现两种口径。 */
void view_score_status(strbuf *sb, int has_score, double total);

/* 成绩类型（grades.attempt）的中文标签。未录入返回 "—"。 */
const char *view_attempt_label(const char *attempt);
void view_attempt_cell(strbuf *sb, const char *attempt);

/* 读取并消费一次性提示消息（存会话里的 flash 太绕，这里用 URL 参数简化） */
void view_flash_from_query(strbuf *sb, http_request *req);

/* ---- 静态资源 (views_common.c) ----
 * 样式与脚本由 C 直接输出，交付仍是单个 exe。 */
void handle_asset_css(const app_ctx *app, const session_user *u,
                      http_request *req, http_response *res);
void handle_asset_js(const app_ctx *app, const session_user *u,
                     http_request *req, http_response *res);

/* ---- 认证 (views_auth.c) ---- */
void handle_login_page(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res);
void handle_login_submit(const app_ctx *app, const session_user *u,
                         http_request *req, http_response *res);
void handle_logout(const app_ctx *app, const session_user *u,
                   http_request *req, http_response *res);
void handle_root(const app_ctx *app, const session_user *u,
                 http_request *req, http_response *res);

/* ---- 学生端 (views_student.c) ---- */
void handle_student_grades(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res);
void handle_student_stats(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res);
void handle_student_profile(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res);
void handle_student_profile_save(const app_ctx *app, const session_user *u,
                                 http_request *req, http_response *res);

/* ---- 教师端 (views_teacher.c) ---- */

/* 课程归属校验：录入、统计、Excel 导入三处必须共用同一份判断，
 * 否则改 URL 里的课程 id 就可能写到别人课上。 */
long long view_my_teacher_id(sqlite3 *db, long long user_id);
int view_load_course(sqlite3 *db, long long tid, long long cid,
                     char *name, size_t namecap, char *klass, size_t klasscap,
                     char *semester, size_t semcap, double *credit);

void handle_teacher_courses(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res);
void handle_teacher_search(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res);
void handle_teacher_grade_form(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res);
void handle_teacher_grade_save(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res);
void handle_teacher_stats(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res);
void handle_teacher_profile(const app_ctx *app, const session_user *u,
                            http_request *req, http_response *res);
void handle_teacher_profile_save(const app_ctx *app, const session_user *u,
                                 http_request *req, http_response *res);

/* ---- 教师端：Excel 导入 (views_import.c) ---- */
void handle_teacher_import(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res);
void handle_teacher_import_template(const app_ctx *app, const session_user *u,
                                    http_request *req, http_response *res);
void handle_teacher_import_upload(const app_ctx *app, const session_user *u,
                                  http_request *req, http_response *res);
void handle_teacher_import_apply(const app_ctx *app, const session_user *u,
                                 http_request *req, http_response *res);

/* ---- 管理端 (views_admin.c) ---- */
void handle_admin_home(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res);
void handle_admin_users(const app_ctx *app, const session_user *u,
                        http_request *req, http_response *res);
void handle_admin_user_create(const app_ctx *app, const session_user *u,
                              http_request *req, http_response *res);
void handle_admin_user_delete(const app_ctx *app, const session_user *u,
                              http_request *req, http_response *res);
void handle_admin_user_reset(const app_ctx *app, const session_user *u,
                             http_request *req, http_response *res);
void handle_admin_classes(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res);
void handle_admin_class_create(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res);
void handle_admin_class_detail(const app_ctx *app, const session_user *u,
                               http_request *req, http_response *res);
void handle_admin_class_student_create(const app_ctx *app, const session_user *u,
                                       http_request *req, http_response *res);
void handle_admin_courses(const app_ctx *app, const session_user *u,
                          http_request *req, http_response *res);
void handle_admin_course_create(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res);
void handle_admin_students(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res);
void handle_admin_logs(const app_ctx *app, const session_user *u,
                       http_request *req, http_response *res);
void handle_admin_course_delete(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res);
void handle_admin_config(const app_ctx *app, const session_user *u,
                         http_request *req, http_response *res);
void handle_admin_config_toggle(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res);
void handle_admin_config_backup(const app_ctx *app, const session_user *u,
                                http_request *req, http_response *res);

#endif /* GS_VIEWS_H */
