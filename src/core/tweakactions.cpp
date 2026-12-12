// =============================================================================
//  SlexionTools - 动作分发实现 (tweakactions.cpp)
// -----------------------------------------------------------------------------
//  全部动作的具体实现。约定：本文件**不弹消息框**（用户交互类对话框除外），
//  一律通过 Result 把结果交回调用方，由 MainWindow 统一展示与记录日志。
//
//  【实现原则】
//    · 能走原生 API 的绝不调用外部程序；确实只能靠系统命令完成的
//      （bcdedit / net user / powercfg / shutdown）才用 QProcess 调系统自带 exe。
//    · 所有会改变系统状态的动作都在返回信息中说明"已做了什么"，便于用户核对。
//
//  ！！风险警告！！
//    修改注册表存在系统风险，高危操作可能导致系统异常，修改前务必备份。
//    本文件中的删除类动作（重置组策略、重置外观、重置文件夹视图）不可撤销。
// =============================================================================

#include "tweakactions.h"
#include "tweakcatalog.h"
#include "regutil.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

#include <string>

#include "xsudodialog.h"
#include "ui/diskcleanupdialog.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shellapi.h>   // ShellExecuteW（WIN32_LEAN_AND_MEAN 下不会自动引入）

namespace {

// =============================================================================
//  GUID：手工给值，避免依赖 uuid.lib / initguid.h 在不同工具链上的差异
// =============================================================================
const GUID kCLSID_ShellLink =
    { 0x00021401, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
const GUID kIID_IShellLinkW =
    { 0x000214F9, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
const GUID kIID_IPersistFile =
    { 0x0000010B, 0x0000, 0x0000, { 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

// =============================================================================
//  小工具
// =============================================================================

// 展开 %VAR% 环境变量
QString expandEnv(const QString& s)
{
    if (s.isEmpty())
        return s;
    const std::wstring in(reinterpret_cast<const wchar_t*>(s.utf16()));
    const DWORD need = ExpandEnvironmentStringsW(in.c_str(), nullptr, 0);
    if (need == 0)
        return s;
    std::wstring out(need, L'\0');
    if (ExpandEnvironmentStringsW(in.c_str(), out.data(), need) == 0)
        return s;
    while (!out.empty() && out.back() == L'\0')
        out.pop_back();
    return QString(reinterpret_cast<const QChar*>(out.c_str()),
                   static_cast<int>(out.size()));
}

// 桌面目录
QString desktopDir()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (dir.isEmpty())
        dir = QDir::homePath() + QStringLiteral("/Desktop");
    return dir;
}

// 枚举注册表子键（RegUtil 不提供枚举，这里直接用原生 API）
QStringList enumSubKeys(HKEY root, const QString& subKey, bool force64)
{
    QStringList result;

    REGSAM sam = KEY_READ | KEY_ENUMERATE_SUB_KEYS;
    if (force64)
        sam |= KEY_WOW64_64KEY;

    const std::wstring sub(reinterpret_cast<const wchar_t*>(subKey.utf16()));
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, sub.c_str(), 0, sam, &key) != ERROR_SUCCESS || !key)
        return result;

    DWORD index = 0;
    wchar_t name[512];
    for (;;) {
        DWORD len = static_cast<DWORD>(sizeof(name) / sizeof(name[0]));
        const LSTATUS st = RegEnumKeyExW(key, index, name, &len, nullptr, nullptr,
                                         nullptr, nullptr);
        if (st == ERROR_NO_MORE_ITEMS)
            break;
        if (st != ERROR_SUCCESS)
            break;
        result << QString(reinterpret_cast<const QChar*>(name), static_cast<int>(len));
        ++index;
    }
    RegCloseKey(key);
    return result;
}

// 写一个键的「默认值」（REG_SZ）
bool writeDefaultString(HKEY root, const QString& subKey, const QString& value)
{
    // 值名传空字符串（而不是 null QString），确保 RegSetValueExW 收到 L""
    return RegUtil::writeString(root, subKey, QStringLiteral(""), value, false,
                                RegUtil::View::Auto);
}

// 写一个键的 DWORD 值
bool writeDword(HKEY root, const QString& subKey, const QString& name, quint32 value)
{
    return RegUtil::writeDword(root, subKey, name, value, RegUtil::View::Auto);
}

// 用 ShellExecuteW 打开一个 URI / 文件 / 程序
bool shellOpen(const QString& what)
{
    const std::wstring target(reinterpret_cast<const wchar_t*>(what.utf16()));
    const HINSTANCE h = ShellExecuteW(nullptr, L"open", target.c_str(),
                                      nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(h) > 32;
}

// 运行外部程序并等待结束
bool runAndWait(const QString& program, const QStringList& args,
                QString* output, int timeoutMs = 20000)
{
    QProcess proc;
    proc.setProgram(program);
    proc.setArguments(args);
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start();
    if (!proc.waitForStarted(5000)) {
        if (output)
            *output = QStringLiteral("无法启动 %1").arg(program);
        return false;
    }
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(2000);
        if (output)
            *output = QStringLiteral("%1 执行超时").arg(program);
        return false;
    }

    const QString text = QString::fromLocal8Bit(proc.readAll());
    if (output)
        *output = text.trimmed();

    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}

// =============================================================================
//  重启资源管理器（图标缓存 / 右键菜单 / 任务栏类改动生效所必需）
// -----------------------------------------------------------------------------
//  【为什么不能直接 QProcess::startDetached("explorer.exe")】
//    本程序以管理员身份运行（写 HKLM 必须提权），子进程会**继承提权令牌**。
//    于是新起的 explorer.exe 也带管理员令牌，整个桌面 / 任务栏变成
//    "以管理员身份运行"：拖放到普通程序失效、部分 shell 扩展不加载、右键菜单缺项。
//    正确做法是趁 shell 还活着，复制一份**它的用户令牌**，
//    杀进程后用 CreateProcessAsUserW 以原始用户身份把资源管理器起回来。
//
//  【为什么"杀"必须同步等待】
//    iconcache_*.db / thumbcache_*.db 被 explorer.exe **独占打开**。
//    旧实现是"先删缓存 → 再重启资源管理器"，顺序写反了 ——
//    文件当时还被锁着，一个都删不掉，等于白删。
// =============================================================================

// 从当前 shell 进程复制一份可供 CreateProcessAsUserW 使用的**主令牌**。
// 拿不到（例如资源管理器已经不在）返回 nullptr，调用方退化为直接启动。
HANDLE duplicateShellUserToken()
{
    const HWND shell = GetShellWindow();     // 桌面窗口 = 资源管理器进程的窗口
    if (!shell)
        return nullptr;

    DWORD pid = 0;
    GetWindowThreadProcessId(shell, &pid);
    if (pid == 0)
        return nullptr;

    // 先试权限要求最低的 PROCESS_QUERY_LIMITED_INFORMATION（Vista+）
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        proc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!proc)
        return nullptr;

    HANDLE tok = nullptr;
    const BOOL opened = OpenProcessToken(
        proc, TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &tok);
    CloseHandle(proc);
    if (!opened || !tok)
        return nullptr;

    // 只有**主令牌**才能交给 CreateProcessAsUserW
    HANDLE primary = nullptr;
    const BOOL duped = DuplicateTokenEx(tok, TOKEN_ALL_ACCESS, nullptr,
                                        SecurityImpersonation, TokenPrimary, &primary);
    CloseHandle(tok);
    return duped ? primary : nullptr;
}

// 同步结束资源管理器：taskkill 本身会等进程终止，返回后再轮询确认 shell 窗口消失
void killExplorerSync()
{
    QProcess proc;
    proc.start(QStringLiteral("taskkill"),
               QStringList{ QStringLiteral("/f"), QStringLiteral("/im"),
                            QStringLiteral("explorer.exe") });
    proc.waitForFinished(8000);

    // 顺带把消息泵转一下，避免界面在这 1 秒多里完全没反应。
    // 注意：Windows 有 AutoRestartShell 机制，explorer 可能被系统自己拉起来；
    // 真出现这种情况也不影响 —— explorer.exe 是单实例，我们后面再启动一次
    // 会被它识别成"已存在"，只是激活已有窗口，不会起出第二个桌面。
    for (int i = 0; i < 12; ++i) {
        if (GetShellWindow() == nullptr
            && FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr) {
            break;
        }
        Sleep(120);                          // 最长再等约 1.4 秒
        QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
    }
}

// 用给定令牌（原始用户身份）启动资源管理器；token 为空或失败返回 false
bool startExplorerWithToken(HANDLE token)
{
    if (!token)
        return false;

    wchar_t winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0)
        return false;

