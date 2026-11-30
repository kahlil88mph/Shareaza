#!/usr/bin/env python3
"""Turns the resources the engine uses into C++ (rc.exe does this on Windows).

Reads shareaza/Shareaza.rc and Res/Shareaza.rc2 with the IDs from
resource.h, and writes one C++ file holding:

  - the string table (every STRINGTABLE entry), sorted by ID;
  - the HTML, XSL and GZIP resources and the PNG images, as bytes. A GZIP
    resource names Res/<file>.gz, which the Windows build makes with 7-Zip;
    here the .gz is made from <file> with Python's gzip, so the engine's own
    code ungzips it as on Windows. Text gets CRLF line ends, as a Windows
    checkout has;
  - the main icon (IDR_MAINFRAME) as an .ico file, which is what the web
    remote's /favicon.ico is (Windows rebuilds it from the icon resources).

The .rc file is read as UTF-8, which is what it holds, although it declares
code page 1252.

  rc2res.py <shareaza dir> <output.cpp> [--depfile <file.d>]
"""

import gzip
import os
import re
import sys

EMBED_TYPES = ("HTML", "XSL", "GZIP", "PNG")
MFC_COMMANDS = ("ID_WINDOW_ARRANGE", "ID_WINDOW_CASCADE", "ID_WINDOW_TILE_HORZ", "ID_WINDOW_TILE_VERT",
                "ID_NEXT_PANE", "ID_PREV_PANE")


# A Windows checkout has CRLF line ends (.gitattributes: text=auto), and
# rc.exe embeds the files as they are: the first line of an HTML resource is
# the HTTP status line, which must end with CRLF.
TEXT_TYPES = ("HTML", "XSL")


def crlf(data):
    return data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")


def read_ids(path):
    ids = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            m = re.match(r"\s*#define\s+(\w+)\s+(0[xX][0-9a-fA-F]+|\d+)\b", line)
            if m:
                ids[m.group(1)] = int(m.group(2), 0)
    return ids


def unescape(body):
    """The text of an .rc string literal (without its quotes)."""
    out = []
    i = 0
    while i < len(body):
        c = body[i]
        if c == '"' and body[i + 1:i + 2] == '"':
            out.append('"')
            i += 2
        elif c == "\\" and i + 1 < len(body):
            n = body[i + 1]
            simple = {"n": "\n", "t": "\t", "r": "\r", "a": "\a", "\\": "\\", '"': '"'}
            if n in simple:
                out.append(simple[n])
                i += 2
            elif n in "xX":
                m = re.match(r"[0-9a-fA-F]{1,4}", body[i + 2:])
                out.append(chr(int(m.group(0), 16)) if m else "x")
                i += 2 + (len(m.group(0)) if m else 0)
            elif n in "01234567":
                m = re.match(r"[0-7]{1,3}", body[i + 1:])
                out.append(chr(int(m.group(0), 8)))
                i += 1 + len(m.group(0))
            else:
                out.append(n)
                i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


STRING = r'"((?:[^"]|"")*)"'


def read_strings(text, ids, errors):
    strings = {}
    for block in re.finditer(r"^STRINGTABLE\b.*?^BEGIN\s*$(.*?)^END\s*$", text, re.S | re.M):
        for m in re.finditer(r"(\w+)\s*,?\s*" + STRING, block.group(1)):
            name, body = m.group(1), m.group(2)
            nid = int(name, 0) if name[0].isdigit() else ids.get(name)
            if nid is None and (name.startswith("AFX_IDS_") or name in MFC_COMMANDS):
                continue	# MFC's frame-window strings (afxres.h): no window here
            if nid is None:
                errors.append("string %s: no ID in resource.h" % name)
                continue
            strings[nid] = unescape(body)
    return strings


