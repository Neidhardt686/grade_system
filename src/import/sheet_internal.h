/* sheet_internal.h - 两种格式的解析入口，仅供 sheet.c 调用 */
#ifndef GS_SHEET_INTERNAL_H
#define GS_SHEET_INTERNAL_H

#include "sheet.h"

int sheet_parse_xlsx(const unsigned char *d, size_t n, sheet_grid *g,
                     char *err, size_t errcap);
int sheet_parse_text(const unsigned char *d, size_t n, sheet_grid *g,
                     char *err, size_t errcap);

#endif /* GS_SHEET_INTERNAL_H */
