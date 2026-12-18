/* strbuf.h - 可增长字符串缓冲
 *
 * 用途：拼接 HTML 响应体、生成 SQL 之外的纯文本。
 * 所有写入都会自动扩容，调用方不需要预先计算长度。
 */
#ifndef GS_STRBUF_H
#define GS_STRBUF_H

#include <stddef.h>

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} strbuf;

void  sb_init(strbuf *sb);
void  sb_free(strbuf *sb);
void  sb_clear(strbuf *sb);
int   sb_reserve(strbuf *sb, size_t need);

void  sb_add(strbuf *sb, const char *s);
void  sb_addn(strbuf *sb, const char *s, size_t n);
void  sb_addch(strbuf *sb, char c);
void  sb_addint(strbuf *sb, long long v);
void  sb_addf2(strbuf *sb, double v);          /* 保留一位小数，空值输出 "-" */
void  sb_addf1(strbuf *sb, double v);

/* HTML 转义写入：& < > " ' 全部实体化。所有用户数据必须走这个函数。 */
void  sb_addesc(strbuf *sb, const char *s);

/* 属性值专用转义（额外处理换行） */
void  sb_addesc_attr(strbuf *sb, const char *s);

const char *sb_str(const strbuf *sb);
size_t      sb_len(const strbuf *sb);

/* 取出缓冲区所有权（调用方 free），并把 sb 复位 */
char *sb_take(strbuf *sb);

#endif /* GS_STRBUF_H */
