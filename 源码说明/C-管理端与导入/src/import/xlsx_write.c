/* xlsx_write.c - 手写 ZIP（stored）+ 最小 OOXML */
#include "xlsx_write.h"
#include "strbuf.h"

#include <stdio.h>
#include <string.h>

/* ---------- ZIP 基础 ---------- */

typedef struct {
    const char   *name;
    size_t        off;      /* 本地头在输出中的偏移 */
    unsigned long crc;
    size_t        len;
} zip_ent;

static unsigned long crc32_of(const unsigned char *p, size_t n)
{
    unsigned long crc = 0xFFFFFFFFul;
    size_t i;
    int k;

    for (i = 0; i < n; i++) {
        crc ^= (unsigned long)p[i];
        for (k = 0; k < 8; k++) {
            if (crc & 1ul) crc = (crc >> 1) ^ 0xEDB88320ul;
            else crc >>= 1;
        }
    }
    return crc ^ 0xFFFFFFFFul;
}

static void put16(strbuf *o, unsigned v)
{
    char b[2];
    b[0] = (char)(v & 0xFFu);
    b[1] = (char)((v >> 8) & 0xFFu);
    sb_addn(o, b, 2);
}

static void put32(strbuf *o, unsigned long v)
{
    char b[4];
    b[0] = (char)(v & 0xFFul);
    b[1] = (char)((v >> 8) & 0xFFul);
    b[2] = (char)((v >> 16) & 0xFFul);
    b[3] = (char)((v >> 24) & 0xFFul);
    sb_addn(o, b, 4);
}

/* 固定的 DOS 时间戳：2026-01-01 00:00。用当前时间没有意义，
 * 反而会让同样的输入产生不同字节，不利于测试比对。 */
#define ZIP_DOS_TIME 0u
#define ZIP_DOS_DATE (unsigned)(((2026 - 1980) << 9) | (1 << 5) | 1)

static void zip_add_stored(strbuf *out, zip_ent *e, const char *name,
                           const char *data, size_t len)
{
    size_t nlen = strlen(name);

    e->name = name;
    e->off = sb_len(out);
    e->crc = crc32_of((const unsigned char *)data, len);
    e->len = len;

    put32(out, 0x04034b50ul);      /* 本地文件头 */
    put16(out, 20);                /* 解压所需版本 */
    put16(out, 0);                 /* 通用标志：文件名全 ASCII，无需 UTF-8 标志 */
    put16(out, 0);                 /* 压缩方式：0 = stored */
    put16(out, ZIP_DOS_TIME);
    put16(out, ZIP_DOS_DATE);
    put32(out, e->crc);
    put32(out, (unsigned long)len);/* 压缩后长度 */
    put32(out, (unsigned long)len);/* 原始长度 */
    put16(out, (unsigned)nlen);
    put16(out, 0);                 /* 扩展字段长度 */
    sb_addn(out, name, nlen);
    sb_addn(out, data, len);
}

static void zip_central_entry(strbuf *out, const zip_ent *e)
{
    size_t nlen = strlen(e->name);

    put32(out, 0x02014b50ul);
    put16(out, 20);                /* 创建版本 */
    put16(out, 20);                /* 解压所需版本 */
    put16(out, 0);
    put16(out, 0);
    put16(out, ZIP_DOS_TIME);
    put16(out, ZIP_DOS_DATE);
    put32(out, e->crc);
    put32(out, (unsigned long)e->len);
    put32(out, (unsigned long)e->len);
    put16(out, (unsigned)nlen);
    put16(out, 0);                 /* 扩展 */
    put16(out, 0);                 /* 注释 */
    put16(out, 0);                 /* 起始磁盘号 */
    put16(out, 0);                 /* 内部属性 */
    put32(out, 0);                 /* 外部属性 */
    put32(out, (unsigned long)e->off);
    sb_addn(out, e->name, nlen);
}

/* ---------- 单元格坐标 ---------- */

static void col_ref(int c, char *out, size_t cap)
{
    char tmp[4];
    int n = 0, i;

    c += 1;
    while (c > 0 && n < 3) {
        int d = (c - 1) % 26;
        tmp[n++] = (char)('A' + d);
        c = (c - 1) / 26;
    }
    for (i = 0; i < n && (size_t)(i + 1) < cap; i++) out[i] = tmp[n - 1 - i];
    out[n < (int)cap ? n : (int)cap - 1] = '\0';
}

/* ---------- 主函数 ---------- */