    std::wstring exe(winDir);
    exe += L"\\explorer.exe";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    // 必须显式指定 winsta0\default，否则新进程可能起在不可见的窗口站上
    si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessAsUserW(token, exe.c_str(), nullptr, nullptr, nullptr,
                                         FALSE, 0, nullptr, nullptr, &si, &pi);
    if (!ok)
        return false;

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// 兜底启动：拿不到令牌时用。桌面一定会回来（代价是可能带提权令牌）
void startExplorerFallback()
{
    const QString exe = expandEnv(QStringLiteral("%SystemRoot%\\explorer.exe"));
    if (exe.isEmpty() || !QFile::exists(exe)) {
        QProcess::startDetached(QStringLiteral("explorer.exe"), QStringList());
        return;
    }
    ShellExecuteW(nullptr, L"open", reinterpret_cast<const wchar_t*>(exe.utf16()),
                  nullptr, nullptr, SW_SHOWNORMAL);
}

// 结束资源管理器并以**原始用户身份**把它起回来
void restartExplorer()
{
    HANDLE token = duplicateShellUserToken();
    killExplorerSync();
    const bool ok = startExplorerWithToken(token);
    if (token)
        CloseHandle(token);
    if (!ok)
        startExplorerFallback();
}

// 创建 .lnk 快捷方式（IShellLinkW，纯系统 API）
bool createShortcut(const QString& lnkPath, const QString& target,
                    const QString& args, const QString& workDir,
                    const QString& description)
{
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needUninit = SUCCEEDED(hrInit);

    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(kCLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  kIID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (FAILED(hr) || !link) {
        if (needUninit)
            CoUninitialize();
        return false;
    }

    const std::wstring wTarget(reinterpret_cast<const wchar_t*>(target.utf16()));
    const std::wstring wArgs(reinterpret_cast<const wchar_t*>(args.utf16()));
    const std::wstring wWork(reinterpret_cast<const wchar_t*>(workDir.utf16()));
    const std::wstring wDesc(reinterpret_cast<const wchar_t*>(description.utf16()));

    link->SetPath(wTarget.c_str());
    if (!args.isEmpty())
        link->SetArguments(wArgs.c_str());
    if (!workDir.isEmpty())
        link->SetWorkingDirectory(wWork.c_str());
    if (!description.isEmpty())
        link->SetDescription(wDesc.c_str());
    link->SetIconLocation(wTarget.c_str(), 0);

    bool ok = false;
    IPersistFile* file = nullptr;
    hr = link->QueryInterface(kIID_IPersistFile, reinterpret_cast<void**>(&file));
    if (SUCCEEDED(hr) && file) {
        const std::wstring wLnk(reinterpret_cast<const wchar_t*>(lnkPath.utf16()));
        ok = SUCCEEDED(file->Save(wLnk.c_str(), TRUE));
        file->Release();
    }

    link->Release();
    if (needUninit)
        CoUninitialize();
    return ok;
}

// 在桌面创建快捷方式，返回 .lnk 的完整路径（失败返回空）
QString createDesktopShortcut(const QString& name, const QString& target,
                              const QString& args, const QString& description)
{
    const QString path = desktopDir() + QLatin1String("/") + name + QLatin1String(".lnk");
    if (!createShortcut(path, target, args, QFileInfo(target).absolutePath(), description))
        return QString();
    return path;
}

// =============================================================================
//  动作实现（分组）
// =============================================================================

// ---- 打开类 ----
TweakActions::Result actOpenPerformanceOptions()
{
    TweakActions::Result r;
    r.ok = shellOpen(QStringLiteral("SystemPropertiesPerformance.exe"));
    r.message = r.ok ? QStringLiteral("已打开“性能选项”对话框，可在“视觉效果”选项卡中调整动画。")
                     : QStringLiteral("无法打开性能选项对话框。");
    return r;
}

TweakActions::Result actOpenRegedit(const QString& arg)
{
    TweakActions::Result r;
    if (arg.isEmpty()) {
        r.ok = false;
        r.message = QStringLiteral("未指定要定位的注册表路径。");
        return r;
    }

    // regedit 会把最后一次浏览的位置记在 Applets\Regedit\LastKey，
    // 事先写入该值再启动，就能直接定位到目标键（无需第三方工具）。
    const QString sub = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Applets\\Regedit");
    if (!RegUtil::writeString(HKEY_CURRENT_USER, sub, QStringLiteral("LastKey"),
                              arg, false, RegUtil::View::Auto)) {
        r.ok = false;
        r.message = QStringLiteral("无法写入 regedit 定位信息：%1").arg(RegUtil::lastError());
        return r;
    }

    r.ok = shellOpen(QStringLiteral("regedit.exe"));
    r.message = r.ok ? QStringLiteral("已在注册表编辑器中定位到：\n%1").arg(arg)
                     : QStringLiteral("无法启动注册表编辑器。");
    return r;
}

// ---- 工具类 ----
TweakActions::Result actSyncAccent()
{
    TweakActions::Result r;
    const QString dwm = QStringLiteral("Software\\Microsoft\\Windows\\DWM");

    quint32 accent = 0;
    if (!RegUtil::readDword(HKEY_CURRENT_USER, dwm, QStringLiteral("AccentColor"),
                            &accent, RegUtil::View::Auto)) {
        r.ok = false;
        r.message = QStringLiteral("系统中没有找到强调色（AccentColor 未设置），"
                                   "请先设置强调色或使用本页的标题栏颜色项。");
        return r;
    }

    if (!RegUtil::writeDword(HKEY_CURRENT_USER, dwm, QStringLiteral("ColorizationColor"),
                             accent, RegUtil::View::Auto)) {
        r.ok = false;
        r.message = QStringLiteral("同步失败：%1").arg(RegUtil::lastError());
        return r;
    }

    const QString hex = QStringLiteral("%1").arg(accent, 8, 16, QLatin1Char('0')).toUpper();
    r.message = QStringLiteral("已把 Aero 玻璃色同步为当前强调色（0x%1）。").arg(hex);
    return r;
}

TweakActions::Result actResetWindowMetrics()
{
    TweakActions::Result r;
    const QString key = QStringLiteral("Control Panel\\Desktop\\WindowMetrics");
    if (!RegUtil::keyExists(HKEY_CURRENT_USER, key, RegUtil::View::Auto)) {
        r.message = QStringLiteral("高级外观设置已经是默认状态，无需重置。");
        return r;
    }
    if (!RegUtil::deleteKey(HKEY_CURRENT_USER, key, true, RegUtil::View::Auto)) {
        r.ok = false;
        r.message = QStringLiteral("重置失败：%1").arg(RegUtil::lastError());
        return r;
    }
    r.message = QStringLiteral("已重置高级外观设置。注销或重启后系统会重建默认的窗口度量与字体。");
    return r;
}

TweakActions::Result actClearSearchHistory()
{
    TweakActions::Result r;
    const QString key = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\WordWheelQuery");
    if (!RegUtil::keyExists(HKEY_CURRENT_USER, key, RegUtil::View::Auto)) {
        r.message = QStringLiteral("没有找到搜索结果历史记录，无需清理。");
        return r;
    }
    if (!RegUtil::deleteKey(HKEY_CURRENT_USER, key, true, RegUtil::View::Auto)) {
        r.ok = false;
        r.message = QStringLiteral("清理失败：%1").arg(RegUtil::lastError());
        return r;
    }
    r.message = QStringLiteral("已清除文件资源管理器的搜索下拉历史。");
    return r;
}

TweakActions::Result actResetFolderViews()
{
    TweakActions::Result r;
    const QString base = QStringLiteral("Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\Shell");
    int removed = 0;

    for (const QString& leaf : { QStringLiteral("Bags"), QStringLiteral("BagMRU") }) {
        const QString key = base + QLatin1String("\\") + leaf;
        if (RegUtil::keyExists(HKEY_CURRENT_USER, key, RegUtil::View::Auto)) {
            if (RegUtil::deleteKey(HKEY_CURRENT_USER, key, true, RegUtil::View::Auto))
                ++removed;
        }
    }

    restartExplorer();
    r.message = QStringLiteral("已重置 %1 组文件夹视图数据，并重启了资源管理器。"
                               "各文件夹会回到系统自动检测的默认视图。").arg(removed);
    return r;
}

TweakActions::Result actRunAs(bool add)
{
    TweakActions::Result r;

    struct Entry {
        const wchar_t* cls;
        const wchar_t* command;
    };
    const Entry entries[] = {
        { L"Msi.Package", L"msiexec /i \"%1\"" },
        { L"VBSFile",     L"\"%SystemRoot%\\System32\\WScript.exe\" \"%1\" %*" },
        { L"batfile",     L"\"%1\" %*" },
        { L"cmdfile",     L"\"%1\" %*" },
        { L"regfile",     L"regedit.exe \"%1\"" },
    };

    int changed = 0;
    for (const Entry& e : entries) {
        const QString cls = QString::fromWCharArray(e.cls);
        const QString verb = QStringLiteral("shell\\runas");
        const QString base = cls + QLatin1String("\\") + verb;

        if (add) {
            // verb 键名为 runas 时，资源管理器会主动以管理员身份启动该命令
            writeDefaultString(HKEY_CLASSES_ROOT, base, QStringLiteral("以管理员身份运行(&A)"));
            writeDefaultString(HKEY_CLASSES_ROOT, base + QStringLiteral("\\command"),
                               QString::fromWCharArray(e.command));
            // 空字符串值即可触发 UAC 盾牌图标
            RegUtil::writeString(HKEY_CLASSES_ROOT, base, QStringLiteral("HasLUAShield"),
                                 QString(), false, RegUtil::View::Auto);
            ++changed;
        } else {
            const QString full = cls + QLatin1String("\\") + verb;
            if (RegUtil::keyExists(HKEY_CLASSES_ROOT, full, RegUtil::View::Auto)
                && RegUtil::deleteKey(HKEY_CLASSES_ROOT, full, true, RegUtil::View::Auto))
                ++changed;
        }
    }

    r.ok = (changed > 0);
    if (r.ok)
        r.message = add
            ? QStringLiteral("已为 %1 种文件类型添加“以管理员身份运行”菜单项。").arg(changed)
            : QStringLiteral("已移除 %1 种文件类型的“以管理员身份运行”菜单项。").arg(changed);
    else
        r.message = add ? QStringLiteral("添加失败：%1").arg(RegUtil::lastError())
                        : QStringLiteral("没有找到需要移除的菜单项。");
    return r;
}

TweakActions::Result actTakeOwnership(bool add)
{
    TweakActions::Result r;

    const QStringList classes{
        QStringLiteral("*"),
        QStringLiteral("Directory"),
        QStringLiteral("Drive"),
    };
    // 32 位程序把 %1 交给 takeown 后，用内置的 Administrators SID 授权，
    // 不依赖中文组名，避免不同语言的 Windows 上失败。
    const QString command = QStringLiteral(
        "cmd.exe /c takeown /f \"%1\" && icacls \"%1\" /grant *S-1-5-32-544:F");

    int changed = 0;
    for (const QString& cls : classes) {
        const QString base = cls + QStringLiteral("\\shell\\runas");
        if (add) {
            writeDefaultString(HKEY_CLASSES_ROOT, base,
                               QStringLiteral("取得所有权(&O)"));
            writeDefaultString(HKEY_CLASSES_ROOT, base + QStringLiteral("\\command"), command);
            RegUtil::writeString(HKEY_CLASSES_ROOT, base, QStringLiteral("HasLUAShield"),
                                 QString(), false, RegUtil::View::Auto);
            ++changed;
        } else {
            if (RegUtil::keyExists(HKEY_CLASSES_ROOT, base, RegUtil::View::Auto)
                && RegUtil::deleteKey(HKEY_CLASSES_ROOT, base, true, RegUtil::View::Auto))
                ++changed;
        }
    }

    r.ok = (changed > 0);
    if (r.ok)
        r.message = add
            ? QStringLiteral("已为文件、文件夹、驱动器添加“取得所有权”菜单项。\n"
                             "使用时请右键目标 → 取得所有权，命令会以管理员权限执行。")
            : QStringLiteral("已移除“取得所有权”菜单项。");
    else
        r.message = add ? QStringLiteral("添加失败：%1").arg(RegUtil::lastError())
                        : QStringLiteral("没有找到需要移除的菜单项。");
    return r;
}

TweakActions::Result actUefiMenu(bool add)
{
    TweakActions::Result r;
    const QString base = QStringLiteral("DesktopBackground\\Shell\\RestartToUEFI");

    if (add) {
        writeDefaultString(HKEY_CLASSES_ROOT, base,
                           QStringLiteral("重启到 UEFI 固件设置(&U)"));
        RegUtil::writeString(HKEY_CLASSES_ROOT, base, QStringLiteral("Icon"),
                             QStringLiteral("shell32.dll,27"), false, RegUtil::View::Auto);
        RegUtil::writeString(HKEY_CLASSES_ROOT, base, QStringLiteral("HasLUAShield"),
                             QString(), false, RegUtil::View::Auto);
        writeDefaultString(HKEY_CLASSES_ROOT, base + QStringLiteral("\\command"),
                           QStringLiteral("shutdown /r /fw /t 0"));
        r.message = QStringLiteral("已在桌面右键菜单添加“重启到 UEFI 固件设置”。\n"
                                   "仅在 UEFI 固件且关闭了快速启动的机器上有效。");
    } else {
        if (RegUtil::keyExists(HKEY_CLASSES_ROOT, base, RegUtil::View::Auto)
            && RegUtil::deleteKey(HKEY_CLASSES_ROOT, base, true, RegUtil::View::Auto)) {
            r.message = QStringLiteral("已移除桌面右键菜单中的“重启到 UEFI 固件设置”。");
        } else {
            r.ok = false;
            r.message = QStringLiteral("没有找到需要移除的菜单项。");
        }
    }
    return r;
}

TweakActions::Result actPhotoViewer(bool add)
{
    TweakActions::Result r;

    const QString app  = QStringLiteral("Applications\\photoviewer.dll");
    const QString caps = QStringLiteral("SOFTWARE\\Microsoft\\Windows Photo Viewer\\Capabilities");

    if (!add) {
        int removed = 0;
        if (RegUtil::keyExists(HKEY_CLASSES_ROOT, app, RegUtil::View::Auto)
            && RegUtil::deleteKey(HKEY_CLASSES_ROOT, app, true, RegUtil::View::Auto))
            ++removed;
        if (RegUtil::keyExists(HKEY_LOCAL_MACHINE, caps, RegUtil::View::Force64)
            && RegUtil::deleteKey(HKEY_LOCAL_MACHINE, caps, true, RegUtil::View::Force64))
            ++removed;
        r.ok = removed > 0;
        r.message = r.ok ? QStringLiteral("已移除经典照片查看器的注册信息。")
                         : QStringLiteral("没有找到需要移除的注册信息。");
        return r;
    }

    // ---- 注册 Applications\photoviewer.dll ----
    const QString openKey = app + QStringLiteral("\\shell\\open");
    writeDefaultString(HKEY_CLASSES_ROOT, openKey, QStringLiteral("打开(&O)"));
    RegUtil::writeString(HKEY_CLASSES_ROOT, openKey, QStringLiteral("MuiVerb"),
                         QStringLiteral("@%ProgramFiles%\\Windows Photo Viewer\\photoviewer.dll,-3043"),
                         false, RegUtil::View::Auto);
    writeDefaultString(HKEY_CLASSES_ROOT, openKey + QStringLiteral("\\command"),
                       QStringLiteral("\"%ProgramFiles%\\Windows Photo Viewer\\PhotoViewer.dll\", "
                                      "ImageView_Fullscreen %1"));
    RegUtil::writeString(HKEY_CLASSES_ROOT, openKey + QStringLiteral("\\DropTarget"),
                         QStringLiteral("Clsid"),
                         QStringLiteral("{FFE2A43C-56B9-4bf5-9A79-CC6D4285608A}"),
                         false, RegUtil::View::Auto);

    static const wchar_t* kPhotoExts[] = {
        L".bmp", L".dib", L".gif", L".jfif", L".jpe", L".jpeg", L".jpg",
        L".png", L".tif", L".tiff", L".wdp", L".jxr"
    };
    for (const wchar_t* ext : kPhotoExts) {
        RegUtil::writeString(HKEY_CLASSES_ROOT, app + QStringLiteral("\\SupportedTypes"),
                             QString::fromWCharArray(ext), QString(),
                             false, RegUtil::View::Auto);
    }

    // ---- 注册 Capabilities（决定"打开方式"里是否出现） ----
    RegUtil::writeString(HKEY_LOCAL_MACHINE, caps, QStringLiteral("ApplicationName"),
                         QStringLiteral("@%ProgramFiles%\\Windows Photo Viewer\\photoviewer.dll,-3069"),
                         false, RegUtil::View::Force64);
    RegUtil::writeString(HKEY_LOCAL_MACHINE, caps, QStringLiteral("ApplicationDescription"),
                         QStringLiteral("@%ProgramFiles%\\Windows Photo Viewer\\photoviewer.dll,-3002"),
                         false, RegUtil::View::Force64);

    // ---- 文件关联 ----
    struct Assoc { const wchar_t* ext; const wchar_t* progId; };
    static const Assoc kAssocs[] = {
        { L".bmp",  L"PhotoViewer.FileAssoc.Bitmap"      },
        { L".dib",  L"PhotoViewer.FileAssoc.Bitmap"      },
        { L".gif",  L"PhotoViewer.FileAssoc.Gif"         },
        { L".jpeg", L"PhotoViewer.FileAssoc.Jpeg"        },
        { L".jpg",  L"PhotoViewer.FileAssoc.Jpeg"        },
        { L".jfif", L"PhotoViewer.FileAssoc.Jpeg"        },
        { L".png",  L"PhotoViewer.FileAssoc.Png"         },
        { L".tif",  L"PhotoViewer.FileAssoc.Tiff"        },
        { L".tiff", L"PhotoViewer.FileAssoc.Tiff"        },
    };
    for (const Assoc& a : kAssocs) {
        RegUtil::writeString(HKEY_LOCAL_MACHINE,
                             caps + QStringLiteral("\\FileAssociations"),
                             QString::fromWCharArray(a.ext),
                             QString::fromWCharArray(a.progId),
                             false, RegUtil::View::Force64);
    }

    r.message = QStringLiteral("已注册经典 Windows 照片查看器。\n"
                               "右键图片 → 打开方式 → 选择其他应用 → 更多应用，"
                               "即可看到“Windows 照片查看器”。");
    return r;
}

TweakActions::Result actPowerUnhide()
{
    TweakActions::Result r;
    const QString base = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Power\\PowerSettings");

    int count = 0;
    const QStringList groups = enumSubKeys(HKEY_LOCAL_MACHINE, base, false);
    for (const QString& group : groups) {
        const QString groupKey = base + QLatin1Char('\\') + group;
        // 直接挂在 PowerSettings 下的设置项
        if (writeDword(HKEY_LOCAL_MACHINE, groupKey, QStringLiteral("Attributes"), 2))
            ++count;

        // 二级：PowerSettings\<子组>\<设置GUID>
        const QStringList settings = enumSubKeys(HKEY_LOCAL_MACHINE, groupKey, false);
        for (const QString& setting : settings) {
            if (writeDword(HKEY_LOCAL_MACHINE,
                           groupKey + QLatin1Char('\\') + setting,
                           QStringLiteral("Attributes"), 2))
                ++count;
        }
    }

    r.ok = count > 0;
    r.message = r.ok
        ? QStringLiteral("已把 %1 个电源设置项的 Attributes 设为 2（可见）。\n"
                         "打开“电源选项 → 更改计划设置 → 更改高级电源设置”即可看到全部选项。").arg(count)
        : QStringLiteral("没有找到可解锁的电源设置项：%1").arg(RegUtil::lastError());
    return r;
}

TweakActions::Result actBatteryReport()
{
    TweakActions::Result r;

    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    const QString out = dir + QStringLiteral("/SlexionTools-battery-report.html");
    QFile::remove(out);

    QString output;
    const bool ok = runAndWait(QStringLiteral("powercfg.exe"),
                               QStringList{ QStringLiteral("/batteryreport"),
                                            QStringLiteral("/output"), out },
                               &output, 30000);

    if (!ok || !QFileInfo::exists(out)) {
        r.ok = false;
        r.message = QStringLiteral("生成电池报告失败。\n%1\n%2")
                        .arg(output, QStringLiteral("（本机可能没有电池，或 powercfg 被策略禁用）"));
        return r;
    }

    shellOpen(out);
    r.message = QStringLiteral("电池报告已生成并打开：\n%1\n\n"
                               "报告中包含设计容量、实际满充容量与充放电历史，"
                               "可用实际容量 ÷ 设计容量估算电池健康度。").arg(out);
    return r;
}

TweakActions::Result actTcpNoDelay(bool enable)
{
    TweakActions::Result r;
    static const wchar_t* kBases[] = {
        L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters\\Interfaces",
        L"SYSTEM\\CurrentControlSet\\Services\\Tcpip6\\Parameters\\Interfaces",
    };

    int changed = 0;
    for (const wchar_t* b : kBases) {
        const QString base = QString::fromWCharArray(b);
        const QStringList ifaces = enumSubKeys(HKEY_LOCAL_MACHINE, base, false);
        for (const QString& iface : ifaces) {
            const QString key = base + QLatin1Char('\\') + iface;
            if (enable) {
                if (writeDword(HKEY_LOCAL_MACHINE, key, QStringLiteral("TcpAckFrequency"), 1)
                    && writeDword(HKEY_LOCAL_MACHINE, key, QStringLiteral("TCPNoDelay"), 1))
                    ++changed;
            } else {
                const bool a = RegUtil::deleteValue(HKEY_LOCAL_MACHINE, key,
                                                    QStringLiteral("TcpAckFrequency"),
                                                    RegUtil::View::Auto);
                const bool b2 = RegUtil::deleteValue(HKEY_LOCAL_MACHINE, key,
                                                     QStringLiteral("TCPNoDelay"),
                                                     RegUtil::View::Auto);
                if (a || b2)
                    ++changed;
            }
        }
    }

    r.ok = changed > 0;
    r.message = r.ok
        ? (enable ? QStringLiteral("已为 %1 个网络接口关闭 Nagle 算法与延迟确认，"
                                   "重启后生效。").arg(changed)
                  : QStringLiteral("已为 %1 个网络接口恢复默认的 Nagle 行为，"
                                   "重启后生效。").arg(changed))
        : QStringLiteral("没有找到可操作的网络接口。");
    return r;
}

// =============================================================================
//  TCP 拥塞控制算法（BBR2）
// -----------------------------------------------------------------------------
//  【为什么是动作而不是注册表值】
//    全量扫描 System32（9553 个 dll/exe，ASCII + UTF-16）后确认：
//    算法名只出现在 netiohlp.dll（netsh 的 helper）与 tcpip.sys（内核）里，
//    HKLM\SYSTEM\CurrentControlSet\Services\Tcpip\Parameters 下**没有任何**
//    与之对应的键值 —— 这个设置只能由 netsh 改。
//  【退出码不可靠】
//    netsh 失败时也可能返回 0，所以改完一定要回读确认。
// =============================================================================
const QString kNetShExe   = QStringLiteral("%SystemRoot%\\System32\\netsh.exe");
const QString kBcdEditExe = QStringLiteral("%SystemRoot%\\System32\\bcdedit.exe");

// 回读当前拥塞算法名（小写）；读不出来返回空串。
// 注意 netsh 的输出是本地化中文，但**算法名本身是 ASCII**，
// 所以按算法名做子串匹配是稳的。匹配顺序不能乱：dctcp 里含有 ctcp。
QString readCongestionProvider()
{
    QString out;
    if (!runAndWait(expandEnv(kNetShExe),
                    { QStringLiteral("int"), QStringLiteral("tcp"), QStringLiteral("show"),
                      QStringLiteral("supplemental"), QStringLiteral("template=internet") },
                    &out, 10000)) {
        return QString();
    }

    const QString low = out.toLower();
    static const char* kAlgos[] = { "bbr2", "dctcp", "ctcp", "newreno", "cubic", "default" };
    for (const char* a : kAlgos) {
        if (low.contains(QLatin1String(a)))
            return QString::fromLatin1(a);
    }
    return QString();
}

TweakActions::Result actTcpCongestion(bool bbr2)
{
    TweakActions::Result r;

    const QString want = bbr2 ? QStringLiteral("bbr2") : QStringLiteral("default");
    QString out;
    const bool launched = runAndWait(
        expandEnv(kNetShExe),
        { QStringLiteral("int"), QStringLiteral("tcp"), QStringLiteral("set"),
          QStringLiteral("supplemental"), QStringLiteral("template=internet"),
          QStringLiteral("congestionprovider=") + want },
        &out, 15000);

    // 不看退出码，直接回读 —— netsh 说成功也可能什么都没做
    const QString now = readCongestionProvider();
    const bool effective = (now == want);

    r.ok = effective;
    if (effective) {
        r.message = QStringLiteral(
            "已将 Internet 模板的拥塞控制算法设为 %1（回读确认：%1）。\n"
            "  命令：netsh int tcp set supplemental template=internet "
            "congestionprovider=%1\n"
            "对已建立的连接不生效，新建连接即按新算法协商。")
            .arg(want);
    } else {
        r.ok = false;
        r.message = QStringLiteral(
            "设置未能生效。回读到的算法是「%1」，期望「%2」。\n"
            "  netsh 输出：%3\n\n"
            "常见原因：当前进程没有管理员权限；或系统版本不认识 bbr2 "
            "（该算法需要 Windows 11 / Server 2022 及以上）。")
            .arg(now.isEmpty() ? QStringLiteral("(读不出来)") : now, want,
                 launched ? (out.isEmpty() ? QStringLiteral("(无输出)") : out)
                          : QStringLiteral("无法启动 netsh.exe"));
    }
    return r;
}

// =============================================================================
//  数据执行保护（DEP / nx）
// -----------------------------------------------------------------------------
//  DEP 的策略位在 **BCD 启动配置**里，不在注册表（HKLM\BCD00000000 由 SYSTEM
//  独占 ACL，普通管理员也读不了），所以只能走 bcdedit。改完需重启才生效。
// =============================================================================
QString readDepNxToken()
{
    QString out;
    if (!runAndWait(expandEnv(kBcdEditExe),
                    { QStringLiteral("/enum"), QStringLiteral("{current}") },
                    &out, 10000)) {
        return QString();
    }
    const QString low = out.toLower();
    static const char* kTokens[] = { "alwaysoff", "alwayson", "optin", "optout" };
    for (const char* t : kTokens) {
        if (low.contains(QLatin1String(t)))
            return QString::fromLatin1(t);
    }
    return QString();
}

TweakActions::Result actDep(bool alwaysOff)
{
    TweakActions::Result r;

    const QString want = alwaysOff ? QStringLiteral("AlwaysOff") : QStringLiteral("OptIn");
    QString out;
    const bool launched = runAndWait(
        expandEnv(kBcdEditExe),
        { QStringLiteral("/set"), QStringLiteral("{current}"),
          QStringLiteral("nx"), want },
        &out, 15000);

    const QString now = readDepNxToken();
    const bool effective = !now.isEmpty() && now.compare(want, Qt::CaseInsensitive) == 0;

    r.ok = effective;
    if (effective) {
        r.message = QStringLiteral(
            "已把 DEP 策略设为 %1（回读确认：%1），**重启后生效**。\n"
            "  OptIn    = 只保护 Windows 核心程序与服务（系统默认）\n"
            "  AlwaysOff= 完全关闭数据执行保护（降低安全性，不建议）")
            .arg(want);
    } else {
        r.ok = false;
        r.message = QStringLiteral(
            "设置未能生效。回读到的 DEP 策略是「%1」，期望「%2」。\n"
            "  bcdedit 输出：%3\n\n"
            "bcdedit 修改启动配置必须管理员权限。")
            .arg(now.isEmpty() ? QStringLiteral("(读不出来，通常是没有管理员权限)")
                               : now,
                 want,
                 launched ? (out.isEmpty() ? QStringLiteral("(无输出)") : out)
                          : QStringLiteral("无法启动 bcdedit.exe"));
    }
    return r;
}

// 探测：0 = 不开启（系统默认算法）/ 1 = 已开启 BBR2
int probeTcpCongestion()
{
    const QString now = readCongestionProvider();
    if (now.isEmpty())
        return -1;
    return now == QLatin1String("bbr2") ? 1 : 0;
}

// 探测：0 = 开启（非 AlwaysOff）/ 1 = 已禁用（AlwaysOff）
int probeDep()
{
    const QString now = readDepNxToken();
    if (!now.isEmpty())
        return now == QLatin1String("alwaysoff") ? 1 : 0;

    // 退一步：问内核当前生效的策略（不需要管理员，但只在重启后才更新）。
    //
    // ⚠ 枚举成员名两条工具链不一样：MinGW 的 winbase.h 叫 DEPPolicyAlwaysOff，
    //   MSVC 的 winnt.h 叫 AlwaysOff —— 所以这里**不能**写名字，只用数值，
    //   否则换个编译器就编不过（本工程要同时保证 MinGW 与 MSVC 两条链）。
    //   DEP_SYSTEM_POLICY_TYPE: 0=AlwaysOff 1=AlwaysOn 2=OptIn 3=OptOut
    const int kDepPolicyAlwaysOff = 0;
    return (static_cast<int>(GetSystemDEPPolicy()) == kDepPolicyAlwaysOff) ? 1 : 0;
}

TweakActions::Result actResetIconCache()
{
    TweakActions::Result r;

    // 图标 / 缩略图缓存固定存放在用户的本地应用数据目录下
    const QString cacheDir = expandEnv(QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\Explorer"));

    QDir d(cacheDir);
    if (!d.exists()) {
        r.ok = false;
        r.message = QStringLiteral("找不到图标缓存目录：%1").arg(cacheDir);
        return r;
    }

    int removed = 0;
    const QStringList patterns{ QStringLiteral("iconcache*.db"),
                                QStringLiteral("thumbcache*.db") };
    const QFileInfoList files = d.entryInfoList(patterns, QDir::Files | QDir::Hidden);
    for (const QFileInfo& fi : files) {
        if (QFile::remove(fi.absoluteFilePath()))
            ++removed;
    }

    restartExplorer();

    r.message = QStringLiteral("已删除 %1 个图标 / 缩略图缓存文件，并重启了资源管理器。\n"
                               "缓存会由系统自动重建，桌面图标可能短暂闪烁属正常现象。").arg(removed);
    return r;
}

TweakActions::Result actResetGroupPolicy()
{
    TweakActions::Result r;

    struct Target { HKEY root; const wchar_t* path; };
    static const Target kTargets[] = {
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\Policies" },
        { HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies" },
        { HKEY_CURRENT_USER,  L"SOFTWARE\\Policies" },
        { HKEY_CURRENT_USER,  L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies" },
    };

    int removed = 0;
    for (const Target& t : kTargets) {
        const QString path = QString::fromWCharArray(t.path);
        if (RegUtil::keyExists(t.root, path, RegUtil::View::Auto)
            && RegUtil::deleteKey(t.root, path, true, RegUtil::View::Auto))
            ++removed;
    }

    r.ok = removed > 0;
    r.message = r.ok
        ? QStringLiteral("已删除 %1 个策略根键，所有被组策略锁定的设置恢复为“未配置”。\n"
                         "重启后生效。域环境下的机器会被域控重新下发策略。").arg(removed)
        : QStringLiteral("没有找到需要重置的策略键。");
    return r;
}

TweakActions::Result actAccountAdmin(bool enable)
{
    TweakActions::Result r;
    QString output;
    const bool ok = runAndWait(QStringLiteral("net.exe"),
                               QStringList{ QStringLiteral("user"), QStringLiteral("Administrator"),
                                            enable ? QStringLiteral("/active:yes")
                                                   : QStringLiteral("/active:no") },
                               &output);

    r.ok = ok;
    if (ok) {
        r.message = enable
            ? QStringLiteral("内置 Administrator 账户已启用。\n"
                             "⚠ 该账户默认不受 UAC 约束，请立即为其设置强密码后再登录。")
            : QStringLiteral("内置 Administrator 账户已禁用，恢复系统默认状态。");
    } else {
        r.message = QStringLiteral("操作失败（通常是因为当前进程没有管理员权限）：\n%1")
                        .arg(output.isEmpty() ? QStringLiteral("net.exe 无输出") : output);
    }
    return r;
}

TweakActions::Result actSafeMode(bool enable)
{
    TweakActions::Result r;
    QString output;

    const bool ok = enable
        ? runAndWait(QStringLiteral("bcdedit.exe"),
                     QStringList{ QStringLiteral("/set"), QStringLiteral("{current}"),
                                  QStringLiteral("safeboot"), QStringLiteral("minimal") },
                     &output)
        : runAndWait(QStringLiteral("bcdedit.exe"),
                     QStringList{ QStringLiteral("/deletevalue"), QStringLiteral("{current}"),
                                  QStringLiteral("safeboot") },
                     &output);

    r.ok = ok;
    if (ok) {
        r.message = enable
            ? QStringLiteral("已设置下次启动进入安全模式。\n"
                             "⚠ 恢复方法：重启时按 F8 选择“正常启动”，"
                             "或在本工具执行“退出安全模式（恢复正常启动）”。")
            : QStringLiteral("已删除 BCD 中的 safeboot 标志，系统将恢复正常启动。");
    } else {
        r.message = QStringLiteral("bcdedit 执行失败（通常是因为没有管理员权限）：\n%1")
                        .arg(output.isEmpty() ? QStringLiteral("bcdedit.exe 无输出") : output);
    }
    return r;
}

TweakActions::Result actCreateShortcut(const QString& actionId)
{
    TweakActions::Result r;

    struct Spec {
        const char*  id;
        const char*  name;
        const wchar_t* target;
        const wchar_t* args;
        const char*  desc;
    };
    static const Spec kSpecs[] = {
        { "tool.shortcut.lock", "锁定计算机", L"rundll32.exe", L"user32.dll,LockWorkStation",
          "双击锁定当前工作站" },
        { "tool.shortcut.sleep", "睡眠", L"rundll32.exe", L"powrprof.dll,SetSuspendState 0,1,0",
          "双击让计算机进入睡眠" },
        { "tool.shortcut.hibernate", "休眠", L"shutdown.exe", L"/h",
          "双击让计算机休眠（需先启用休眠功能）" },
        { "tool.shortcut.shutdown", "高级关机", L"shutdown.exe", L"/s /t 10",
          "双击后 10 秒关机（可用 shutdown /a 取消）" },
        { "tool.shortcut.advancedboot", "高级启动选项", L"shutdown.exe", L"/r /o /t 0",
          "双击重启进入高级启动（故障恢复）菜单" },
        { "tool.shortcut.uefi", "UEFI 固件设置", L"shutdown.exe", L"/r /fw /t 0",
          "双击重启进入 BIOS/UEFI 设置界面" },
    };

    for (const Spec& s : kSpecs) {
        if (actionId != QLatin1String(s.id))
            continue;

        const QString path = createDesktopShortcut(
            QString::fromUtf8(s.name),
            QString::fromWCharArray(s.target),
            QString::fromWCharArray(s.args),
            QString::fromUtf8(s.desc));

        if (path.isEmpty()) {
            r.ok = false;
            r.message = QStringLiteral("创建快捷方式失败，请检查桌面目录是否可写。");
        } else {
            r.message = QStringLiteral("已在桌面创建快捷方式：\n%1").arg(path);
        }
        return r;
    }

    r.ok = false;
    r.message = QStringLiteral("未知的快捷方式类型：%1").arg(actionId);
    return r;
}

TweakActions::Result actShortcutForTweakPage(QWidget* parent)
{
    TweakActions::Result r;

    QStringList names;
    QStringList ids;
    const QList<TweakCategoryGroup> groups = TweakCatalog::groups();
    for (const TweakCategoryGroup& g : groups) {
        for (const TweakCategory& c : g.children) {
            names << QStringLiteral("%1 → %2").arg(g.name, c.name);
            ids << c.id;
        }
    }

    bool ok = false;
    const QString chosen = QInputDialog::getItem(
        parent, QStringLiteral("创建调优页快捷方式"),
        QStringLiteral("选择要创建快捷方式的分类："), names, 0, false, &ok);
    if (!ok || chosen.isEmpty()) {
        r.cancelled = true;
        r.message = QStringLiteral("已取消。");
        return r;
    }

    const int index = names.indexOf(chosen);
    if (index < 0 || index >= ids.size()) {
        r.ok = false;
        r.message = QStringLiteral("无法确定所选分类。");
        return r;
    }

    const QString exe  = QCoreApplication::applicationFilePath();
    const QString args = QStringLiteral("--category=%1").arg(ids.at(index));
    const QString path = createDesktopShortcut(chosen, exe, args,
                                               QStringLiteral("SlexionTools 调优页快捷方式"));
    if (path.isEmpty()) {
        r.ok = false;
        r.message = QStringLiteral("创建快捷方式失败，请检查桌面目录是否可写。");
    } else {
        r.message = QStringLiteral("已创建快捷方式：\n%1\n\n双击将直接打开「%2」。")
                        .arg(path, chosen);
    }
    return r;
}

// ---- 说明类 ----
TweakActions::Result actInfo(const QString& actionId)
{
    TweakActions::Result r;

    // 说明：这里原本有一条 info.taskbarposition，声称"Win11 无法调整任务栏位置"。
    // 该说法对旧版本成立，但 Win11 从 build 26100.9278(24H2) / 26200.9278(25H2) /
    // 2800.3086(26H1) 起已经原生支持（注册表 TaskbarLocation），
    // 因此条目已从"查看说明"改为真实可写的单选控件，本分支随之删除。

    if (actionId == QLatin1String("info.classictaskbar")) {
        r.message = QStringLiteral(
            "恢复 Windows 10 风格经典任务栏\n\n"
            "Win11 的任务栏是全新的 WinUI/XAML 实现，旧任务栏代码已被移除，\n"
            "不存在可以从注册表切换回去的开关。\n\n"
            "第三方工具（ExplorerPatcher、StartAllBack）通过注入外壳进程替换实现，\n"
            "能还原经典任务栏与开始菜单，但会修改系统组件、可能被更新破坏，\n"
            "请自行评估后再使用。");
    } else if (actionId == QLatin1String("info.aerolite")) {
        r.message = QStringLiteral(
            "关于 Aero Lite\n\n"
            "【它是什么】\n"
            "Aero Lite 是 Windows 8 起引入的精简视觉样式（Win8 早期叫 Windows Basic），\n"
            "系统一直自带，但个性化界面里不列出。它不带模糊 / 透明效果。\n\n"
            "【它不是什么】\n"
            "它不是 Windows Vista/7 的 Aero 玻璃效果，也不会把系统变回 Win7 外观。\n"
            "想要毛玻璃需要 Mica / Acrylic 或第三方工具，与本项无关。\n\n"
            "【为什么生效这么快】\n"
            "系统自带 C:\\Windows\\Resources\\Themes\\Aero\\Aerolite.msstyles。\n"
            "启用 Aero Lite = 生成一个把 [VisualStyles] Path 指向该文件的 .theme 文件，\n"
            "再交给系统主题处理器应用。应用主题本身就是即时生效的操作，\n"
            "所以不需要重启或注销。\n\n"
            "【本工具怎么做的】\n"
            "  · .theme 文件写在 %LocalAppData%\\Microsoft\\Windows\\Themes\\，\n"
            "    这是 Windows 存放自定义主题的目录，不需要管理员权限；\n"
            "  · 不修改 C:\\Windows 下的任何文件，也不替换系统主题；\n"
            "  · 启用前会把当前主题另存为还原点，点〔恢复 Windows 默认主题〕即可精确还原。\n\n"
            "【已知限制】\n"
            "  · 标题栏文字默认是黑色。若你使用深色标题栏，请改用「白色标题文字」那一条；\n"
            "  · Win11 的部分新组件（部分设置页 / 新式对话框）未适配 Aero Lite，\n"
            "    外观可能不一致，属正常现象；\n"
            "  · 某些第三方软件会自行绘制标题栏，不受主题影响。\n"
            "  · 极少数机型 / 精简版系统上 Aerolite.msstyles 可能被移除，\n"
            "    此时本工具会明确提示，而不会假装成功。");
    } else if (actionId == QLatin1String("info.briefcase")) {
        r.message = QStringLiteral(
            "启用「公文包」功能\n\n"
            "公文包是 Windows 95 时代的双向同步工具，需要在注册表中注册\n"
            "  · HKCU\\Software\\Classes\\CLSID\\{85BBD920-42A0-1069-A2E4-08002B30309D}\n"
            "    （含 DefaultIcon、ShellNew 子键）\n"
            "  · 并把它加回「此电脑」命名空间 NameSpace 键\n"
            "才可能出现。整套键值较多，且该功能在新版系统上已不被维护，\n"
            "本工具仅提供说明，如需启用可参考上述键路径手动添加。");
    } else if (actionId == QLatin1String("info.ucalaunch")) {
        r.message = QStringLiteral(
            "免 UAC 提示以管理员身份启动程序\n\n"
            "Windows 没有提供“免 UAC 提权启动”的注册表开关。通行做法是：\n"
            "  1) 用 taskschd.msc 创建一个以“最高权限运行”的计划任务；\n"
            "  2) 为该任务创建快捷方式（schtasks /create ... 或任务计划程序导出）。\n"
            "双击快捷方式即可静默提权，代价是任何人都能通过该任务提权，\n"
            "安全强度等同于关闭 UAC 对管理员的提示。\n\n"
            "本工具不自动创建该任务，避免在你不知情的情况下留下提权后门。");
    } else if (actionId == QLatin1String("info.actioncenter")) {
        r.message = QStringLiteral(
            "始终打开操作中心\n\n"
            "Win10/11 没有“默认展开操作中心”的注册表开关。\n"
            "可用的替代做法：\n"
            "  · 任务栏设置中开启“在任务栏上显示通知计数”，便于发现新通知；\n"
            "  · 用 Win + N 快捷键直接展开操作中心。\n"
            "若你只需要关闭它，请使用同页的“完全禁用操作中心”。");
    } else if (actionId == QLatin1String("info.theme")) {
        r.message = QStringLiteral(
            "本工具主题：赛博朋克（Neon Noir）深色皮肤\n\n"
            "界面完全由 resources/qss/cyberpunk.qss 绘制，配色集中在\n"
            "MainWindow::cyberpunkTokens() 的 token 表里（@TOKEN@ 占位符注入）。\n\n"
            "想换成别的霓虹配色（例如荧光绿 + 紫），只改那张表里的色值即可，\n"
            "QSS 一行都不用动。主题固定为深色，不跟随系统深浅色设置。");
    } else if (actionId == QLatin1String("info.xmouse")) {
        r.message = QStringLiteral(
            "关于 XMouse（鼠标悬停即激活窗口）\n\n"
            "【为什么「写注册表」这条路走不通】\n"
            "网上流传的做法是在\n"
            "  HKCU\\Control Panel\\Desktop\\ActiveWindowTracking\n"
            "写一个 DWORD = 1。本工具的早期版本也这么写过。\n"
            "实测（Windows 11 build 26300）证明：**Windows 根本不读这个值**。\n"
            "写完既不立即生效，注销重启同样无效 —— 这就是它「没用」的原因。\n\n"
            "真正的持久化位置是同一个键下的 UserPreferencesMask，\n"
            "一个 12 字节的二进制「用户偏好位图」：\n"
            "  · 第 0 字节 bit0 (0x01) = 焦点跟随鼠标（本项）\n"
            "  · 第 0 字节 bit6 (0x40) = 悬停时把窗口提到最前（ZOrder）\n"
            "掩码里还塞着几十个互不相干的偏好，整块覆盖会误伤其他设置，\n"
            "所以本工具不直接写它，而是调用系统的\n"
            "  SystemParametersInfo(SPI_SETACTIVEWINDOWTRACKING)\n"
            "让 Windows 自己去改那一位。\n\n"
            "【为什么不需要注销】\n"
            "带 SPIF_SENDCHANGE 标志调用 SPI 后，系统会向所有窗口广播设置变更，\n"
            "鼠标行为的切换是即时的。\n\n"
            "【焦点跟随 ≠ 窗口置顶】\n"
            "开启焦点跟随后，鼠标经过的窗口会拿到键盘输入，但它未必浮到最上层。\n"
            "想让窗口同时上浮，请再开启同页的〔悬停时置顶（ZOrder）〕。\n\n"
            "【已知限制】\n"
            "  · 管理员提权窗口（UAC 安全桌面）、部分全屏游戏与自行抓取鼠标的\n"
            "    程序不会响应悬停激活，这是系统机制，不是设置没生效；\n"
            "  · 打字时鼠标不小心扫到别的窗口会丢字，建议熟悉后再长期开启；\n"
            "  · 「悬停多久才激活」（ActiveWndTrkTimeout）的落盘值带有\n"
            "    0x80000000 标志位、语义不确定，本工具刻意不提供该项。");
    } else if (actionId == QLatin1String("info.ribbon")) {
        r.message = QStringLiteral(
            "关于「在文件资源管理器中启用 Ribbon」\n\n"
            "【为什么以前的写法没用】\n"
            "本项早期版本写的是\n"
            "  HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Ribbon\\IsRibbonPresent\n"
            "这是在照抄网上流传、但系统中并不存在的键。实测（Windows 11 build 26300）：\n"
            "  · 全量扫描 C:\\Windows\\System32 下的 4260 个 dll/exe，没有任何一个文件\n"
            "    含有 IsRibbonPresent 字符串（ASCII 与 UTF-16 两种编码都没有）——\n"
            "    也就是没有任何程序读它，写进去自然不会有任何变化。\n\n"
            "【真正生效的机制】\n"
            "系统里仍会处理 Ribbon 状态的是 ExplorerFrame.dll，它含有\n"
            "  QatItems / MinimizedStateTabletModeOn / MinimizedStateTabletModeOff\n"
            "等字符串，说明 26H2 依旧保留着旧版 Ribbon 的实现，只是默认不加载。\n"
            "Win11 资源管理器顶部那条命令栏由 Shell 扩展\n"
            "  {e2bf9676-5f8f-435c-97eb-11607a5bedf7}\n"
            "提供（注册名 Ribbon Modern Share Verb，实现在 ntshrui.dll）。\n"
            "把它登记进 HKLM 的 Shell Extensions\\Blocked 之后，命令栏模块无法加载，\n"
            "资源管理器就会回退到 ExplorerFrame.dll 里的旧版 Ribbon。\n"
            "这就是本页那个勾选项所做的事 —— 它写的是 Blocked 名单，不是一个开关。\n\n"
            "【代价与注意事项】\n"
            "  · 该模块同时提供「共享」动词，屏蔽后资源管理器的共享功能会一并失效；\n"
            "  · 属于机器级设置（HKLM），对所有用户生效，需要管理员权限；\n"
            "  · 改完需要重启资源管理器；若界面没有变化，再注销或重启一次确认。\n"
            "  · 系统里那份 Ribbon 状态键（HKCU\\...\\Explorer\\Ribbon 下的 QatItems、\n"
            "    MinimizedStateTabletModeOn/Off）只有 Ribbon 真的被加载后才有意义，\n"
            "    单独改它们不会让 Ribbon 出现。\n\n"
            "【如果还是不行】\n"
            "24H2 之后微软把资源管理器顶部逐步改为 WinUI 实现，部分内部版本可能已经\n"
            "强制使用新命令栏、不再回退旧 Ribbon。此时注册表这条路就走到头了，\n"
            "只能用 ExplorerPatcher / StartAllBack 这类工具 —— 它们在内存中替换外壳\n"
            "组件，因此能绕开这个限制，但也更容易被系统更新破坏。");
    } else {
        r.ok = false;
        r.message = QStringLiteral("未知的说明条目：%1").arg(actionId);
    }
    return r;
}

// =============================================================================
//  Shell 覆盖图标（Shell Icons）—— 快捷方式箭头 / NTFS 压缩蓝箭头
// -----------------------------------------------------------------------------
//  【为什么不用系统自带的 shell32.dll,-50】
//    那个资源在 Win10 / Win11 上并不会渲染成"透明"。实际表现是箭头位置变成
//    一块黑色方块，严重时连整个图标都被画成黑色。
//
//  【黑块的真正原因：ICO 的 AND 掩码语义是反的】
//    ICO 里每个图像 = 一张 32bpp 的 XOR 彩色位图 + 一张 1bpp 的 AND 掩码：
//        AND 掩码 位 = 1  →  该像素**透明**（保留底下的原图标）
//        AND 掩码 位 = 0  →  该像素**不透明**，用 XOR 彩色位图覆盖过去
//    v0.3.x 那枚手工造的 blank.ico 把 XOR 刷成全 0（纯黑）之后，
//    **AND 掩码也留在了全 0**。于是走 DrawIconEx(DI_NORMAL) / MaskBlt
//    这条掩码合成路径时，等于"拿一张纯黑位图整块盖住原图标" ——
//    于是箭头位置一块黑，严重时整个图标变黑。实测复现：白底上绘制后
//    16x16 全部 256 像素变黑、32x32 全部 1024 像素变黑。
//    修法：AND 掩码必须**全 1**。掩码路径下 dst 保持原样，再 XOR 全 0 不变，
//    结果才是真正的"什么都不画"。
//
//  【尺寸要齐】
//    图标选择器会挑"最接近请求尺寸"的条目；缺尺寸时它去缩放相邻尺寸，
//    某些缩放路径会产生伪影。所以 blank.ico 里放齐了
//    1/2/4/8/16/20/24/32/40/48/64/96/128/256 共 14 个尺寸
//    （20/24/40/48/96 对应 125%/150%/250%/300% 等 DPI 缩放）。
//    生成器：tools/make_blank_ico.py（自带 XOR 全 0 / AND 全 1 自检）。
//
//  【怎么交付】
//    内嵌进 exe（:/icons/blank.ico，见 resources.qrc），应用时释放到
//    %ProgramData%\SlexionTools\blank.ico 再写注册表 —— 不依赖外部文件。
//    注意：指向**不存在**的路径同样会被画成黑块，所以释放完还要回读校验。
//
//  覆盖图标编号：29 = 快捷方式箭头；179 = NTFS 压缩文件的蓝色双箭头。
// =============================================================================

const QString kShellIconsKey =
    QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Icons");

// 校验磁盘上那个文件确实是我们想要的那枚 ICO（防截断 / 防被别的程序占坑）
bool looksLikeValidIco(const QString& path, qint64 expectedSize)
{
    QFile f(path);
    if (!f.exists() || f.size() != expectedSize)
        return false;
    if (!f.open(QIODevice::ReadOnly))
        return false;

    const QByteArray head = f.read(6);       // ICONDIR：reserved(2) type(2) count(2)
    f.close();
    if (head.size() != 6)
        return false;

    const uchar* p = reinterpret_cast<const uchar*>(head.constData());
    const quint16 reserved = quint16(p[0] | (p[1] << 8));
    const quint16 type     = quint16(p[2] | (p[3] << 8));
    const quint16 count    = quint16(p[4] | (p[5] << 8));

    return reserved == 0 && type == 1 && count > 0;
}

// 把内嵌的透明图标释放到磁盘，返回最终路径；失败返回空串并填充 error
QString ensureBlankIcon(QString* error)
{
    const QString dir = expandEnv(QStringLiteral("%ProgramData%\\SlexionTools"));
    if (dir.isEmpty() || !QDir().mkpath(dir)) {
        if (error)
            *error = QStringLiteral("无法创建目录 %1").arg(dir);
        return QString();
    }

    QFile src(QStringLiteral(":/icons/blank.ico"));
    if (!src.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("内嵌资源 :/icons/blank.ico 打不开（资源没编译进 exe？）");
        return QString();
    }
    const QByteArray data = src.readAll();
    src.close();
    if (data.isEmpty()) {
        if (error)
            *error = QStringLiteral("内嵌资源 :/icons/blank.ico 是空的");
        return QString();
    }

    const QString dst = dir + QStringLiteral("\\blank.ico");

    // 磁盘上的文件已经正确（大小 + ICONDIR 头都对）就不重复写盘
    if (!looksLikeValidIco(dst, data.size())) {
        QFile out(dst);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (error)
                *error = QStringLiteral("无法写入 %1：%2").arg(dst, out.errorString());
            return QString();
        }
        const bool written = (out.write(data) == data.size());
        out.flush();
        out.close();

        // 写完必须回读校验：写坏 / 被安全软件拦截时，宁可报错也不要
        // 让注册表指向一个坏文件 —— 那会被画成黑块，正是我们要根除的症状。
        if (!written || !looksLikeValidIco(dst, data.size())) {
            if (error)
                *error = QStringLiteral("写入 %1 后校验失败（文件不完整或不是合法 ICO）").arg(dst);
            return QString();
        }
    }
    return dst;
}

// 删除图标 / 缩略图缓存文件，返回实际删除的数量。
// 必须在资源管理器**退出之后**调用，否则 iconcache_*.db 被独占打开，删不掉。
int clearIconCacheFiles()
{
    int removed = 0;

    // Win10/11 的位置：%LOCALAPPDATA%\Microsoft\Windows\Explorer\iconcache_*.db
    const QString cacheDir =
        expandEnv(QStringLiteral("%LOCALAPPDATA%\\Microsoft\\Windows\\Explorer"));
    QDir d(cacheDir);
    if (d.exists()) {
        const QFileInfoList files = d.entryInfoList(
            QStringList{ QStringLiteral("iconcache*.db"),
                         QStringLiteral("thumbcache*.db") },
            QDir::Files | QDir::Hidden);
        for (const QFileInfo& fi : files) {
            if (QFile::remove(fi.absoluteFilePath()))
                ++removed;
        }
    }

    // 兼容 Win7/8 时代遗留在 %LOCALAPPDATA% 根目录的单文件缓存
    const QString legacy =
        expandEnv(QStringLiteral("%LOCALAPPDATA%\\IconCache.db"));
    if (!legacy.isEmpty() && QFile::exists(legacy) && QFile::remove(legacy))
        ++removed;

    return removed;
}

// =============================================================================
//  覆盖图标 / 图标缓存类改动后的"生效"流程
// -----------------------------------------------------------------------------
//  顺序必须是：取令牌 → 结束资源管理器 → 删缓存 → 降权重启 → 通知外壳。
//  v0.3.x 的顺序是"先删缓存再重启资源管理器"，文件当时还被 explorer 锁着，
//  一个都删不掉 —— 这也是"改完没反应"的来源之一。
// =============================================================================
void refreshIconCache()
{
    // 1) 趁 shell 还活着，先复制它的用户令牌（杀完就取不到了）
    HANDLE token = duplicateShellUserToken();

    // 2) 结束资源管理器（同步等待，缓存文件才会被释放）
    killExplorerSync();

    // 3) 删除磁盘上的图标 / 缩略图缓存
    clearIconCacheFiles();

    // 4) 以原始用户身份把资源管理器起回来；失败则退化为直接启动（保证桌面回来）
    const bool restored = startExplorerWithToken(token);
    if (token)
        CloseHandle(token);
    if (!restored)
        startExplorerFallback();

    // 5) 通知外壳：图像变了 + 关联变了。
    //    SHCNE_UPDATEIMAGE 才是"图标图像已变"的专用通知，
    //    比只发 SHCNE_ASSOCCHANGED 更对症。
    SHChangeNotify(SHCNE_UPDATEIMAGE, SHCNF_DWORD, nullptr, nullptr);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, nullptr, nullptr);
}

// 写入 Shell Icons\<编号> = "<透明图标路径>,0"
TweakActions::Result actShellIconBlank(const QString& valueName)
{
    TweakActions::Result r;

    // 参数缺省时按快捷方式箭头（29）处理
    const QString name = valueName.trimmed().isEmpty()
                             ? QStringLiteral("29")
                             : valueName.trimmed();

    QString err;
    const QString ico = ensureBlankIcon(&err);
    if (ico.isEmpty()) {
        r.ok = false;
        r.message = QStringLiteral("无法准备透明图标文件：%1").arg(err);
        return r;
    }

    if (!RegUtil::writeString(HKEY_LOCAL_MACHINE, kShellIconsKey, name,
                              ico + QStringLiteral(",0"), false,
                              RegUtil::View::Force64)) {
        r.ok = false;
        r.message = QStringLiteral("写入 Shell Icons\\%1 失败：%2")
                        .arg(name, RegUtil::lastError());
        return r;
    }
    RegUtil::flushKey(HKEY_LOCAL_MACHINE, kShellIconsKey, RegUtil::View::Force64);

    refreshIconCache();
    r.message = QStringLiteral(
        "已把覆盖图标 Shell Icons\\%1 指向全透明图标：\n  %2,0\n\n"
        "同时刷新了图标缓存并重启资源管理器。\n"
        "若个别图标仍显示旧图案，注销一次或重启即可。").arg(name, ico);
    return r;
}

// 删除 Shell Icons\<编号>，覆盖图标回到系统默认
TweakActions::Result actShellIconRestore(const QString& valueName)
{
    TweakActions::Result r;

    const QString name = valueName.trimmed().isEmpty()
                             ? QStringLiteral("29")
                             : valueName.trimmed();

    if (!RegUtil::valueExists(HKEY_LOCAL_MACHINE, kShellIconsKey, name,
                              RegUtil::View::Force64)) {
        r.message = QStringLiteral("Shell Icons\\%1 本来就没有被修改过，无需还原。").arg(name);
        return r;
    }

    if (!RegUtil::deleteValue(HKEY_LOCAL_MACHINE, kShellIconsKey, name,
                              RegUtil::View::Force64)) {
        r.ok = false;
        r.message = QStringLiteral("删除 Shell Icons\\%1 失败：%2")
                        .arg(name, RegUtil::lastError());
        return r;
    }

    refreshIconCache();
    r.message = QStringLiteral(
        "已删除 Shell Icons\\%1，覆盖图标恢复系统默认。\n"
        "同时刷新了图标缓存并重启资源管理器。").arg(name);
    return r;
}

// =============================================================================
//  XMouse（鼠标悬停即激活窗口 / 焦点跟随鼠标）与「悬停时置顶」
// -----------------------------------------------------------------------------
//  【为什么不能像别的条目那样"写一个注册表值"】
//    网上（以及本工具 v0.3.x 自己）都把这一项写成
//        HKCU\Control Panel\Desktop\ActiveWindowTracking = 1
//    但实测（Windows 11 build 26300）证明：**这个值根本不会被读取**。
//    写进去既不会立即生效，注销重启同样不会生效 —— 这正是"XMouse 没用"的原因。
//
//    真正的持久化位置是同一个 Desktop 键下的 UserPreferencesMask，它是一个
//    12 字节的二进制"用户偏好位图"，其中
//        第 0 字节 bit0 (0x01) = 焦点跟随鼠标（XMouse）
//        第 0 字节 bit6 (0x40) = 悬停时把窗口提到最前（ZOrder）
//    掩码里还塞着几十个互不相干的偏好（菜单动画、字体平滑……），整块覆盖会误伤
//    其他设置，所以只能交给系统自己去改那一位 —— 也就是下面的 SPI 调用。
//
//  【SPI 调用约定：实测校正，与大多数教程写的相反】
//      SystemParametersInfoW(SPI_SETACTIVEWINDOWTRACKING /*0x1001*/,
//                            uiParam = 0,
//                            pvParam = <非 NULL = 开启 / NULL = 关闭>,
//                            SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
//    * uiParam 必须是 0。传 1 / 2 会直接失败，返回 FALSE 且
//      GetLastError() = ERROR_INVALID_PARAMETER(87)。
//    * pvParam 只判断"是不是 NULL"，**完全不读它指向的内容**，
//      所以 pvParam = &BOOL(FALSE) 的效果是「开启」而不是「关闭」。
//      这是整件事最反直觉、也最容易写错的一处。
//    * 带 SPIF_SENDCHANGE 时立即生效，既不需要注销，也不需要重启资源管理器。
//  ZOrder 走 SPI_SETACTIVEWNDTRKZORDER(0x100D)，约定完全相同。
//
//  【刻意没做的部分】
//    SPI_SETACTIVEWNDTRKTIMEOUT(0x2003)（悬停多久才激活）落盘到
//    Desktop\ActiveWndTrkTimeout 时会附带一个 0x80000000 标志位
//    （写 200 读回 0x800000C8），语义不够确定，因此本工具不提供该项，
//    避免给出"看起来能改、其实不准"的控件。
// =============================================================================

// zorder=true 操作"悬停置顶"，false 操作"焦点跟随鼠标"；enable=true 开启
TweakActions::Result actXMouse(bool zorder, bool enable)
{
    TweakActions::Result r;

    const UINT setAction = zorder ? SPI_SETACTIVEWNDTRKZORDER
                                  : SPI_SETACTIVEWINDOWTRACKING;
    const UINT getAction = zorder ? SPI_GETACTIVEWNDTRKZORDER
                                  : SPI_GETACTIVEWINDOWTRACKING;

    // pvParam 非 NULL 即开启（内容被忽略），NULL 即关闭
    BOOL  dummy = TRUE;
    void* pv    = enable ? static_cast<void*>(&dummy) : nullptr;

    SetLastError(0);
    const BOOL ok = SystemParametersInfoW(setAction, 0, pv,
                                          SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
    if (!ok) {
        r.ok = false;
        r.message = QStringLiteral(
            "调用 SystemParametersInfo(0x%1) 失败（错误码 %2），设置未改动。")
            .arg(QString::number(static_cast<uint>(setAction), 16).toUpper())
            .arg(static_cast<qulonglong>(GetLastError()));
        return r;
    }

    // 回读确认，避免出现"API 说成功、状态其实没变"
    BOOL now = FALSE;
    SystemParametersInfoW(getAction, 0, &now, 0);
    if ((enable ? TRUE : FALSE) != now) {
        r.ok = false;
        r.message = QStringLiteral(
            "系统已接受请求，但回读到的状态仍是%1，请注销一次后重试。")
            .arg(now ? QStringLiteral("开启") : QStringLiteral("关闭"));
        return r;
    }

    if (zorder) {
        r.message = enable
            ? QStringLiteral(
                  "已开启「悬停时把窗口提到最前」。\n"
                  "鼠标移到某个窗口上时，该窗口不仅获得键盘焦点，还会浮到最上层。\n"
                  "已立即生效，无需注销。")
            : QStringLiteral(
                  "已关闭「悬停时把窗口提到最前」。\n"
                  "焦点跟随鼠标本身不受影响（那是另一个开关）。\n"
                  "已立即生效，无需注销。");
    } else {
        r.message = enable
            ? QStringLiteral(
                  "已开启 XMouse（鼠标悬停即激活窗口）。\n"
                  "鼠标经过哪个窗口，键盘输入就交给哪个窗口，无需点击。\n"
                  "已立即生效，无需注销。\n\n"
                  "提示：如果焦点过去了、窗口却没浮到最上层，\n"
                  "可以再点同页的〔开启悬停时置顶〕。")
            : QStringLiteral(
                  "已关闭 XMouse（鼠标悬停即激活窗口）。\n"
                  "窗口恢复为「点击才激活」的默认行为。\n"
                  "已立即生效，无需注销。");
    }
    return r;
}

// =============================================================================
//  Aero Lite 主题（appearance.aero.lite / litewhite / restore）
// -----------------------------------------------------------------------------
//  【机制：已在 Windows 10/11 上核实】
//    1) 系统自带真·Aero Lite 视觉样式：
//         C:\Windows\Resources\Themes\Aero\Aerolite.msstyles
//       不需要网络流传的"把 aero.msstyles 复制成 aerolite.msstyles"那一步。
//    2) 真正要做的是生成一个 .theme 文件，把 [VisualStyles] Path 指向
//       Aerolite.msstyles，再交给系统主题处理器去【应用】它。
//       HKCR\.theme 的关联就是应用入口：
//         themefile\shell\open\command
//           = rundll32.exe %SystemRoot%\System32\themecpl.dll,OpenThemeAction %1
//       应用是立即生效的：不需要重启，也不需要注销。
//    3) .theme 放在用户目录即可生效（Windows 保存"自定义主题"就是放在这里，
//       CurrentTheme 通常指向该目录下的 Custom.theme），也就是下面这个目录：
//         %LocalAppData%\Microsoft\Windows\Themes
//       不需要管理员权限，也完全不碰 C:\Windows 系统目录。
//
//  【与 aero.theme 的全部差异（这就是"启用 Aero Lite"的全部内容）】
//       [Theme]        DisplayName = Aero Lite      （原为资源引用）
//       [VisualStyles] Path        = ...\Aerolite.msstyles（原为 Aero.msstyles）
//       [VisualStyles] AutoColorization = 1         （原为 0）
//
//  【两个变体】
//    · default —— Aero Lite 原始样式，窗口标题文字为黑色
//    · white   —— 标题文字改为白色，取自经典配色键
//                 HKCU\Control Panel\Colors 的 TitleText / InactiveTitleText
//                 （系统默认值就是 "0 0 0"，即黑色）
//
//  【还原点】
//    启用前会把"切换前的当前主题文件"复制为 SlexionAeroLite.backup.theme，
//    〔恢复 Windows 默认主题〕优先应用它，从而精确回到切换前的样子。
//
//  【三个踩过的坑（都会表现为"点了没反应 / 假装成功"）】
//    A) 「命令发出去了」不等于「样式切过去了」。
//       applyThemeFile() 只能证明 rundll32 起来了。真实的判据是
//       HKCU\...\CurrentVersion\ThemeManager\DllName —— uxtheme 按它加载样式。
//       所以启用/还原【都必须回读这个值】，失败要如实报错，不能谎报成功。
//    B) 少了 WM_THEMECHANGED / WM_SYSCOLORCHANGE，已经画出来的窗口不会重载样式。
//       只发 WM_SETTINGCHANGE("WindowMetrics") 的话，界面看起来"几乎没反应"，
//       非要注销才生效。
//    C) 还原点必须做 [VisualStyles] 校验，而且【不能删】。
//       Windows 自动生成的 Custom.theme 可能整段缺 [VisualStyles]，
//       应用它就是什么都不发生；而还原点在被应用之后正是系统 CurrentTheme
//       指向的文件，删掉会让 CurrentTheme 悬空，系统随后可能回退到上一次
//       可用的样式（即"恢复了又弹回 Aero Lite"）。
// =============================================================================

// 读取 .theme 文本，并告知原编码（写回时必须保持一致，否则系统可能解析失败）
bool readThemeText(const QString& path, QString* text, bool* isUtf16)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray raw = f.readAll();
    f.close();
    if (raw.isEmpty())
        return false;

    const uchar* p = reinterpret_cast<const uchar*>(raw.constData());
    const int n = raw.size();
    const bool hasBom = (n >= 2 && p[0] == 0xFF && p[1] == 0xFE);
    // 无 BOM 但呈"每两字节一个 ASCII + 0x00"也是 UTF-16LE
    const bool utf16  = hasBom || (n >= 2 && p[1] == 0x00 && p[0] != 0x00);
    if (utf16) {
        const int off = hasBom ? 2 : 0;
        *text = QString::fromUtf16(
            reinterpret_cast<const char16_t*>(raw.constData() + off), (n - off) / 2);
    } else {
        // Latin-1 与原始字节一一对应：未改动的部分写回后逐字节不变
        *text = QString::fromLatin1(raw);
    }
    *isUtf16 = utf16;
    return true;
}

// 按原编码写回 .theme
bool writeThemeText(const QString& path, const QString& text, bool isUtf16)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (isUtf16) {
        static const char kBom[2] = { '\xFF', '\xFE' };
        f.write(kBom, 2);
        f.write(reinterpret_cast<const char*>(text.utf16()),
                static_cast<qint64>(text.size()) * 2);
    } else {
        f.write(text.toLatin1());
    }
    f.close();
    return true;
}

// 在 INI 风格文本中设置 [section] 下的 key=value。
//   键已存在 → 原地替换值；段存在但键不存在 → 段末追加；段不存在 → 文件末新建段。
//   行尾风格（CRLF / LF）与原文件保持一致。
void setIniValue(QString* text, const QString& section, const QString& key,
                 const QString& value)
{
    const QString eol = text->contains(QStringLiteral("\r\n"))
                            ? QStringLiteral("\r\n") : QStringLiteral("\n");
    const QString header = QStringLiteral("[") + section + QStringLiteral("]");
    const QString prefix = key + QLatin1Char('=');

    QStringList lines = text->split(QLatin1Char('\n'));
    for (QString& l : lines)                 // 统一去掉 \r，后面按 eol 重新拼接
        if (l.endsWith(QLatin1Char('\r')))
            l.chop(1);
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();                  // 末尾空行由 join+追加逻辑统一处理

    int start = -1;
    int end   = lines.size();
    for (int i = 0; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.compare(header, Qt::CaseInsensitive) == 0) {
            start = i;
            continue;
        }
        // .theme 的注释以 ; 开头；段头以 [ 开头、] 结尾
        if (start >= 0 && t.startsWith(QLatin1Char('['))
            && t.endsWith(QLatin1Char(']'))) {
            end = i;
            break;
        }
    }

    if (start < 0) {
        lines << header << (prefix + value);
        *text = lines.join(eol) + eol;
        return;
    }
    for (int i = start + 1; i < end; ++i) {
        if (lines.at(i).trimmed().startsWith(prefix, Qt::CaseInsensitive)) {
            lines[i] = prefix + value;
            *text = lines.join(eol) + eol;
            return;
        }
    }
    lines.insert(end, prefix + value);
    *text = lines.join(eol) + eol;
}

// 应用 .theme 文件（等价于双击该文件）。返回"应用命令是否成功发出"。
bool applyThemeFile(const QString& themePath)
{
    const QString native = QDir::toNativeSeparators(themePath);
    const QString dll = expandEnv(QStringLiteral("%SystemRoot%\\System32\\themecpl.dll"));

    QProcess proc;
    proc.setProgram(QStringLiteral("rundll32.exe"));
    proc.setArguments(QStringList{ dll + QStringLiteral(",OpenThemeAction"), native });
    proc.start();
    if (proc.waitForStarted(5000)) {
        // OpenThemeAction 的返回值不是标准错误码，故只等它结束，不看退出码
        proc.waitForFinished(20000);
        return true;
    }
    // 兜底：交给 Shell 按 .theme 的注册关联打开
    return shellOpen(native);
}

// 通知所有窗口"外观已变化"。改 HKCU\Control Panel\Colors 后需要它才会立即刷新。
void broadcastWindowMetrics()
{
    DWORD_PTR unused = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"WindowMetrics"),
                        SMTO_ABORTIFHUNG, 1000, &unused);
}

