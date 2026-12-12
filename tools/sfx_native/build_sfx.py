#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SlexionTools 单文件安装包构建脚本 —— 最小 Win32 解压壳 + 尾部追加载荷

交付物是**唯一一个 exe**，布局与 D:\\Project\\Chromium\\dist 的自解压完全一致：

    [ stub 映像 ][ 载荷 blob ][ 32 字节 trailer ]

trailer（文件最后 32 字节，小端）：
    @+0   b"SXOVERL1"
    @+8   u64  blob 偏移（= stub 长度）
    @+16  u64  blob 长度
    @+24  b"SXOVERLN"

壳在运行期用 GetModuleFileNameW 打开自身、读尾部 trailer 定位 blob，
因此**不需要资源段、不需要任何外部 .cab / .dll / 数据文件**，
exe 改名、移动、从任意目录双击都能自洽。

压缩与解压都走 Windows 自带的 ntdll!RtlCompressBuffer / RtlDecompressBufferEx
（WIM / CompactOS 的 XPRESS-Huffman）：
  · 构建期用 ctypes 调 RtlCompressBuffer
  · 运行期壳调 RtlDecompressBufferEx
两侧是同一套系统 API，互操作性由系统保证；壳里没有一行自写解码器。

用法: python build_sfx.py            （全量：重压载荷 + 重编壳 + 组装）
      SKIP_PAYLOAD=1 python build_sfx.py   （复用已有载荷，只重编壳）
