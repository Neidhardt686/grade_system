/* sheet.c - 网格基础操作与格式分派 */
#include "sheet.h"
#include "sheet_internal.h"
#include "zip.h"

#include <stdio.h>
#include <string.h>

const char *sheet_cell(const sheet_grid *g, int r, int c)
{
    if (!g || r < 0 || r >= g->rows || c < 0 || c >= SHEET_MAX_COLS) return "";
    return g->cell[r][c];
}

void sheet_set_cell(sheet_grid *g, int r, int c, const char *text)
{
    size_t n;

    if (!g || r < 0 || r >= SHEET_MAX_ROWS || c < 0 || c >= SHEET_MAX_COLS) return;

    if (!text) text = "";
    n = strlen(text);
    if (n >= SHEET_CELL_MAX) n = SHEET_CELL_MAX - 1;
    memcpy(g->cell[r][c], text, n);
    g->cell[r][c][n] = '\0';

    if (r + 1 > g->rows) g->rows = r + 1;
    if (c + 1 > g->cols) g->cols = c + 1;
    if (g->row_label[r] == 0) g->row_label[r] = r + 1;
}

int sheet_row_empty(const sheet_grid *g, int r)
{
    int c;

    if (!g || r < 0 || r >= g->rows) return 1;
    for (c = 0; c < g->cols; c++) {
        const char *s = g->cell[r][c];
        while (*s == ' ' || *s == '\t') s++;
        if (*s) return 0;
    }
    return 1;
}

int sheet_load(const unsigned char *data, size_t len,
               sheet_grid *g, char *err, size_t errcap)
{
    if (!data || len == 0) {
        snprintf(err, errcap, "文件是空的");
        return -1;
    }
    memset(g, 0, sizeof(*g));

    if (zip_looks_like_zip(data, len)) return sheet_parse_xlsx(data, len, g, err, errcap);

    /* 旧版 .xls（BIFF）以 D0 CF 11 E0 开头，不是 ZIP，也不打算支持 */
    if (len >= 8 && data[0] == 0xD0 && data[1] == 0xCF && data[2] == 0x11 && data[3] == 0xE0) {
        snprintf(err, errcap,
                 "这是旧版 .xls 文件，无法直接读取。请用 Excel 打开后「另存为」"
                 ".xlsx 或「CSV（逗号分隔）」再上传。");
        return -1;
    }
    return sheet_parse_text(data, len, g, err, errcap);
}
