/* grade_sheet.c - 表格 → 待写入成绩行（含列映射与名单比对） */
#include "grade_sheet.h"
#include "db.h"
#include "gpa.h"
#include "xstr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 表头归一化 ---------- */

/* 去掉空白、大小写、括号注释：把"平时成绩（30%）"变成"平时成绩" */
static void norm_key(const char *s, char *out, size_t cap)
{
    size_t k = 0;

    while (s && *s && k + 1 < cap) {
        unsigned char c = (unsigned char)*s;

        if (c == '(') break;
        if (c == 0xEF && s[1] && s[2]
            && (unsigned char)s[1] == 0xBC && (unsigned char)s[2] == 0x88) break; /* （ */
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n'
            || c == ':' || c == '*' || c == '_' || c == '\'') {
            s++;
            continue;
        }
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        out[k++] = (char)c;
        s++;
    }
    out[k] = '\0';
}

/* 列角色：0 学号 1 姓名 2 平时 3 期中 4 期末 5 补考
 *
 * 每一行都必须以 NULL 结尾——下面两个查找函数拿 NULL 当终止条件，
 * 少写一个 NULL 就会越界把后面的常量当指针去 strcmp/strstr（崩过）。 */
#define ROLE_N 9
static const char *ROLE_ALIAS[6][ROLE_N] = {
    { "学号", "学生学号", "学号编号", "学生编号", "studentno", "student_no", "sno", NULL },
    { "姓名", "学生姓名", "名字", "name", "studentname", NULL },
    { "平时", "平时成绩", "平时分", "平时分数", "regular", "regularscore", NULL },
    { "期中", "期中成绩", "期中分", "期中分数", "midterm", "mid", NULL },
    { "期末", "期末成绩", "期末分", "期末分数", "final", "finalexam", "期末考核", NULL },
    { "补考", "补考成绩", "补考分", "补考分数", "重修", "重修成绩", "makeup", "retake", NULL }
};

static int role_exact(const char *key)
{
    int role, i;

    if (!key[0]) return -1;
    for (role = 0; role < 6; role++) {
        for (i = 0; i < ROLE_N && ROLE_ALIAS[role][i]; i++) {
            if (strcmp(key, ROLE_ALIAS[role][i]) == 0) return role;
        }
    }
    return -1;
}

/* 精确匹配失败再退到"包含"：能认"本学期平时成绩"这种加长表头。
 * 顺序按 补考→期末→期中→平时→学号→姓名，"期末补考"必须先判成补考。 */
static int role_loose(const char *key)
{
    static const int ORDER[6] = { 5, 4, 3, 2, 0, 1 };
    int k, i;

    if (!key[0]) return -1;
    for (k = 0; k < 6; k++) {
        int role = ORDER[k];
        for (i = 0; i < ROLE_N && ROLE_ALIAS[role][i]; i++) {
            if (strstr(key, ROLE_ALIAS[role][i])) return role;
        }
    }
    return -1;
}

static int role_of(const char *raw)
{
    char key[48];
    int r;

    norm_key(raw, key, sizeof(key));
    r = role_exact(key);
    if (r < 0) r = role_loose(key);
    return r;
}

/* ---------- 学号归一化 ---------- */

/* 去掉空白引号；把 Excel 数字格式带出来的 ".0" 尾巴去掉 */
static void norm_no(const char *raw, char *out, size_t cap)
{
    size_t k = 0;
    const char *s = raw;

    while (s && *s && k + 1 < cap) {
        unsigned char c = (unsigned char)*s;
        if (c == ' ' || c == '\t' || c == '"' || c == '\'') { s++; continue; }
        out[k++] = (char)c;
        s++;
    }
    out[k] = '\0';

    if (k > 2 && out[k - 2] == '.' && out[k - 1] == '0') {
        size_t i;
        int digits = 1;
        for (i = 0; i + 2 < k; i++) {
            if (out[i] < '0' || out[i] > '9') { digits = 0; break; }
        }
        if (digits) out[k - 2] = '\0';
    }
}

/* ---------- 名单 ---------- */

typedef struct {
    long long eid;
    char no[32];
    char name[96];
    int used;
} roster_ent;

