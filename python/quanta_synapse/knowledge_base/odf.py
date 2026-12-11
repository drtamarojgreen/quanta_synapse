"""Read and write OpenDocument files (LibreOffice / OpenOffice) with the standard library.

Supported for reading: text (.odt, .ott, .fodt), spreadsheets (.ods, .ots,
.fods), presentations (.odp, .fodp) and drawings (.odg, .fodg). Writing: .odt
and .ods. Packaged files are ZIP archives whose content.xml holds the body; the
flat variants (.fodt, ...) are a single XML file.

Reading handles what LibreOffice actually writes:
  * runs of spaces, tabs and line breaks encoded as <text:s text:c="n"/>,
    <text:tab/> and <text:line-break/>;
  * tracked changes: deleted text is stored in <text:tracked-changes> and is
    skipped; comments (office:annotation), footnotes and generated indexes
    (tables of contents) are skipped too, so their text is not duplicated;
  * spreadsheet repeats: number-columns-repeated / number-rows-repeated, where
    LibreOffice pads sheets with ~1M repeated empty rows that must not be
    expanded; typed cell values are read from office:value / office:date-value
    / office:boolean-value rather than from the formatted display text.

Untrusted documents: XML with a DOCTYPE is rejected (ODF never uses one, and
DTDs enable entity-expansion attacks), parts larger than MAX_PART_BYTES are
rejected, encrypted (password-protected) parts are reported as such, and
macros are never read or run.
"""

import os
import re
import zipfile
import xml.etree.ElementTree as ET

NS = {
    "office": "urn:oasis:names:tc:opendocument:xmlns:office:1.0",
    "text": "urn:oasis:names:tc:opendocument:xmlns:text:1.0",
    "table": "urn:oasis:names:tc:opendocument:xmlns:table:1.0",
    "draw": "urn:oasis:names:tc:opendocument:xmlns:drawing:1.0",
    "presentation": "urn:oasis:names:tc:opendocument:xmlns:presentation:1.0",
    "style": "urn:oasis:names:tc:opendocument:xmlns:style:1.0",
    "fo": "urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0",
    "meta": "urn:oasis:names:tc:opendocument:xmlns:meta:1.0",
    "dc": "http://purl.org/dc/elements/1.1/",
    "manifest": "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0",
    "xlink": "http://www.w3.org/1999/xlink",
}
for _prefix, _uri in NS.items():
    ET.register_namespace(_prefix, _uri)

MIMETYPES = {
    "text": "application/vnd.oasis.opendocument.text",
    "spreadsheet": "application/vnd.oasis.opendocument.spreadsheet",
    "presentation": "application/vnd.oasis.opendocument.presentation",
    "drawing": "application/vnd.oasis.opendocument.graphics",
}
MAX_PART_BYTES = 64 * 1024 * 1024
MAX_COLUMNS = 16384          # LibreOffice Calc's limit
MAX_EXPANDED_ROWS = 100000   # guard against huge repeats of non-empty rows
ODF_VERSION = "1.3"


class ODFError(Exception):
    pass


def q(prefixed):
    """'text:p' -> '{urn:...text:1.0}p'"""
    prefix, local = prefixed.split(":")
    return "{%s}%s" % (NS[prefix], local)


# Elements whose content must not appear in the extracted text.
SKIP_TEXT = {q("office:annotation"), q("office:annotation-end"), q("text:note"),
             q("text:tracked-changes"), q("text:bookmark-ref"), q("text:sequence-decls"),
             q("text:variable-decls"), q("text:user-field-decls"),
             q("presentation:notes")}
# Generated indexes repeat headings and captions.
INDEX_ELEMENTS = {q("text:table-of-content"), q("text:alphabetical-index"),
                  q("text:illustration-index"), q("text:table-index"),
                  q("text:object-index"), q("text:user-index"), q("text:bibliography")}


# ------------------------------------------------------------------ loading
def _parse_xml(data, part):
    if len(data) > MAX_PART_BYTES:
        raise ODFError(f"{part} is larger than {MAX_PART_BYTES} bytes")
    if re.search(rb"<!DOCTYPE", data[:4096], re.IGNORECASE):
        raise ODFError(f"{part} declares a DOCTYPE; refusing to parse it")
    try:
        return ET.fromstring(data)
    except ET.ParseError as e:
        raise ODFError(f"{part} is not well-formed XML: {e}") from e


