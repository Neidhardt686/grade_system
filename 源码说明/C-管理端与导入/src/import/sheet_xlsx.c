/* sheet_xlsx.c - xlsx 解析
 *
 * 一个 xlsx 里我们只需要三样东西：
 *   xl/workbook.xml            找到第一个工作表的 r:id
 *   xl/_rels/workbook.xml.rels 把 r:id 换成实际路径
 *   xl/sharedStrings.xml       共享字符串表（数字单元格不用）
 *   以及那个工作表 XML 本身
 *
 * 不用"猜 sheet1.xml"：工作表可以被重命名、调序，猜错就会把别的
 * 表当成成绩表导入，属于静默错误，比报错严重得多。
 */
#include "sheet_internal.h"
#include "zip.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XLSX_MAX_XML     (8u * 1024u * 1024u)
#define XLSX_MAX_SHARED  20000

/* ---------- XML 小工具 ---------- */

/* 找下一个 <name ...>（紧跟空格/制表/换行/> 或 /），返回 '<' 位置 */
static const char *find_open(const char *p, const char *name)
{
    size_t nl = strlen(name);

    while ((p = strchr(p, '<')) != NULL) {
        if (strncmp(p + 1, name, nl) == 0) {
            char c = p[1 + nl];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '>' || c == '/') return p;
        }
        p++;
    }
    return NULL;
}

/* 指向开标签的 '>'；没有返回 NULL */
static const char *tag_end(const char *tag)
{
    while (*tag && *tag != '>') tag++;
    return *tag ? tag : NULL;
}