static int load_roster(sqlite3 *db, long long cid, roster_ent **out, int *out_n)
{
    sqlite3_stmt *q = NULL;
    roster_ent *arr = NULL;
    int cap = 0, n = 0;

    *out = NULL;
    *out_n = 0;

    if (sq_prepare(db,
        "SELECT e.id, s.student_no, s.name FROM enrollments e "
        "JOIN students s ON s.id=e.student_id WHERE e.course_id=? "
        "ORDER BY s.student_no", &q) != 0) {
        return -1;
    }
    sq_bind_int(q, 1, cid);

    while (sq_step(q) == SQ_ROW) {
        if (n == cap) {
            int ncap = cap ? cap * 2 : 64;
            roster_ent *na = (roster_ent *)realloc(arr, (size_t)ncap * sizeof(*na));
            if (!na) { sq_finalize(q); free(arr); return -1; }
            arr = na;
            cap = ncap;
        }
        arr[n].eid = sq_col_int64(q, 0);
        snprintf(arr[n].no, sizeof(arr[n].no), "%s", sq_col_text(q, 1));
        snprintf(arr[n].name, sizeof(arr[n].name), "%s", sq_col_text(q, 2));
        arr[n].used = 0;
        n++;
    }
    sq_finalize(q);

    *out = arr;
    *out_n = n;
    return 0;
}

static int roster_find(const roster_ent *arr, int n, const char *no)
{
    int lo = 0, hi = n - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = strcmp(arr[mid].no, no);
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1;
        else hi = mid - 1;
    }
    return -1;
}

/* ---------- 主流程 ---------- */

void gs_free(gs_sheet *gs)
{
    if (!gs) return;
    free(gs->rows);
    gs->rows = NULL;
    gs->n = 0;
}