输出: D:\\Project\\SlexionTools\\dist\\SlexionTools_0.3.0_x64_Setup.exe
"""

import ctypes
import os
import struct
import subprocess
import zlib

MINGW = os.environ.get("SFX_MINGW") or r"Z:\Qt\Tools\mingw1310_64\bin"
SRC   = r"D:\Project\SlexionTools\dist\setup"
HERE  = os.path.dirname(os.path.abspath(__file__))
WORK  = os.path.join(HERE, "_build")
# 版本号只在文件名里出现，允许用 SFX_OUT 覆盖（发布新版本时不用改代码）
OUT   = os.environ.get("SFX_OUT") or r"D:\Project\SlexionTools\dist\SlexionTools_0.4.0_x64_Setup.exe"

MAGIC        = b"SXPKG5\x00\x00"
TRAILER_MAGIC = b"SXOVERL1"
TRAILER_END   = b"SXOVERLN"
TRAILER_SIZE  = 32
PAYLOAD      = os.path.join(WORK, "payload.bin")
FORMAT       = 4          # COMPRESSION_FORMAT_XPRESS_HUFF（比 XPRESS 再多约 10% 压缩率）


# ---------------------------------------------------------------- ntdll 压缩

ntdll = ctypes.WinDLL("ntdll")
PLONG = ctypes.POINTER(ctypes.c_ulong)
ntdll.RtlGetCompressionWorkSpaceSize.argtypes = [ctypes.c_ushort, PLONG, PLONG]
ntdll.RtlGetCompressionWorkSpaceSize.restype = ctypes.c_long
ntdll.RtlCompressBuffer.argtypes = [ctypes.c_ushort, ctypes.c_char_p, ctypes.c_ulong,
                                    ctypes.c_char_p, ctypes.c_ulong, ctypes.c_ulong,
                                    PLONG, ctypes.c_char_p]
ntdll.RtlCompressBuffer.restype = ctypes.c_long
ntdll.RtlDecompressBufferEx.argtypes = [ctypes.c_ushort, ctypes.c_char_p, ctypes.c_ulong,
                                        ctypes.c_char_p, ctypes.c_ulong, PLONG,
                                        ctypes.c_char_p]
ntdll.RtlDecompressBufferEx.restype = ctypes.c_long

_WS = {}


def _workspace(fmt):
    if fmt not in _WS:
        cb = ctypes.c_ulong(0)
        db = ctypes.c_ulong(0)
        st = ntdll.RtlGetCompressionWorkSpaceSize(fmt, ctypes.byref(cb), ctypes.byref(db))
        if st != 0:
            raise OSError("RtlGetCompressionWorkSpaceSize 0x%08x" % (st & 0xFFFFFFFF))
        _WS[fmt] = (cb.value, db.value)
    return _WS[fmt]


def compress(data, fmt=FORMAT):
    """压缩到独立缓冲区；STATUS_BUFFER_TOO_SMALL(0xC0000023) 时翻倍重试。
       注意：XPRESS 系列对「已压缩数据」可能膨胀，输出缓冲不能只加固定小量。"""
    cb, _db = _workspace(fmt)
    ws = ctypes.create_string_buffer(cb)
    cap = len(data) + len(data) // 8 + (1 << 20)
    while True:
        dst = ctypes.create_string_buffer(cap)
        got = ctypes.c_ulong(0)
        st = ntdll.RtlCompressBuffer(fmt, data, len(data), dst, cap,
                                     4096, ctypes.byref(got), ws)
        if st == 0:
            return dst.raw[:got.value]
        if (st & 0xFFFFFFFF) == 0xC0000023:
            cap *= 2
            continue
        raise OSError("RtlCompressBuffer 0x%08x" % (st & 0xFFFFFFFF))


def decompress(blob, raw_len, fmt=FORMAT):
    """XPRESS_HUFF 必须走 Ex 入口（普通 RtlDecompressBuffer 返回 0xC00000E8）"""
    _cb, db = _workspace(fmt)
    dst = ctypes.create_string_buffer(raw_len if raw_len else 1)
    ws = ctypes.create_string_buffer(max(db, 4096))
    got = ctypes.c_ulong(0)
    st = ntdll.RtlDecompressBufferEx(fmt, dst, raw_len, blob, len(blob),
                                     ctypes.byref(got), ws)
    if st != 0:
        raise OSError("RtlDecompressBufferEx 0x%08x" % (st & 0xFFFFFFFF))
    if got.value != raw_len:
        raise OSError("解压长度不符 %d != %d" % (got.value, raw_len))
    return dst.raw[:got.value]


# ---------------------------------------------------------------- 杂项

def run(cmd):
    print("$", " ".join(cmd))
    p = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    if p.stdout.strip():
        print(p.stdout.strip())
    if p.returncode != 0:
        print("STDERR:", p.stderr.strip())
        raise SystemExit("命令失败 rc=%d" % p.returncode)
    return p.stdout


def collect(root):
    items = []
    for dirpath, _dirnames, filenames in os.walk(root):
        for fn in filenames:
            full = os.path.join(dirpath, fn)
            items.append(os.path.relpath(full, root).replace(os.sep, "/"))
    items.sort()
    return items


def build_payload(files):
    """header + 表 + 各文件 XPRESS 块"""
    table = bytearray()
    blobs = []
    raw_total = 0
    comp_total = 0

    for rel in files:
        with open(os.path.join(SRC, rel), "rb") as f:
            data = f.read()
        blob = compress(data)
        # 逐文件立刻验证，别等运行期才发现压坏了
        if decompress(blob, len(data)) != data:
            raise SystemExit("压缩往返校验失败: " + rel)

        name = rel.encode("utf-8")
        table += struct.pack("<H", len(name)) + name
        table += struct.pack("<III", len(data), len(blob), zlib.crc32(data) & 0xFFFFFFFF)
        blobs.append(blob)
        raw_total += len(data)
        comp_total += len(blob)

    data_off = 24 + len(table)
    table_crc = zlib.crc32(bytes(table)) & 0xFFFFFFFF
    header = MAGIC + struct.pack("<IIII", len(files), data_off, table_crc, FORMAT)
    payload = header + bytes(table) + b"".join(blobs)
    assert len(payload) == data_off + comp_total
    return payload, raw_total, comp_total, data_off


def verify_payload(payload, files):
    assert payload[:6] == MAGIC[:6]
    count, data_off, table_crc, fmt = struct.unpack("<IIII", payload[8:24])
    assert count == len(files), "文件数不符"
    assert fmt == FORMAT, "压缩格式字段不符"
    assert zlib.crc32(payload[24:data_off]) & 0xFFFFFFFF == table_crc, "表区 CRC 不符"

    pos, off = 24, data_off
    for rel in files:
        (nlen,) = struct.unpack("<H", payload[pos:pos + 2])
        pos += 2
        name = payload[pos:pos + nlen].decode("utf-8")
        pos += nlen
        raw_size, comp_size, crc = struct.unpack("<III", payload[pos:pos + 12])
        pos += 12
        assert name == rel, "条目顺序错乱: %s != %s" % (name, rel)
        out = decompress(payload[off:off + comp_size], raw_size)
        assert zlib.crc32(out) & 0xFFFFFFFF == crc, "CRC 不符: " + rel
        with open(os.path.join(SRC, rel), "rb") as f:
            assert f.read() == out, "内容不符: " + rel
        off += comp_size
    assert off == len(payload), "尾部有多余字节"


def build_stub(stage_path):
    """只编壳（图标/版本/清单 + 代码），输出到 _build，绝不动交付路径"""
    gcc     = os.path.join(MINGW, "gcc.exe")
    windres = os.path.join(MINGW, "windres.exe")
    res_o   = os.path.join(WORK, "stub_res.o")

    run([windres, "-I", HERE, os.path.join(HERE, "stub.rc"), "-O", "coff", "-o", res_o])
    run([gcc, "-O2", "-s", "-municode", "-mwindows",
         os.path.join(HERE, "stub.c"), res_o, "-o", stage_path,
         "-lcomctl32", "-lshell32", "-luser32", "-lgdi32"])


def assemble(stub_path, payload_path, out_path):
    """[stub][blob][trailer] —— 与 Chromium/dist/sfx_pack.py 同一布局"""
    with open(stub_path, "rb") as f:
        stub = f.read()
    with open(payload_path, "rb") as f:
        blob = f.read()

    trailer = (TRAILER_MAGIC
               + struct.pack("<QQ", len(stub), len(blob))
               + TRAILER_END)
    assert len(trailer) == TRAILER_SIZE

    tmp = out_path + ".part"
    with open(tmp, "wb") as out:
        out.write(stub)
        out.write(blob)
        out.write(trailer)
    os.replace(tmp, out_path)
    return len(stub), len(blob)


def verify_final(path, payload):
    """从成品尾部反解 trailer，逐字节比对载荷 —— 别只看 magic 在不在"""
    with open(path, "rb") as f:
        data = f.read()
    assert len(data) > TRAILER_SIZE, "成品过小"
    tr = data[-TRAILER_SIZE:]
    assert tr[:8] == TRAILER_MAGIC, "trailer 头不符"
    assert tr[24:] == TRAILER_END, "trailer 尾不符"
    off, size = struct.unpack("<QQ", tr[8:24])
    assert off + size + TRAILER_SIZE == len(data), "trailer 偏移与文件长度不自洽"
    assert data[off:off + size] == payload, "尾部载荷与 payload.bin 不一致"
    return off, size


def main():
    if not os.path.isdir(SRC):
        raise SystemExit("源目录不存在: " + SRC)
    os.makedirs(WORK, exist_ok=True)

    skip = os.environ.get("SKIP_PAYLOAD") == "1" and os.path.isfile(PAYLOAD)
    if skip:
        with open(PAYLOAD, "rb") as f:
            payload = f.read()
        print("复用已有载荷 _build/payload.bin: %.2f MB" % (len(payload) / 1048576.0))
        files = collect(SRC)
    else:
        files = collect(SRC)
        print("待打包 %d 个文件" % len(files))
        payload, raw_total, comp_total, data_off = build_payload(files)
        with open(PAYLOAD, "wb") as f:
            f.write(payload)
        print("载荷: 原始 %.2f MB -> 压缩 %.2f MB（%.1f%%），表区 %d 字节"
              % (raw_total / 1048576.0, comp_total / 1048576.0,
                 comp_total * 100.0 / raw_total, data_off - 24))

    verify_payload(payload, files)
    print("载荷自校验通过（逐文件解压 + CRC + 字节比对）")

    stage = os.path.join(WORK, "stub_stage.exe")
    build_stub(stage)
    stub_size = os.path.getsize(stage)
    print("壳: %.1f KB" % (stub_size / 1024.0))

    stub_len, blob_len = assemble(stage, PAYLOAD, OUT)
    size = os.path.getsize(OUT)
    print("")
    print("产物: %s" % OUT)
    print("大小: %.2f MB (%d 字节)  = 壳 %d + 载荷 %d + trailer %d"
          % (size / 1048576.0, size, stub_len, blob_len, TRAILER_SIZE))

    off, blob = verify_final(OUT, payload)
    print("成品自检通过：trailer 自洽，尾部 %d 字节载荷与 _build/payload.bin 逐字节相等"
          % blob)
    assert os.path.getsize(OUT) - stub_len == blob + TRAILER_SIZE


if __name__ == "__main__":
    main()
