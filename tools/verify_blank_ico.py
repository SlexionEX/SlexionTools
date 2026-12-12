# -*- coding: utf-8 -*-
"""临时探针：用 Win32 真实渲染路径检验一枚 .ico 会不会被画成黑块。

判据（纯 ctypes，不依赖任何第三方库）：
  1. LoadImageW(LR_LOADFROMFILE) —— 与 Explorer 加载覆盖图标同一条路径
  2. GetIconInfo -> hbmMask —— 直接读 1bpp AND 掩码的原始位
  3. 在白底 32bpp DIB 上 DrawIconEx(DI_NORMAL) —— 走 AND/XOR 掩码合成，复现"黑块"
"""
import ctypes
import ctypes.wintypes as w
import os
import sys

user32 = ctypes.WinDLL("user32", use_last_error=True)
gdi32 = ctypes.WinDLL("gdi32", use_last_error=True)

IMAGE_ICON = 1
LR_LOADFROMFILE = 0x0010
LR_DEFAULTSIZE = 0x0040
DI_NORMAL = 0x0003
DIB_RGB_COLORS = 0
BI_RGB = 0


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [
        ("biSize", w.DWORD), ("biWidth", ctypes.c_long), ("biHeight", ctypes.c_long),
        ("biPlanes", w.WORD), ("biBitCount", w.WORD), ("biCompression", w.DWORD),
        ("biSizeImage", w.DWORD), ("biXPelsPerMeter", ctypes.c_long),
        ("biYPelsPerMeter", ctypes.c_long), ("biClrUsed", w.DWORD),
        ("biClrImportant", w.DWORD),
    ]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", w.DWORD * 3)]


class ICONINFO(ctypes.Structure):
    _fields_ = [
        ("fIcon", w.BOOL), ("xHotspot", w.DWORD), ("yHotspot", w.DWORD),
        ("hbmMask", w.HANDLE), ("hbmColor", w.HANDLE),
    ]


class BITMAP(ctypes.Structure):
    _fields_ = [
        ("bmType", ctypes.c_long), ("bmWidth", ctypes.c_long),
        ("bmHeight", ctypes.c_long), ("bmWidthBytes", ctypes.c_long),
        ("bmPlanes", w.WORD), ("bmBitsPixel", w.WORD), ("bmBits", ctypes.c_void_p),
    ]


user32.LoadImageW.restype = w.HANDLE
user32.LoadImageW.argtypes = [w.HINSTANCE, w.LPCWSTR, w.UINT,
                              ctypes.c_int, ctypes.c_int, w.UINT]
user32.GetIconInfo.argtypes = [w.HANDLE, ctypes.POINTER(ICONINFO)]
user32.DrawIconEx.argtypes = [w.HDC, ctypes.c_int, ctypes.c_int, w.HANDLE,
                              ctypes.c_int, ctypes.c_int, w.UINT, w.HANDLE, w.UINT]
user32.DestroyIcon.argtypes = [w.HANDLE]
user32.DestroyIcon.restype = w.BOOL
gdi32.GetObjectW.argtypes = [w.HANDLE, ctypes.c_int, ctypes.c_void_p]
gdi32.GetBitmapBits.argtypes = [w.HANDLE, ctypes.c_long, ctypes.c_void_p]
gdi32.DeleteObject.argtypes = [w.HANDLE]
gdi32.DeleteObject.restype = w.BOOL
gdi32.DeleteDC.argtypes = [w.HDC]
gdi32.DeleteDC.restype = w.BOOL
gdi32.SelectObject.argtypes = [w.HDC, w.HANDLE]
gdi32.SelectObject.restype = w.HANDLE
gdi32.CreateCompatibleDC.argtypes = [w.HDC]
gdi32.CreateCompatibleDC.restype = w.HDC
gdi32.CreateDCW.argtypes = [w.LPCWSTR, w.LPCWSTR, w.LPCWSTR, ctypes.c_void_p]
gdi32.CreateDCW.restype = w.HDC
gdi32.CreateDIBSection.argtypes = [w.HDC, ctypes.POINTER(BITMAPINFO), w.UINT,
                                   ctypes.POINTER(ctypes.c_void_p), w.HANDLE, w.DWORD]
gdi32.CreateDIBSection.restype = w.HANDLE
gdi32.GdiFlush.argtypes = []


