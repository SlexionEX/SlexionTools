#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SlexionTools 安装包打包器
=======================================================================
把「安装程序 exe」与「要安装的文件」合成**一个**可双击运行的安装包：

    SlexionToolsSetup.exe = [SlexionSetup.exe 的 PE 映像][归档][文件尾]

Windows 加载器忽略 PE 映像之后的附加数据，因此不需要额外 DLL、
不需要第三方压缩库——安装程序运行时读自己就能解包。

归档格式必须与 installer/src/sxpackage.cpp 逐字节一致（小端序）：

    归档头 32B : "SXPKG01\\0" | u32 版本 | u32 条目数 | u64 TOC长度 | u64 数据长度
    TOC 条目   : u32 路径长 | 路径(UTF-8) | u64 偏移 | u64 压缩后长 | u64 原始长 | u32 CRC32
    文件尾 32B : u64 归档偏移 | u64 归档长度 | u32 条目数 | u32 TOC-CRC32 | "SXPKGE1\\0"

压缩用 qCompress 的字节格式（4 字节**大端**原始长度 + zlib 流），
读取端 qUncompress 可直接解。

用法：
    python tools/make_installer_package.py \\
        --exe         build-installer/SlexionSetup.exe \\
        --payload     build-mingw/bin/Release \\
        --out         dist/setup/SlexionToolsSetup.exe \\
        --uninstaller build-installer/SlexionSetup.exe \\
        --exclude     translations
"""

import argparse
import os
import shutil
import struct
import sys
import zlib

ARCHIVE_MAGIC = b"SXPKG01\0"
FOOTER_MAGIC = b"SXPKGE1\0"
FORMAT_VERSION = 1

HEADER_SIZE = 32
FOOTER_SIZE = 32
ENTRY_FIXED = 28          # 偏移(8) + 压缩后(8) + 原始(8) + CRC(4)


def should_skip(rel, excludes):
    for pattern in excludes:
        p = pattern.strip()
        if not p:
            continue
        if p.startswith("*.") and rel.lower().endswith(p[1:].lower()):
            return True
        if rel == p or rel.startswith(p.rstrip("/") + "/"):
            return True
    return False


def collect_files(payload_dir, excludes, extra):
    files = []
    for root, _dirs, names in os.walk(payload_dir):
        for name in sorted(names):
            full = os.path.join(root, name)
            rel = os.path.relpath(full, payload_dir).replace(os.sep, "/")
            if should_skip(rel, excludes):
                print("  skip  %s" % rel)
                continue
            files.append((rel, full))

    for rel, full in extra:
        files = [f for f in files if f[0] != rel]
        files.append((rel, full))

    files.sort(key=lambda x: x[0])
    return files


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True, help="安装程序 exe（不带附加数据）")
    ap.add_argument("--payload", required=True, help="要安装的文件目录")
    ap.add_argument("--out", required=True, help="输出安装包路径")
    ap.add_argument("--uninstaller", help="卸载程序 exe（放进 payload 根目录，随安装写到目标目录）")
    ap.add_argument("--uninstaller-name", default="SlexionUninstall.exe")
    ap.add_argument("--exclude", action="append", default=[],
                    help="排除项：目录名、具体路径或 *.ext 通配，可重复")
    args = ap.parse_args()

    for path in (args.exe, args.payload):
        if not os.path.exists(path):
            print("not found: %s" % path)
            return 2

    extra = []
    if args.uninstaller:
        if not os.path.exists(args.uninstaller):
            print("uninstaller not found: %s" % args.uninstaller)
            return 2
        extra.append((args.uninstaller_name, args.uninstaller))

    print("payload : %s" % args.payload)
    files = collect_files(args.payload, args.exclude, extra)
    if not files:
        print("payload is empty")
        return 2
    print("files   : %d" % len(files))

    # ---- 逐文件压缩（qCompress 格式：大端原长 + zlib 流）----
    entries = []
    data = bytearray()
    raw_total = 0
    for rel, full in files:
        with open(full, "rb") as f:
            raw = f.read()
        packed = struct.pack(">I", len(raw)) + zlib.compress(raw, 9)
        entries.append({
            "rel": rel,
            "rel_offset": len(data),
            "packed": len(packed),
            "raw": len(raw),
            "crc": zlib.crc32(raw) & 0xFFFFFFFF,
        })
        data += packed
        raw_total += len(raw)

    # ---- TOC 长度先算出来，才能确定数据区绝对起点 ----
    toc_size = sum(4 + len(e["rel"].encode("utf-8")) + ENTRY_FIXED for e in entries)

    os.makedirs(os.path.dirname(os.path.abspath(args.out)) or ".", exist_ok=True)
    shutil.copyfile(args.exe, args.out)

    base = os.path.getsize(args.out)                 # 归档起点 = PE 映像长度
    data_start = base + HEADER_SIZE + toc_size

    toc = bytearray()
    for e in entries:
        path_bytes = e["rel"].encode("utf-8")
        toc += struct.pack("<I", len(path_bytes)) + path_bytes
        toc += struct.pack("<QQQI",
                           data_start + e["rel_offset"],
                           e["packed"],
                           e["raw"],
                           e["crc"])
    assert len(toc) == toc_size, (len(toc), toc_size)

    header = ARCHIVE_MAGIC + struct.pack("<IIQQ",
                                         FORMAT_VERSION,
                                         len(entries),
                                         toc_size,
                                         len(data))
    footer = struct.pack("<QQII",
                         base,
                         HEADER_SIZE + toc_size + len(data),
                         len(entries),
                         zlib.crc32(bytes(toc)) & 0xFFFFFFFF) + FOOTER_MAGIC

    with open(args.out, "r+b") as f:
        f.seek(base)
        f.write(header)
        f.write(toc)
        f.write(data)
        f.write(footer)

    total = os.path.getsize(args.out)
    print("raw     : %.1f MB" % (raw_total / 1048576.0))
    print("archive : %.1f MB  (%.0f%%)"
          % (total / 1048576.0, 100.0 * total / max(1, raw_total + base)))
    print("output  : %s" % args.out)
    print("verify  : \"%s\" --silent --dir <测试目录>" % args.out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
