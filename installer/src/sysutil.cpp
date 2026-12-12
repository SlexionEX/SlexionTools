#include "sysutil.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QDirIterator>
#include <QFileInfo>

#include <algorithm>
#include <string>      // std::wstring（别指望 <QString> 顺带拉进来）

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <objbase.h>
#include <knownfolders.h>

namespace {

QString fromWide(const wchar_t* p)
{
    return p ? QString::fromWCharArray(p) : QString();
}

QString knownFolder(REFKNOWNFOLDERID id)
{
    PWSTR raw = nullptr;
    if (SUCCEEDED(::SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw))) {
        const QString value = fromWide(raw);
        ::CoTaskMemFree(raw);
        return QDir::toNativeSeparators(value);
    }
    return QString();
}

// 注册表写入：只用于 Uninstall 键，字段都是固定名字，因此不引入 RegUtil。
bool regSetString(HKEY root, const QString& subKey, const QString& name, const QString& value)
{
    HKEY key = nullptr;
    const LONG st = ::RegCreateKeyExW(root,
                                      reinterpret_cast<LPCWSTR>(subKey.utf16()),
                                      0, nullptr, REG_OPTION_NON_VOLATILE,
                                      KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS)
        return false;

    const LONG vst = ::RegSetValueExW(key,
                                      reinterpret_cast<LPCWSTR>(name.utf16()),
                                      0, REG_SZ,
                                      reinterpret_cast<const BYTE*>(value.utf16()),
                                      static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    ::RegCloseKey(key);
    return vst == ERROR_SUCCESS;
}

bool regSetDword(HKEY root, const QString& subKey, const QString& name, DWORD value)
{
    HKEY key = nullptr;
    const LONG st = ::RegCreateKeyExW(root,
                                      reinterpret_cast<LPCWSTR>(subKey.utf16()),
                                      0, nullptr, REG_OPTION_NON_VOLATILE,
                                      KEY_WRITE, nullptr, &key, nullptr);
    if (st != ERROR_SUCCESS)
        return false;

    const LONG vst = ::RegSetValueExW(key,
                                      reinterpret_cast<LPCWSTR>(name.utf16()),
                                      0, REG_DWORD,
                                      reinterpret_cast<const BYTE*>(&value), sizeof(value));
    ::RegCloseKey(key);
    return vst == ERROR_SUCCESS;
}

const wchar_t* kUninstallSubKey =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\SlexionTools";

} // namespace

namespace SxSys {

// =============================================================================
//  权限
// =============================================================================
bool isElevated()
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;

    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const BOOL ok = ::GetTokenInformation(token, TokenElevation,
                                          &elevation, sizeof(elevation), &size);
    ::CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

QString exePath()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}

bool relaunchElevated(const QStringList& args, QString* error)
{
    QString params;
    for (const QString& a : args) {
        if (!params.isEmpty())
            params += QLatin1Char(' ');
        params += (a.contains(QLatin1Char(' ')) ? QStringLiteral("\"%1\"").arg(a) : a);
    }

    const std::wstring file = exePath().toStdWString();
    const std::wstring verb = L"runas";
    const std::wstring param = params.toStdWString();

    SHELLEXECUTEINFOW info{};
    info.cbSize       = sizeof(info);
    info.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    info.lpVerb       = verb.c_str();
    info.lpFile       = file.c_str();
    info.lpParameters = param.empty() ? nullptr : param.c_str();
    info.nShow        = SW_SHOWNORMAL;

    if (!::ShellExecuteExW(&info)) {
        const DWORD err = ::GetLastError();
        if (error) {
            *error = (err == ERROR_CANCELLED)
                         ? QStringLiteral("已取消：未获得管理员授权。")
                         : QStringLiteral("启动提权进程失败（错误码 0x%1）")
                               .arg(err, 8, 16, QLatin1Char('0'));
        }
        return false;
    }

    if (info.hProcess)
        ::CloseHandle(info.hProcess);
    return true;
}

// =============================================================================
//  路径
// =============================================================================
QString desktopDir()           { return knownFolder(FOLDERID_Desktop); }
QString startMenuProgramsDir() { return knownFolder(FOLDERID_Programs); }
QString documentsDir()         { return knownFolder(FOLDERID_Documents); }