def read_files(text, ids, errors):
    """(ID, type, file) of each embedded resource."""
    files = []
    for m in re.finditer(r"^(\w+)\s+(\w+)\s+\"([^\"]+)\"\s*$", text, re.M):
        name, kind, path = m.groups()
        if kind not in EMBED_TYPES and not (kind == "ICON" and name == "IDR_MAINFRAME"):
            continue
        nid = ids.get(name)
        if nid is None:
            errors.append("%s %s: no ID in resource.h" % (kind, name))
            continue
        files.append((nid, "ICOFILE" if kind == "ICON" else kind, path.replace("\\\\", "/")))
    return files


def wide_literal(s):
    out = ['L"']
    for ch in s:
        o = ord(ch)
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        elif ch == "?":
            out.append("\\?")		# no trigraphs
        elif 0x20 <= o < 0x7F:
            out.append(ch)
        elif o < 0x80:
            out.append("\\%03o" % o)
        elif o > 0xFFFF:
            out.append("\\U%08X" % o)
        else:
            out.append("\\u%04X" % o)
    out.append('"')
    return "".join(out)


def main(argv):
    if len(argv) not in (3, 5) or (len(argv) == 5 and argv[3] != "--depfile"):
        sys.exit(__doc__)
    src, output = argv[1], argv[2]
    ids = read_ids(os.path.join(src, "resource.h"))
    sources = [os.path.join(src, "Shareaza.rc"), os.path.join(src, "Res", "Shareaza.rc2")]
    text = ""
    for path in sources:
        with open(path, encoding="utf-8", errors="replace") as f:
            text += f.read().replace("\r\n", "\n") + "\n"

    errors = []
    strings = read_strings(text, ids, errors)
    files = read_files(text, ids, errors)
    if errors:
        sys.exit("\n".join(errors))

    blobs = []
    inputs = list(sources) + [os.path.join(src, "resource.h")]
    for nid, kind, rel in sorted(files):
        path = os.path.join(src, rel)
        if kind == "GZIP":
            plain = path[:-3] if path.endswith(".gz") else path
            inputs.append(plain)
            with open(plain, "rb") as f:
                data = gzip.compress(crlf(f.read()), mtime=0)
        else:
            inputs.append(path)
            with open(path, "rb") as f:
                data = f.read()
            if kind in TEXT_TYPES:
                data = crlf(data)
        blobs.append((nid, kind, rel, data))

    lines = [
        "// Generated by linux/tools/rc2res.py from Shareaza.rc and Res/Shareaza.rc2. Do not edit.",
        '#include "ResourcesLinux.h"',
        "",
        "namespace LinuxResources {",
        "",
        "const StringEntry Strings[] = {",
    ]
    for nid in sorted(strings):
        lines.append("\t{ %d, %s }," % (nid, wide_literal(strings[nid])))
    lines += ["};", "const size_t StringCount = sizeof( Strings ) / sizeof( Strings[ 0 ] );", ""]
    for i, (nid, kind, rel, data) in enumerate(blobs):
        lines.append("// %s %s" % (kind, rel))
        lines.append("static const unsigned char Blob%d[] = {" % i)
        for j in range(0, len(data), 24):
            lines.append("\t" + ",".join(str(b) for b in data[j:j + 24]) + ",")
        lines.append("};")
    lines.append("")
    lines.append("const BlobEntry Blobs[] = {")
    for i, (nid, kind, rel, data) in enumerate(blobs):
        lines.append('\t{ %d, "%s", Blob%d, sizeof( Blob%d ) },' % (nid, kind, i, i))
    lines += ["};", "const size_t BlobCount = sizeof( Blobs ) / sizeof( Blobs[ 0 ] );", "", "} // namespace LinuxResources", ""]

    content = "\n".join(lines)
    old = None
    if os.path.exists(output):
        with open(output, encoding="utf-8") as f:
            old = f.read()
    if old != content:
        with open(output, "w", encoding="utf-8") as f:
            f.write(content)
    if len(argv) == 5:
        with open(argv[4], "w", encoding="utf-8") as f:
            f.write("%s: %s\n" % (output.replace(" ", "\\ "), " ".join(p.replace(" ", "\\ ") for p in inputs)))
    print("rc2res: %d strings, %d files" % (len(strings), len(blobs)))


if __name__ == "__main__":
    main(sys.argv)