// 【必须单独发这两条，否则"立即生效"是假的】
//   WM_SETTINGCHANGE/"WindowMetrics" 只让窗口重新量尺寸，
//   已经画出来的窗口边框 / 任务栏【不会】因此重新加载视觉样式。
//   真正让每个进程重新 OpenThemeData 的是 WM_THEMECHANGED；
//   改经典配色（Control Panel\Colors）后要生效则依赖 WM_SYSCOLORCHANGE。
//   少了这两条，表现就是"命令执行了、界面却几乎没反应"，要注销才看得到效果。
void broadcastThemeChanged()
{
    DWORD_PTR unused = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_THEMECHANGED, 0, 0,
                        SMTO_ABORTIFHUNG, 1000, &unused);
}

void broadcastSysColorChange()
{
    DWORD_PTR unused = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SYSCOLORCHANGE, 0, 0,
                        SMTO_ABORTIFHUNG, 1000, &unused);
}

// uxtheme 就是按这个值加载视觉样式的，所以它可以当作"到底切没切过去"的真实依据。
// 注意：applyThemeFile()（rundll32 themecpl.dll,OpenThemeAction）返回成功只代表
// "命令发出去了"，系统有可能静默不生效 —— 必须回读这个值来确认。
const QString kThemeManagerKey =
    QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\ThemeManager");