/* 读属性值。要求属性名前是空白字符，否则 "Id" 会误匹配 "SheetId"。 */
static int attr_value(const char *tag, const char *lim, const char *name,
                      char *out, size_t cap)
{
    size_t nl = strlen(name);
    const char *p;

    if (cap) out[0] = '\0';
    for (p = tag; p + nl + 2 < lim; p++) {
        const char *v;
        size_t k = 0;
        char q;

        if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') continue;
        if (memcmp(p + 1, name, nl) != 0) continue;
        if (p[1 + nl] != '=') continue;

        v = p + 2 + nl;
        if (*v == '"' || *v == '\'') { q = *v; v++; }
        else q = ' ';
        while (*v && v < lim && *v != q && *v != '>' && *v != '\r' && *v != '\n') {
            if (k + 1 < cap) out[k++] = *v;
            v++;
        }
        if (cap) out[k] = '\0';
        return 1;
    }
    return 0;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 追加 UTF-8 码点（只处理 BMP 与常见范围内） */
static void put_utf8(char *out, size_t cap, size_t *k, unsigned cp)
{
    if (cp < 0x80) {
        if (*k + 1 < cap) out[(*k)++] = (char)cp;
    } else if (cp < 0x800) {
        if (*k + 2 < cap) {
            out[(*k)++] = (char)(0xC0 | (cp >> 6));
            out[(*k)++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (*k + 3 < cap) {
            out[(*k)++] = (char)(0xE0 | (cp >> 12));
            out[(*k)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[(*k)++] = (char)(0x80 | (cp & 0x3F));
        }
    }
}

/* XML 文本 → 明文（只处理 5 个命名实体与数字实体，够 xlsx 用） */
static void xml_unescape(const char *s, size_t n, char *out, size_t cap)
{
    size_t i = 0, k = 0;

    if (cap == 0) return;
    while (i < n && k + 1 < cap) {
        if (s[i] != '&') { out[k++] = s[i++]; continue; }
        {
            size_t semi = i + 1;
            while (semi < n && s[semi] != ';' && semi - i < 12) semi++;
            if (semi >= n || s[semi] != ';') { out[k++] = s[i++]; continue; }

            {
                size_t elen = semi - i - 1;
                const char *e = s + i + 1;

                if (elen == 3 && memcmp(e, "amp", 3) == 0) { out[k++] = '&'; }
                else if (elen == 2 && memcmp(e, "lt", 2) == 0) { out[k++] = '<'; }
                else if (elen == 2 && memcmp(e, "gt", 2) == 0) { out[k++] = '>'; }
                else if (elen == 4 && memcmp(e, "quot", 4) == 0) { out[k++] = '"'; }
                else if (elen == 4 && memcmp(e, "apos", 4) == 0) { out[k++] = '\''; }
                else if (elen >= 2 && e[0] == '#') {
                    unsigned cp = 0;
                    size_t j;
                    int ok = 1;
                    if (e[1] == 'x' || e[1] == 'X') {
                        for (j = 2; j < elen; j++) {
                            int h = hexval(e[j]);
                            if (h < 0) { ok = 0; break; }
                            cp = cp * 16 + (unsigned)h;
                        }
                    } else {
                        for (j = 1; j < elen; j++) {
                            if (e[j] < '0' || e[j] > '9') { ok = 0; break; }
                            cp = cp * 10 + (unsigned)(e[j] - '0');
                        }
                    }
                    if (ok && cp > 0 && cp < 0x10000) put_utf8(out, cap, &k, cp);
                    else if (k + 1 < cap) out[k++] = '?';
                } else {
                    /* 未知实体原样保留，避免悄悄丢字符 */
                    size_t j;
                    for (j = i; j <= semi && k + 1 < cap; j++) out[k++] = s[j];
                }
                i = semi + 1;
            }
        }
    }
    out[k] = '\0';
}

/* ---------- 读取 zip 里的 XML ---------- */

static char *load_xml(const unsigned char *zip, size_t zlen, const char *name, long *out_len)
{
    unsigned char *buf;
    long n;

    buf = (unsigned char *)malloc(XLSX_MAX_XML + 1);
    if (!buf) return NULL;
    n = zip_read(zip, zlen, name, buf, XLSX_MAX_XML);
    if (n < 0) { free(buf); return NULL; }
    buf[n] = '\0';
    if (out_len) *out_len = n;
    return (char *)buf;
}

/* ---------- 工作表定位 ---------- */

static int resolve_sheet_path(const unsigned char *zip, size_t zlen, char *out, size_t cap)
{
    char *wb, *rels;
    const char *p, *end;
    char rid[32] = "";
    char target[256] = "";

    wb = load_xml(zip, zlen, "xl/workbook.xml", NULL);
    if (!wb) return -1;

    p = find_open(wb, "sheet");
    if (p) {
        const char *te = tag_end(p);
        if (te) attr_value(p, te, "r:id", rid, sizeof(rid));
    }
    free(wb);

    if (rid[0]) {
        rels = load_xml(zip, zlen, "xl/_rels/workbook.xml.rels", NULL);
        if (rels) {
            end = rels + strlen(rels);
            p = rels;
            while ((p = find_open(p, "Relationship")) != NULL) {
                const char *te = tag_end(p);
                char id[32];

                if (!te) break;
                if (attr_value(p, te, "Id", id, sizeof(id)) && strcmp(id, rid) == 0) {
                    attr_value(p, te, "Target", target, sizeof(target));
                    break;
                }
                p = te + 1;
                if (p >= end) break;
            }
            free(rels);
        }
    }

    if (target[0]) {
        if (target[0] == '/') snprintf(out, cap, "%s", target + 1);
        else snprintf(out, cap, "xl/%s", target);
        if (zip_has(zip, zlen, out)) return 0;
    }

    /* 兜底：标准布局 */
    snprintf(out, cap, "xl/worksheets/sheet1.xml");
    if (zip_has(zip, zlen, out)) return 0;

    /* 再兜底：任意一个 sheetN.xml（N 最小者） */
    {
        int i;
        for (i = 1; i <= 9; i++) {
            snprintf(out, cap, "xl/worksheets/sheet%d.xml", i);
            if (zip_has(zip, zlen, out)) return 0;
        }
    }
    return -1;
}

/* ---------- 共享字符串 ---------- */

static int parse_shared(const unsigned char *zip, size_t zlen, char ***out, int *out_n)
{
    char *x;
    const char *p;
    char **arr = NULL;
    int cap = 0, n = 0;

    *out = NULL;
    *out_n = 0;

    x = load_xml(zip, zlen, "xl/sharedStrings.xml", NULL);
    if (!x) return 0;   /* 没有共享字符串是合法的（全部用内联字符串） */

    p = x;
    for (;;) {
        const char *si = find_open(p, "si");
        const char *si_end, *t;
        char text[SHEET_CELL_MAX];
        size_t k = 0;

        if (!si) break;
        si_end = strstr(si, "</si>");
        if (!si_end) break;
        if (n >= XLSX_MAX_SHARED) break;

        text[0] = '\0';
        t = si;
        while ((t = find_open(t, "t")) != NULL && t < si_end) {
            const char *te = tag_end(t);
            const char *cs;
            char piece[SHEET_CELL_MAX];

            if (!te || te > si_end) break;
            if (te[-1] == '/') { t = te + 1; continue; }   /* <t/> 空文本 */

            cs = strstr(te, "</t>");
            if (!cs || cs > si_end) break;
            xml_unescape(te + 1, (size_t)(cs - (te + 1)), piece, sizeof(piece));
            {
                size_t pl = strlen(piece);
                if (k + pl >= sizeof(text) - 1) pl = sizeof(text) - 1 - k;
                memcpy(text + k, piece, pl);
                k += pl;
                text[k] = '\0';
            }
            t = cs + 4;
        }

        if (n == cap) {
            int ncap = cap ? cap * 2 : 64;
            char **na = (char **)realloc(arr, (size_t)ncap * sizeof(char *));
            if (!na) break;
            arr = na;
            cap = ncap;
        }
        if (arr) {
            size_t tl = strlen(text);
            arr[n] = (char *)malloc(tl + 1);
            if (!arr[n]) break;
            memcpy(arr[n], text, tl + 1);
            n++;
        }
        p = si_end + 5;
    }

    free(x);
    *out = arr;
    *out_n = n;
    return 0;
}

static void free_shared(char **arr, int n)
{
    int i;

    if (!arr) return;
    for (i = 0; i < n; i++) free(arr[i]);
    free(arr);
}

/* ---------- 数值单元格 → 文本 ---------- */

static void copy_bounded(char *out, size_t cap, const char *s)
{
    size_t n;

    if (!cap) return;
    n = strlen(s);
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = '\0';
}

static void num_to_text(const char *v, char *out, size_t cap)
{
    char *stop = NULL;
    double d = strtod(v, &stop);

    if (stop == v) { copy_bounded(out, cap, v); return; }

    /* 学号这类整数不能显示成 2.02101e+07，整数就按整数输出 */
    if (fabs(d) < 1e15 && d == floor(d)) snprintf(out, cap, "%.0f", d);
    else snprintf(out, cap, "%.10g", d);
}

/* 列引用 "AB12" → 27 */
static int ref_col(const char *ref)
{
    int v = 0;

    while (*ref >= 'A' && *ref <= 'Z') {
        v = v * 26 + (*ref - 'A' + 1);
        ref++;
    }
    return v > 0 ? v - 1 : -1;
}

int sheet_parse_xlsx(const unsigned char *d, size_t n, sheet_grid *g,
                     char *err, size_t errcap)
{
    char sheet_path[256];
    char *sheet;
    char **shared = NULL;
    int shared_n = 0;
    const char *p;
    int grid_row = 0, last_excel_row = 0;

    if (resolve_sheet_path(d, n, sheet_path, sizeof(sheet_path)) != 0) {
        snprintf(err, errcap,
                 "没能在这个 xlsx 里找到工作表。文件可能已损坏，或是不支持的结构"
                 "（如 ZIP64）。请用 Excel 打开后「另存为」新的 .xlsx 再试。");
        return -1;
    }

    sheet = load_xml(d, n, sheet_path, NULL);
    if (!sheet) {
        snprintf(err, errcap, "读取工作表内容失败（%s）", sheet_path);
        return -1;
    }

    parse_shared(d, n, &shared, &shared_n);

    p = sheet;
    for (;;) {
        const char *rt = find_open(p, "row");
        const char *rte, *close, *rowlim;
        const char *cp;
        int excel_row = 0;
        char buf[32];

        if (!rt) break;
        rte = tag_end(rt);
        if (!rte) break;

        if (attr_value(rt, rte, "r", buf, sizeof(buf))) excel_row = atoi(buf);
        if (excel_row <= 0) excel_row = last_excel_row + 1;
        last_excel_row = excel_row;

        if (excel_row > SHEET_MAX_ROWS) {
            snprintf(err, errcap, "表格行数超过 %d 行，请拆分后分批导入", SHEET_MAX_ROWS);
            free(sheet);
            free_shared(shared, shared_n);
            return -1;
        }

        if (grid_row >= SHEET_MAX_ROWS) break;

        if (rte[-1] == '/') {   /* <row .../> 空行 */
            p = rte + 1;
            continue;
        }

        close = strstr(rte, "</row>");
        rowlim = close ? close : (sheet + strlen(sheet));
        g->row_label[grid_row] = excel_row;

        cp = rte + 1;
        {
            int seq_col = 0;

            while (cp < rowlim) {
                const char *ct = find_open(cp, "c");
                const char *cte;
                int col;
                char ref[24] = "", type[24] = "";
                char value[SHEET_CELL_MAX * 2];

                if (!ct || ct >= rowlim) break;
                cte = tag_end(ct);
                if (!cte) break;

                col = seq_col;
                if (attr_value(ct, cte, "r", ref, sizeof(ref))) {
                    int c2 = ref_col(ref);
                    if (c2 >= 0) col = c2;
                }
                seq_col = col + 1;

                attr_value(ct, cte, "t", type, sizeof(type));
                value[0] = '\0';

                if (cte[-1] != '/') {
                    const char *cend = strstr(cte, "</c>");
                    const char *lim2 = (cend && cend < rowlim) ? cend : rowlim;
                    const char *v = find_open(cte + 1, "v");
                    const char *is = find_open(cte + 1, "is");

                    if (v && v < lim2) {
                        const char *ve = tag_end(v);
                        if (ve && ve < lim2 && ve[-1] != '/') {
                            const char *cs = strstr(ve, "</v>");
                            if (cs && cs <= lim2) {
                                char raw[128];
                                size_t rl = (size_t)(cs - (ve + 1));
                                if (rl >= sizeof(raw)) rl = sizeof(raw) - 1;
                                memcpy(raw, ve + 1, rl);
                                raw[rl] = '\0';
                                if (strcmp(type, "s") == 0) {
                                    int idx = atoi(raw);
                                    if (idx >= 0 && idx < shared_n && shared[idx])
                                        snprintf(value, sizeof(value), "%s", shared[idx]);
                                } else if (strcmp(type, "str") == 0) {
                                    xml_unescape(raw, rl, value, sizeof(value) - 8);
                                } else {
                                    num_to_text(raw, value, sizeof(value) - 8);
                                }
                            }
                        }
                    } else if (is && is < lim2) {
                        /* 内联字符串：<is><t>文本</t></is> */
                        const char *t = find_open(is + 1, "t");
                        if (t && t < lim2) {
                            const char *te = tag_end(t);
                            if (te && te < lim2 && te[-1] != '/') {
                                const char *cs = strstr(te, "</t>");
                                if (cs && cs <= lim2)
                                    xml_unescape(te + 1, (size_t)(cs - (te + 1)),
                                                 value, sizeof(value) - 8);
                            }
                        }
                    }
                }

                if (col >= 0 && col < SHEET_MAX_COLS && value[0]) {
                    sheet_set_cell(g, grid_row, col, value);
                } else if (col >= 0 && col < SHEET_MAX_COLS) {
                    if (grid_row + 1 > g->rows) g->rows = grid_row + 1;
                    if (col + 1 > g->cols) g->cols = col + 1;
                }

                cp = cte + 1;
            }
        }

        grid_row++;
        p = close ? close + 6 : rowlim;
        if (!close) break;
    }

    free(sheet);
    free_shared(shared, shared_n);

    if (g->rows == 0) {
        snprintf(err, errcap, "工作表里没有任何数据");
        return -1;
    }

    /* 去掉尾部空行，避免预览里多出空白 */
    while (g->rows > 0 && sheet_row_empty(g, g->rows - 1)) g->rows--;
    if (g->rows == 0) {
        snprintf(err, errcap, "工作表里没有任何数据");
        return -1;
    }
    return 0;
}
