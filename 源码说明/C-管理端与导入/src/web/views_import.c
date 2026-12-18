/* views_import.c - 教师端：从 Excel / CSV 批量导入成绩
 *
 * 流程刻意拆成两步：
 *   上传 → 解析 → 预览（只读，不落库）→ 教师确认 → 真正写入
 * 教师的成绩表常带着各种格式问题（学号是数字、多了一个合计行、
 * 列名写"平时成绩(30%)"），一步写入出错就得手工回滚。预览把
 * "哪一行会被写、哪一行被拒绝、为什么被拒绝"先摆出来。
 *
 * 预览与确认之间靠一个临时文件传递（temp_import/<token>.dat）：
 * 确认时重新解析同一份字节，走完全一样的校验路径，不信任浏览器
 * 回传的分数，也不需要在内存里挂状态。
 */
#include "views.h"
#include "appctx.h"
#include "appdir.h"
#include "db.h"
#include "gpa.h"
#include "grade_sheet.h"
#include "grade_store.h"
#include "rng.h"
#include "sheet.h"
#include "strbuf.h"
#include "timestamp.h"
#include "xlsx_write.h"
#include "xstr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#define IMPORT_MAX_BYTES  (8u * 1024u * 1024u)
#define IMPORT_TOKEN_LEN  32
#define IMPORT_STAGE_KEEP_HOURS 6

/* ---------- 临时文件（预览 → 确认） ---------- */

static int import_stage_dir(char *dir, size_t cap)
{
    if (app_path("temp_import", dir, cap) != 0) return -1;
    app_mkdir(dir);          /* 已存在返回 0，失败也继续，后面写文件会报错 */
    return 0;
}

static int import_stage_path(const char *token, wchar_t *out, size_t cap)
{
    char rel[96];

    snprintf(rel, sizeof(rel), "temp_import\\%s.dat", token);
    return app_wpath(rel, out, cap);
}

/* 清掉早就该确认却没确认的临时文件，避免目录无限增长。
 * 每次上传顺手扫一遍，不需要额外的清理任务。 */
static void import_stage_sweep(void)
{
    wchar_t dirw[APPDIR_MAX];
    wchar_t pat[APPDIR_MAX + 8];
    WIN32_FIND_DATAW fd;
    HANDLE h;
    FILETIME nowft;
    ULARGE_INTEGER now, cut;

    if (import_stage_path("x", dirw, APPDIR_MAX) != 0) return;
    {
        wchar_t *slash = wcsrchr(dirw, L'\\');
        if (!slash) return;
        *slash = L'\0';
    }
    if (swprintf(pat, APPDIR_MAX + 8, L"%s\\*.dat", dirw) < 0) return;

    GetSystemTimeAsFileTime(&nowft);
    now.LowPart = nowft.dwLowDateTime;
    now.HighPart = nowft.dwHighDateTime;
    cut.QuadPart = now.QuadPart - (ULONGLONG)IMPORT_STAGE_KEEP_HOURS * 3600ULL * 10000000ULL;

    h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        ULARGE_INTEGER ft;
        wchar_t full[APPDIR_MAX * 2];

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        ft.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ft.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        if (ft.QuadPart >= cut.QuadPart) continue;
        if (swprintf(full, APPDIR_MAX * 2, L"%s\\%s", dirw, fd.cFileName) < 0) continue;
        DeleteFileW(full);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static int import_stage_save(const char *token, const unsigned char *data, size_t len)
{
    char dir[APPDIR_MAX];
    wchar_t wp[APPDIR_MAX];
    FILE *f;

    if (import_stage_dir(dir, sizeof(dir)) != 0) return -1;
    if (import_stage_path(token, wp, APPDIR_MAX) != 0) return -1;
    (void)dir;

    f = _wfopen(wp, L"wb");
    if (!f) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        DeleteFileW(wp);
        return -1;
    }
    fclose(f);
    return 0;
}

