# -*- coding: utf-8 -*-
"""生成 resources/icons/blank.ico —— 一枚"真正全透明"的多尺寸图标。

为什么需要这个脚本（而不是随便找个 blank.ico）
-------------------------------------------------------------------------------
ICO 里的每个图像 = 一张 32bpp 的 XOR 彩色位图 + 一张 1bpp 的 AND 掩码。
关键陷阱在 AND 掩码的**语义是反的**：

    AND 掩码 位 = 1  →  该像素**透明**（保留底下的原图标）
    AND 掩码 位 = 0  →  该像素**不透明**，用 XOR 彩色位图覆盖过去

网上流传的很多"空白图标"只把 XOR 位图刷成全 0（纯黑）、AND 掩码忘了填或填成 0，
结果走 `DrawIconEx(DI_NORMAL)` / `MaskBlt` 这条掩码合成路径时，
等于"用黑色位图整块盖住原图标" —— 表现就是**箭头位置一块黑，严重时整个图标变黑**。

本脚本因此对每个尺寸都保证：
    XOR  全 0x00          （BGRA 全零：颜色黑、alpha 透明）
    AND  全 0xFF          （每一位都是 1 = 全透明 → 掩码路径下也什么都不画）

尺寸清单
-------------------------------------------------------------------------------
用户指定：1 / 2 / 4 / 8 / 16 / 32 / 64 / 128 / 256
另外补齐 Windows 标准的 shell 小图标尺寸 20 / 24 / 40 / 48 / 96
（对应 125% / 150% / 250% / 300% 等 DPI 缩放；缺了这些尺寸时系统会去缩放
 相邻尺寸，某些缩放路径会产生伪影）。合起来 14 个尺寸，覆盖全部常见请求。

全部使用未压缩的 DIB（不采用 256x256 常见的 PNG 内嵌），
以兼容所有版本的图标加载路径；代价是文件约 470 KB（对 exe 体积无实质影响）。

用法：
    python tools/make_blank_ico.py            # 默认写到 resources/icons/blank.ico
    python tools/make_blank_ico.py <输出路径>
"""

import os
import struct
import sys

# 1/2/4/8 由用户指定；20/24/40/48/96 是 Windows 标准 shell 小图标尺寸，一并补齐。
SIZES = (1, 2, 4, 8, 16, 20, 24, 32, 40, 48, 64, 96, 128, 256)

ICONDIR_SIZE = 6
ICONDIR_ENTRY_SIZE = 16
BITMAPINFOHEADER_SIZE = 40


