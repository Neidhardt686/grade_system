/* xlsx_write.h - 生成最小可用的 .xlsx（只写一张表，全部按文本写入）
 *
 * 用途：给教师下载"已带本课程学生名单"的模板，填完直接传回来。
 * 刻意只用 ZIP 的 stored（不压缩）方式：这样不需要内置 deflate 压縮器，
 * 逻辑简单、可审计，文件也才十几 KB。Excel/WPS 都能正常打开。
 */
#ifndef GS_XLSX_WRITE_H
#define GS_XLSX_WRITE_H

#include "strbuf.h"

/* cells 是 rows*cols 的字符串数组，下标 r*cols+c；NULL 或空串表示空单元格。
 * 所有非空单元格都写成"内联字符串"（inlineStr），学号因此不会被转成
 * 20210101.0 这种浮点数。
 * 成功返回 0，参数非法返回 -1。 */
int xlsx_write_grid(const char *sheet_name,
                    const char *const *cells, int rows, int cols,
                    strbuf *out);

#endif /* GS_XLSX_WRITE_H */