QString localAppDataDir()
{
    const QString p = knownFolder(FOLDERID_LocalAppData);
    return p.isEmpty() ? QDir::homePath() : p;
}

QString programFilesDir()
{
    const QString p = knownFolder(FOLDERID_ProgramFiles);
    return p.isEmpty() ? QStringLiteral("C:\\Program Files") : p;
}

// =============================================================================
//  快捷方式
// =============================================================================
bool createShortcut(const QString& lnkPath,
                    const QString& targetPath,
                    const QString& arguments,
                    const QString& workingDir,
                    const QString& description,
                    const QString& iconPath,
                    QString* error)
{
    auto fail = [error](const QString& text, HRESULT hr) {
        if (error)
            *error = QStringLiteral("%1（HRESULT 0x%2）")
                         .arg(text, QString::number(static_cast<quint32>(hr), 16)
                                        .rightJustified(8, QLatin1Char('0')));
        return false;
    };

    // 安装程序主线程没初始化 COM（Qt Widgets 不需要），这里自己初始化，
    // 且用 COINIT_APARTMENTTHREADED —— IShellLink 是 STA 组件。
    const HRESULT co = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    IShellLinkW* link = nullptr;
    HRESULT hr = ::CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (FAILED(hr)) {
        if (SUCCEEDED(co))
            ::CoUninitialize();
        return fail(QStringLiteral("创建 ShellLink 对象失败"), hr);
    }

    const std::wstring wTarget = QDir::toNativeSeparators(targetPath).toStdWString();
    const std::wstring wArgs   = arguments.toStdWString();
    const std::wstring wDir    = QDir::toNativeSeparators(workingDir).toStdWString();
    const std::wstring wDesc   = description.toStdWString();
    const std::wstring wIcon   = QDir::toNativeSeparators(iconPath).toStdWString();

    link->SetPath(wTarget.c_str());
    link->SetArguments(wArgs.c_str());
    link->SetWorkingDirectory(wDir.c_str());
    link->SetDescription(wDesc.c_str());
    link->SetIconLocation(wIcon.c_str(), 0);

    IPersistFile* persist = nullptr;
    hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persist));
    if (SUCCEEDED(hr)) {
        QDir().mkpath(QFileInfo(lnkPath).absolutePath());
        hr = persist->Save(reinterpret_cast<LPCOLESTR>(lnkPath.toStdWString().c_str()),
                           TRUE);
        persist->Release();
    }
    link->Release();
    if (SUCCEEDED(co))
        ::CoUninitialize();

    if (FAILED(hr))
        return fail(QStringLiteral("写入快捷方式失败"), hr);

    if (error)
        error->clear();
    return true;
}

// =============================================================================
//  卸载登记
// =============================================================================
bool writeUninstallEntry(const UninstallInfo& info, QString* error)
{
    const HKEY root = info.allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const QString sub = QString::fromWCharArray(kUninstallSubKey);

    bool ok = true;
    ok = regSetString(root, sub, QStringLiteral("DisplayName"), info.displayName) && ok;
    ok = regSetString(root, sub, QStringLiteral("DisplayVersion"), info.version) && ok;
    ok = regSetString(root, sub, QStringLiteral("Publisher"), info.publisher) && ok;
    ok = regSetString(root, sub, QStringLiteral("InstallLocation"), info.installDir) && ok;
    ok = regSetString(root, sub, QStringLiteral("DisplayIcon"), info.displayIcon) && ok;
    ok = regSetString(root, sub, QStringLiteral("UninstallString"),
                      QStringLiteral("\"%1\" --uninstall").arg(info.uninstaller)) && ok;
    ok = regSetString(root, sub, QStringLiteral("QuietUninstallString"),
                      QStringLiteral("\"%1\" --uninstall --silent").arg(info.uninstaller)) && ok;
    ok = regSetDword(root, sub, QStringLiteral("NoModify"), 1) && ok;
    ok = regSetDword(root, sub, QStringLiteral("NoRepair"), 1) && ok;
    ok = regSetDword(root, sub, QStringLiteral("EstimatedSize"),
                     static_cast<DWORD>(info.estimatedBytes / 1024)) && ok;

    if (!ok) {
        if (error) {
            *error = info.allUsers
                         ? QStringLiteral("写入卸载登记失败（HKLM 需要管理员权限）")
                         : QStringLiteral("写入卸载登记失败（HKCU 被拒绝，可能被安全软件拦截）");
        }
        return false;
    }
    if (error)
        error->clear();
    return true;
}

