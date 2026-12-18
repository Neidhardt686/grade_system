/* import_selftest.c - 导入模块的独立对拍工具（不参与交付 exe）
 *
 * 用法：
 *   import_selftest inflate <deflate.bin> <expect.bin>      解压成功且内容一致
 *   import_selftest inflate-fail <deflate.bin>              解压必须失败（坏数据）
 *   import_selftest zip <archive.zip> <entry> <expect.bin>  取出条目并一致
 *   import_selftest sheet <file.xlsx|csv>                   打印网格为 TSV
 *
 * 只做验证，没有任何写操作，可以放心拿任意文件跑。
 */
#include "inflate.h"
#include "sheet.h"
#include "zip.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *read_all(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    unsigned char *buf;
    long n;

    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    buf = (unsigned char *)malloc((size_t)n + 1);
    if (!buf) { fclose(f); return NULL; }
    if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return NULL; }
    buf[n] = '\0';
    fclose(f);
    *out_len = (size_t)n;
    return buf;
}

int main(int argc, char **argv)
{
    /* 文本模式下 CRT 会把 \n 变成 \r\n，导出给对拍工具的结果要逐字节可比 */
    _setmode(_fileno(stdout), _O_BINARY);

    if (argc >= 4 && strcmp(argv[1], "inflate") == 0) {
        size_t clen = 0, elen = 0;
        unsigned char *comp = read_all(argv[2], &clen);
        unsigned char *exp = read_all(argv[3], &elen);
        unsigned char *out;
        size_t cap = elen * 2 + 4096;
        long got;

        if (!comp || !exp) { fprintf(stderr, "读文件失败\n"); return 2; }
        out = (unsigned char *)malloc(cap);
        if (!out) return 2;
        got = inflate_raw(comp, clen, out, cap);
        if (got < 0) { fprintf(stderr, "FAIL 解压出错\n"); return 1; }
        if ((size_t)got != elen || memcmp(out, exp, elen) != 0) {
            size_t i;
            fprintf(stderr, "FAIL 长度 %ld != %zu\n", got, elen);
            for (i = 0; i < elen && i < (size_t)got; i++) {
                if (out[i] != exp[i]) { fprintf(stderr, "  首个差异在偏移 %zu\n", i); break; }
            }
            return 1;
        }
        printf("OK  inflate %ld 字节\n", got);
        free(comp); free(exp); free(out);
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "inflate-fail") == 0) {
        size_t clen = 0;
        unsigned char *comp = read_all(argv[2], &clen);
        unsigned char *out;
        long got;

        if (!comp) { fprintf(stderr, "读文件失败\n"); return 2; }
        out = (unsigned char *)malloc(4u * 1024u * 1024u);
        if (!out) return 2;
        got = inflate_raw(comp, clen, out, 4u * 1024u * 1024u);
        if (got >= 0) { fprintf(stderr, "FAIL 坏数据竟解出 %ld 字节\n", got); return 1; }
        printf("OK  坏数据被拒绝\n");
        free(comp); free(out);
        return 0;
    }

    if (argc >= 5 && strcmp(argv[1], "zip") == 0) {
        size_t zlen = 0, elen = 0;
        unsigned char *zip = read_all(argv[2], &zlen);
        unsigned char *exp = read_all(argv[4], &elen);
        unsigned char *out;
        long got;

        if (!zip || !exp) { fprintf(stderr, "读文件失败\n"); return 2; }
        out = (unsigned char *)malloc(elen + 4096);
        if (!out) return 2;
        got = zip_read(zip, zlen, argv[3], out, elen + 4096);
        if (got < 0) { fprintf(stderr, "FAIL 取条目 %s 失败（%ld）\n", argv[3], got); return 1; }
        if ((size_t)got != elen || memcmp(out, exp, elen) != 0) {
            fprintf(stderr, "FAIL 内容不一致（%ld vs %zu）\n", got, elen);
            return 1;
        }
        printf("OK  zip 条目 %s %ld 字节\n", argv[3], got);
        free(zip); free(exp); free(out);
        return 0;
    }

    if (argc >= 3 && strcmp(argv[1], "sheet") == 0) {
        size_t len = 0;
        unsigned char *data = read_all(argv[2], &len);
        sheet_grid *g;
        char err[256];
        int r, c;

        if (!data) { fprintf(stderr, "读文件失败\n"); return 2; }
        g = (sheet_grid *)malloc(sizeof(sheet_grid));
        if (!g) return 2;
        if (sheet_load(data, len, g, err, sizeof(err)) != 0) {
            fprintf(stderr, "FAIL %s\n", err);
            return 1;
        }
        printf("rows=%d cols=%d\n", g->rows, g->cols);
        for (r = 0; r < g->rows; r++) {
            printf("%d:", g->row_label[r]);
            for (c = 0; c < g->cols; c++) printf("\t%s", g->cell[r][c]);
            printf("\n");
        }
        free(g);
        free(data);
        return 0;
    }

    fprintf(stderr,
            "用法:\n"
            "  import_selftest inflate <deflate.bin> <expect.bin>\n"
            "  import_selftest inflate-fail <deflate.bin>\n"
            "  import_selftest zip <archive.zip> <entry> <expect.bin>\n"
            "  import_selftest sheet <file>\n");
    return 2;
}