def _read_package(path):
    try:
        zf = zipfile.ZipFile(path)
    except zipfile.BadZipFile as e:
        raise ODFError(f"{path} is not an OpenDocument package (not a ZIP file)") from e
    with zf:
        names = set(zf.namelist())
        if "content.xml" not in names:
            raise ODFError(f"{path} has no content.xml")
        mimetype = zf.read("mimetype").decode("ascii", "replace").strip() if "mimetype" in names else ""
        if "META-INF/manifest.xml" in names:
            manifest = _parse_xml(zf.read("META-INF/manifest.xml"), "manifest.xml")
            for entry in manifest.iter(q("manifest:file-entry")):
                if entry.get(q("manifest:full-path")) == "content.xml" and \
                        entry.find(q("manifest:encryption-data")) is not None:
                    raise ODFError(f"{path} is password-protected (encrypted); "
                                   "save it without a password first")
        for part in ("content.xml", "meta.xml"):
            if part in names and zf.getinfo(part).file_size > MAX_PART_BYTES:
                raise ODFError(f"{path}: {part} is larger than {MAX_PART_BYTES} bytes")
        content = _parse_xml(zf.read("content.xml"), "content.xml")
        meta = _parse_xml(zf.read("meta.xml"), "meta.xml") if "meta.xml" in names else None
    return mimetype, content, meta


def _read_flat(path):
    with open(path, "rb") as f:
        data = f.read(MAX_PART_BYTES + 1)
    root = _parse_xml(data, os.path.basename(path))
    if root.tag != q("office:document"):
        raise ODFError(f"{path} is not a flat OpenDocument file (root is {root.tag})")
    return root.get(q("office:mimetype"), ""), root, root


def _kind_from_mimetype(mimetype, body):
    for kind, mt in MIMETYPES.items():
        if mimetype.startswith(mt):
            return kind
    for kind, tag in (("text", "office:text"), ("spreadsheet", "office:spreadsheet"),
                      ("presentation", "office:presentation"), ("drawing", "office:drawing")):
        if body is not None and body.find(q(tag)) is not None:
            return kind
    raise ODFError(f"Unsupported document type {mimetype or '(unknown)'}")


def _metadata(meta_root):
    result = {}
    if meta_root is None:
        return result
    meta = meta_root.find(q("office:meta"))
    if meta is None:
        return result
    for key, tag in (("title", "dc:title"), ("subject", "dc:subject"),
                     ("description", "dc:description"), ("creator", "dc:creator"),
                     ("initial_creator", "meta:initial-creator"), ("modified", "dc:date"),
                     ("created", "meta:creation-date")):
        el = meta.find(q(tag))
        if el is not None and (el.text or "").strip():
            result[key] = el.text.strip()
    keywords = [k.text.strip() for k in meta.findall(q("meta:keyword")) if (k.text or "").strip()]
    if keywords:
        result["keywords"] = keywords
    return result


def read_document(path):
    """Read an OpenDocument file.

    Returns {"kind", "mimetype", "meta", "path", ...} plus, by kind:
      text:         "blocks": list of dicts {"type": "heading", "level", "text"},
                    {"type": "paragraph", "text"}, {"type": "list_item", "level", "text"},
                    {"type": "table", "rows": [[str]]}
      spreadsheet:  "sheets": [{"name", "rows": [[value]]}] with float/bool/str/None
                    values (dates and times as ISO strings)
      presentation / drawing: "pages": [{"name", "texts": [str]}]
    """
    if not os.path.isfile(path):
        raise ODFError(f"{path} does not exist")
    with open(path, "rb") as f:
        head = f.read(4)
    if head.startswith(b"PK"):
        mimetype, content, meta = _read_package(path)
    else:
        mimetype, content, meta = _read_flat(path)
    body = content.find(q("office:body"))
    if body is None:
        raise ODFError(f"{path} has no office:body")
    kind = _kind_from_mimetype(mimetype, body)
    doc = {"kind": kind, "mimetype": mimetype, "meta": _metadata(meta), "path": path}
    if kind == "text":
        doc["blocks"] = _text_blocks(body.find(q("office:text")))
    elif kind == "spreadsheet":
        doc["sheets"] = _sheets(body.find(q("office:spreadsheet")))
    else:
        container = body.find(q("office:presentation" if kind == "presentation" else "office:drawing"))
        doc["pages"] = _pages(container)
    return doc


