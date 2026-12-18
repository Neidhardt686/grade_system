/* strbuf.c */
#include "strbuf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sb_init(strbuf *sb)
{
    sb->buf = NULL;
    sb->len = 0;
    sb->cap = 0;
}

void sb_free(strbuf *sb)
{
    free(sb->buf);
    sb_init(sb);
}

void sb_clear(strbuf *sb)
{
    sb->len = 0;
    if (sb->buf) sb->buf[0] = '\0';
}

int sb_reserve(strbuf *sb, size_t need)
{
    size_t want;
    char *p;

    if (need + 1 <= sb->cap) return 0;

    want = sb->cap ? sb->cap : 256;
    while (want < need + 1) {
        if (want > (size_t)-1 / 2) return -1;
        want *= 2;
    }
    p = (char *)realloc(sb->buf, want);
    if (!p) return -1;
    sb->buf = p;
    sb->cap = want;
    if (sb->len == 0) sb->buf[0] = '\0';
    return 0;
}

void sb_addn(strbuf *sb, const char *s, size_t n)
{
    if (!s || n == 0) return;
    if (sb_reserve(sb, sb->len + n) != 0) return;
    memcpy(sb->buf + sb->len, s, n);
    sb->len += n;
    sb->buf[sb->len] = '\0';
}

void sb_add(strbuf *sb, const char *s)
{
    if (s) sb_addn(sb, s, strlen(s));
}

void sb_addch(strbuf *sb, char c)
{
    sb_addn(sb, &c, 1);
}

void sb_addint(strbuf *sb, long long v)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%lld", v);
    sb_add(sb, tmp);
}

void sb_addf1(strbuf *sb, double v)
{
    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%.1f", v);
    sb_add(sb, tmp);
}

void sb_addf2(strbuf *sb, double v)
{
    char tmp[32];
    /* 用 NaN 哨兵表示"无成绩" */
    if (v != v) {
        sb_add(sb, "-");
        return;
    }
    snprintf(tmp, sizeof(tmp), "%.1f", v);
    sb_add(sb, tmp);
}

void sb_addesc(strbuf *sb, const char *s)
{
    if (!s) return;
    while (*s) {
        switch (*s) {
        case '&':  sb_add(sb, "&amp;");  break;
        case '<':  sb_add(sb, "&lt;");   break;
        case '>':  sb_add(sb, "&gt;");   break;
        case '"':  sb_add(sb, "&quot;"); break;
        case '\'': sb_add(sb, "&#39;");  break;
        default:   sb_addch(sb, *s);     break;
        }
        s++;
    }
}

void sb_addesc_attr(strbuf *sb, const char *s)
{
    if (!s) return;
    while (*s) {
        switch (*s) {
        case '&':  sb_add(sb, "&amp;");  break;
        case '<':  sb_add(sb, "&lt;");   break;
        case '>':  sb_add(sb, "&gt;");   break;
        case '"':  sb_add(sb, "&quot;"); break;
        case '\'': sb_add(sb, "&#39;");  break;
        case '\n': sb_add(sb, "&#10;");  break;
        case '\r': sb_add(sb, "&#13;");  break;
        default:   sb_addch(sb, *s);     break;
        }
        s++;
    }
}

const char *sb_str(const strbuf *sb)
{
    return sb->buf ? sb->buf : "";
}

size_t sb_len(const strbuf *sb)
{
    return sb->len;
}

char *sb_take(strbuf *sb)
{
    char *p = sb->buf;
    if (!p) p = (char *)calloc(1, 1);
    sb_init(sb);
    return p;
}