QString loadedMsstyles()
{
    QString dll;
    RegUtil::readString(HKEY_CURRENT_USER, kThemeManagerKey,
                        QStringLiteral("DllName"), &dll, true);
    return dll;
}

bool loadedMsstylesIsAerolite()
{
    return loadedMsstyles().contains(QStringLiteral("Aerolite.msstyles"),
                                     Qt::CaseInsensitive);
}

// "rundll32 退出"不等于"样式已经落地"，直接读有可能读到旧值。
// 这里做几次短轮询，避免把"还没写完"误判成"没生效"而错跑兜底逻辑。
bool waitUntilMsstyles(bool wantAerolite, int tries = 8, int intervalMs = 120)
{
    for (int i = 0; i < tries; ++i) {
        if (loadedMsstylesIsAerolite() == wantAerolite)
            return true;
        Sleep(static_cast<DWORD>(intervalMs));
    }
    return (loadedMsstylesIsAerolite() == wantAerolite);
}

// .theme 文件里有没有 [VisualStyles] 段。
// 关键：Windows 自动生成的 Custom.theme 有可能整段缺失，此时应用它
// 【不会切换视觉样式】——"恢复默认主题没反应"就是这么来的。
bool themeHasVisualStyles(const QString& themeFile)
{
    QString text;
    bool utf16 = false;
    if (!readThemeText(themeFile, &text, &utf16))
        return false;
    return text.contains(QStringLiteral("[VisualStyles]"), Qt::CaseInsensitive);
}