# ---------------------------------------------------------------- text runs
def _paragraph_text(el):
    """Visible text of a paragraph-like element. XML whitespace collapses to one
    space, as ODF specifies; text:s, text:tab and text:line-break are literal."""
    raw = []

    def walk(node, top=False):
        if not top and node.tag in SKIP_TEXT:
            return
        if node.tag == q("text:s"):
            raw.append(("lit", " " * int(node.get(q("text:c"), "1"))))
        elif node.tag == q("text:tab"):
            raw.append(("lit", "\t"))
        elif node.tag == q("text:line-break"):
            raw.append(("lit", "\n"))
        else:
            if node.text:
                raw.append(("xml", node.text))
            for child in node:
                walk(child)
                if child.tail:
                    raw.append(("xml", child.tail))

    walk(el, top=True)
    # In ODF, whitespace in the XML collapses to one space and is ignored at the
    # start and end of a paragraph; encoded runs (text:s, ...) are literal.
    pieces = [[kind, re.sub(r"[ \t\r\n]+", " ", value) if kind == "xml" else value]
              for kind, value in raw]
    for order in (pieces, list(reversed(pieces))):
        for piece in order:
            if piece[0] != "xml":
                break
            piece[1] = piece[1].lstrip(" ") if order is pieces else piece[1].rstrip(" ")
            if piece[1]:
                break
    return "".join(value for _, value in pieces)


# --------------------------------------------------------------- text body
def _text_blocks(container):
    blocks = []
    if container is None:
        return blocks

    def walk(node, list_level=0):
        for child in node:
            tag = child.tag
            if tag in SKIP_TEXT or tag in INDEX_ELEMENTS:
                continue
            if tag == q("text:h"):
                level = int(child.get(q("text:outline-level"), "1"))
                blocks.append({"type": "heading", "level": level, "text": _paragraph_text(child)})
            elif tag == q("text:p"):
                text = _paragraph_text(child)
                if list_level:
                    blocks.append({"type": "list_item", "level": list_level, "text": text})
                elif text:
                    blocks.append({"type": "paragraph", "text": text})
                for frame in child.iter(q("draw:text-box")):  # text boxes anchored in the paragraph
                    walk(frame, list_level)
            elif tag == q("text:list"):
                walk(child, list_level + 1)
            elif tag in (q("text:list-item"), q("text:list-header")):
                walk(child, list_level)
            elif tag == q("table:table"):
                rows = [[_cell_text(c) for c in row] for row in _table_rows(child)]
                blocks.append({"type": "table", "rows": [r for r in rows if any(r)]})
            elif tag in (q("text:section"), q("text:soft-page-break")):
                walk(child, list_level)

    walk(container)
    return blocks


def _cell_text(value):
    if value is None:
        return ""
    if isinstance(value, bool):
        return "TRUE" if value else "FALSE"
    if isinstance(value, float) and value.is_integer():
        return str(int(value))
    return str(value)


# -------------------------------------------------------------- spreadsheets
def _cell_value(cell):
    vtype = cell.get(q("office:value-type"))
    if vtype in ("float", "percentage", "currency"):
        return float(cell.get(q("office:value"), "0"))
    if vtype == "boolean":
        return cell.get(q("office:boolean-value"), "false") == "true"
    if vtype == "date":
        return cell.get(q("office:date-value"))
    if vtype == "time":
        return cell.get(q("office:time-value"))
    paragraphs = [_paragraph_text(p) for p in cell.findall(q("text:p"))]
    if vtype == "string" or paragraphs:
        text = "\n".join(paragraphs)
        return text if (text or vtype == "string") else None
    return None


def _iter_rows(table):
    """Yield (row element, repeat) for rows, descending into row groups."""
    for child in table:
        if child.tag == q("table:table-row"):
            yield child, int(child.get(q("table:number-rows-repeated"), "1"))
        elif child.tag in (q("table:table-header-rows"), q("table:table-row-group"),
                           q("table:table-rows")):
            yield from _iter_rows(child)