def probe_mask(path, cx, cy):
    """加载图标并把 AND 掩码 + 颜色位图的原始位读出来。"""
    hicon = user32.LoadImageW(None, path, IMAGE_ICON, cx, cy, LR_LOADFROMFILE)
    if not hicon:
        return None, "LoadImageW 失败 err=%d" % ctypes.get_last_error()

    ii = ICONINFO()
    if not user32.GetIconInfo(hicon, ctypes.byref(ii)):
        user32.DestroyIcon(hicon)
        return None, "GetIconInfo 失败"

    bm = BITMAP()
    gdi32.GetObjectW(ii.hbmMask, ctypes.sizeof(BITMAP), ctypes.byref(bm))
    nbytes = bm.bmWidthBytes * abs(bm.bmHeight)
    buf = ctypes.create_string_buffer(nbytes)
    gdi32.GetBitmapBits(ii.hbmMask, nbytes, buf)
    mask = buf.raw
    # 1bpp 掩码：1 = 透明，0 = 不透明。统计 1 的比例
    ones = sum(bin(b).count("1") for b in mask)
    total_bits = bm.bmWidth * abs(bm.bmHeight)
    info = {
        "w": bm.bmWidth, "h": abs(bm.bmHeight), "bpp": bm.bmBitsPixel,
        "transparent_pct": 100.0 * ones / total_bits if total_bits else 0.0,
        "row0": mask[:bm.bmWidthBytes].hex(),
    }
    gdi32.DeleteObject(ii.hbmMask)
    if ii.hbmColor:
        gdi32.DeleteObject(ii.hbmColor)
    user32.DestroyIcon(hicon)
    return info, None


def probe_draw(path, cx, cy):
    """白底上 DrawIconEx(DI_NORMAL)，统计画完之后的像素分布。"""
    hicon = user32.LoadImageW(None, path, IMAGE_ICON, cx, cy, LR_LOADFROMFILE)
    if not hicon:
        return None
    hdc_screen = gdi32.CreateDCW("DISPLAY", None, None, None)
    hdc = gdi32.CreateCompatibleDC(hdc_screen)

    bmi = BITMAPINFO()
    bmi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bmi.bmiHeader.biWidth = cx
    bmi.bmiHeader.biHeight = -cy          # 负高度 = 自上而下，方便按行索引
    bmi.bmiHeader.biPlanes = 1
    bmi.bmiHeader.biBitCount = 32
    bmi.bmiHeader.biCompression = BI_RGB

    bits = ctypes.c_void_p()
    hbmp = gdi32.CreateDIBSection(hdc_screen, ctypes.byref(bmi), DIB_RGB_COLORS,
                                  ctypes.byref(bits), None, 0)
    old = gdi32.SelectObject(hdc, hbmp)

    nbytes = cx * cy * 4
    ctypes.memset(bits, 0xFF, nbytes)     # 纯白底
    user32.DrawIconEx(hdc, 0, 0, hicon, 0, 0, 0, 0, DI_NORMAL)
    gdi32.GdiFlush()

    raw = ctypes.string_at(bits, nbytes)
    black = white = other = 0
    for i in range(0, nbytes, 4):
        b, g, r = raw[i], raw[i + 1], raw[i + 2]
        if r == 0 and g == 0 and b == 0:
            black += 1
        elif r == 255 and g == 255 and b == 255:
            white += 1
        else:
            other += 1

    gdi32.SelectObject(hdc, old)
    gdi32.DeleteObject(hbmp)
    gdi32.DeleteDC(hdc)
    gdi32.DeleteDC(hdc_screen)
    user32.DestroyIcon(hicon)
    return {"black": black, "white": white, "other": other, "total": cx * cy}


def main():
    path = os.path.abspath(sys.argv[1])
    sizes = [int(a) for a in sys.argv[2:]]
    if not sizes:
        sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    print("ICO =", path, " size =", os.path.getsize(path), "bytes")
    for sz in sizes:
        info, err = probe_mask(path, sz, sz)
        if err:
            print("  [%dx%d] %s" % (sz, sz, err))
        else:
            print("  [%3dx%-3d] hbmMask %dx%d %dbpp  透明位占比=%5.1f%%  row0=%s"
                  % (sz, sz, info["w"], info["h"], info["bpp"],
                     info["transparent_pct"], info["row0"]))
        d = probe_draw(path, sz, sz)
        if d:
            print("           白底 DrawIconEx(DI_NORMAL) -> 黑=%-6d 白=%-6d 其他=%-4d / %d"
                  % (d["black"], d["white"], d["other"], d["total"]))


if __name__ == "__main__":
    main()
