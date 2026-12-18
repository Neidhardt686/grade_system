"""生成导入模块的测试向量。

不依赖 openpyxl：xlsx 就是 zip + xml，直接手写，好处是能精确控制
共享字符串、内联字符串、数字单元格、工作表路由等各个分支。
"""
import os
import zipfile
import zlib

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "build", "itest")
OUT = os.path.abspath(OUT)
os.makedirs(OUT, exist_ok=True)


def w(name, data):
    if isinstance(data, str):
        data = data.encode("utf-8")
    with open(os.path.join(OUT, name), "wb") as f:
        f.write(data)
    return data


def raw_deflate(data, level):
    c = zlib.compressobj(level, zlib.DEFLATED, -15)
    return c.compress(data) + c.flush()


# ---------------- inflate 向量 ----------------
def gen_inflate():
    samples = {
        "tiny": b"A",
        "text": b"hello world, this is a small plain text",
        "repeat": b"x" * 70000,                       # 长匹配
        "lorem": (b"student grade system test data line\n" * 900),
        "rand": bytes((i * 37 + 11) % 256 for i in range(5000)),
        "cn": ("学生成绩管理系统导入测试" * 400).encode("utf-8"),
        "mixed": (b"20210101,Zhang Wei,85.5,90,95\n" * 1200),
        "binary": bytes(range(256)) * 20,
    }
    n = 0
    for name, data in samples.items():
        for lvl in (0, 1, 6, 9):
            comp = raw_deflate(data, lvl)
            w("inflate_%s_l%d.bin" % (name, lvl), comp)
            w("inflate_%s_l%d.expect" % (name, lvl), data)
            n += 1
    # 坏数据：截断的流必须失败
    comp = raw_deflate(samples["mixed"], 6)
    w("inflate_broken.bin", comp[: len(comp) // 2])
    return n


# ---------------- zip 向量 ----------------
def gen_zip():
    xml = ("<?xml version=\"1.0\"?><worksheet><sheetData>"
           + "".join("<row r=\"%d\"><c r=\"A%d\"><v>%d</v></c></row>" % (i, i, i * 7) for i in range(1, 200))
           + "</sheetData></worksheet>")
    for method, tag in ((zipfile.ZIP_DEFLATED, "deflated"), (zipfile.ZIP_STORED, "stored")):
        buf = os.path.join(OUT, "zip_%s.zip" % tag)
        with zipfile.ZipFile(buf, "w", method) as z:
            z.writestr("xl/worksheets/sheet1.xml", xml)
            z.writestr("other.txt", "not needed")
        w("zip_%s.expect" % tag, xml)


# ---------------- xlsx 向量 ----------------
def col_letter(i):
    s = ""
    i += 1
    while i:
        i, r = divmod(i - 1, 26)
        s = chr(65 + r) + s
    return s


def esc(s):
    return (s.replace("&", "&amp;").replace("<", "&lt;")
             .replace(">", "&gt;").replace('"', "&quot;"))


def build_xlsx(path, rows, sheet_file, sheet_name, compresslevel=6, extra_sheets=None,
               inline_row=None):
    """rows: 每行为 list，元素为 str / int / float / None(空)"""
    shared = []
    idx = {}

    def sid(text):
        if text not in idx:
            idx[text] = len(shared)
            shared.append(text)
        return idx[text]

    body = []
    for r_i, row in enumerate(rows, start=1):
        cells = []
        for c_i, v in enumerate(row):
            ref = "%s%d" % (col_letter(c_i), r_i)
            if v is None or v == "":
                continue
            if isinstance(v, str):
                # 指定行改用内联字符串，覆盖另一条解析分支
                if inline_row == r_i:
                    cells.append('<c r="%s" t="inlineStr"><is><t>%s</t></is></c>' % (ref, esc(v)))
                else:
                    cells.append('<c r="%s" t="s"><v>%d</v></c>' % (ref, sid(v)))
            else:
                num = ("%d" % v) if isinstance(v, int) or (isinstance(v, float) and v == int(v)) else repr(v)
                cells.append('<c r="%s"><v>%s</v></c>' % (ref, num))
        body.append('<row r="%d">%s</row>' % (r_i, "".join(cells)))

    sheet_xml = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
                 '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
                 '<dimension ref="A1:F40"/><sheetData>' + "".join(body) +
                 '</sheetData></worksheet>')

    ss_xml = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
              '<sst xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" count="%d" uniqueCount="%d">'
              % (len(shared), len(shared))
              + "".join("<si><t>%s</t></si>" % esc(s) for s in shared) + "</sst>")

    sheets = [("rId1", sheet_file, sheet_name)] + (extra_sheets or [])

    ct = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
          '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
          '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
          '<Default Extension="xml" ContentType="application/xml"/>'
          '<Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/>'
          + "".join('<Override PartName="/%s" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/>' % f
                    for _, f, _ in sheets)
          + '<Override PartName="/xl/sharedStrings.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml"/>'
          '</Types>')

    root_rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
                 '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
                 '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="xl/workbook.xml"/>'
                 '</Relationships>')

    wb = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
          '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
          'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
          '<sheets>'
          + "".join('<sheet name="%s" sheetId="%d" r:id="%s"/>' % (esc(nm), i + 1, rid)
                    for i, (rid, _, nm) in enumerate(sheets))
          + '</sheets></workbook>')

    wb_rels = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
               '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
               + "".join('<Relationship Id="%s" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet" Target="worksheets/%s"/>'
                         % (rid, os.path.basename(f)) for rid, f, _ in sheets)
               + '</Relationships>')

    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=compresslevel) as z:
        z.writestr("[Content_Types].xml", ct)
        z.writestr("_rels/.rels", root_rels)
        z.writestr("xl/workbook.xml", wb)
        z.writestr("xl/_rels/workbook.xml.rels", wb_rels)
        z.writestr("xl/sharedStrings.xml", ss_xml)
        z.writestr(sheet_file, sheet_xml)
        for rid, f, _ in (extra_sheets or []):
            junk = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
                    '<worksheet><sheetData><row r="1"><c r="A1" t="inlineStr"><is><t>这不是成绩表</t></is></c></row>'
                    '</sheetData></worksheet>')
            z.writestr(f, junk)
    return sheet_xml