def _row_values(row):
    runs = []
    for cell in row:
        if cell.tag not in (q("table:table-cell"), q("table:covered-table-cell")):
            continue
        repeat = int(cell.get(q("table:number-columns-repeated"), "1"))
        value = None if cell.tag == q("table:covered-table-cell") else _cell_value(cell)
        runs.append((value, repeat))
    while runs and runs[-1][0] in (None, ""):  # trailing padding cells
        runs.pop()
    values = []
    for value, repeat in runs:
        if len(values) + repeat > MAX_COLUMNS:
            raise ODFError(f"row is wider than {MAX_COLUMNS} columns")
        values.extend([value] * repeat)
    return values


def _table_rows(table):
    rows, pending_empty = [], 0
    for row, repeat in _iter_rows(table):
        values = _row_values(row)
        if not values:
            pending_empty += repeat  # only materialised if a non-empty row follows
            continue
        if pending_empty:
            if len(rows) + pending_empty > MAX_EXPANDED_ROWS:
                raise ODFError(f"sheet has more than {MAX_EXPANDED_ROWS} rows")
            rows.extend([[] for _ in range(pending_empty)])
            pending_empty = 0
        if len(rows) + repeat > MAX_EXPANDED_ROWS:
            raise ODFError(f"sheet has more than {MAX_EXPANDED_ROWS} rows")
        rows.extend([list(values) for _ in range(repeat)])
    return rows


def _sheets(container):
    if container is None:
        return []
    return [{"name": t.get(q("table:name"), f"Sheet{i}"), "rows": _table_rows(t)}
            for i, t in enumerate(container.findall(q("table:table")), 1)]


# ---------------------------------------------------- presentations/drawings
def _pages(container):
    pages = []
    if container is None:
        return pages
    for i, page in enumerate(container.findall(q("draw:page")), 1):
        texts = []
        for block in _text_blocks_in_frames(page):
            texts.append(block)
        pages.append({"name": page.get(q("draw:name"), f"page{i}"), "texts": texts})
    return pages


def _text_blocks_in_frames(page):
    texts = []
    for node in page.iter():
        if node.tag == q("presentation:notes"):
            break  # speaker notes follow the slide content
        if node.tag in (q("text:p"), q("text:h")):
            text = _paragraph_text(node)
            if text:
                texts.append(text)
    return texts


# ------------------------------------------------------------------ writing
def _add_text(parent, text):
    """Append text to an element using ODF's encoding for spaces, tabs and newlines."""
    last = None

    def append_str(s):
        nonlocal last
        if not s:
            return
        if last is None:
            parent.text = (parent.text or "") + s
        else:
            last.tail = (last.tail or "") + s

    def append_el(tag, **attrs):
        nonlocal last
        el = ET.SubElement(parent, q(tag), {q(k.replace("_", ":", 1)): v for k, v in attrs.items()})
        last = el

    for token in re.split(r"(\t|\n|  +)", text):
        if token == "\t":
            append_el("text:tab")
        elif token == "\n":
            append_el("text:line-break")
        elif token.startswith("  "):
            append_str(" ")
            append_el("text:s", text_c=str(len(token) - 1))
        else:
            append_str(token)
    if text.startswith(" "):
        # a leading space would be collapsed; encode it
        parent.text = (parent.text or "")[1:]
        el = ET.Element(q("text:s"))
        parent.insert(0, el)
        el.tail = parent.text
        parent.text = None


