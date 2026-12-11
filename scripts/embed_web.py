#!/usr/bin/env python3
"""Embed web/index.html into tools/ggweb_page.h (run after editing the page)."""
from pathlib import Path
root = Path(__file__).resolve().parent.parent
html = (root / "web" / "index.html").read_bytes()
lines = []
for i in range(0, len(html), 16):
    lines.append("    " + ", ".join(f"0x{b:02x}" for b in html[i:i + 16]) + ",")
(root / "tools" / "ggweb_page.h").write_text(
    "/* GENERATED from web/index.html by scripts/embed_web.py - do not edit */\n"
    "static const char ggweb_page[] = {\n" + "\n".join(lines) + "\n    0x00\n};\n",
    encoding="utf-8")
print(f"embedded {len(html)} bytes")