def gen_xlsx():
    rows = [
        ["学号", "姓名", "平时", "期中", "期末", "补考"],
        [20210101, "张伟", 85, 90, 95, None],
        [20210102, "李&强", 78.5, 82, 88, None],      # 含实体转义
        [20210103, "王芳", 92, 91, 96, None],
        [20210104, None, 55, 60, 48, 62],             # 姓名留空 + 有补考
        [20210105, "赵敏", 100, 100, 100, None],
        [None, None, None, None, None, None],          # 中间空行
        [20210106, "孙悦", None, None, None, None],   # 只有学号，无成绩
    ]

    # A：两个工作表，成绩在前；B：只有 sheet3.xml，靠 rels 定位
    build_xlsx(os.path.join(OUT, "grades_a.xlsx"), rows, "xl/worksheets/sheet1.xml", "成绩录入",
               extra_sheets=[("rId2", "xl/worksheets/sheet2.xml", "说明")], inline_row=3)
    build_xlsx(os.path.join(OUT, "grades_b.xlsx"), rows, "xl/worksheets/sheet3.xml", "总表")

    # 期望网格：数字统一按整数/小数文本，None 变空
    lines = []
    for i, row in enumerate(rows, start=1):
        cells = []
        for v in row:
            if v is None:
                cells.append("")
            elif isinstance(v, float):
                cells.append(repr(v))
            else:
                cells.append(str(v))
        lines.append("%d:" % i + "".join("\t" + c for c in cells))
    w("xlsx_a.expect", "\n".join(lines) + "\n")
    w("xlsx_b.expect", "\n".join(lines) + "\n")


def gen_csv():
    rows = [
        ["学号", "姓名", "平时", "期中", "期末", "补考"],
        ["20210101", "张伟", "85", "90", "95", ""],
        ["20210102", "李,强", "78.5", "82", "88", ""],       # 字段内含逗号
        ["20210103", '王"芳"', "92", "91", "96", ""],        # 字段内含引号
        ["20210104", "张三\n李四", "55", "60", "48", "62"],  # 字段内含换行
    ]

    def to_tsv(rs):
        out = []
        for i, row in enumerate(rs, start=1):
            cells = []
            for v in row:
                cells.append(v.replace("\n", " ") if v is not None else "")
            # 网格里的换行会保留；期望文件也保留，比较时逐字节一致
            out.append("%d:" % i + "".join("\t" + c for c in row))
        return "\n".join(out) + "\n"

    def csv_text(rs, delim=","):
        lines = []
        for row in rs:
            cells = []
            for v in row:
                if delim in v or '"' in v or "\n" in v:
                    cells.append('"' + v.replace('"', '""') + '"')
                else:
                    cells.append(v)
            lines.append(delim.join(cells))
        return "\r\n".join(lines) + "\r\n"

    # 1) UTF-8 + BOM + 逗号
    w("csv_utf8.csv", b"\xef\xbb\xbf" + csv_text(rows).encode("utf-8"))
    w("csv_utf8.expect", to_tsv(rows))

    # 2) GBK + 分号
    w("csv_gbk.csv", csv_text(rows, ";").encode("gbk"))
    w("csv_gbk.expect", to_tsv(rows))

    # 3) UTF-16LE + BOM + 制表符（Excel"Unicode 文本"）
    w("csv_utf16.txt", b"\xff\xfe" + csv_text(rows, "\t").encode("utf-16-le"))
    w("csv_utf16.expect", to_tsv(rows))


if __name__ == "__main__":
    n = gen_inflate()
    gen_zip()
    gen_xlsx()
    gen_csv()
    print("生成完成：inflate 用例 %d 组，其余含 zip/xlsx/csv" % n)
