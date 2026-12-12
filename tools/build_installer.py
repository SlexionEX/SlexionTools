#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
SlexionTools 一条命令交付：构建 → 部署 → 打包 → 自检
=======================================================================
把 README 6.3 里的四个步骤串起来，并把"自检"也做进去 —— 编译通过不等于能跑，
所以最后一定会真的执行一次静默安装/卸载，逐文件比对。

自检全程**不碰系统**：
    --no-desktop --no-startmenu --no-registry
因此不会创建快捷方式、不会写卸载登记，只往临时目录里写文件，结束后删干净。

用法：
    python tools/build_installer.py
    python tools/build_installer.py --qt "D:/Programs/Qt/6.11.1/mingw_64" --skip-app
"""

import argparse
import filecmp
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(cmd, cwd=None, check=True, label=None):
    if label:
        print("\n=== %s ===" % label)
    print("  $ %s" % " ".join(cmd))
    p = subprocess.run(cmd, cwd=cwd or ROOT, shell=False)
    if check and p.returncode != 0:
        print("FAILED (%d): %s" % (p.returncode, " ".join(cmd)))
        sys.exit(p.returncode)
    return p.returncode


def find_ninja():
    """找一个**真的能执行**的 ninja。

    本机 PATH 上排第一的是 D:\\depot_tools\\ninja —— 它不是 exe，CMake 调它会报
    "inappropriate file type or format"，然后莫名其妙地报 CXX_COMPILER not set。
    所以这里必须验证 --version 能跑通，再退到 pip 装的那份（在 <python>\\Scripts 下，
    默认不在 PATH 上）。
    """
    cand = shutil.which("ninja")
    if cand:
        # .bat/.cmd 包装器能跑通 --version，但 CMake/GCC 把它当程序直接调时可能出问题，
        # 而且 depot_tools 那份根本不是真正的 ninja —— 只认 .exe
        if cand.lower().endswith(".exe"):
            try:
                r = subprocess.run([cand, "--version"], capture_output=True,
                                   text=True, timeout=15)
                if r.returncode == 0 and r.stdout.strip():
                    return cand
            except Exception:
                pass
    fallback = os.path.join(os.path.dirname(sys.executable), "Scripts", "ninja.exe")
    if os.path.isfile(fallback):
        return fallback
    return None


def run_exe(cmd, timeout=300):
    """跑一个 exe 并返回 (退出码, stderr)。

    必须带 timeout：安装/卸载程序若因缺 Qt 插件弹了致命错误对话框，会继承这里的
    管道并且一直不退出 → communicate() 等 EOF 永远不返回，整个脚本静默挂死
    （真实踩过：卡了 7 分钟才发现是那个对话框）。
    """
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
        return r.returncode, (r.stderr or "")
    except subprocess.TimeoutExpired:
        print("  超时（>%ds），已放弃等待：%s" % (timeout, os.path.basename(cmd[0])))
        return 124, ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qt", default="D:/Programs/Qt/6.11.1/mingw_64",
                    help="Qt 套件前缀（含 bin/windeployqt.exe）")
    ap.add_argument("--mingw", default=None, help="MinGW bin 目录（默认取 Qt 同级 Tools）")
    ap.add_argument("--skip-app", action="store_true", help="跳过主程序（只构建安装程序）")
    ap.add_argument("--jobs", default="1", help="Ninja 并行度（本机 mainwindow.cpp 只能用 1）")
    args = ap.parse_args()

    qt = args.qt.replace("\\", "/")
    if not os.path.isdir(qt):
        print("Qt 套件不存在：%s\n请先安装 Qt（或改 --qt 指向正确前缀）。" % qt)
        return 2

    windeployqt = os.path.join(qt, "bin", "windeployqt.exe")
    if not os.path.isfile(windeployqt):
        print("找不到 windeployqt：%s" % windeployqt)
        return 2

    mingw = args.mingw
    if not mingw:
        guessed = os.path.join(os.path.dirname(os.path.dirname(qt)), "Tools", "mingw1310_64", "bin")
        if os.path.isdir(guessed):
            mingw = guessed
    if mingw:
        os.environ["PATH"] = mingw + ";" + os.environ.get("PATH", "")
        print("MinGW   : %s" % mingw)

    cmake = shutil.which("cmake") or r"C:\Program Files\CMake\bin\cmake.exe"
    if not os.path.isfile(cmake) and not shutil.which(cmake):
        print("找不到 cmake")
        return 2

    ninja = find_ninja()
    if not ninja:
        print("找不到可用的 ninja（pip install ninja 或装 Qt 的 Ninja 工具）")
        return 2
    os.environ["PATH"] = os.path.dirname(ninja) + ";" + os.environ.get("PATH", "")
    print("Ninja   : %s" % ninja)
    # 显式传给 CMake：只靠 PATH 会被 depot_tools 里那个不可执行的 ninja 抢走
    make_program = "-DCMAKE_MAKE_PROGRAM=" + ninja.replace("\\", "/")

    app_dir = os.path.join(ROOT, "build-mingw")
    app_exe = os.path.join(app_dir, "bin", "Release", "SlexionTools.exe")
    setup_dir = os.path.join(ROOT, "build-installer")
    setup_exe = os.path.join(setup_dir, "SlexionSetup.exe")
    dist_dir = os.path.join(ROOT, "dist", "setup")
    setup_pkg = os.path.join(dist_dir, "SlexionToolsSetup.exe")

    # ---------------- 1) 主程序 ----------------
    if not args.skip_app:
        run([cmake, "--fresh", "-S", ROOT, "-B", app_dir, "-G", "Ninja",
             "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_PREFIX_PATH=" + qt, make_program],
            label="配置主程序")
        run([cmake, "--build", app_dir, "--", "-j", args.jobs], label="编译主程序")
        run([windeployqt, "--release", "--no-translations", app_exe], label="部署主程序 Qt 运行时")
    if not os.path.isfile(app_exe):
        print("主程序产物不存在：%s" % app_exe)
        return 2

    # ---------------- 2) 安装程序 ----------------
    run([cmake, "--fresh", "-S", os.path.join(ROOT, "installer"), "-B", setup_dir, "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_PREFIX_PATH=" + qt, make_program],
        label="配置安装程序")
    run([cmake, "--build", setup_dir], label="编译安装程序")
    run([windeployqt, "--release", "--no-translations", setup_exe],
        label="部署安装程序 Qt 运行时（供 --shot 直接运行）")

    # ---------------- 3) 打包 ----------------
    payload = os.path.dirname(app_exe)
    run([sys.executable, os.path.join(ROOT, "tools", "make_installer_package.py"),
         "--exe", setup_exe,
         "--payload", payload,
         "--out", setup_pkg,
         "--uninstaller", setup_exe,
         "--exclude", "translations"],
        label="打包单文件安装包")

    # 安装程序自己也是 Qt 程序，光有 exe 跑不起来（0xC0000135 DLL 未找到）。
    # Qt 是动态库，没法塞进"单文件"，所以交付形态是"exe + 同目录 Qt 运行时"。
    # 这一步把 Qt 运行时铺到成品目录，打包前后顺序不能反：先有 exe 才有得部署。
    run([windeployqt, "--release", "--no-translations", "--dir", dist_dir, setup_pkg],
        label="部署安装包自己的 Qt 运行时（与 exe 同目录）")

    # ---------------- 4) 自检：真的装一遍 ----------------
    print("\n=== 自检：静默安装到临时目录 ===")
    test_dir = os.path.join(tempfile.gettempdir(), "slexion-setup-selftest")
    shutil.rmtree(test_dir, ignore_errors=True)

    install_args = [setup_pkg, "--silent", "--dir", test_dir,
                    "--no-desktop", "--no-startmenu", "--no-registry"]
    rc, errout = run_exe(install_args)
    # 新编出来的 exe 第一次执行常返回 127（杀软在扫描还没放行），再跑一次就好。
    if rc == 127:
        print("  首次执行返回 127（疑似杀软扫描），重试一次…")
        shutil.rmtree(test_dir, ignore_errors=True)
        rc, errout = run_exe(install_args)
    for line in errout.strip().splitlines()[-4:]:
        print("  " + line)
    if rc != 0:
        print("自检失败：安装退出码 %d" % rc)
        return 1

    # 逐文件比对（安装目录应包含 payload 全部文件 + SlexionUninstall.exe）
    missing, differ = [], []
    for root, _dirs, names in os.walk(payload):
        for name in names:
            src = os.path.join(root, name)
            rel = os.path.relpath(src, payload)
            if rel.startswith("translations"):
                continue
            dst = os.path.join(test_dir, rel)
            if not os.path.isfile(dst):
                missing.append(rel)
            elif not filecmp.cmp(src, dst, shallow=True):
                differ.append(rel)

    uninst = os.path.join(test_dir, "SlexionUninstall.exe")
    print("  文件比对：缺失 %d / 内容不同 %d / 卸载程序 %s"
          % (len(missing), len(differ), "有" if os.path.isfile(uninst) else "缺"))

    ok = not missing and not differ and os.path.isfile(uninst)

    # ---------------- 5) 自检：再卸一遍 ----------------
    print("\n=== 自检：卸载 ===")
    if os.path.isfile(uninst):
        rc, errout = run_exe([uninst, "--silent", "--uninstall", "--dir", test_dir])
        for line in errout.strip().splitlines()[-3:]:
            print("  " + line)
        left = os.listdir(test_dir) if os.path.isdir(test_dir) else []
        # 正在运行的卸载程序不可能删掉自己（它不是文件被占用，而是"执行中的映像"），
        # 只能登记成「重启后删除」。所以这个文件留在目录里是**预期行为**，不算残留 ——
        # 反过来把它当失败，就会每次自检都假失败。
        self_left = [n for n in left if n.lower() == "slexionuninstall.exe"]
        left = [n for n in left if n.lower() != "slexionuninstall.exe"]
        if self_left:
            print("  卸载程序本体按预期保留（已登记重启后删除）：%s" % self_left[0])
        if left:
            print("  卸载后仍有残留：%s" % (left if len(left) < 6 else "%d 项" % len(left)))
            ok = False
        else:
            print("  目录已清空")

        # 卸载程序自己会被 MoveFileExW 安排重启后删除，这里手工清掉避免留垃圾
        shutil.rmtree(test_dir, ignore_errors=True)

    print("\n=== 结果 ===")
    print("安装包 : %s  (%.1f MB)" % (setup_pkg, os.path.getsize(setup_pkg) / 1048576.0))
    print("安装程序目录 : %s" % dist_dir)
    print("自检 : %s" % ("PASS" if ok else "FAIL"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
