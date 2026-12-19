"""Writes the small sample documents in tests/data. Everything in them is invented."""
import pathlib, struct, sys, zipfile, zlib

out = pathlib.Path(__file__).resolve().parent.parent / "tests" / "data"
out.mkdir(parents=True, exist_ok=True)

def package(name, parts):
    with zipfile.ZipFile(out / name, "w", zipfile.ZIP_DEFLATED) as z:
        for path, text in parts.items():
            z.writestr(path, text)

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'
package("letter.docx", {
    "[Content_Types].xml": "<Types/>",
    "word/document.xml": f'<?xml version="1.0"?><w:document {W}><w:body><w:p><w:r><w:t>Quarterly </w:t></w:r><w:r><w:t>budget &amp; forecast</w:t></w:r></w:p>'
                         f'<w:p><w:r><w:t>الميزانية السنوية للمشروع</w:t></w:r></w:p></w:body></w:document>',
    "word/footer1.xml": f'<w:ftr {W}><w:p><w:r><w:t>confidential footer</w:t></w:r></w:p></w:ftr>'})
package("table.xlsx", {
    "xl/workbook.xml": "<workbook/>",
    "xl/sharedStrings.xml": '<sst><si><t>Region</t></si><si><r><t>North</t></r><r><t> West</t></r></si></sst>',
    "xl/worksheets/sheet1.xml": '<worksheet><sheetData><row><c t="s"><v>0</v></c><c t="s"><v>1</v></c></row><row><c><v>4711</v></c><c t="inlineStr"><is><t>inline cell</t></is></c></row></sheetData></worksheet>'})
A = 'xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main"'
package("slides.pptx", {
    "ppt/presentation.xml": "<p/>",
    "ppt/slides/slide10.xml": f'<p {A}><a:p><a:r><a:t>Tenth slide</a:t></a:r></a:p></p>',
    "ppt/slides/slide2.xml": f'<p {A}><a:p><a:r><a:t>Second slide roadmap</a:t></a:r></a:p></p>',
    "ppt/notesSlides/notesSlide1.xml": f'<p {A}><a:p><a:r><a:t>speaker note</a:t></a:r></a:p></p>'})

def pdf(name, pages):
    objects = ["<</Type/Catalog/Pages 2 0 R>>", None, "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>"]
    kids = []
    for text in pages:
        stream = zlib.compress(f"BT /F1 24 Tf 72 700 Td ({text}) Tj ET".encode())
        objects.append((f"<</Length {len(stream)}/Filter/FlateDecode>>\nstream\n".encode() + stream + b"\nendstream"))
        content = len(objects)
        objects.append(f"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>/Contents {content} 0 R>>")
        kids.append(f"{len(objects)} 0 R")
    objects[1] = f"<</Type/Pages/Kids[{' '.join(kids)}]/Count {len(kids)}>>"
    data, offsets = b"%PDF-1.5\n", []
    for i, o in enumerate(objects, 1):
        offsets.append(len(data))
        data += f"{i} 0 obj\n".encode() + (o if isinstance(o, bytes) else o.encode()) + b"\nendobj\n"
    xref = len(data)
    data += f"xref\n0 {len(objects) + 1}\n0000000000 65535 f \n".encode() + b"".join(f"{o:010} 00000 n \n".encode() for o in offsets)
    data += f"trailer<</Size {len(objects) + 1}/Root 1 0 R>>\nstartxref\n{xref}\n%%EOF\n".encode()
    (out / name).write_bytes(data)

pdf("two_pages.pdf", ["Annual inspection report", "Appendix with measurements"])

def png(name, w, h, rgb):
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    rows = b"".join(b"\0" + bytes(rgb) * w for _ in range(h))
    (out / name).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
png("teal.png", 400, 200, (15, 123, 131))
print("wrote", *sorted(p.name for p in out.iterdir()))