// 从 .theme 里取出 [VisualStyles] 的 Path，并展开环境变量；取不到返回空。
// .theme 里的 %ResourceDir% 指 %SystemRoot%\Resources，ExpandEnvironmentStringsW
// 不认识它，必须先手工替换。
QString visualStylePathOf(const QString& themeFile)
{
    QString text;
    bool utf16 = false;
    if (!readThemeText(themeFile, &text, &utf16))
        return QString();

    const QString resourceDir = expandEnv(QStringLiteral("%SystemRoot%\\Resources"));
    const QStringList lines = text.split(QLatin1Char('\n'));
    bool inVisualStyles = false;
    for (const QString& raw : lines) {
        const QString t = raw.trimmed();
        if (t.startsWith(QLatin1Char('['))) {
            inVisualStyles =
                (t.compare(QStringLiteral("[VisualStyles]"), Qt::CaseInsensitive) == 0);
            continue;
        }
        if (!inVisualStyles || t.startsWith(QLatin1Char(';')))
            continue;
        if (!t.startsWith(QStringLiteral("Path"), Qt::CaseInsensitive))
            continue;
        const int eq = t.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        QString v = t.mid(eq + 1).trimmed();
        v.replace(QStringLiteral("%ResourceDir%"), resourceDir, Qt::CaseInsensitive);
        return expandEnv(v);
    }
    return QString();
}

