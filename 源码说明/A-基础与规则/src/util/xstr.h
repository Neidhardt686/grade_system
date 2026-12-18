/* xstr.h - 表单解析与输入校验
 *
 * 所有外部输入（URL、POST body、Cookie）都必须经过这里的函数，
 * 不接受任何直接的 strcpy 使用。
 */
#ifndef GS_XSTR_H
#define GS_XSTR_H

#include <stddef.h>

/* 解码 application/x-www-form-urlencoded 的值（%XX 与 '+'）。
 * 返回写入 out 的字节数（不含结尾 0），失败返回 0 并把 out 置空串。 */
size_t url_decode(const char *in, char *out, size_t outcap);

/* URL 编码（RFC 3986 非保留字符之外全部 %XX，空格编码为 %20） */
void url_encode(const char *in, char *out, size_t outcap);

/* 在编码串中查找 key 的值并解码到 out。
 * 找到返回 1（值可能为空串），未找到返回 0。 */
int form_get(const char *encoded, const char *key, char *out, size_t outcap);

/* 就地去除首尾空白（空格、\t、\r、\n） */
void str_trim(char *s);

/* 严格解析 0~100 的成绩。空串或 "-" 返回 0（未录入）；
 * 合法返回 1 并写入 *out；非法（越界/非数字）返回 -1。 */
int parse_score(const char *s, double *out);

/* 解析正整数，非法返回 -1 */
long parse_id(const char *s);

/* 大小写不敏感比较（仅 ASCII，够用） */
int str_ieq(const char *a, const char *b);

/* 生成 HTML input 的 value 属性内容：数值原样，NaN 输出空 */
void fmt_score_input(double v, char *out, size_t cap);

/* 判断字符串是否只含安全字符（用于学期、学号等字段） */
int str_is_safe_token(const char *s);

#endif /* GS_XSTR_H */