int xlsx_write_grid(const char *sheet_name,
                    const char *const *cells, int rows, int cols,
                    strbuf *out)
{
    strbuf sheet, wb, ct, rels, wbrels, esc;
    zip_ent ents[8];
    int nent = 0;
    int r, c;
    size_t cd_off, cd_size;
    int i;

    if (!out || !cells || rows <= 0 || cols <= 0 || cols > 64) return -1;

    sb_init(&sheet);
    sb_init(&wb);
    sb_init(&ct);
    sb_init(&rels);
    sb_init(&wbrels);
    sb_init(&esc);

    /* 表名要写进属性，先转义再拼 */
    sb_addesc(&esc, (sheet_name && sheet_name[0]) ? sheet_name : "Sheet1");

    /* --- xl/worksheets/sheet1.xml --- */
    sb_add(&sheet, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                   "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
                   "<cols>");
    for (c = 0; c < cols; c++) {
        sb_add(&sheet, "<col min=\"");
        sb_addint(&sheet, c + 1);
        sb_add(&sheet, "\" max=\"");
        sb_addint(&sheet, c + 1);
        /* 学号、姓名列宽一点，分数列窄一点 */
        sb_add(&sheet, c < 2 ? "\" width=\"16\" customWidth=\"1\"/>"
                             : "\" width=\"10\" customWidth=\"1\"/>");
    }
    sb_add(&sheet, "</cols><sheetData>");

    for (r = 0; r < rows; r++) {
        sb_add(&sheet, "<row r=\"");
        sb_addint(&sheet, r + 1);
        sb_add(&sheet, "\">");
        for (c = 0; c < cols; c++) {
            const char *v = cells[(size_t)r * (size_t)cols + (size_t)c];
            char ref[8];

            if (!v || !v[0]) continue;
            col_ref(c, ref, sizeof(ref));
            sb_add(&sheet, "<c r=\"");
            sb_add(&sheet, ref);
            sb_addint(&sheet, r + 1);
            sb_add(&sheet, "\" t=\"inlineStr\"><is><t>");
            sb_addesc(&sheet, v);
            sb_add(&sheet, "</t></is></c>");
        }
        sb_add(&sheet, "</row>");
    }
    sb_add(&sheet, "</sheetData></worksheet>");

    /* --- xl/workbook.xml --- */
    sb_add(&wb, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\""
                " xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                "<sheets><sheet name=\"");
    sb_add(&wb, sb_str(&esc));
    sb_add(&wb, "\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");

    /* --- xl/_rels/workbook.xml.rels --- */
    sb_add(&wbrels, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                    "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                    "<Relationship Id=\"rId1\""
                    " Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\""
                    " Target=\"worksheets/sheet1.xml\"/>"
                    "</Relationships>");

    /* --- _rels/.rels --- */
    sb_add(&rels, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                  "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                  "<Relationship Id=\"rId1\""
                  " Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\""
                  " Target=\"xl/workbook.xml\"/>"
                  "</Relationships>");

    /* --- [Content_Types].xml --- */
    sb_add(&ct, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
                "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
                "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
                "</Types>");

    /* --- 打包 --- */
    zip_add_stored(out, &ents[nent++], "[Content_Types].xml", sb_str(&ct), sb_len(&ct));
    zip_add_stored(out, &ents[nent++], "_rels/.rels", sb_str(&rels), sb_len(&rels));
    zip_add_stored(out, &ents[nent++], "xl/workbook.xml", sb_str(&wb), sb_len(&wb));
    zip_add_stored(out, &ents[nent++], "xl/_rels/workbook.xml.rels", sb_str(&wbrels), sb_len(&wbrels));
    zip_add_stored(out, &ents[nent++], "xl/worksheets/sheet1.xml", sb_str(&sheet), sb_len(&sheet));

    cd_off = sb_len(out);
    for (i = 0; i < nent; i++) zip_central_entry(out, &ents[i]);

    /* 中央目录大小必须在写完 EOCD 之前算好：
     * 边写边算会把 EOCD 自己的 12 字节也算进去，Excel 直接判文件损坏。 */
    cd_size = sb_len(out) - cd_off;

    put32(out, 0x06054b50ul);      /* 中央目录结束 */
    put16(out, 0);
    put16(out, 0);
    put16(out, (unsigned)nent);
    put16(out, (unsigned)nent);
    put32(out, (unsigned long)cd_size);
    put32(out, (unsigned long)cd_off);
    put16(out, 0);

    sb_free(&sheet);
    sb_free(&wb);
    sb_free(&ct);
    sb_free(&rels);
    sb_free(&wbrels);
    sb_free(&esc);
    return 0;
}