// arg: "default"（黑色标题文字）/ "white"（白色标题文字）/ "restore"
TweakActions::Result actAeroLite(const QString& arg)
{
    TweakActions::Result r;

    const QString themeDir    = expandEnv(QStringLiteral("%LocalAppData%\\Microsoft\\Windows\\Themes"));
    const QString ourTheme    = themeDir + QStringLiteral("\\SlexionAeroLite.theme");
    const QString backupTheme = themeDir + QStringLiteral("\\SlexionAeroLite.backup.theme");
    const QString mss         = expandEnv(QStringLiteral("%SystemRoot%\\Resources\\Themes\\Aero\\Aerolite.msstyles"));
    const QString stockTheme  = expandEnv(QStringLiteral("%SystemRoot%\\Resources\\Themes\\aero.theme"));
    const QString themesKey   = QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Themes");
    const QString colorsKey   = QStringLiteral("Control Panel\\Colors");

    const bool wantWhite   = (arg == QLatin1String("white"));
    const bool wantRestore = (arg == QLatin1String("restore"));

    // Aero Lite 的窗口标题文字颜色取自经典配色键，系统默认是 "0 0 0"（黑）
    const auto setTitleTextColor = [&colorsKey](const QString& color) {
        RegUtil::writeString(HKEY_CURRENT_USER, colorsKey,
                             QStringLiteral("TitleText"), color, false);
        RegUtil::writeString(HKEY_CURRENT_USER, colorsKey,
                             QStringLiteral("InactiveTitleText"), color, false);
    };

    // ------------------------------------------------------------------ 还原
    if (wantRestore) {
        // 1) 选定还原目标。
        //    这里必须和"启用"分支一样做 [VisualStyles] 校验 ——
        //    还原点只是"启用前那个 .theme 的字节副本"，而 Windows 自动生成的
        //    Custom.theme 有可能没有 [VisualStyles] 段（或 Path 指向不存在的文件）。
        //    这种情况下应用它就是"什么都没发生"，用户看到的就是"点了几乎没反应"。
        const bool hasBackup = QFile::exists(backupTheme);
        QString target  = hasBackup ? backupTheme : stockTheme;
        bool usedStock  = !hasBackup;
        if (hasBackup && !themeHasVisualStyles(backupTheme)) {
            target   = stockTheme;
            usedStock = true;
        }
        if (!QFile::exists(target)) {
            r.ok = false;
            r.message = QStringLiteral("找不到可应用的主题文件：\n  %1")
                            .arg(QDir::toNativeSeparators(target));
            return r;
        }

        // 2) 应用 + 回读校验。
        //    applyThemeFile() 返回 true 只代表 rundll32 启动成功，
        //    系统主题处理器有可能静默不生效，所以以系统实际加载的
        //    msstyles（ThemeManager\DllName）为准。
        if (!applyThemeFile(target)) {
            r.ok = false;
            r.message = QStringLiteral("调用系统主题处理器失败，未能应用：\n  %1")
                            .arg(QDir::toNativeSeparators(target));
            return r;
        }

        bool restored = waitUntilMsstyles(/*wantAerolite=*/false);
        bool viaStock = false;

        // 2a) 二级兜底：换系统自带的 aero.theme 再应用一次
        if (!restored && target != stockTheme && QFile::exists(stockTheme)) {
            if (applyThemeFile(stockTheme)) {
                viaStock = true;
                restored = waitUntilMsstyles(false);
            }
        }
        // 2b) 三级兜底：直接把 uxtheme 读的那个值改回去，再自己广播主题变更。
        //     取不到 Path（或指到不存在的文件）就不做，避免把系统改到一个猜出来的路径。
        if (!restored) {
            const QString stylePath = visualStylePathOf(target);
            if (!stylePath.isEmpty() && QFile::exists(stylePath)) {
                RegUtil::writeString(HKEY_CURRENT_USER, kThemeManagerKey,
                                     QStringLiteral("DllName"), stylePath, false);
                broadcastThemeChanged();
                restored = waitUntilMsstyles(false);
            }
        }

        // 3) 标题文字颜色必须【在应用主题之后】再写。
        //    应用 .theme 会把它自带的 [Control Panel\Colors] 整段刷进注册表，
        //    写在应用之前会被直接覆盖掉。
        setTitleTextColor(QStringLiteral("0 0 0"));
        broadcastWindowMetrics();
        broadcastSysColorChange();
        broadcastThemeChanged();

        // 4) 清理：只删本工具生成的那个主题文件。
        //    ⚠ 绝不能删还原点 —— 它此刻正是系统 CurrentTheme 指向的文件。
        //    删掉会让 CurrentTheme 变成悬空路径，Windows 随后可能回退到上一次
        //    可用的视觉样式（表现就是"恢复了又弹回 Aero Lite"）。
        QFile::remove(ourTheme);

        if (!restored) {
            r.ok = false;
            r.message = QStringLiteral(
                "视觉样式【没有】切回默认，本次还原未生效。\n"
                "  已应用：%1\n"
                "  系统当前加载的样式仍是：%2\n\n"
                "可以手工完成：打开「设置 → 个性化 → 主题」随便选一个主题，\n"
                "或者直接双击这个文件：\n  %3")
                .arg(QDir::toNativeSeparators(target),
                     QDir::toNativeSeparators(loadedMsstyles()),
                     QDir::toNativeSeparators(stockTheme));
            return r;
        }

        r.message = usedStock
            ? QStringLiteral(
                  "未找到可用的还原点（或还原点里没有 [VisualStyles] 段），"
                  "已改为应用系统自带的默认主题：\n  %1\n"
                  "标题文字颜色已还原为黑色。\n"
                  "提示：也可以在「设置 → 个性化 → 主题」中直接选择其它主题。")
                  .arg(QDir::toNativeSeparators(target))
            : QStringLiteral(
                  "已恢复为启用 Aero Lite 之前的主题，标题文字颜色还原为黑色。\n"
                  "  使用的还原点：%1%2\n"
                  "（还原点文件保留，下次启用 Aero Lite 时会重新记录基线）")
                  .arg(QDir::toNativeSeparators(target),
                       viaStock
                           ? QStringLiteral("\n  （该还原点未生效，实际改用了系统自带 aero.theme）")
                           : QString());
        return r;
    }

    // ------------------------------------------------------------------ 启用
    if (!QFile::exists(mss)) {
        r.ok = false;
        r.message = QStringLiteral(
            "本系统未提供 Aero Lite 的视觉样式文件：\n  %1\n"
            "缺少该文件时无法启用 Aero Lite。这属于系统版本差异，不是权限问题。")
            .arg(QDir::toNativeSeparators(mss));
        return r;
    }

    // 1) 以"当前主题文件"为模板（这样壁纸 / 光标 / 声音 / 配色都能保留）
    QString current;
    RegUtil::readString(HKEY_CURRENT_USER, themesKey, QStringLiteral("CurrentTheme"),
                        &current, true);
    current = expandEnv(current);
    if (current.isEmpty() || !QFile::exists(current))
        current = stockTheme;

    QString text;
    bool utf16 = false;
    if (!readThemeText(current, &text, &utf16)) {
        r.ok = false;
        r.message = QStringLiteral("读取当前主题文件失败：\n  %1")
                        .arg(QDir::toNativeSeparators(current));
        return r;
    }
    // 模板缺少 [VisualStyles] 段时改用系统自带的 aero.theme（该段完整）
    if (!text.contains(QStringLiteral("[VisualStyles]"), Qt::CaseInsensitive)) {
        if (!readThemeText(stockTheme, &text, &utf16)) {
            r.ok = false;
            r.message = QStringLiteral("读取系统默认主题失败：\n  %1")
                            .arg(QDir::toNativeSeparators(stockTheme));
            return r;
        }
        current = stockTheme;
    }

    // 2) 还原点。当前主题若本来就是 Aero Lite，说明之前已切换过，不要覆盖还原点
    if (!QDir().mkpath(themeDir)) {
        r.ok = false;
        r.message = QStringLiteral("无法创建主题目录：\n  %1")
                        .arg(QDir::toNativeSeparators(themeDir));
        return r;
    }
    const bool alreadyAerolite =
        text.contains(QStringLiteral("Aerolite.msstyles"), Qt::CaseInsensitive);
    if (!alreadyAerolite) {
        // 用已经读进内存的原文写还原点，不用 QFile::copy：
        //   · Qt 的 QFile::copy 不覆盖已存在的目标文件；
        //   · 而且"当前主题恰好就是上一次的还原点"时（用户刚还原过），
        //     先 remove 再 copy 会把源文件一起删掉，导致复制失败、还原点丢失。
        // writeThemeText 是截断重写，两种情况都能正确处理。失败不致命，继续执行。
        writeThemeText(backupTheme, text, utf16);
    }

    // 3) 生成 Aero Lite 主题：只改这三处
    setIniValue(&text, QStringLiteral("Theme"), QStringLiteral("DisplayName"),
                wantWhite ? QStringLiteral("Aero Lite (White Title Text)")
                          : QStringLiteral("Aero Lite"));
    setIniValue(&text, QStringLiteral("VisualStyles"), QStringLiteral("Path"),
                QStringLiteral("%ResourceDir%\\Themes\\Aero\\Aerolite.msstyles"));
    setIniValue(&text, QStringLiteral("VisualStyles"), QStringLiteral("AutoColorization"),
                QStringLiteral("1"));

    if (!writeThemeText(ourTheme, text, utf16)) {
        r.ok = false;
        r.message = QStringLiteral("写入主题文件失败：\n  %1")
                        .arg(QDir::toNativeSeparators(ourTheme));
        return r;
    }

    // 4) 应用主题 —— 这是让视觉样式切到 Aero Lite 的唯一动作
    if (!applyThemeFile(ourTheme)) {
        r.ok = false;
        r.message = QStringLiteral(
            "主题文件已生成，但调用系统主题处理器失败：\n  %1\n"
            "可以手动双击该文件来应用。").arg(QDir::toNativeSeparators(ourTheme));
        return r;
    }

    // 5) 回读校验 + 兜底：确认视觉样式真的切到了 Aerolite.msstyles。
    //    只看 applyThemeFile() 的返回值会"假装成功"。
    bool switched = waitUntilMsstyles(/*wantAerolite=*/true);
    if (!switched) {
        RegUtil::writeString(HKEY_CURRENT_USER, kThemeManagerKey,
                             QStringLiteral("DllName"), mss, false);
        broadcastThemeChanged();
        switched = waitUntilMsstyles(true);
    }

    // 6) 标题文字颜色必须在【应用主题之后】再写：
    //    应用 .theme 会把它自带的 [Control Panel\Colors] 整段刷进注册表，
    //    写在应用之前会被直接覆盖 —— 旧版本的"白字"变体因此一直不生效。
    setTitleTextColor(wantWhite ? QStringLiteral("255 255 255")
                                : QStringLiteral("0 0 0"));
    broadcastWindowMetrics();
    broadcastSysColorChange();
    broadcastThemeChanged();

    if (!switched) {
        r.ok = false;
        r.message = QStringLiteral(
            "主题文件已生成，但系统没有切到 Aero Lite。\n"
            "  主题文件：%1\n"
            "  当前的视觉样式：%2\n"
            "可以双击该主题文件手工应用，或注销一次后确认。")
            .arg(QDir::toNativeSeparators(ourTheme),
                 QDir::toNativeSeparators(loadedMsstyles()));
        return r;
    }

    r.message = QStringLiteral(
        "已启用 Aero Lite%1，主题已立即生效（无需重启、无需注销）。\n"
        "  主题文件：%2\n"
        "  视觉样式：%3\n"
        "  还原点  ：%4\n"
        "如需改回，请点同页的〔恢复 Windows 默认主题〕。")
        .arg(wantWhite ? QStringLiteral("（白色标题文字）")
                       : QStringLiteral("（默认黑色标题文字）"),
             QDir::toNativeSeparators(ourTheme),
             QDir::toNativeSeparators(mss),
             alreadyAerolite
                 ? QStringLiteral("当前主题本就是 Aero Lite，未覆盖已有还原点")
                 : QDir::toNativeSeparators(backupTheme));
    return r;
}