bool removeUninstallEntry(bool allUsers)
{
    const HKEY root = allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;
    const std::wstring sub = kUninstallSubKey;
    const LONG st = ::RegDeleteTreeW(root, sub.c_str());
    return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND;
}

QString installedDir(bool* allUsersOut)
{
    for (int pass = 0; pass < 2; ++pass) {
        const bool allUsers = (pass == 0);
        const HKEY root = allUsers ? HKEY_LOCAL_MACHINE : HKEY_CURRENT_USER;

        HKEY key = nullptr;
        if (::RegOpenKeyExW(root, kUninstallSubKey, 0, KEY_READ, &key) != ERROR_SUCCESS)
            continue;

        wchar_t buf[1024] = { 0 };
        DWORD size = sizeof(buf);
        DWORD type = 0;
        const LONG st = ::RegQueryValueExW(key,
                                           L"InstallLocation", nullptr, &type,
                                           reinterpret_cast<BYTE*>(buf), &size);
        ::RegCloseKey(key);

        if (st == ERROR_SUCCESS && type == REG_SZ && buf[0] != L'\0') {
            if (allUsersOut)
                *allUsersOut = allUsers;
            return QDir::toNativeSeparators(fromWide(buf));
        }
    }
    return QString();
}

// =============================================================================
//  文件系统
// =============================================================================
quint64 dirSize(const QString& dir)
{
    quint64 sum = 0;
    QDirIterator it(dir, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        sum += static_cast<quint64>(it.fileInfo().size());
    }
    return sum;
}

qint64 freeBytes(const QString& dir)
{
    // 目标目录可能还不存在 → 逐级往上找到第一个存在的父目录再问
    QString probe = QDir::toNativeSeparators(dir);
    while (!probe.isEmpty() && !QFileInfo::exists(probe)) {
        const int slash = probe.lastIndexOf(QLatin1Char('\\'));
        if (slash <= 0)
            break;
        probe.truncate(slash);
    }

    ULARGE_INTEGER freeForUser{};
    if (!::GetDiskFreeSpaceExW(reinterpret_cast<LPCWSTR>(probe.toStdWString().c_str()),
                               &freeForUser, nullptr, nullptr))
        return -1;
    return static_cast<qint64>(freeForUser.QuadPart);
}

bool removeDirRecursive(const QString& dir, QStringList* failed)
{
    QDir root(dir);
    if (!root.exists())
        return true;

    bool allOk = true;
    // 先删文件，再自底向上删目录（QDir::removeRecursively 遇到占用会整体失败，
    // 这里拆开做才能"能删的删掉，删不掉的报告出来"）
    QDirIterator it(dir, QDir::Files | QDir::NoSymLinks | QDir::Hidden,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString file = it.next();
        if (!QFile::remove(file)) {
            allOk = false;
            if (failed)
                failed->append(file);
        }
    }

    QStringList dirs;
    QDirIterator dit(dir, QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden,
                     QDirIterator::Subdirectories);
    while (dit.hasNext())
        dirs.append(dit.next());
    // 深度优先：先深后浅
    std::sort(dirs.begin(), dirs.end(), [](const QString& a, const QString& b) {
        return a.size() > b.size();
    });
    for (const QString& d : dirs) {
        if (!QDir().rmdir(d)) {
            allOk = false;
            if (failed)
                failed->append(d);
        }
    }
    if (!QDir().rmdir(dir)) {
        allOk = false;
        if (failed)
            failed->append(dir);
    }
    return allOk;
}

bool scheduleSelfDelete(const QString& filePath)
{
    const std::wstring path = QDir::toNativeSeparators(filePath).toStdWString();
    return ::MoveFileExW(path.c_str(), nullptr,
                         MOVEFILE_DELAY_UNTIL_REBOOT) != 0;
}

bool pathWritable(const QString& dir)
{
    if (!QDir().mkpath(dir))
        return false;

    const QString probe = QDir(dir).filePath(
        QStringLiteral(".slexion-write-test-%1").arg(::GetCurrentProcessId()));
    QFile f(probe);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write("x");
    f.close();
    return QFile::remove(probe);
}

} // namespace SxSys
