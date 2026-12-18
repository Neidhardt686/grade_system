/* sheet_csv.c - 纯文本成绩表解析（CSV / TSV）
 *
 * 教师手上的文件不一定都是 xlsx：从教务系统导出、从 WPS 另存，常见
 * CSV、制表符文本，甚至 Excel 的"Unicode 文本"（UTF-16）。这些都在
 * 这里统一处理，编码自动判定，免得教师为了导入专门去转格式。
 *
 * 支持：UTF-8（含 BOM）、GBK/ANSI、UTF-16LE/BE（含 BOM）；
 *       分隔符自动判逗号 / 分号 / 制表符；引号包裹、双引号转义、字段内换行。
 */
#include "sheet_internal.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 粗略但够用的 UTF-8 校验：只查续字节与长度，不查过长编码 */
static int utf8_valid(const unsigned char *s, size_t n)
{
    size_t i = 0;

    while (i < n) {
        unsigned char c = s[i];
        int extra, k;

        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else return 0;

        if (i + (size_t)extra >= n) return 0;
        for (k = 1; k <= extra; k++) {
            if ((s[i + (size_t)k] & 0xC0) != 0x80) return 0;
        }
        i += (size_t)extra + 1;
    }
    return 1;
}

static char *wide_to_utf8_buf(const wchar_t *w, int wlen, size_t *outlen)
{
    int need;
    char *out;

    need = WideCharToMultiByte(CP_UTF8, 0, w, wlen, NULL, 0, NULL, NULL);
    if (need <= 0) return NULL;
    out = (char *)malloc((size_t)need + 1);
    if (!out) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, wlen, out, need, NULL, NULL);
    out[need] = '\0';
    *outlen = (size_t)need;
    return out;
}

