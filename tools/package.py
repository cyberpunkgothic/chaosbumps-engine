#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 cyberpunkgothic.  Part of ChaosBumps Engine; see LICENSE.
"""Make what people get, from the built programs: package.py
  build/ChaosBumps Engine 1.0.1/     the folder (files are replaced; a Games folder in it is left alone)
  ChaosBumpsEngine-1.0.1.zip         the same, zipped (never with games), in the project's root
  ChaosBumpsEngine-1.0.1-source.zip  the committed source, as the GPL asks
package.py --manual OUT.html         just the manual (for tools/release/linux.sh and macos.sh)"""
import html
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

VERSION = "1.0.1"
ROOT = Path(__file__).resolve().parent.parent
NAME = f"ChaosBumps Engine {VERSION}"
STYLE = """body{max-width:44em;margin:2em auto;padding:0 1em;font:16px/1.5 Verdana,Tahoma,sans-serif;color:#111;background:#fff}
h1,h2{color:#000080}h1{border-bottom:4px solid #000080}h2{margin-top:2em;border-bottom:1px solid #808080}
table{border-collapse:collapse;margin:1em 0}th,td{border:1px solid #808080;padding:.3em .7em;text-align:left;vertical-align:top}
th{background:#c0c0c0}code{background:#eee;padding:0 .2em}li{margin:.2em 0}"""


def inline(s):
    s = html.escape(s, quote=False)
    s = re.sub(r"`([^`]+)`", r"<code>\1</code>", s)
    return re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", s)


def manual(md):
    """The Markdown that MANUAL.md uses: headings, paragraphs, tables, and lists (one level inside another)."""
    out, lists, lines = [], [], md.splitlines()

    def close(depth):
        while len(lists) > depth:
            out.append(f"</li></{lists.pop()}>")

    table = False
    for line in lines:
        m = re.match(r"( *)(-|\d+\.) (.*)", line)
        if table and not line.startswith("|"):
            out.append("</table>")
            table = False
        if m:
            depth = 2 if len(m[1]) >= 4 else 1
            kind = "ul" if m[2] == "-" else "ol"
            if len(lists) >= depth:
                close(depth)
                out.append("</li>")
            else:
                lists.append(kind)
                out.append(f"<{kind}>")
            out.append(f"<li>{inline(m[3])}")
            continue
        if not line.strip():
            continue
        close(0)
        if line.startswith("|"):
            cells = [c.strip() for c in line.strip("|").split("|")]
            if all(re.fullmatch(r"-+", c) for c in cells):
                continue
            tag = "td" if table else "th"
            if not table:
                out.append("<table>")
                table = True
            out.append("<tr>" + "".join(f"<{tag}>{inline(c)}</{tag}>" for c in cells) + "</tr>")
        elif h := re.match(r"(#+) (.*)", line):
            out.append(f"<h{len(h[1])}>{inline(h[2])}</h{len(h[1])}>")
        else:
            out.append(f"<p>{inline(line)}</p>")
    close(0)
    if table:
        out.append("</table>")
    return (f'<!DOCTYPE html>\n<html lang="en-GB">\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width">\n'
            f"<title>{NAME}</title>\n<style>{STYLE}</style>\n" + "\n".join(out) + "\n</html>\n")


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--manual":
        Path(sys.argv[2]).write_text(manual((ROOT / "MANUAL.md").read_text("utf-8")), "utf-8", newline="\n")
        return
    if len(sys.argv) > 1:
        sys.exit(__doc__)
    files = {
        "ChaosBumpsEngine.exe": "build/ChaosBumpsEngine.exe",
        "bin/chaosbumps.exe": "build/chaosbumps.exe",
        "bin/SDL3.dll": "third_party/SDL3/lib/x64/SDL3.dll",
        "bin/cihost.exe": "build/x86/cihost.exe",
        "bin/muhost.exe": "build/x86/muhost.exe",
        "bin/sshost.exe": "build/x86/sshost.exe",
        "Licences/ChaosBumps Engine (GPL 2).txt": "LICENSE",
        "Licences/FFmpeg (LGPL 2.1).txt": "src/core/ffmpeg/COPYING.LGPLv2.1",
        "Licences/SDL 3 (zlib).txt": "third_party/SDL3/LICENSE.txt",
    }
    newest = max(p.stat().st_mtime for p in (ROOT / "src").rglob("*") if p.is_file() and "tools" not in p.parts)
    for to, name in files.items():
        if name.startswith("build/") and (ROOT / name).stat().st_mtime < newest:
            print(f"note: {name} is older than some of the source; was everything rebuilt?")
    folder = ROOT / "build" / NAME
    for to, name in files.items():
        (folder / to).parent.mkdir(parents=True, exist_ok=True)
        if name.startswith(("LICENSE", "src", "third_party/SDL3/LICENSE")):     # text: Windows line ends
            (folder / to).write_text((ROOT / name).read_text("utf-8"), "utf-8", newline="\r\n")
        else:
            shutil.copy2(ROOT / name, folder / to)
    (folder / "Manual.html").write_text(manual((ROOT / "MANUAL.md").read_text("utf-8")), "utf-8", newline="\r\n")
    out = ROOT / f"ChaosBumpsEngine-{VERSION}.zip"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for to in sorted([*files, "Manual.html"]):
            z.write(folder / to, f"{NAME}/{to}")
    source = ROOT / f"ChaosBumpsEngine-{VERSION}-source.zip"
    subprocess.check_call(["git", "archive", "--format=zip", f"--prefix=ChaosBumpsEngine-{VERSION}-source/", "-o", str(source), "HEAD"], cwd=ROOT)
    for p in (folder, out, source):
        print(p, "" if p.is_dir() else f"{p.stat().st_size:,} bytes")


main()
