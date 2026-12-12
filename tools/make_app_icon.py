#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SlexionTools 图标生成器
=======================================================================
把 AI 生成的主图（1024x1024，右下角带水印）处理成可用的应用图标：

  1. 裁掉右下角水印区域 —— 靠"裁切"而不是"涂抹"，不引入糊状色块；
  2. 以符号实际重心重新居中，得到干净的正方形母版；
  3. 导出多尺寸 ICO（16/20/24/32/40/48/64/96/128/256）；
  4. 小尺寸额外做一次锐化 —— 霓虹外发光降采样后会糊成一团，
     不锐化的话 16/24 px 就看不出是 "S"；
  5. 另出一份"透明版"（alpha 由亮度推导），供安装程序界面叠加在深色底上，
     避免图标自带方块底色与界面渐变打架。

用法（在项目根目录）：
    python tools/make_app_icon.py <源图.png>
"""

import os
import struct
import sys

from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ICON_DIR = os.path.join(ROOT, "resources", "icons")
INSTALLER_ICON_DIR = os.path.join(ROOT, "installer", "resources")

# 不该写死裁切框：AI 出的图每次位置都略有偏移，写死框会把外框四角切掉。
# 改为「屏蔽水印 → 按亮度算包围盒 → 加固定留白」，这样换源图也不会出错。
WATERMARK_BOX_RATIO = (0.85, 0.89, 1.0, 1.0)   # 右下角，按比例
LUMA_THRESHOLD = 14                            # 外框是暗线（峰值亮度约 20、边缘 12~16）；
                                               # 阈值 26 只剩发光本体，8 会把渐变压暗处也算进来
PADDING_RATIO = 0.09                           # 四边留白，占内容边长的比例

ICO_SIZES = [256, 128, 96, 64, 48, 40, 32, 24, 20, 16]
# 小于该尺寸需要先"去光晕"：霓虹外发光降采样后会把笔画糊成一团青色，
# 直接缩会在 16/24 px 变成一块看不出形状的色斑。
DEGLOW_BELOW = 48
DEGLOW_FLOOR = 46           # 低于此亮度一律压成纯背景（外框暗线也会一并消失，小尺寸本就无法辨认）


def make_master(src_path: str) -> Image.Image:
    im = Image.open(src_path).convert("RGB")
    w, h = im.size

    # 1) 先用水印同色块盖住右下角，否则它会把包围盒撑到画布边缘。
    #    采样点取左上角的纯背景色，比写死某个 RGB 更稳。
    bg = im.getpixel((6, 6))
    x0, y0, x1, y1 = WATERMARK_BOX_RATIO
    im.paste(bg, (int(w * x0), int(h * y0), int(w * x1), int(h * y1)))

    # 2) 亮度包围盒：外框是暗线（亮度 ~15），阈值必须压到很低才含得进去。
    luma = im.convert("L").point(lambda v: 255 if v > LUMA_THRESHOLD else 0)
    box = luma.getbbox()
    if box is None:
        raise SystemExit("源图里找不到任何内容（全黑？）")
    left, top, right, bottom = box

    # 3) 取正方形并补留白，保证内容绝对居中
    side = max(right - left, bottom - top)
    side = int(side * (1.0 + PADDING_RATIO * 2))
    cx, cy = (left + right) // 2, (top + bottom) // 2
    half = side // 2
    canvas = Image.new("RGB", (side, side), bg)
    canvas.paste(im, (-(cx - half), -(cy - half)))

    return canvas.resize((1024, 1024), Image.LANCZOS)


def _deglow(master: Image.Image) -> Image.Image:
    """压掉外发光雾，只留笔画本体的亮部（供小尺寸使用）。"""
    import numpy as np

    a = np.asarray(master.convert("RGB"), dtype=np.float32)
    scale = 255.0 / (255.0 - DEGLOW_FLOOR)
    a = np.clip((a - DEGLOW_FLOOR) * scale, 0, 255)
    return Image.fromarray(a.astype("uint8"), "RGB")


def resized(master: Image.Image, size: int) -> Image.Image:
    """按目标尺寸降采样。

    小尺寸走「去光晕 + 锐化」：笔画保持锐利、外发光收掉，
    代价是暗色芯片外框在 16/24 px 上会消失 —— 那个尺寸下它本来就是噪点。
    """
    if size < DEGLOW_BELOW:
        src = _deglow(master)
        small = src.resize((size, size), Image.LANCZOS)
        return small.filter(
            ImageFilter.UnsharpMask(radius=0.8, percent=150, threshold=1)
        )
    return master.resize((size, size), Image.LANCZOS)


def to_transparent(master: Image.Image) -> Image.Image:
    """深底霓虹图 → 透明底。

    对"亮色发光体 + 近黑底"这类图，alpha 取亮度、RGB 取原色近似即可：
    合成到任意深色背景上时，观感与母版几乎一致，而方块底不再可见。
    """
    rgb = master.convert("RGB")
    alpha = rgb.convert("L").point(lambda v: 0 if v < 10 else min(255, int(v * 1.9)))
    out = rgb.convert("RGBA")
    out.putalpha(alpha)
    return out


def _bmp_frame(img: Image.Image) -> bytes:
    """把一帧打包成 ICO 里的 BMP/DIB 结构（32bpp BGRA + 1bpp AND 掩码）。

    ⚠ 这一步不能用 Pillow 的 `Image.save(format="ICO")`：它会把**所有**尺寸都写成
      PNG 压缩帧，而 Win32 的 `DrawIconEx` / `LoadImage` 对 PNG 帧只保证支持 256，
      小尺寸会画不出来（实测 16px 直接是空白）。资源管理器里就会看到"没有图标"。
      因此这里手工写：≤128 用 BMP 帧，仅 256 保留 PNG（体积小且被明确支持）。
    """
    img = img.convert("RGBA")
    w, h = img.size
    px = img.tobytes()                       # 上到下、RGBA

    # XOR 位图：BGRA、自下而上、每行无填充（32bpp 天然 4 字节对齐）
    rows = []
    for y in range(h - 1, -1, -1):
        row = bytearray(w * 4)
        base = y * w * 4
        for x in range(w):
            o = x * 4
            r, g, b, a = px[base + o: base + o + 4]
            row[o] = b
            row[o + 1] = g
            row[o + 2] = r
            row[o + 3] = a
        rows.append(bytes(row))
    xor = b"".join(rows)

    # AND 掩码：1bpp，**1 = 透明**（与常见直觉相反），每行按 4 字节对齐
    stride = ((w + 31) // 32) * 4
    mask = bytearray()
    for y in range(h - 1, -1, -1):
        bits = bytearray(stride)
        for x in range(w):
            if px[(y * w + x) * 4 + 3] == 0:
                bits[x // 8] |= 0x80 >> (x % 8)
        mask += bits

    header = struct.pack("<IiiHHIIiiII",
                         40,          # biSize
                         w,           # biWidth
                         h * 2,       # biHeight = 两倍（XOR + AND 两张位图）
                         1, 32, 0,    # biPlanes / biBitCount / biCompression
                         len(xor) + len(mask),
                         0, 0, 0, 0)
    return header + xor + bytes(mask)


def write_ico(frames, path: str) -> None:
    """按尺寸顺序写多帧 ICO：>=256 用 PNG，其余用 BMP。"""
    blobs = []
    for img in frames:
        if img.size[0] >= 256:
            import io

            buf = io.BytesIO()
            img.save(buf, format="PNG", optimize=True)
            blobs.append(buf.getvalue())
        else:
            blobs.append(_bmp_frame(img))

    count = len(frames)
    out = bytearray(struct.pack("<HHH", 0, 1, count))
    offset = 6 + 16 * count
    for img, blob in zip(frames, blobs):
        w, h = img.size
        out += struct.pack("<BBBBHHII",
                           w if w < 256 else 0,
                           h if h < 256 else 0,
                           0, 0, 1, 32,
                           len(blob), offset)
        offset += len(blob)
    for blob in blobs:
        out += blob

    with open(path, "wb") as f:
        f.write(out)


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: python tools/make_app_icon.py <source.png>")
        return 2

    src = sys.argv[1]
    if not os.path.isfile(src):
        print("source not found:", src)
        return 2

    os.makedirs(ICON_DIR, exist_ok=True)
    os.makedirs(INSTALLER_ICON_DIR, exist_ok=True)

    master = make_master(src)
    master_path = os.path.join(ICON_DIR, "slexion_1024.png")
    master.save(master_path)
    print("master  :", master_path)

    # 主应用 ICO（多尺寸；Windows 会按 DPI / 场景自动挑）
    ico_path = os.path.join(ICON_DIR, "slexion.ico")
    frames = [resized(master, s) for s in ICO_SIZES]
    write_ico(frames, ico_path)
    print("ico     :", ico_path, "sizes=", ICO_SIZES)

    # 文档 / README 用
    doc_png = os.path.join(ICON_DIR, "slexion_256.png")
    resized(master, 256).save(doc_png)
    print("doc png :", doc_png)

    # 安装程序界面用（透明底，叠在渐变面板上）
    logo = to_transparent(master)
    for size in (256, 128, 64):
        p = os.path.join(INSTALLER_ICON_DIR, "logo_%d.png" % size)
        logo.resize((size, size), Image.LANCZOS).save(p)
        print("logo    :", p)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