/* 成功返回读到的字节数，失败 -1；*out 由调用方 free */
static long import_stage_read(const char *token, unsigned char **out)
{
    wchar_t wp[APPDIR_MAX];
    FILE *f;
    long size;
    unsigned char *buf;

    *out = NULL;
    if (import_stage_path(token, wp, APPDIR_MAX) != 0) return -1;
    f = _wfopen(wp, L"rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    size = ftell(f);
    if (size <= 0 || (unsigned long)size > IMPORT_MAX_BYTES) { fclose(f); return -1; }
    rewind(f);

    buf = (unsigned char *)malloc((size_t)size);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(buf);
        return -1;
    }
    fclose(f);
    *out = buf;
    return size;
}

static void import_stage_remove(const char *token)
{
    wchar_t wp[APPDIR_MAX];

    if (import_stage_path(token, wp, APPDIR_MAX) == 0) DeleteFileW(wp);
}

static int token_ok(const char *t)
{
    int i;

    if (!t || strlen(t) != IMPORT_TOKEN_LEN) return 0;
    for (i = 0; i < IMPORT_TOKEN_LEN; i++) {
        char c = t[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

/* ---------- 共用小工具 ---------- */

static void import_back_href(long long cid, char *buf, size_t cap)
{
    snprintf(buf, cap, "/teacher/course/%lld", cid);
}

static void import_self_href(long long cid, char *buf, size_t cap)
{
    snprintf(buf, cap, "/teacher/import/%lld", cid);
}

/* 文件名是否自称是 xlsx（大小写不敏感的后缀比较） */
static int name_is_xlsx(const char *name)
{
    size_t n = name ? strlen(name) : 0;

    return n >= 5 && _stricmp(name + n - 5, ".xlsx") == 0;
}


static void import_err_page(const session_user *u, long long cid, http_response *res,
                            const char *msg, int status)
{
    strbuf sb;
    char back[64], self[64];

    import_back_href(cid, back, sizeof(back));
    import_self_href(cid, self, sizeof(self));

    sb_init(&sb);
    view_doc_begin_nav(&sb, "Excel 导入", u, "/teacher", back, "成绩录入");
    view_alert(&sb, 2, msg);
    sb_add(&sb, "<div class=\"card\"><h2>重新上传</h2>"
                "<p class=\"muted\">修正表格后可以再传一次；也可以直接回成绩录入页手工填写。</p>"
                "<div class=\"row\"><a class=\"btn\" href=\"");
    sb_addesc_attr(&sb, self);
    sb_add(&sb, "\">选择文件重新上传</a><a class=\"btn ghost\" href=\"");
    sb_addesc_attr(&sb, back);
    sb_add(&sb, "\">返回成绩录入</a></div></div>");
    view_doc_end(&sb);
    http_res_html(res, status, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* 上传内容与扩展名明显不符时，先给一句人话，别让解析层报"没有数据行"。
 * 返回 1 表示已经处理完响应。 */
static int import_reject_by_magic(const session_user *u, long long cid,
                                  const http_upload *up, http_response *res)
{
    const unsigned char *d = (const unsigned char *)up->data;

    /* OLE 复合文档：Excel 97-2003 的 .xls，读不了，但能一眼认出来 */
    if (up->len >= 8 && d[0] == 0xD0 && d[1] == 0xCF && d[2] == 0x11 && d[3] == 0xE0) {
        import_err_page(u, cid, res,
            "这是 Excel 97-2003 的旧格式（.xls），系统不能直接读取。"
            "请用 Excel 打开后「另存为」→「Excel 工作簿(*.xlsx)」，"
            "或者直接下载本页的模板，把分数填进去再上传。", 400);
        return 1;
    }
    /* 真正的 xlsx 一定是 zip（PK 开头）。扩展名是 .xlsx 却不是 zip，
     * 基本是改了后缀的网页、文本，或下载不完整的文件。 */
    if (name_is_xlsx(up->filename) && !(up->len >= 2 && d[0] == 'P' && d[1] == 'K')) {
        import_err_page(u, cid, res,
            "文件后缀是 .xlsx，但内容不是 Excel 2007 及以上的表格"
            "（常见原因是把网页/文本文件改了后缀名，或文件下载不完整）。"
            "请用 Excel 打开确认后重新另存为 .xlsx，或直接改传 .csv 文件。", 400);
        return 1;
    }
    return 0;
}

/* ---------- 上传页 ---------- */

static void render_import_page(const app_ctx *app, const session_user *u,
                               long long cid, http_request *req,
                               http_response *res, const char *msg, int kind)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    char cname[128], kname[64], semester[64];
    double credit = 0.0;
    strbuf sb;
    char back[64], self[64], tpl[80];
    int total = 0, graded = 0;
    sqlite3_stmt *q = NULL;

    (void)req;

    if (tid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                     semester, sizeof(semester), &credit)) {
        import_err_page(u, cid, res, "课程不存在，或你没有该课程的操作权限。", 403);
        return;
    }

    import_back_href(cid, back, sizeof(back));
    import_self_href(cid, self, sizeof(self));
    snprintf(tpl, sizeof(tpl), "%s/template", self);

    if (sq_prepare(db,
        "SELECT (SELECT COUNT(*) FROM enrollments e WHERE e.course_id=c.id),"
        " (SELECT COUNT(*) FROM enrollments e JOIN grades g ON g.enrollment_id=e.id"
        "   WHERE e.course_id=c.id) FROM courses c WHERE c.id=?", &q) == 0) {
        sq_bind_int(q, 1, cid);
        if (sq_step(q) == SQ_ROW) {
            total = sq_col_int(q, 0);
            graded = sq_col_int(q, 1);
        }
        sq_finalize(q);
    }

    sb_init(&sb);
    view_doc_begin_nav(&sb, "Excel 导入成绩", u, "/teacher", back, "成绩录入");
    if (msg && msg[0]) view_alert(&sb, kind, msg);
    if (db_cfg_int(db, "grade_open", 1) != 1) {
        view_alert(&sb, 2, "教务处已关闭成绩录入，导入同样被禁止。需要修改请联系管理员。");
    }

    sb_add(&sb, "<div class=\"card\"><h2>");
    sb_addesc(&sb, cname);
    sb_add(&sb, "<small>");
    sb_addesc(&sb, kname);
    sb_add(&sb, " · ");
    sb_addesc(&sb, semester);
    sb_add(&sb, " · ");
    sb_addf1(&sb, credit);
    sb_add(&sb, " 学分</small></h2><div class=\"cards\">");
    {
        char v[32];
        snprintf(v, sizeof(v), "%d", total);
        view_stat_card(&sb, "应录人数", v, "本课程选课学生");
        snprintf(v, sizeof(v), "%d", graded);
        view_stat_card(&sb, "已有成绩", v, "含正考与补考记录");
        snprintf(v, sizeof(v), "%d", total - graded);
        view_stat_card(&sb, "尚未录入", v, "导入只更新表格里出现的成绩");
    }
    sb_add(&sb, "</div></div>");

    /* 第一步：模板 */
    sb_add(&sb, "<div class=\"card\"><h2>第一步：准备表格<small>不确定格式就先下载模板</small></h2>"
                "<p class=\"muted\" style=\"margin:0 0 12px;line-height:1.9\">"
                "模板里已经排好本课程全部学生的学号和姓名，你只需要在"
                "「平时」「期中」「期末」三列填分数（补考成绩填最后一列）。</p>"
                "<div class=\"row\"><a class=\"btn ghost\" href=\"");
    sb_addesc_attr(&sb, tpl);
    sb_add(&sb, "\">下载导入模板（.xlsx）</a></div>"
                "<div class=\"hint\">"
                "<b>认识这些列名</b>：学号（必须有）、姓名、平时、期中、期末、补考。"
                "表头可以带括号说明，如「平时成绩(30%)」；列顺序随意，多余的列会被忽略。<br>"
                "<b>支持的格式</b>：.xlsx、.csv、制表符文本（从教务系统直接导出的表通常都能读）。"
                "旧版 .xls 请先用 Excel 另存为 .xlsx。<br>"
                "<b>覆盖规则</b>：按学号匹配本课程学生，只更新表格里填了分数的格子，"
                "空格子不会清空已有成绩。</div></div>");

    /* 第二步：上传 */
    sb_add(&sb, "<div class=\"card\"><h2>第二步：上传并预览<small>预览阶段不写入数据库</small></h2>");
    sb_add(&sb, "<form method=\"post\" enctype=\"multipart/form-data\" action=\"");
    sb_addesc_attr(&sb, self);
    sb_add(&sb, "\">");
    view_hidden_csrf(&sb, u->csrf);
    sb_add(&sb, "<div class=\"row\"><div style=\"flex:1;min-width:260px\">"
                "<label>选择成绩表文件</label>"
                "<input type=\"file\" name=\"file\" accept=\".xlsx,.csv,.txt\"></div>"
                "<div><button class=\"btn\" type=\"submit\">解析并预览</button></div></div>");
    sb_add(&sb, "<div class=\"hint\">下一步会逐行列出「将写入 / 被拒绝 / 跳过」，"
                "确认后才真正写库。单文件 ≤ 8MB，最多 1000 行。</div></form></div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

void handle_teacher_import(const app_ctx *app, const session_user *u,
                           http_request *req, http_response *res)
{
    long long cid = parse_id(http_path_param(req, "cid"));

    if (cid < 0) {
        http_res_text(res, 400, "400 参数错误");
        return;
    }
    render_import_page(app, u, cid, req, res, "", 0);
}

/* ---------- 模板下载 ---------- */

void handle_teacher_import_template(const app_ctx *app, const session_user *u,
                                    http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    long long cid = parse_id(http_path_param(req, "cid"));
    char cname[128], kname[64], semester[64];
    sqlite3_stmt *q = NULL;
    int n = 0, i = 0, cols = 6, rows;
    char (*text)[48] = NULL;
    const char **cells = NULL;
    strbuf x;
    char fname[64];

    if (cid < 0) {
        http_res_text(res, 400, "400 参数错误");
        return;
    }
    if (tid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                     semester, sizeof(semester), NULL)) {
        http_res_text(res, 403, "403 无权操作该课程");
        return;
    }

    if (sq_prepare(db, "SELECT COUNT(*) FROM enrollments WHERE course_id=?", &q) != 0) {
        http_res_text(res, 500, "500 查询失败");
        return;
    }
    sq_bind_int(q, 1, cid);
    if (sq_step(q) == SQ_ROW) n = sq_col_int(q, 0);
    sq_finalize(q);

    rows = n + 1;
    text = (char (*)[48])calloc((size_t)rows * (size_t)cols, sizeof(*text));
    cells = (const char **)calloc((size_t)rows * (size_t)cols, sizeof(*cells));
    if (!text || !cells) {
        free(text);
        free(cells);
        http_res_text(res, 500, "500 内存不足");
        return;
    }

#define CELL_AT(r, c) ((char *)(text[(size_t)(r) * cols + (size_t)(c)]))
    snprintf(CELL_AT(0, 0), 48, "%s", "学号");
    snprintf(CELL_AT(0, 1), 48, "%s", "姓名");
    snprintf(CELL_AT(0, 2), 48, "%s", "平时");
    snprintf(CELL_AT(0, 3), 48, "%s", "期中");
    snprintf(CELL_AT(0, 4), 48, "%s", "期末");
    snprintf(CELL_AT(0, 5), 48, "%s", "补考");

    if (sq_prepare(db,
        "SELECT s.student_no, s.name FROM enrollments e "
        "JOIN students s ON s.id=e.student_id WHERE e.course_id=? "
        "ORDER BY s.student_no", &q) == 0) {
        sq_bind_int(q, 1, cid);
        while (sq_step(q) == SQ_ROW && i < n) {
            snprintf(CELL_AT(i + 1, 0), 48, "%s", sq_col_text(q, 0));
            snprintf(CELL_AT(i + 1, 1), 48, "%s", sq_col_text(q, 1));
            i++;
        }
        sq_finalize(q);
    }
    rows = i + 1;

    for (i = 0; i < rows * cols; i++) {
        cells[i] = text[i][0] ? (const char *)text[i] : NULL;
    }

    sb_init(&x);
    if (xlsx_write_grid("成绩", cells, rows, cols, &x) != 0) {
        sb_free(&x);
        free(text);
        free(cells);
        http_res_text(res, 500, "500 生成模板失败");
        return;
    }

    res->status = 200;
    snprintf(res->content_type, sizeof(res->content_type),
             "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet");
    sb_clear(&res->body);
    sb_addn(&res->body, sb_str(&x), sb_len(&x));

    snprintf(fname, sizeof(fname), "grades-%lld.xlsx", cid);
    {
        char hdr[128];
        snprintf(hdr, sizeof(hdr),
                 "Content-Disposition: attachment; filename=\"%s\"", fname);
        http_res_header(res, hdr);
    }

    sb_free(&x);
    free(text);
    free(cells);
#undef CELL_AT
}

/* ---------- 预览页 ---------- */

static void score_td(strbuf *sb, const gs_row *row, int slot)
{
    sb_add(sb, "<td class=\"num\">");
    if (!row->has[slot]) sb_add(sb, "<span class=\"muted\">—</span>");
    else sb_addf1(sb, row->v[slot]);
    sb_add(sb, "</td>");
}

static void render_preview(const app_ctx *app, const session_user *u,
                           long long cid, const gs_sheet *gs, const char *fname,
                           const char *token, http_response *res)
{
    sqlite3 *db = app->db;
    char back[64], self[64], apply[80];
    strbuf sb;
    int i;
    double wr = db_cfg_double(db, "weight_regular", 0.3);
    double wf = db_cfg_double(db, "weight_final", 0.7);

    import_self_href(cid, self, sizeof(self));
    import_back_href(cid, back, sizeof(back));
    snprintf(apply, sizeof(apply), "%s/apply", self);

    sb_init(&sb);
    view_doc_begin_nav(&sb, "导入预览", u, "/teacher", self, "重新选择文件");
    view_alert(&sb, 0, "预览阶段还没有写入数据库。核对下面的清单，确认无误后再点最下方的按钮。");

    sb_add(&sb, "<div class=\"card\"><h2>");
    sb_addesc(&sb, fname[0] ? fname : "已上传的表格");
    sb_add(&sb, "<small>表头在第 ");
    sb_addint(&sb, gs->header_row > 0 ? gs->header_row : 1);
    sb_add(&sb, " 行</small></h2><div class=\"cards\">");
    {
        char v[32];
        snprintf(v, sizeof(v), "%d", gs->ok_n);
        view_stat_card(&sb, "将写入", v, "这些行确认后立即生效");
        snprintf(v, sizeof(v), "%d", gs->bad_n);
        view_stat_card(&sb, "有问题", v, "会被拒绝，见下表说明");
        snprintf(v, sizeof(v), "%d", gs->skip_n);
        view_stat_card(&sb, "无成绩跳过", v, "只有学号姓名，不动原成绩");
        snprintf(v, sizeof(v), "%d", gs->missing_n);
        view_stat_card(&sb, "名单中未出现", v, "这些学生保持原成绩");
    }
    sb_add(&sb, "</div></div>");

    sb_add(&sb, "<div class=\"card\"><h2>逐行清单</h2>");
    sb_add(&sb, "<table><thead><tr><th class=\"num\">行号</th><th>学号</th><th>姓名</th>"
                "<th class=\"num\">平时</th><th class=\"num\">期中</th><th class=\"num\">期末</th>"
                "<th class=\"num\">补考</th><th class=\"num\">总评</th><th>结果</th>"
                "</tr></thead><tbody>");

    for (i = 0; i < gs->n; i++) {
        const gs_row *row = &gs->rows[i];

        sb_add(&sb, "<tr><td class=\"num muted\">");
        sb_addint(&sb, row->xrow);
        sb_add(&sb, "</td><td class=\"mono\">");
        sb_addesc(&sb, row->no);
        sb_add(&sb, "</td><td>");
        sb_addesc(&sb, row->name);
        sb_add(&sb, "</td>");
        score_td(&sb, row, GS_COL_REG);
        score_td(&sb, row, GS_COL_MID);
        score_td(&sb, row, GS_COL_FIN);
        score_td(&sb, row, GS_COL_MK);

        sb_add(&sb, "<td class=\"num\" style=\"font-weight:600\">");
        if (row->has[GS_COL_REG] && row->has[GS_COL_FIN]) {
            sb_addf1(&sb, gpa_total(row->v[GS_COL_REG], row->v[GS_COL_FIN], wr, wf));
        } else {
            sb_add(&sb, "<span class=\"muted\">—</span>");
        }
        sb_add(&sb, "</td><td>");

        if (row->err[0]) {
            sb_add(&sb, "<span class=\"badge b-bad\">拒绝</span> <span class=\"muted\">");
            sb_addesc(&sb, row->err);
            sb_add(&sb, "</span>");
        } else if (row->skip) {
            sb_add(&sb, "<span class=\"badge b-info\">跳过</span>");
        } else {
            sb_add(&sb, "<span class=\"badge b-ok\">将写入</span>");
        }
        sb_add(&sb, "</td></tr>");
    }
    sb_add(&sb, "</tbody></table>");
    sb_add(&sb, "<div class=\"hint\">总评按当前权重（平时 ");
    {
        char v[32];
        snprintf(v, sizeof(v), "%.0f%%", wr * 100.0);
        sb_addesc(&sb, v);
        sb_add(&sb, " + 期末 ");
        snprintf(v, sizeof(v), "%.0f%%", wf * 100.0);
        sb_addesc(&sb, v);
    }
    sb_add(&sb, "）自动计算；补考成绩单独记一条记录，原始正考成绩保留。</div></div>");

    /* 确认 */
    sb_add(&sb, "<div class=\"card\"><h2>确认写入</h2>");
    if (gs->ok_n > 0) {
        sb_add(&sb, "<form method=\"post\" action=\"");
        sb_addesc_attr(&sb, apply);
        sb_add(&sb, "\">");
        view_hidden_csrf(&sb, u->csrf);
        sb_add(&sb, "<input type=\"hidden\" name=\"token\" value=\"");
        sb_addesc_attr(&sb, token);
        sb_add(&sb, "\">");
        sb_add(&sb, "<div class=\"row\"><div><label>补考列按哪种记录写入</label>"
                    "<select name=\"makeup_kind\" style=\"width:140px\">"
                    "<option value=\"补考\">补考</option>"
                    "<option value=\"重修\">重修</option></select></div>"
                    "<div><button class=\"btn\" type=\"submit\">确认写入 ");
        sb_addint(&sb, gs->ok_n);
        sb_add(&sb, " 名学生的成绩</button></div>"
                    "<div><a class=\"btn ghost\" href=\"");
        sb_addesc_attr(&sb, self);
        sb_add(&sb, "\">取消，重新选择文件</a></div></div>");
        sb_add(&sb, "<div class=\"hint\">写入是一次事务：中途任何一行失败都会整体回滚，"
                    "不会出现「导了一半」的成绩。</div></form>");
    } else {
        view_alert(&sb, 2, "这次没有任何可以写入的行，请按上表的拒绝原因修正表格后重传。");
        sb_add(&sb, "<div class=\"row\"><a class=\"btn\" href=\"");
        sb_addesc_attr(&sb, self);
        sb_add(&sb, "\">重新选择文件</a><a class=\"btn ghost\" href=\"");
        sb_addesc_attr(&sb, back);
        sb_add(&sb, "\">返回成绩录入</a></div>");
    }
    sb_add(&sb, "</div>");

    view_doc_end(&sb);
    http_res_html(res, 200, sb_str(&sb), sb_len(&sb));
    sb_free(&sb);
}

/* ---------- 上传：解析并预览 ---------- */

void handle_teacher_import_upload(const app_ctx *app, const session_user *u,
                                  http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    long long cid = parse_id(http_path_param(req, "cid"));
    char cname[128], kname[64], semester[64];
    http_upload up;
    sheet_grid *grid = NULL;
    gs_sheet gs;
    char err[256] = "";
    char token[IMPORT_TOKEN_LEN + 1];

    if (cid < 0) {
        http_res_text(res, 400, "400 参数错误");
        return;
    }
    if (tid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                     semester, sizeof(semester), NULL)) {
        import_err_page(u, cid, res, "课程不存在，或你没有该课程的操作权限。", 403);
        return;
    }
    if (db_cfg_int(db, "grade_open", 1) != 1) {
        import_err_page(u, cid, res, "教务处已关闭成绩录入，当前不能导入。", 403);
        return;
    }

    if (!http_multipart_file(req, "file", &up) || up.len == 0) {
        render_import_page(app, u, cid, req, res, "请选择要上传的成绩表文件。", 2);
        return;
    }
    if (up.len > IMPORT_MAX_BYTES) {
        import_err_page(u, cid, res, "文件超过 8MB，请拆分后再导入。", 413);
        return;
    }
    if (import_reject_by_magic(u, cid, &up, res)) return;

    grid = (sheet_grid *)malloc(sizeof(*grid));
    if (!grid) {
        import_err_page(u, cid, res, "内存不足，无法解析这个文件。", 500);
        return;
    }
    if (sheet_load((const unsigned char *)up.data, up.len, grid, err, sizeof(err)) != 0) {
        free(grid);
        import_err_page(u, cid, res, err[0] ? err : "无法识别这个文件格式。", 400);
        return;
    }
    memset(&gs, 0, sizeof(gs));
    if (gs_build(db, cid, grid, &gs) != 0) {
        free(grid);
        import_err_page(u, cid, res, gs.err[0] ? gs.err : "表格内容无法解析。", 400);
        return;
    }
    free(grid);

    if (rng_hex(IMPORT_TOKEN_LEN / 2, token) != 0 || !token_ok(token)) {
        gs_free(&gs);
        import_err_page(u, cid, res, "服务端随机数生成失败，请重试。", 500);
        return;
    }
    import_stage_sweep();
    if (import_stage_save(token, (const unsigned char *)up.data, up.len) != 0) {
        gs_free(&gs);
        import_err_page(u, cid, res, "临时文件写入失败，请检查程序目录的写入权限。", 500);
        return;
    }

    render_preview(app, u, cid, &gs, up.filename, token, res);
    gs_free(&gs);
}

/* ---------- 确认写入 ---------- */

void handle_teacher_import_apply(const app_ctx *app, const session_user *u,
                                 http_request *req, http_response *res)
{
    sqlite3 *db = app->db;
    long long tid = view_my_teacher_id(db, u->user_id);
    long long cid = parse_id(http_path_param(req, "cid"));
    char cname[128], kname[64], semester[64];
    char token[64], kind[16];
    unsigned char *data = NULL;
    long len;
    sheet_grid *grid = NULL;
    gs_sheet gs;
    char err[256] = "";
    int i, written = 0, failed = 0;
    double wr, wf;
    char ts[32];

    if (cid < 0) {
        http_res_text(res, 400, "400 参数错误");
        return;
    }
    if (tid < 0 || !view_load_course(db, tid, cid, cname, sizeof(cname), kname, sizeof(kname),
                                     semester, sizeof(semester), NULL)) {
        import_err_page(u, cid, res, "课程不存在，或你没有该课程的操作权限。", 403);
        return;
    }
    if (db_cfg_int(db, "grade_open", 1) != 1) {
        import_err_page(u, cid, res, "教务处已关闭成绩录入，当前不能导入。", 403);
        return;
    }

    token[0] = '\0';
    if (!http_form_field(req, "token", token, sizeof(token)) || !token_ok(token)) {
        import_err_page(u, cid, res, "预览已失效，请重新上传表格。", 400);
        return;
    }
    if (!http_form_field(req, "makeup_kind", kind, sizeof(kind))) {
        snprintf(kind, sizeof(kind), "补考");
    }
    if (strcmp(kind, "重修") != 0) snprintf(kind, sizeof(kind), "补考");

    len = import_stage_read(token, &data);
    if (len <= 0) {
        import_err_page(u, cid, res, "预览文件已过期（超过 6 小时会自动清理），请重新上传。", 400);
        return;
    }

    grid = (sheet_grid *)malloc(sizeof(*grid));
    if (!grid) {
        free(data);
        import_err_page(u, cid, res, "内存不足。", 500);
        return;
    }
    memset(&gs, 0, sizeof(gs));
    if (sheet_load(data, (size_t)len, grid, err, sizeof(err)) != 0) {
        free(grid);
        free(data);
        import_stage_remove(token);
        import_err_page(u, cid, res, err[0] ? err : "无法识别这个文件格式。", 400);
        return;
    }
    if (gs_build(db, cid, grid, &gs) != 0) {
        free(grid);
        free(data);
        import_stage_remove(token);
        import_err_page(u, cid, res, gs.err[0] ? gs.err : "表格内容无法解析。", 400);
        return;
    }
    free(grid);
    free(data);

    wr = db_cfg_double(db, "weight_regular", 0.3);
    wf = db_cfg_double(db, "weight_final", 0.7);
    now_local_str(ts, sizeof(ts));

    sq_exec(db, "BEGIN");
    for (i = 0; i < gs.n; i++) {
        const gs_row *row = &gs.rows[i];
        grade_input in;

        if (row->err[0] || row->skip) continue;

        memset(&in, 0, sizeof(in));
        for (int k = 0; k < 4; k++) {
            in.v[k] = row->v[k];
            in.has[k] = row->has[k];
        }
        if (grade_store_one(db, row->eid, &in, kind, u->user_id, ts, wr, wf) < 0) {
            failed++;
            break;
        }
        written++;
    }

    if (failed > 0) {
        sq_exec(db, "ROLLBACK");
        gs_free(&gs);
        import_err_page(u, cid, res, "写入过程中出错，本次导入已全部回滚，数据库未被改动。", 500);
        return;
    }
    sq_exec(db, "COMMIT");
    import_stage_remove(token);

    {
        char detail[300];
        char plain[200];
        char enc[600];
        char loc[720];

        snprintf(detail, sizeof(detail),
                 "课程 %s（%s）：写入 %d 行，跳过 %d 行，拒绝 %d 行，补考列记作%s",
                 cname, semester, written, gs.skip_n, gs.bad_n, kind);
        db_audit(db, u->user_id, u->username, "Excel 导入成绩", cname, detail, req->ip);

        snprintf(plain, sizeof(plain), "Excel 导入完成：写入 %d 名学生的成绩", written);
        if (gs.bad_n > 0) {
            char more[96];
            snprintf(more, sizeof(more), "（%d 行被拒绝，未写入）", gs.bad_n);
            strncat(plain, more, sizeof(plain) - strlen(plain) - 1);
        }
        url_encode(plain, enc, sizeof(enc));
        snprintf(loc, sizeof(loc), "/teacher/course/%lld?ok=%s", cid, enc);
        http_res_redirect(res, loc);
    }
    gs_free(&gs);
}