// =============================================================================
//  已实现的动作 ID（自检用；必须与上面的分发保持一致）
// =============================================================================
QStringList buildKnownIds()
{
    return {
        // 打开类
        QStringLiteral("open.performanceoptions"),
        QStringLiteral("open.regedit.key"),
        QStringLiteral("open.uri"),
        QStringLiteral("open.path"),
        QStringLiteral("shell.run"),
        // 磁盘清理
        QStringLiteral("cleanup.open"),
        // 工具类
        QStringLiteral("tool.syncaccent"),
        QStringLiteral("tool.reset.windowmetrics"),
        QStringLiteral("tool.clear.searchhistory"),
        QStringLiteral("tool.reset.folderviews"),
        QStringLiteral("tool.runas.add"),
        QStringLiteral("tool.runas.remove"),
        QStringLiteral("tool.takeownership.add"),
        QStringLiteral("tool.takeownership.remove"),
        QStringLiteral("tool.uefi.add"),
        QStringLiteral("tool.uefi.remove"),
        QStringLiteral("tool.shortcut.tweakpage"),
        QStringLiteral("tool.safemode.on"),
        QStringLiteral("tool.safemode.off"),
        QStringLiteral("tool.admin.enable"),
        QStringLiteral("tool.admin.disable"),
        QStringLiteral("tool.photoviewer.add"),
        QStringLiteral("tool.photoviewer.remove"),
        QStringLiteral("tool.power.unhide"),
        QStringLiteral("tool.batteryreport"),
        QStringLiteral("tool.tcp.nodelay.on"),
        QStringLiteral("tool.tcp.nodelay.off"),
        // 拥塞控制算法（netsh）与 DEP（bcdedit）：都不在注册表里
        QStringLiteral("tool.tcp.congestion.bbr2"),
        QStringLiteral("tool.tcp.congestion.default"),
        QStringLiteral("tool.dep.optin"),
        QStringLiteral("tool.dep.alwaysoff"),
        QStringLiteral("tool.reset.iconcache"),
        QStringLiteral("tool.reset.grouppolicy"),
        // Aero Lite 主题（参数：default / white / restore）
        QStringLiteral("tool.aerolite"),
        // Shell 覆盖图标（参数为图标编号：29=快捷方式箭头 / 179=NTFS 压缩箭头）
        QStringLiteral("tool.shellicon.blank"),
        QStringLiteral("tool.shellicon.restore"),
        // XMouse：焦点跟随鼠标 / 悬停置顶（走 SystemParametersInfo，立即生效）
        QStringLiteral("tool.xmouse.on"),
        QStringLiteral("tool.xmouse.off"),
        QStringLiteral("tool.xmouse.zorder.on"),
        QStringLiteral("tool.xmouse.zorder.off"),
        QStringLiteral("tool.shortcut.lock"),
        QStringLiteral("tool.shortcut.sleep"),
        QStringLiteral("tool.shortcut.hibernate"),
        QStringLiteral("tool.shortcut.shutdown"),
        QStringLiteral("tool.shortcut.advancedboot"),
        QStringLiteral("tool.shortcut.uefi"),
        // 说明类
        QStringLiteral("info.classictaskbar"),
        QStringLiteral("info.aerolite"),
        QStringLiteral("info.briefcase"),
        QStringLiteral("info.ucalaunch"),
        QStringLiteral("info.actioncenter"),
        QStringLiteral("info.theme"),
        QStringLiteral("info.xmouse"),
        QStringLiteral("info.ribbon"),
        // 由 MainWindow 直接处理（需要文件对话框 / 全局条目列表），此处登记为已知
        QStringLiteral("backup.export"),
        QStringLiteral("backup.import"),
        QStringLiteral("tool.resetall"),
        QStringLiteral("xsudo.open"),
    };
}

