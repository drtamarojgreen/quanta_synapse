#!/usr/bin/env python3
"""Write a minimal valid Writer document (.odt) using only the standard library.
Usage: python3 write_minimal_odt.py out.odt"""
import sys
import zipfile
from xml.sax.saxutils import escape

MIMETYPE = "application/vnd.oasis.opendocument.text"
CONTENT = """<?xml version="1.0" encoding="UTF-8"?>
<office:document-content xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
    xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" office:version="1.3">
  <office:body><office:text>
    <text:h text:outline-level="1">{title}</text:h>
    <text:p>{body}</text:p>
  </office:text></office:body>
</office:document-content>
"""
MANIFEST = """<?xml version="1.0" encoding="UTF-8"?>
<manifest:manifest xmlns:manifest="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0" manifest:version="1.3">
  <manifest:file-entry manifest:full-path="/" manifest:version="1.3" manifest:media-type="{mt}"/>
  <manifest:file-entry manifest:full-path="content.xml" manifest:media-type="text/xml"/>
</manifest:manifest>
"""

with zipfile.ZipFile(sys.argv[1], "w") as zf:
    # The mimetype must be the first entry and stored uncompressed.
    zf.writestr(zipfile.ZipInfo("mimetype"), MIMETYPE, compress_type=zipfile.ZIP_STORED)
    zf.writestr("content.xml", CONTENT.format(title=escape("Rules"), body=escape("Keep <tags> & quotes")),
                compress_type=zipfile.ZIP_DEFLATED)
    zf.writestr("META-INF/manifest.xml", MANIFEST.format(mt=MIMETYPE), compress_type=zipfile.ZIP_DEFLATED)
