#!/usr/bin/env python3
"""Generates the binary parser fixtures (DOCX, PDF) deterministically.

Run from anywhere:  python3 tests/data/make_binary_fixtures.py
Only uses the standard library.
"""
import os
import zipfile

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "parsers")
FIXED_DATE = (2024, 1, 1, 0, 0, 0)


def write_zip(path, entries):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries:
            info = zipfile.ZipInfo(name, FIXED_DATE)
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)


def make_docx():
    content_types = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
        '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
        '<Default Extension="xml" ContentType="application/xml"/>'
        '<Override PartName="/word/document.xml" '
        'ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/>'
        '<Override PartName="/docProps/core.xml" '
        'ContentType="application/vnd.openxmlformats-package.core-properties+xml"/>'
        "</Types>"
    )
    rels = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">'
        '<Relationship Id="rId1" Type="http://schemas.openxmlformats.org/officeDocument/2006/'
        'relationships/officeDocument" Target="word/document.xml"/>'
        "</Relationships>"
    )
    document = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>'
        "<w:p><w:r><w:t>Quarterly Report</w:t></w:r></w:p>"
        '<w:p><w:r><w:t xml:space="preserve">Revenue grew </w:t></w:r>'
        "<w:r><w:rPr><w:b/></w:rPr><w:t>twelve percent</w:t></w:r>"
        "<w:r><w:t> in the café segment.</w:t></w:r></w:p>"
        "<w:p><w:r><w:delText>deleted words</w:delText></w:r></w:p>"
        "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>Region</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>North</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
        "</w:body></w:document>"
    )
    core = (
        '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>'
        '<cp:coreProperties xmlns:cp="http://schemas.openxmlformats.org/package/2006/metadata/core-properties" '
        'xmlns:dc="http://purl.org/dc/elements/1.1/">'
        "<dc:title>Q3 Report</dc:title><dc:creator>Ada Lovelace</dc:creator>"
        "</cp:coreProperties>"
    )
    write_zip(
        os.path.join(HERE, "sample.docx"),
        [
            ("[Content_Types].xml", content_types),
            ("_rels/.rels", rels),
            ("word/document.xml", document),
            ("docProps/core.xml", core),
        ],
    )
    # A zip without word/document.xml, and a truncated zip.
    write_zip(os.path.join(HERE, "missing_document.docx"), [("[Content_Types].xml", content_types)])
    with open(os.path.join(HERE, "sample.docx"), "rb") as f:
        data = f.read()
    with open(os.path.join(HERE, "corrupt.docx"), "wb") as f:
        f.write(data[: len(data) // 2])


def pdf_bytes(pages, title):
    """Builds a minimal valid PDF with Helvetica text, one string per line."""
    objects = []

    def add(obj):
        objects.append(obj)
        return len(objects)

    font = add(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>")
    pages_id = len(objects) + 1 + 2 * len(pages)  # reserved later
    page_ids = []
    for lines in pages:
        ops = ["BT /F1 12 Tf 72 720 Td 14 TL"]
        for line in lines:
            esc = line.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
            ops.append("(%s) Tj T*" % esc)
        ops.append("ET")
        stream = "\n".join(ops).encode("latin-1")
        content = add(b"<< /Length %d >>\nstream\n" % len(stream) + stream + b"\nendstream")
        page_ids.append(
            add(
                b"<< /Type /Page /Parent %d 0 R /MediaBox [0 0 612 792] "
                b"/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R >>" % (pages_id, font, content)
            )
        )
    kids = b" ".join(b"%d 0 R" % p for p in page_ids)
    assert add(b"<< /Type /Pages /Kids [%s] /Count %d >>" % (kids, len(page_ids))) == pages_id
    catalog = add(b"<< /Type /Catalog /Pages %d 0 R >>" % pages_id)
    info = add(b"<< /Title (%s) /Author (Grace Hopper) >>" % title.encode("latin-1"))

    out = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = []
    for i, obj in enumerate(objects, start=1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % i + obj + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for off in offsets:
        out += b"%010d 00000 n \n" % off
    out += b"trailer\n<< /Size %d /Root %d 0 R /Info %d 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (
        len(objects) + 1,
        catalog,
        info,
        xref,
    )
    return bytes(out)


def make_pdf():
    data = pdf_bytes(
        [["Vector databases store embeddings.", "FAISS supports inner product search."],
         ["Second page mentions PostgreSQL."]],
        "Search Notes",
    )
    with open(os.path.join(HERE, "sample.pdf"), "wb") as f:
        f.write(data)
    with open(os.path.join(HERE, "corrupt.pdf"), "wb") as f:
        f.write(b"%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R\ngarbage garbage\n")
    with open(os.path.join(HERE, "not_really.pdf"), "wb") as f:
        f.write(b"This is plain text pretending to be a PDF.\n")


if __name__ == "__main__":
    os.makedirs(HERE, exist_ok=True)
    make_docx()
    make_pdf()
    print("fixtures written to", HERE)