// =============================================================================
//  已实现的探测 ID（自检用；必须与 probe() 的分发保持一致）
// =============================================================================
QStringList buildKnownProbeIds()
{
    return {
        QStringLiteral("probe.tcp.congestion"),
        QStringLiteral("probe.dep"),
    };
}

} // namespace

// =============================================================================
//  对外接口
// =============================================================================
namespace TweakActions {

QStringList knownActionIds()
{
    return buildKnownIds();
}

bool isKnown(const QString& actionId)
{
    return buildKnownIds().contains(actionId);
}

QStringList knownProbeIds()
{
    return buildKnownProbeIds();
}

int probe(const QString& probeId)
{
    if (probeId == QLatin1String("probe.tcp.congestion"))
        return probeTcpCongestion();
    if (probeId == QLatin1String("probe.dep"))
        return probeDep();
    return -1;
}

Result run(const QString& actionId, const QString& arg, QWidget* parent)
{
    // ---- 打开类 ----
    if (actionId == QLatin1String("open.performanceoptions"))
        return actOpenPerformanceOptions();

    if (actionId == QLatin1String("open.regedit.key"))
        return actOpenRegedit(arg);

    if (actionId == QLatin1String("open.uri")
        || actionId == QLatin1String("shell.run")
        || actionId == QLatin1String("open.path")) {
        Result r;
        const QString what = (actionId == QLatin1String("open.path")) ? expandEnv(arg) : arg;
        if (what.isEmpty()) {
            r.ok = false;
            r.message = QStringLiteral("该动作没有配置目标。");
            return r;
        }
        r.ok = shellOpen(what);
        r.message = r.ok ? QStringLiteral("已打开：%1").arg(what)
                         : QStringLiteral("无法打开：%1").arg(what);
        return r;
    }

    // ---- XSudo：表单式工具，对话框自己负责展示执行结果 ----
    if (actionId == QLatin1String("xsudo.open")) {
        XSudoDialog dlg(parent);
        dlg.exec();
        Result r;
        r.message.clear();   // 结果已在对话框里显示，不要再弹一次空的信息框
        return r;
    }

    // ---- 磁盘清理：独立面板，负责扫描 / 勾选 / 执行 / 报告 ----
    if (actionId == QLatin1String("cleanup.open")) {
        DiskCleanupDialog dlg(parent);
        dlg.exec();
        Result r;
        r.message.clear();   // 清理结果已在面板里逐项展示
        return r;
    }

    // ---- 工具类 ----
    if (actionId == QLatin1String("tool.syncaccent"))        return actSyncAccent();
    if (actionId == QLatin1String("tool.reset.windowmetrics")) return actResetWindowMetrics();
    if (actionId == QLatin1String("tool.clear.searchhistory")) return actClearSearchHistory();
    if (actionId == QLatin1String("tool.reset.folderviews"))  return actResetFolderViews();
    if (actionId == QLatin1String("tool.runas.add"))          return actRunAs(true);
    if (actionId == QLatin1String("tool.runas.remove"))       return actRunAs(false);
    if (actionId == QLatin1String("tool.takeownership.add"))  return actTakeOwnership(true);
    if (actionId == QLatin1String("tool.takeownership.remove")) return actTakeOwnership(false);
    if (actionId == QLatin1String("tool.uefi.add"))           return actUefiMenu(true);
    if (actionId == QLatin1String("tool.uefi.remove"))        return actUefiMenu(false);
    if (actionId == QLatin1String("tool.photoviewer.add"))    return actPhotoViewer(true);
    if (actionId == QLatin1String("tool.photoviewer.remove")) return actPhotoViewer(false);
    if (actionId == QLatin1String("tool.power.unhide"))       return actPowerUnhide();
    if (actionId == QLatin1String("tool.batteryreport"))      return actBatteryReport();
    if (actionId == QLatin1String("tool.tcp.nodelay.on"))     return actTcpNoDelay(true);
    if (actionId == QLatin1String("tool.tcp.nodelay.off"))    return actTcpNoDelay(false);
    // 拥塞控制算法：走 netsh（真实的设置不在注册表里）
    if (actionId == QLatin1String("tool.tcp.congestion.bbr2"))    return actTcpCongestion(true);
    if (actionId == QLatin1String("tool.tcp.congestion.default")) return actTcpCongestion(false);
    // DEP：走 bcdedit（nx 是 BCD 启动配置，不是注册表值）
    if (actionId == QLatin1String("tool.dep.optin"))          return actDep(false);
    if (actionId == QLatin1String("tool.dep.alwaysoff"))      return actDep(true);
    if (actionId == QLatin1String("tool.reset.iconcache"))    return actResetIconCache();
    if (actionId == QLatin1String("tool.reset.grouppolicy"))  return actResetGroupPolicy();
    // arg = "default" 黑色标题文字 / "white" 白色标题文字 / "restore" 还原
    if (actionId == QLatin1String("tool.aerolite"))           return actAeroLite(arg);
    // arg = 覆盖图标编号（"29" 快捷方式箭头 / "179" NTFS 压缩箭头）
    if (actionId == QLatin1String("tool.shellicon.blank"))    return actShellIconBlank(arg);
    if (actionId == QLatin1String("tool.shellicon.restore"))  return actShellIconRestore(arg);
    // XMouse：真值在 Desktop\UserPreferencesMask 的位图里，必须走 SPI
    if (actionId == QLatin1String("tool.xmouse.on"))          return actXMouse(false, true);
    if (actionId == QLatin1String("tool.xmouse.off"))         return actXMouse(false, false);
    if (actionId == QLatin1String("tool.xmouse.zorder.on"))   return actXMouse(true, true);
    if (actionId == QLatin1String("tool.xmouse.zorder.off"))  return actXMouse(true, false);
    if (actionId == QLatin1String("tool.admin.enable"))       return actAccountAdmin(true);
    if (actionId == QLatin1String("tool.admin.disable"))      return actAccountAdmin(false);
    if (actionId == QLatin1String("tool.safemode.on"))        return actSafeMode(true);
    if (actionId == QLatin1String("tool.safemode.off"))       return actSafeMode(false);
    if (actionId == QLatin1String("tool.shortcut.tweakpage")) return actShortcutForTweakPage(parent);

    if (actionId.startsWith(QLatin1String("tool.shortcut.")))
        return actCreateShortcut(actionId);

    // ---- 说明类 ----
    if (actionId.startsWith(QLatin1String("info.")))
        return actInfo(actionId);

    // ---- 由 MainWindow 处理的动作，误调到此说明一下 ----
    if (actionId == QLatin1String("backup.export")
        || actionId == QLatin1String("backup.import")
        || actionId == QLatin1String("tool.resetall")) {
        Result r;
        r.ok = false;
        r.message = QStringLiteral("内部动作 %1 应由主窗口处理。").arg(actionId);
        return r;
    }

    Result r;
    r.ok = false;
    r.message = QStringLiteral("未知动作：%1（目录数据与动作实现可能不同步）").arg(actionId);
    return r;
}

} // namespace TweakActions
