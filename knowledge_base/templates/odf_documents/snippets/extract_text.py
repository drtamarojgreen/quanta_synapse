#!/usr/bin/env python3
"""Print the headings and paragraphs of a Writer document (.odt) using only the
standard library. Usage: python3 extract_text.py file.odt"""
import re
import sys
import zipfile
import xml.etree.ElementTree as ET

TEXT = "urn:oasis:names:tc:opendocument:xmlns:text:1.0"
OFFICE = "urn:oasis:names:tc:opendocument:xmlns:office:1.0"
T = lambda local: f"{{{TEXT}}}{local}"  # noqa: E731
SKIP = {T("tracked-changes"), T("note"), T("table-of-content"), f"{{{OFFICE}}}annotation"}


def paragraph_text(el):
    parts = [re.sub(r"\s+", " ", el.text or "")]
    for child in el:
        if child.tag == T("s"):                      # encoded run of spaces
            parts.append(" " * int(child.get(T("c"), "1")))
        elif child.tag == T("tab"):
            parts.append("\t")
        elif child.tag == T("line-break"):
            parts.append("\n")
        elif child.tag not in SKIP:                  # spans, links, ...
            parts.append(paragraph_text(child))
        parts.append(re.sub(r"\s+", " ", child.tail or ""))
    return "".join(parts)


def walk(node, out):
    for child in node:
        if child.tag in SKIP:                        # deleted text, comments, generated TOC
            continue
        if child.tag == T("h"):
            out.append("#" * int(child.get(T("outline-level"), "1")) + " " + paragraph_text(child).strip())
        elif child.tag == T("p"):
            text = paragraph_text(child).strip()
            if text:
                out.append(text)
        else:                                        # lists, sections, tables
            walk(child, out)


with zipfile.ZipFile(sys.argv[1]) as zf:
    data = zf.read("content.xml")
if b"<!DOCTYPE" in data[:4096]:
    sys.exit("refusing XML with a DOCTYPE")
root = ET.fromstring(data)
lines = []
walk(root.find(f"{{{OFFICE}}}body/{{{OFFICE}}}text"), lines)
print("\n".join(lines))