/* ANSI(GBK) → UTF-8 */
static char *ansi_to_utf8_buf(const unsigned char *s, size_t n, size_t *outlen)
{
    wchar_t *w;
    int wlen;
    char *out;

    wlen = MultiByteToWideChar(CP_ACP, 0, (const char *)s, (int)n, NULL, 0);
    if (wlen <= 0) return NULL;
    w = (wchar_t *)malloc(((size_t)wlen + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_ACP, 0, (const char *)s, (int)n, w, wlen);
    w[wlen] = L'\0';

    out = wide_to_utf8_buf(w, wlen, outlen);
    free(w);
    return out;
}

/* UTF-16 → UTF-8（be 为 1 时先交换字节序） */
static char *utf16_to_utf8_buf(const unsigned char *s, size_t n, int be, size_t *outlen)
{
    size_t units = n / 2;
    wchar_t *w;
    char *out;
    size_t i;

    w = (wchar_t *)malloc((units + 1) * sizeof(wchar_t));
    if (!w) return NULL;
    for (i = 0; i < units; i++) {
        unsigned lo = s[i * 2], hi = s[i * 2 + 1];
        unsigned v = be ? ((lo << 8) | hi) : ((hi << 8) | lo);
        w[i] = (wchar_t)v;
    }
    w[units] = L'\0';
    out = wide_to_utf8_buf(w, (int)units, outlen);
    free(w);
    return out;
}

static int count_char(const char *s, size_t n, char ch)
{
    size_t i;
    int c = 0;

    for (i = 0; i < n; i++) if (s[i] == ch) c++;
    return c;
}

static char detect_delim(const char *s, size_t n)
{
    size_t end = 0;
    char best = ',';
    int best_n;

    while (end < n && s[end] != '\n' && end < 4096) end++;

    best_n = count_char(s, end, ',');
    {
        int semi = count_char(s, end, ';');
        int tab = count_char(s, end, '\t');
        int bar = count_char(s, end, '|');

        if (semi > best_n) { best_n = semi; best = ';'; }
        if (tab > best_n) { best_n = tab; best = '\t'; }
        /* 竖线只在前三者都没有时才考虑，避免把"1|2"类内容误判 */
        if (bar > best_n && best_n == 0) best = '|';
    }
    return best;
}

int sheet_parse_text(const unsigned char *d, size_t n, sheet_grid *g,
                     char *err, size_t errcap)
{
    char *buf = NULL;
    size_t buflen = 0;
    int owned = 0;
    char delim;
    size_t p;
    int row = 0, col = 0;
    int in_quotes = 0;
    char *cur;
    size_t curlen = 0;

    /* ---- 1. 编码判定 ---- */
    if (n >= 2 && d[0] == 0xFF && d[1] == 0xFE) {
        buf = utf16_to_utf8_buf(d + 2, n - 2, 0, &buflen);
        owned = 1;
    } else if (n >= 2 && d[0] == 0xFE && d[1] == 0xFF) {
        buf = utf16_to_utf8_buf(d + 2, n - 2, 1, &buflen);
        owned = 1;
    } else if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) {
        buflen = n - 3;
        buf = (char *)malloc(buflen + 1);
        if (buf) {
            memcpy(buf, d + 3, buflen);
            buf[buflen] = '\0';
            owned = 1;
        }
    } else if (utf8_valid(d, n)) {
        buflen = n;
        buf = (char *)malloc(buflen + 1);
        if (buf) {
            memcpy(buf, d, buflen);
            buf[buflen] = '\0';
            owned = 1;
        }
    } else {
        buf = ansi_to_utf8_buf(d, n, &buflen);
        owned = 1;
    }

    if (!buf) {
        snprintf(err, errcap, "无法识别文件编码（可能是加密或二进制文件）");
        return -1;
    }

    /* ---- 2. 分隔符 ---- */
    delim = detect_delim(buf, buflen);

    /* ---- 3. 逐字符扫描 ---- */
    cur = g->cell[0][0];
    cur[0] = '\0';
    g->row_label[0] = 1;
    /* 第 0 列总是存在的。不先置 1，那么"只有一列、且没有分隔符和换行"
     * 的文件（比如把 .xls 改名成 .csv 传上来）会因为 cols 停在 0 被
     * 判成整行为空，最后报"没有任何数据行"，看不出真正原因。 */
    g->cols = 1;

    for (p = 0; p < buflen; p++) {
        char ch = buf[p];

        if (in_quotes) {
            if (ch == '"') {
                if (p + 1 < buflen && buf[p + 1] == '"') {
                    if (curlen + 1 < SHEET_CELL_MAX - 1) cur[curlen++] = '"';
                    p++;
                } else {
                    in_quotes = 0;
                }
            } else if (curlen + 1 < SHEET_CELL_MAX - 1) {
                cur[curlen++] = ch;
            }
            continue;
        }

        if (ch == '"' && curlen == 0) { in_quotes = 1; continue; }

        if (ch == delim) {
            cur[curlen] = '\0';
            if (col + 1 < SHEET_MAX_COLS) {
                col++;
                cur = g->cell[row][col];
                curlen = 0;
                cur[0] = '\0';
                if (col + 1 > g->cols) g->cols = col + 1;
            }
            continue;
        }

        if (ch == '\r' || ch == '\n') {
            if (ch == '\r' && p + 1 < buflen && buf[p + 1] == '\n') p++;
            cur[curlen] = '\0';
            if (row + 1 >= SHEET_MAX_ROWS) {
                snprintf(err, errcap, "表格行数超过 %d 行，请拆分成多个文件分批导入", SHEET_MAX_ROWS);
                if (owned) free(buf);
                return -1;
            }
            row++;
            col = 0;
            g->row_label[row] = row + 1;
            cur = g->cell[row][0];
            curlen = 0;
            cur[0] = '\0';
            if (row + 1 > g->rows) g->rows = row + 1;
            if (g->cols < 1) g->cols = 1;
            continue;
        }

        if (curlen + 1 < SHEET_CELL_MAX - 1) cur[curlen++] = ch;
    }

    cur[curlen] = '\0';
    g->rows = row + 1;

    /* 去掉尾部整行为空的行，否则预览里会多出一堆空白行 */
    while (g->rows > 0 && sheet_row_empty(g, g->rows - 1)) g->rows--;

    if (owned) free(buf);

    if (g->rows <= 0) {
        snprintf(err, errcap, "文件里没有任何数据行");
        return -1;
    }
    return 0;
}