def build_entry_image(size):
    """返回 (BITMAPINFOHEADER 字节, 该图像的 XoR + AND 数据字节)。"""
    width = height = size

    xor_size = width * height * 4                      # 32bpp BGRA
    and_row_bytes = ((width + 31) // 32) * 4           # 1bpp，每行按 4 字节对齐
    and_size = and_row_bytes * height

    header = struct.pack(
        "<IiiHHIIiiII",
        BITMAPINFOHEADER_SIZE,   # biSize
        width,                   # biWidth
        height * 2,              # biHeight = XOR 高度 + AND 高度
        1,                       # biPlanes
        32,                      # biBitCount
        0,                       # biCompression = BI_RGB
        xor_size,                # biSizeImage
        0, 0,                    # 分辨率（0 = 未指定）
        0, 0,                    # biClrUsed / biClrImportant
    )

    xor_data = b"\x00" * xor_size                      # 全零：颜色黑 + alpha 透明
    and_data = b"\xFF" * and_size                      # 全 1：掩码语义下 = 全透明
    return header, xor_data, and_data


def build_ico(sizes=SIZES):
    images = []
    for size in sizes:
        header, xor_data, and_data = build_entry_image(size)
        images.append((size, header + xor_data + and_data))

    count = len(images)
    offset = ICONDIR_SIZE + ICONDIR_ENTRY_SIZE * count

    out = bytearray()
    out += struct.pack("<HHH", 0, 1, count)            # reserved / type=ICON / count

    for size, blob in images:
        dim = 0 if size >= 256 else size               # 256 在目录项里编码为 0
        out += struct.pack(
            "<BBBBHHII",
            dim, dim,        # bWidth  / bHeight
            0,               # bColorCount = 0（>= 256 色）
            0,               # bReserved
            1,               # wPlanes
            32,              # wBitCount
            len(blob),       # dwBytesInRes
            offset,          # dwImageOffset
        )
        offset += len(blob)

    for _, blob in images:
        out += blob

    return bytes(out)


def verify(blob, sizes=SIZES):
    """把生成结果解析回来，逐项确认 XOR 全 0、AND 全 1、结构自洽。"""
    reserved, ico_type, count = struct.unpack_from("<HHH", blob, 0)
    assert (reserved, ico_type, count) == (0, 1, len(sizes)), "ICONDIR 头不对"
    assert len(blob) >= ICONDIR_SIZE + ICONDIR_ENTRY_SIZE * count, "ICONDIR 被截断"

    pos = ICONDIR_SIZE
    expect_offset = ICONDIR_SIZE + ICONDIR_ENTRY_SIZE * count
    seen = []
    for i in range(count):
        w, h, cc, rsv, planes, bpp, nbytes, offs = struct.unpack_from("<BBBBHHII", blob, pos)
        pos += ICONDIR_ENTRY_SIZE
        width = w or 256
        height = h or 256
        seen.append(width)
        assert (cc, rsv, planes, bpp) == (0, 0, 1, 32), "第 %d 项目录字段不对" % i
        assert offs == expect_offset, "第 %d 项偏移应为 %d，实际 %d" % (i, expect_offset, offs)
        assert offs + nbytes <= len(blob), "第 %d 项数据越界" % i

        bh_size, bi_w, bi_h, bi_planes, bi_bpp = struct.unpack_from("<IiiHH", blob, offs)
        assert bh_size == BITMAPINFOHEADER_SIZE, "第 %d 项 biSize=%d" % (i, bh_size)
        assert (bi_w, bi_h, bi_planes, bi_bpp) == (width, height * 2, 1, 32), \
            "第 %d 项 BITMAPINFOHEADER 不对 (%d,%d,%d,%d)" % (i, bi_w, bi_h, bi_planes, bi_bpp)

        xor_size = width * height * 4
        and_size = ((width + 31) // 32) * 4 * height
        assert nbytes == BITMAPINFOHEADER_SIZE + xor_size + and_size, "第 %d 项长度不符" % i

        xor = blob[offs + BITMAPINFOHEADER_SIZE: offs + BITMAPINFOHEADER_SIZE + xor_size]
        andm = blob[offs + BITMAPINFOHEADER_SIZE + xor_size: offs + nbytes]
        assert not any(xor), "第 %d 项 XOR 位图不是全 0（会画出黑块）" % i
        assert all(b == 0xFF for b in andm), "第 %d 项 AND 掩码不是全 1（会画出黑块）" % i

        expect_offset = offs + nbytes

    assert expect_offset == len(blob), "文件尾部有多余字节"
    assert tuple(seen) == tuple(sizes), "尺寸列表不一致：%s" % (seen,)
    return True


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        root, "resources", "icons", "blank.ico")

    blob = build_ico()
    verify(blob)

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "wb") as fh:
        fh.write(blob)

    print("已生成 %s" % out_path)
    print("  尺寸 %d 个: %s" % (len(SIZES), " / ".join(str(s) for s in SIZES)))
    print("  大小 %d 字节 (%.1f KB)" % (len(blob), len(blob) / 1024.0))
    print("  自检通过: XOR 全 0x00, AND 全 0xFF, ICONDIR/偏移/长度 全部自洽")


if __name__ == "__main__":
    main()
