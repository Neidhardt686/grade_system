/* xstr.c */
#include "xstr.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t url_decode(const char *in, char *out, size_t outcap)
{
    size_t o = 0;

    if (!out || outcap == 0) return 0;
    out[0] = '\0';
    if (!in) return 0;

    while (*in) {
        char c = *in;
        if (c == '+') {
            c = ' ';
            in++;
        } else if (c == '%' && in[1] && in[2]) {
            int hi = hexval(in[1]);
            int lo = hexval(in[2]);
            if (hi < 0 || lo < 0) break;      /* 非法编码，截断 */
            c = (char)((hi << 4) | lo);
            in += 3;
        } else {
            in++;
        }
        if (o + 1 >= outcap) break;           /* 溢出保护：截断而不越界 */
        out[o++] = c;
    }
    out[o] = '\0';
    return o;
}

void url_encode(const char *in, char *out, size_t outcap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;

    if (!out || outcap == 0) return;
    out[0] = '\0';
    if (!in) return;

    while (*in) {
        unsigned char c = (unsigned char)*in;
        int safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                   (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (safe) {
            if (o + 1 >= outcap) break;
            out[o++] = (char)c;
        } else {
            if (o + 3 >= outcap) break;
            out[o++] = '%';
            out[o++] = hex[(c >> 4) & 0x0f];
            out[o++] = hex[c & 0x0f];
        }
        in++;
    }
    out[o] = '\0';
}

int form_get(const char *encoded, const char *key, char *out, size_t outcap)
{
    size_t klen;
    const char *p;

    if (!encoded || !key || !out || outcap == 0) return 0;
    out[0] = '\0';
    klen = strlen(key);
    if (klen == 0) return 0;

    p = encoded;
    while (*p) {
        const char *seg = p;
        const char *amp = strchr(seg, '&');
        size_t seglen = amp ? (size_t)(amp - seg) : strlen(seg);

        /* seg 形如 key=value，比较等号前的部分是否与 key 完全一致 */
        if (seglen > klen && seg[klen] == '=' && strncmp(seg, key, klen) == 0) {
            char tmp[2048];
            size_t vlen = seglen - klen - 1;
            if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
            memcpy(tmp, seg + klen + 1, vlen);
            tmp[vlen] = '\0';
            url_decode(tmp, out, outcap);
            return 1;
        }

        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

void str_trim(char *s)
{
    char *start = s;
    size_t n;

    if (!s) return;
    while (*start && (*start == ' ' || *start == '\t' ||
                      *start == '\r' || *start == '\n')) {
        start++;
    }
    if (start != s) memmove(s, start, strlen(start) + 1);

    n = strlen(s);
    while (n > 0) {
        char c = s[n - 1];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            s[n - 1] = '\0';
            n--;
        } else {
            break;
        }
    }
}

int parse_score(const char *s, double *out)
{
    char *end = NULL;
    double v;

    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '\0') return 0;
    if (*s == '-' && s[1] == '\0') return 0;

    v = strtod(s, &end);
    if (end == s) return -1;
    while (*end == ' ' || *end == '\t') end++;
    if (*end != '\0') return -1;
    if (v < 0.0 || v > 100.0) return -1;

    if (out) *out = v;
    return 1;
}

long parse_id(const char *s)
{
    char *end = NULL;
    long v;

    if (!s || !*s) return -1;
    v = strtol(s, &end, 10);
    if (end == s || *end != '\0') return -1;
    if (v <= 0) return -1;
    return v;
}

int str_ieq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

void fmt_score_input(double v, char *out, size_t cap)
{
    if (v != v) {
        if (cap) out[0] = '\0';
        return;
    }
    /* 整数则去掉小数点，避免输入框显示 88.0 */
    if (v == (double)(long long)v) {
        snprintf(out, cap, "%lld", (long long)v);
    } else {
        snprintf(out, cap, "%.1f", v);
    }
}

int str_is_safe_token(const char *s)
{
    if (!s || !*s) return 0;
    while (*s) {
        unsigned char c = (unsigned char)*s;
        if (!(isalnum(c) || c == '-' || c == '_' || c == '.')) return 0;
        s++;
    }
    return 1;
}