int gs_build(sqlite3 *db, long long course_id, const sheet_grid *g, gs_sheet *out)
{
    int col_role[SHEET_MAX_COLS];
    int header_row = -1;
    int r, c, i;
    roster_ent *roster = NULL;
    int roster_n = 0;
    double wr = db_cfg_double(db, "weight_regular", 0.3);
    double wf = db_cfg_double(db, "weight_final", 0.7);

    memset(out, 0, sizeof(*out));

    if (!g || g->rows <= 0) {
        snprintf(out->err, sizeof(out->err), "表格是空的");
        return -1;
    }

    /* 1. 找表头：前 6 行里出现两个以上可识别列名、且含"学号"的那一行 */
    for (r = 0; r < g->rows && r < 6; r++) {
        int hits = 0, has_no = 0;

        for (c = 0; c < g->cols; c++) {
            int role = role_of(sheet_cell(g, r, c));
            if (role >= 0) {
                hits++;
                if (role == 0) has_no = 1;
            }
        }
        if (hits >= 2 && has_no) { header_row = r; break; }
    }

    memset(col_role, -1, sizeof(col_role));

    if (header_row >= 0) {
        for (c = 0; c < g->cols; c++) {
            int role = role_of(sheet_cell(g, header_row, c));
            if (role >= 0 && role < SHEET_MAX_COLS) {
                /* 同一角色出现多列时只认第一列，避免"补考"两列互相覆盖 */
                int exists = 0, k;
                for (k = 0; k < g->cols; k++) if (col_role[k] == role) exists = 1;
                if (!exists) col_role[c] = role;
            }
        }
        {
            int has_no = 0;
            for (c = 0; c < g->cols; c++) if (col_role[c] == 0) has_no = 1;
            if (!has_no) {
                snprintf(out->err, sizeof(out->err),
                         "第 %d 行看起来是表头，但没有找到「学号」列。列名需包含：学号、姓名、平时、期中、期末、补考。",
                         g->row_label[header_row]);
                return -1;
            }
        }
        out->header_row = g->row_label[header_row];
    } else {
        /* 没有表头：按最常见列序 学号,姓名,平时,期中,期末,补考 */
        for (c = 0; c < g->cols && c < 6; c++) col_role[c] = c;
        out->header_row = 0;
    }

    /* 2. 逐行解析 */
    if (load_roster(db, course_id, &roster, &roster_n) != 0) {
        snprintf(out->err, sizeof(out->err), "读取本课程学生名单失败");
        return -1;
    }

    {
        int cap = 0;
        int start = header_row >= 0 ? header_row + 1 : 0;

        for (r = start; r < g->rows; r++) {
            gs_row row;
            int has_any = 0;

            if (sheet_row_empty(g, r)) continue;

            if (out->n == cap) {
                int ncap = cap ? cap * 2 : 64;
                gs_row *na = (gs_row *)realloc(out->rows, (size_t)ncap * sizeof(*na));
                if (!na) {
                    free(roster);
                    gs_free(out);
                    snprintf(out->err, sizeof(out->err), "内存不足，表格行数太多");
                    return -1;
                }
                out->rows = na;
                cap = ncap;
            }

            memset(&row, 0, sizeof(row));
            row.xrow = g->row_label[r];

            for (i = 0; i < 4; i++) row.v[i] = 0.0;

            for (c = 0; c < g->cols; c++) {
                const char *text;
                int role = col_role[c];

                /* role 0=学号 1=姓名，都不是分数列；只有 >=2 才是分数 */
                if (role < 2) continue;
                text = sheet_cell(g, r, c);
                if (!text[0]) continue;

                {
                    double v = 0.0;
                    int rc = parse_score(text, &v);
                    int slot = role - 2;   /* 2→0 平时, 3→1 期中, 4→2 期末, 5→3 补考 */

                    if (rc < 0) {
                        if (!row.err[0]) {
                            const char *names[4] = { "平时", "期中", "期末", "补考" };
                            snprintf(row.err, sizeof(row.err), "%s成绩「%s」不是 0-100 的数字",
                                     names[slot], text);
                        }
                    } else if (rc == 1) {
                        row.v[slot] = v;
                        row.has[slot] = 1;
                        has_any = 1;
                    }
                }
            }

            /* 学号 */
            {
                const char *no_raw = "";
                for (c = 0; c < g->cols; c++) {
                    if (col_role[c] == 0) { no_raw = sheet_cell(g, r, c); break; }
                }
                norm_no(no_raw, row.no, sizeof(row.no));
            }
            for (c = 0; c < g->cols; c++) {
                if (col_role[c] == 1) {
                    snprintf(row.name, sizeof(row.name), "%s", sheet_cell(g, r, c));
                    break;
                }
            }

            if (!row.no[0]) {
                snprintf(row.err, sizeof(row.err), "缺少学号");
            }

            /* 名单比对先于"是否有成绩"判定：只要学号出现在表里，这个学生就算
             * 已被覆盖。否则分数写错的行会让教师同时看到「这行被拒绝」和
             * 「名单中未出现」两条互相矛盾的提示。 */
            if (row.no[0]) {
                int idx = roster_find(roster, roster_n, row.no);
                if (idx < 0) {
                    if (!row.err[0]) {
                        snprintf(row.err, sizeof(row.err),
                                 "学号 %s 不在本课程名单中（可能不是这门课的学生，或尚未选课）", row.no);
                    }
                } else if (roster[idx].used) {
                    if (!row.err[0]) {
                        snprintf(row.err, sizeof(row.err), "学号 %s 在表格里出现了两次", row.no);
                    }
                } else {
                    roster[idx].used = 1;
                    row.eid = roster[idx].eid;
                }
            }

            if (!row.err[0] && !has_any) {
                row.skip = 1;   /* 只有学号/姓名，没给任何成绩：不动原记录 */
            }

            /* 正考已及格就不该有补考 */
            if (!row.err[0] && row.has[GS_COL_MK] && row.has[GS_COL_REG] && row.has[GS_COL_FIN]) {
                double total = gpa_total(row.v[GS_COL_REG], row.v[GS_COL_FIN], wr, wf);
                if (total >= 60.0) {
                    snprintf(row.err, sizeof(row.err),
                             "正考总评 %.1f 已及格，补考列应留空；请删掉这一格的补考分数后重传", total);
                    row.skip = 0;
                }
            }

            out->rows[out->n++] = row;
            if (row.err[0]) out->bad_n++;
            else if (row.skip) out->skip_n++;
            else out->ok_n++;
        }
    }

    for (i = 0; i < roster_n; i++) if (!roster[i].used) out->missing_n++;
    free(roster);

    if (out->n == 0) {
        snprintf(out->err, sizeof(out->err), "表头下面没有任何数据行");
        gs_free(out);
        return -1;
    }

    if (out->ok_n == 0 && out->bad_n == 0) {
        snprintf(out->err, sizeof(out->err), "表格里没有任何成绩数据（只有学号或姓名）");
        gs_free(out);
        return -1;
    }

    return 0;
}