def _package(path, kind, body_tag, body, title=None):
    root = ET.Element(q("office:document-content"), {q("office:version"): ODF_VERSION})
    office_body = ET.SubElement(root, q("office:body"))
    office_body.append(body)
    body.tag = q(body_tag)
    meta_root = ET.Element(q("office:document-meta"), {q("office:version"): ODF_VERSION})
    meta = ET.SubElement(meta_root, q("office:meta"))
    ET.SubElement(meta, q("meta:generator")).text = "quanta_synapse knowledge base"
    if title:
        ET.SubElement(meta, q("dc:title")).text = title
    manifest = ET.Element(q("manifest:manifest"), {q("manifest:version"): ODF_VERSION})
    for full_path, media in (("/", MIMETYPES[kind]), ("content.xml", "text/xml"), ("meta.xml", "text/xml")):
        attrs = {q("manifest:full-path"): full_path, q("manifest:media-type"): media}
        if full_path == "/":
            attrs[q("manifest:version")] = ODF_VERSION
        ET.SubElement(manifest, q("manifest:file-entry"), attrs)

    def xml_bytes(el):
        return ET.tostring(el, encoding="utf-8", xml_declaration=True)

    tmp = path + ".tmp"
    with zipfile.ZipFile(tmp, "w") as zf:
        # The mimetype must be the first entry, uncompressed, so tools can
        # identify the file from its first bytes.
        zf.writestr(zipfile.ZipInfo("mimetype"), MIMETYPES[kind], compress_type=zipfile.ZIP_STORED)
        zf.writestr("content.xml", xml_bytes(root), compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("meta.xml", xml_bytes(meta_root), compress_type=zipfile.ZIP_DEFLATED)
        zf.writestr("META-INF/manifest.xml", xml_bytes(manifest), compress_type=zipfile.ZIP_DEFLATED)
    os.replace(tmp, path)


def write_text_document(path, blocks, title=None):
    """Write an .odt from blocks: {"type": "heading", "level", "text"},
    {"type": "paragraph", "text"}, {"type": "list", "items": [str]}."""
    body = ET.Element(q("office:text"))
    for block in blocks:
        t = block["type"]
        if t == "heading":
            level = str(int(block.get("level", 1)))
            el = ET.SubElement(body, q("text:h"), {q("text:outline-level"): level,
                                                   q("text:style-name"): f"Heading_20_{level}"})
            _add_text(el, block["text"])
        elif t == "paragraph":
            _add_text(ET.SubElement(body, q("text:p")), block["text"])
        elif t == "list":
            lst = ET.SubElement(body, q("text:list"))
            for item in block["items"]:
                _add_text(ET.SubElement(ET.SubElement(lst, q("text:list-item")), q("text:p")), item)
        else:
            raise ValueError(f"unknown block type {t!r}")
    _package(path, "text", "office:text", body, title)


def write_spreadsheet(path, sheets, title=None):
    """Write an .ods from [(sheet_name, rows)], rows being lists of
    str / int / float / bool / None."""
    body = ET.Element(q("office:spreadsheet"))
    for name, rows in sheets:
        table = ET.SubElement(body, q("table:table"), {q("table:name"): name})
        width = max((len(r) for r in rows), default=1)
        ET.SubElement(table, q("table:table-column"),
                      {q("table:number-columns-repeated"): str(max(width, 1))})
        for row in rows:
            row_el = ET.SubElement(table, q("table:table-row"))
            for value in row:
                cell = ET.SubElement(row_el, q("table:table-cell"))
                if value is None or value == "":
                    continue
                if isinstance(value, bool):
                    cell.set(q("office:value-type"), "boolean")
                    cell.set(q("office:boolean-value"), "true" if value else "false")
                    _add_text(ET.SubElement(cell, q("text:p")), "TRUE" if value else "FALSE")
                elif isinstance(value, (int, float)):
                    cell.set(q("office:value-type"), "float")
                    cell.set(q("office:value"), repr(float(value)) if isinstance(value, float) else str(value))
                    _add_text(ET.SubElement(cell, q("text:p")), _cell_text(float(value)))
                else:
                    cell.set(q("office:value-type"), "string")
                    for line in str(value).split("\n"):
                        _add_text(ET.SubElement(cell, q("text:p")), line)
            if not row:
                ET.SubElement(row_el, q("table:table-cell"))
    _package(path, "spreadsheet", "office:spreadsheet", body, title)


def document_as_text(doc):
    """Plain-text rendering of read_document() output (headings as #, lists as -)."""
    out = []
    if doc["kind"] == "text":
        for b in doc["blocks"]:
            if b["type"] == "heading":
                out.append("#" * min(b["level"], 6) + " " + b["text"])
            elif b["type"] == "paragraph":
                out.append(b["text"])
            elif b["type"] == "list_item":
                out.append("  " * (b["level"] - 1) + "- " + b["text"])
            elif b["type"] == "table":
                out.extend("| " + " | ".join(r) + " |" for r in b["rows"])
    elif doc["kind"] == "spreadsheet":
        for sheet in doc["sheets"]:
            out.append(f"## Sheet: {sheet['name']}")
            out.extend("\t".join(_cell_text(v) for v in row) for row in sheet["rows"])
    else:
        for page in doc["pages"]:
            out.append(f"## {page['name']}")
            out.extend(page["texts"])
    return "\n".join(out) + "\n"


__all__ = ["ODFError", "read_document", "write_text_document", "write_spreadsheet",
           "document_as_text", "NS", "q", "MIMETYPES"]
