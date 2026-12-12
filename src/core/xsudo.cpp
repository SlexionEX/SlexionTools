// =============================================================================
//  SlexionTools - XSudo 身份启动引擎 (xsudo.cpp)
//  实现细节与提权模型见 xsudo.h 顶部注释。
// =============================================================================

#include "xsudo.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTextStream>
#include <QUuid>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <sddl.h>
#include <userenv.h>   // CreateEnvironmentBlock / DestroyEnvironmentBlock

namespace {

// -----------------------------------------------------------------------------
//  Win32 小工具
// -----------------------------------------------------------------------------
QString winError(DWORD code)
{
    wchar_t* raw = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
                       | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   reinterpret_cast<LPWSTR>(&raw), 0, nullptr);
    QString text = raw ? QString::fromWCharArray(raw) : QStringLiteral("未知错误");
    if (raw)
        LocalFree(raw);
    return QStringLiteral("%1（0x%2）")
        .arg(text.trimmed(), QString::number(code, 16).toUpper());
}

// 展开 %VAR%（例如 %SystemRoot%\System32\cmd.exe）。
// 用 Win32 而不是自己正则替换：系统变量的集合和大小写规则以系统为准。
QString expandEnv(const QString& s)
{
    if (!s.contains(QLatin1Char('%')))
        return s;
    const std::wstring in = s.toStdWString();
    const DWORD need = ExpandEnvironmentStringsW(in.c_str(), nullptr, 0);
    if (need == 0)
        return s;
    std::wstring out(need, L'\0');
    const DWORD written = ExpandEnvironmentStringsW(in.c_str(), out.data(), need);
    if (written == 0 || written > need)
        return s;
    out.resize(written - 1);   // written 含结尾 NUL
    return QString::fromStdWString(out);
}

// 排查用：把每次 XSudo 的目标与包装结果追加到 %TEMP%\SlexionXSudo.log。
// 不写注册表、不弹窗；出问题时直接看最后几行即可。
void appendXSudoLog(const QString& text)
{
    QFile f(QDir(QDir::tempPath()).filePath(QStringLiteral("SlexionXSudo.log")));
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append))
        return;
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    ts << QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
       << QStringLiteral(" | ") << text << Qt::endl;
}

// 目标是控制台程序吗？.bat/.cmd 以及 PE Subsystem == IMAGE_SUBSYSTEM_CONSOLE(3)。
// 只对这类程序做"交互模式保持窗口"包装，GUI 程序不需要也不应该被 cmd 包一层。
bool isConsoleTarget(const QString& exe)
{
    const QString suffix = QFileInfo(exe).suffix().toLower();
    if (suffix == QLatin1String("bat") || suffix == QLatin1String("cmd"))
        return true;

    QFile f(exe);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray head = f.read(0x400);
    f.close();
    if (head.size() < 0x48 || head.at(0) != 'M' || head.at(1) != 'Z')
        return false;

    const auto u16 = [&head](int off) -> quint16 {
        return static_cast<quint16>(static_cast<unsigned char>(head.at(off)))
             | (static_cast<quint16>(static_cast<unsigned char>(head.at(off + 1))) << 8);
    };
    const auto u32 = [&head, &u16](int off) -> quint32 {
        return static_cast<quint32>(u16(off))
             | (static_cast<quint32>(u16(off + 2)) << 16);
    };

    const int pe = static_cast<int>(u32(0x3c));
    if (pe < 0 || pe + 24 > head.size() || head.mid(pe, 4) != QByteArray("PE\0\0", 4))
        return false;
    const int opt = pe + 24;
    if (opt + 70 > head.size())
        return false;
    return u16(opt + 68) == 3;   // IMAGE_SUBSYSTEM_WINDOWS_CUI
}

// 交互模式下的控制台程序：生成一个临时 .cmd 包装脚本，末尾 pause 保持窗口。
// 用脚本而不是一行 cmd /c 的原因：批处理按行展开 %VAR%，set 完后下一行 echo 就能
// 拿到真实退出码；同时彻底避开 & / 引号 / 延迟展开在单行命令里的转义地狱。
// 内容全部 ASCII，路径按系统 ANSI 写入，避免 cmd 读 UTF-8 中文乱码。
QString writeConsoleWrapperBatch(const QString& target, const QString& args,
                                const QString& ecFile)
{
    const QString batch = QDir::toNativeSeparators(QDir(QDir::tempPath()).filePath(
        QStringLiteral("xsudo-wrap-%1.cmd")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces))));

    QFile f(batch);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return QString();

    QByteArray data;
    data += "@echo off\r\n";
    data += "\"" + target.toLocal8Bit() + "\"";
    if (!args.isEmpty())
        data += " " + args.toLocal8Bit();
    data += "\r\n";
    data += "set \"XSudoEC=%ERRORLEVEL%\"\r\n";
    data += "> \"" + ecFile.toLocal8Bit() + "\" echo %XSudoEC%\r\n";
    data += "echo Exit code: %XSudoEC%\r\n";
    data += "pause\r\n";
    data += "exit /b %XSudoEC%\r\n";
    f.write(data);
    f.close();
    appendXSudoLog(QStringLiteral("batch content:\n%1").arg(QString::fromLocal8Bit(data)));
    return batch;
}

// 只禁用这一组"提权类"特权；SeChangeNotifyPrivilege / SeIncreaseWorkingSetPrivilege
// 等普通用户也有的特权必须保留，否则 CreateProcess 出来的 cmd.exe 会 0xC0000142
// （DLL 初始化失败）。
void disablePrivilege(HANDLE token, const wchar_t* name)
{
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    if (LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) {
        tp.Privileges[0].Attributes = 0;
        AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    }
}

QString g_privDiag;   // 诊断用：记录每项特权是否真的打开成功

bool enablePrivilege(HANDLE token, const wchar_t* name)
{
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    if (!LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) {
        g_privDiag += QStringLiteral("%1:lookup-FAIL ").arg(QString::fromWCharArray(name));
        return false;
    }
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const BOOL adjusted = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp),
                                                nullptr, nullptr);
    const DWORD err = GetLastError();
    const bool ok = adjusted && err == ERROR_SUCCESS;
    g_privDiag += QStringLiteral("%1:%2(err=%3) ")
                      .arg(QString::fromWCharArray(name), ok ? QStringLiteral("ON")
                                                             : QStringLiteral("OFF"))
                      .arg(err);
    return ok;
}

void enableRequiredPrivileges(HANDLE token)
{
    // 取 SYSTEM/TI 令牌、创建不同会话进程、用主令牌 CreateProcessAsUser 都要这几项。
    // 逐项调用，RESULT 不作为硬失败条件：有的系统/身份缺其中一两项仍可工作。
    enablePrivilege(token, SE_DEBUG_NAME);
    enablePrivilege(token, SE_ASSIGNPRIMARYTOKEN_NAME);
    enablePrivilege(token, SE_INCREASE_QUOTA_NAME);
    enablePrivilege(token, SE_IMPERSONATE_NAME);
    enablePrivilege(token, SE_TAKE_OWNERSHIP_NAME);
}

// 令牌里是否**存在**某项特权（不看是否已启用）。
// 有的 SYSTEM 进程令牌被裁剪过，连 SeAssignPrimaryTokenPrivilege 都没有，
// 拿它去 CreateProcessAsUser 只会得到 0x5。
bool tokenHasPrivilege(HANDLE token, const wchar_t* name)
{
    LUID wanted{};
    if (!LookupPrivilegeValueW(nullptr, name, &wanted))
        return false;
    DWORD len = 0;
    if (GetTokenInformation(token, TokenPrivileges, nullptr, 0, &len) || len == 0)
        return false;
    std::vector<BYTE> buf(len);
    if (!GetTokenInformation(token, TokenPrivileges, buf.data(), len, &len))
        return false;
    const auto* tp = reinterpret_cast<TOKEN_PRIVILEGES*>(buf.data());
    for (DWORD i = 0; i < tp->PrivilegeCount; ++i) {
        if (tp->Privileges[i].Luid.LowPart == wanted.LowPart
                && tp->Privileges[i].Luid.HighPart == wanted.HighPart)
            return true;
    }
    return false;
}

bool isElevatedToken(HANDLE token)
{
    TOKEN_ELEVATION elev{};
    DWORD len = 0;
    return GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &len)
               && elev.TokenIsElevated != 0;
}

PSID sidFromString(const wchar_t* text)
{
    PSID sid = nullptr;
    ConvertStringSidToSidW(text, &sid);
    return sid;    // 调用方 LocalFree
}

QString sidToString(PSID sid)
{
    if (!sid)
        return QString();
    wchar_t* text = nullptr;
    if (!ConvertSidToStringSidW(sid, &text))
        return QString();
    const QString result = QString::fromWCharArray(text);
    LocalFree(text);
    return result;
}

QString tokenUserSid(HANDLE token)
{
    DWORD len = 0;
    if (GetTokenInformation(token, TokenUser, nullptr, 0, &len) || len == 0)
        return QString();
    std::vector<BYTE> buf(len);
    if (!GetTokenInformation(token, TokenUser, buf.data(), len, &len))
        return QString();
    const auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
    return sidToString(tu->User.Sid);
}

DWORD tokenIntegrityRid(HANDLE token)
{
    DWORD len = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &len) || len == 0)
        return 0;
    std::vector<BYTE> buf(len);
    if (!GetTokenInformation(token, TokenIntegrityLevel, buf.data(), len, &len))
        return 0;
    const auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buf.data());
    if (!label->Label.Sid)
        return 0;
    return *GetSidSubAuthority(label->Label.Sid, 0);
}

QString integrityName(DWORD rid)
{
    switch (rid) {
    case SECURITY_MANDATORY_UNTRUSTED_RID: return QStringLiteral("Untrusted");
    case SECURITY_MANDATORY_LOW_RID:       return QStringLiteral("Low");
    case SECURITY_MANDATORY_MEDIUM_RID:    return QStringLiteral("Medium");
    case SECURITY_MANDATORY_MEDIUM_PLUS_RID: return QStringLiteral("Medium+");
    case SECURITY_MANDATORY_HIGH_RID:      return QStringLiteral("High");
    case SECURITY_MANDATORY_SYSTEM_RID:    return QStringLiteral("System");
    case SECURITY_MANDATORY_PROTECTED_PROCESS_RID: return QStringLiteral("Protected");
    default: return QStringLiteral("0x%1").arg(QString::number(rid, 16));
    }
}

// 从 PID 取一份可用的 Primary 令牌。
// PROCESS_QUERY_LIMITED_INFORMATION 对 PPL 进程也能拿到句柄（winlogon 等），
// 但 OpenProcessToken 仍可能被拒 —— 调用方会自行尝试下一个候选进程。
HANDLE tokenFromPid(DWORD pid)
{
    if (pid == 0 || pid == 4)
        return nullptr;

    HANDLE hProcess = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProcess)
        return nullptr;

    HANDLE hToken = nullptr;
    if (!OpenProcessToken(hProcess, TOKEN_QUERY | TOKEN_DUPLICATE, &hToken)) {
        CloseHandle(hProcess);
        return nullptr;
    }

    HANDLE primary = nullptr;
    const BOOL ok = DuplicateTokenEx(hToken, TOKEN_ALL_ACCESS, nullptr,
                                     SecurityImpersonation, TokenPrimary, &primary);
    CloseHandle(hToken);
    CloseHandle(hProcess);
    return ok ? primary : nullptr;
}

// 遍历进程，按用户 SID 找令牌。
//  exactSid 非空时按完整 SID 匹配；suffix 非空时按 SID 结尾匹配（内置 Administrator = ...-500）。
HANDLE findProcessToken(const wchar_t* exactSid, const QString& suffix,
                        DWORD* outPid, QString* outProcess,
                        const wchar_t* requiredPrivilege = nullptr)
{
    const QString wanted = exactSid ? QString::fromWCharArray(exactSid) : QString();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return nullptr;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    HANDLE found = nullptr;

    if (Process32FirstW(snapshot, &pe)) {
        do {
            HANDLE token = tokenFromPid(pe.th32ProcessID);
            if (!token)
                continue;
            const QString user = tokenUserSid(token);
            const bool match = (!exactSid && !suffix.isEmpty() && user.endsWith(suffix, Qt::CaseInsensitive))
                            || (exactSid && user.compare(wanted, Qt::CaseInsensitive) == 0);
            if (match && (!requiredPrivilege
                          || tokenHasPrivilege(token, requiredPrivilege))) {
                found = token;
                if (outPid)
                    *outPid = pe.th32ProcessID;
                if (outProcess)
                    *outProcess = QString::fromWCharArray(pe.szExeFile);
                break;
            }
            CloseHandle(token);
        } while (Process32NextW(snapshot, &pe));
    }

    CloseHandle(snapshot);
    return found;
}

bool startTrustedInstaller(DWORD* outPid)
{
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm)
        return false;

    SC_HANDLE svc = OpenServiceW(scm, L"TrustedInstaller", SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return false;
    }

    StartServiceW(svc, 0, nullptr);   // 已在运行会返回 ERROR_SERVICE_ALREADY_RUNNING，忽略

    SERVICE_STATUS_PROCESS status{};
    DWORD needed = 0;
    const bool ok = QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                         reinterpret_cast<LPBYTE>(&status),
                                         sizeof(status), &needed);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);

    if (ok && status.dwProcessId != 0) {
        if (outPid)
            *outPid = status.dwProcessId;
        return true;
    }
    return false;
}

// 把令牌里**现有的**特权全部打开。不存在的特权无法凭空加进去，所以不做假。
int enableAllPrivileges(HANDLE token)
{
    DWORD len = 0;
    if (GetTokenInformation(token, TokenPrivileges, nullptr, 0, &len) || len == 0)
        return 0;
    std::vector<BYTE> buf(len);
    if (!GetTokenInformation(token, TokenPrivileges, buf.data(), len, &len))
        return 0;

    auto* tp = reinterpret_cast<TOKEN_PRIVILEGES*>(buf.data());
    for (DWORD i = 0; i < tp->PrivilegeCount; ++i)
        tp->Privileges[i].Attributes |= SE_PRIVILEGE_ENABLED;

    AdjustTokenPrivileges(token, FALSE, tp, len, nullptr, nullptr);
    // ERROR_NOT_ALL_ASSIGNED 表示部分特权本来就不在这张令牌里 —— 不是失败。
    return static_cast<int>(tp->PrivilegeCount);
}

// 交互模式：把令牌会话号改成助手所在会话，并显式指向 winsta0\default。
// SYSTEM / TI 的令牌默认在 Session 0，不这么做就看不见用户桌面。
bool assignInteractiveSession(HANDLE token)
{
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session))
        return false;
    if (session == 0)
        return true;
    return SetTokenInformation(token, TokenSessionId, &session, sizeof(session)) != FALSE;
}

// -----------------------------------------------------------------------------
//  参数文件 / 状态文件
// -----------------------------------------------------------------------------
QString b64encode(const QString& text)
{
    return QString::fromLatin1(text.toUtf8().toBase64());
}

QString b64decode(const QString& text)
{
    return QString::fromUtf8(QByteArray::fromBase64(text.toLatin1()));
}

bool writeParamFile(const QString& path, const XSudo::Options& o, const QString& statusFile)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    ts << QStringLiteral("EXE=") << b64encode(o.exe) << Qt::endl;
    ts << QStringLiteral("ARGS=") << b64encode(o.args) << Qt::endl;
    ts << QStringLiteral("MODE=") << QString::number(static_cast<int>(o.identity)) << Qt::endl;
    ts << QStringLiteral("INTERACTIVE=") << (o.interactive ? QStringLiteral("1") : QStringLiteral("0")) << Qt::endl;
    ts << QStringLiteral("PAUSE=") << (o.pauseAfterFinish ? QStringLiteral("1") : QStringLiteral("0")) << Qt::endl;
    ts << QStringLiteral("TIVIA=") << (o.tiViaSystem ? QStringLiteral("1") : QStringLiteral("0")) << Qt::endl;
    ts << QStringLiteral("USERVIA=") << (o.userViaLinked ? QStringLiteral("1") : QStringLiteral("0")) << Qt::endl;
    ts << QStringLiteral("STATUS=") << b64encode(QDir::toNativeSeparators(statusFile)) << Qt::endl;
    ts << QStringLiteral("END") << Qt::endl;
    f.close();
    return true;
}

struct HelperParams
{
    XSudo::Options o;
    QString statusFile;
    QString paramFile;
    QString error;
};

HelperParams readParamFile(const QString& path)
{
    HelperParams p;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        p.error = QStringLiteral("无法读取参数文件：%1").arg(path);
        return p;
    }
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    QByteArray mode;
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        const QString key = line.left(eq);
        const QString val = line.mid(eq + 1);
        if (key == QLatin1String("EXE"))
            p.o.exe = b64decode(val);
        else if (key == QLatin1String("ARGS"))
            p.o.args = b64decode(val);
        else if (key == QLatin1String("MODE"))
            mode = val.toLatin1();
        else if (key == QLatin1String("INTERACTIVE"))
            p.o.interactive = (val == QLatin1String("1"));
        else if (key == QLatin1String("PAUSE"))
            p.o.pauseAfterFinish = (val == QLatin1String("1"));
        else if (key == QLatin1String("TIVIA"))
            p.o.tiViaSystem = (val == QLatin1String("1"));
        else if (key == QLatin1String("USERVIA"))
            p.o.userViaLinked = (val == QLatin1String("1"));
        else if (key == QLatin1String("STATUS"))
            p.statusFile = b64decode(val);
    }
    f.close();

    bool ok = false;
    const int m = mode.toInt(&ok);
    p.o.identity = ok && m >= 0 && m <= 4
                       ? static_cast<XSudo::Identity>(m)
                       : XSudo::Identity::Users;

    if (p.o.exe.isEmpty())
        p.error = QStringLiteral("参数文件里没有目标程序路径");
    else if (p.statusFile.isEmpty())
        p.error = QStringLiteral("参数文件里没有状态文件路径");
    return p;
}

void writeStatus(const QString& path, bool ok, const QString& message,
                 int exitCode, const QString& identity)
{
    if (path.isEmpty())
        return;
    const QString tmp = path + QStringLiteral(".tmp");
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return;
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    ts << (ok ? QStringLiteral("OK") : QStringLiteral("FAIL")) << Qt::endl;
    ts << QStringLiteral("EXIT=") << exitCode << Qt::endl;
    ts << QStringLiteral("IDENTITY=") << b64encode(identity) << Qt::endl;
    ts << QStringLiteral("MSG=") << b64encode(message) << Qt::endl;
    ts << QStringLiteral("END") << Qt::endl;
    f.close();
    QFile::remove(path);
    QFile::rename(tmp, path);   // 原子落地，主进程不会读到半截内容
}

struct StatusData
{
    bool    ok        = false;
    bool    complete  = false;
    int     exitCode  = -1;
    QString identity;
    QString message;
};

StatusData readStatus(const QString& path)
{
    StatusData s;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return s;
    QTextStream ts(&f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    ts.setEncoding(QStringConverter::Utf8);
#else
    ts.setCodec("UTF-8");
#endif
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line == QLatin1String("OK")) {
            s.ok = true;
        } else if (line == QLatin1String("END")) {
            s.complete = true;
        } else if (line.startsWith(QLatin1String("EXIT="))) {
            s.exitCode = line.mid(5).toInt();
        } else if (line.startsWith(QLatin1String("IDENTITY="))) {
            s.identity = b64decode(line.mid(9));
        } else if (line.startsWith(QLatin1String("MSG="))) {
            s.message = b64decode(line.mid(4));
        }
    }
    f.close();
    return s;
}

// -----------------------------------------------------------------------------
//  助手侧：按身份取令牌
// -----------------------------------------------------------------------------
HANDLE acquireToken(XSudo::Identity id, QString* note, QString* error)
{
    HANDLE self = nullptr;
    // TOKEN_ADJUST_PRIVILEGES 不能省：下面 AdjustTokenPrivileges 要打开
    // SeAssignPrimaryTokenPrivilege / SeIncreaseQuotaPrivilege，少了它
    // AdjustTokenPrivileges 静默失败，CreateProcessAsUser 最后报 0x522。
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_ADJUST_PRIVILEGES, &self)) {
        if (error)
            *error = QStringLiteral("OpenProcessToken 失败：%1").arg(winError(GetLastError()));
        return nullptr;
    }

    // 所有分支都从 self 派生；用之前先把需要的内核特权打开。
    enableRequiredPrivileges(self);

    HANDLE token = nullptr;

    switch (id) {
    case XSudo::Identity::Users: {
        // 1) 从当前令牌派生一份 Primary 令牌作为基底。
        HANDLE base = nullptr;
        // 注意：这里刻意**不**用 TokenLinkedToken。实测在本机（Win11 26H2）
        // 用 UAC 链接令牌 + CreateProcessWithTokenW 创建出来的 cmd.exe
        // 立刻 0xC0000142（DLL 初始化失败）。改为从当前令牌手工构造受限令牌，
        // 保留普通用户该有的特权，只关掉提权类特权，实测正常。
        DuplicateTokenEx(self, TOKEN_ALL_ACCESS, nullptr,
                         SecurityImpersonation, TokenPrimary, &base);

        if (!base) {
            if (error)
                *error = QStringLiteral("复制用户令牌失败：%1").arg(winError(GetLastError()));
            CloseHandle(self);
            return nullptr;
        }

        {
            // 手工构造受限令牌：Administrators deny-only + medium IL +
            // 禁用提权类特权（保留 SeChangeNotifyPrivilege 等普通用户特权）。
            PSID adminSid = sidFromString(L"S-1-5-32-544");
            PSID mediumSid = sidFromString(L"S-1-16-8192");
            HANDLE restricted = nullptr;
            bool restrictedOk = false;
            if (adminSid && mediumSid) {
                SID_AND_ATTRIBUTES deny{};
                deny.Sid = adminSid;
                deny.Attributes = 0;
                // 签名顺序：(token, flags, DisableSidCount, SidsToDisable,
                //                     DeletePrivilegeCount, PrivilegesToDelete,
                //                     RestrictedSidCount, SidsToRestrict, out)
                restrictedOk = CreateRestrictedToken(base, 0,
                                                     1, &deny, 0, nullptr, 0, nullptr,
                                                     &restricted) != FALSE;
                if (restrictedOk) {
                    TOKEN_MANDATORY_LABEL label{};
                    label.Label.Attributes = SE_GROUP_INTEGRITY;
                    label.Label.Sid = mediumSid;
                    SetTokenInformation(restricted, TokenIntegrityLevel, &label, sizeof(label));
                    // 只关提权类特权，保留普通用户必需的几个。
                    disablePrivilege(restricted, SE_DEBUG_NAME);
                    disablePrivilege(restricted, SE_ASSIGNPRIMARYTOKEN_NAME);
                    disablePrivilege(restricted, SE_BACKUP_NAME);
                    disablePrivilege(restricted, SE_RESTORE_NAME);
                    disablePrivilege(restricted, SE_TAKE_OWNERSHIP_NAME);
                    disablePrivilege(restricted, SE_LOAD_DRIVER_NAME);
                    disablePrivilege(restricted, SE_SYSTEM_ENVIRONMENT_NAME);
                    disablePrivilege(restricted, SE_IMPERSONATE_NAME);
                    disablePrivilege(restricted, SE_SECURITY_NAME);
                    disablePrivilege(restricted, SE_CREATE_TOKEN_NAME);
                }
            }
            if (adminSid) LocalFree(adminSid);
            if (mediumSid) LocalFree(mediumSid);

            if (restrictedOk) {
                token = restricted;
                if (note)
                    *note = QStringLiteral("Users：medium IL / Administrators deny-only / "
                                           "提权类特权禁用");
            } else {
                token = base;
                if (note)
                    *note = QStringLiteral("Users：受限令牌创建失败，使用原始令牌（%1）")
                                .arg(winError(GetLastError()));
            }
        }
        if (token != base)
            CloseHandle(base);
        break;
    }

    case XSudo::Identity::Administrator: {
        const QString selfSid = tokenUserSid(self);
        if (selfSid.endsWith(QStringLiteral("-500"), Qt::CaseInsensitive)) {
            DuplicateTokenEx(self, TOKEN_ALL_ACCESS, nullptr,
                             SecurityImpersonation, TokenPrimary, &token);
            if (note)
                *note = QStringLiteral("内置 Administrator（RID 500，当前令牌）");
        } else {
            DWORD pid = 0;
            QString proc;
            token = findProcessToken(nullptr, QStringLiteral("-500"), &pid, &proc);
            if (token) {
                if (note)
                    *note = QStringLiteral("内置 Administrator（取自 %1，PID %2）")
                                .arg(proc).arg(pid);
            } else {
                DuplicateTokenEx(self, TOKEN_ALL_ACCESS, nullptr,
                                 SecurityImpersonation, TokenPrimary, &token);
                if (note)
                    *note = QStringLiteral("当前管理员令牌（系统内没有正在运行的 RID 500 进程）");
            }
        }
        break;
    }

    case XSudo::Identity::System: {
        DWORD pid = 0;
        QString proc;
        token = findProcessToken(L"S-1-5-18", QString(), &pid, &proc,
                                 SE_ASSIGNPRIMARYTOKEN_NAME);
        if (token) {
            if (note)
                *note = QStringLiteral("SYSTEM（取自 %1，PID %2）").arg(proc).arg(pid);
        } else {
            if (error)
                *error = QStringLiteral("找不到可复制的 SYSTEM 令牌（GetLastError=%1）")
                             .arg(winError(GetLastError()));
        }
        break;
    }

    case XSudo::Identity::TrustedInstaller:
    case XSudo::Identity::TrustedInstallerFull: {
        DWORD pid = 0;
        if (!startTrustedInstaller(&pid)) {
            if (error)
                *error = QStringLiteral("无法启动 TrustedInstaller 服务：%1")
                             .arg(winError(GetLastError()));
            break;
        }
        token = tokenFromPid(pid);
        if (!token) {
            if (error)
                *error = QStringLiteral("TrustedInstaller 服务已启动（PID %1），但其令牌无法复制：%2")
                             .arg(pid).arg(winError(GetLastError()));
            break;
        }
        if (id == XSudo::Identity::TrustedInstallerFull) {
            const int n = enableAllPrivileges(token);
            if (note)
                *note = QStringLiteral("TrustedInstaller + 全部现有特权已启用（%1 项）").arg(n);
        } else {
            if (note)
                *note = QStringLiteral("TrustedInstaller（PID %1）").arg(pid);
        }
        break;
    }
    }

    CloseHandle(self);
    if (!token && error && error->isEmpty())
        *error = QStringLiteral("无法获取该身份的令牌（GetLastError=%1）")
                     .arg(winError(GetLastError()));
    return token;
}

// -----------------------------------------------------------------------------
//  TI 两级启动
//
//  TrustedInstaller.exe 是 PPL：管理员 even with SeDebugPrivilege 只能拿到
//  PROCESS_QUERY_LIMITED_INFORMATION，OpenProcessToken 直接 0x5（实测）。
//  以 SYSTEM 运行后则可以取到它的令牌 —— 这也是 gsudo / NSudo 的做法。
//  本层负责：提升管理员 → SYSTEM 助手 → 等结果 →（可选）在用户会话里暂停 → 回写状态。
// -----------------------------------------------------------------------------
HANDLE acquireLinkedUserToken(QString* error)
{
    // UAC 链接令牌虽然能查到，但它是**模拟令牌且模拟级别不足**，
    // DuplicateTokenEx(...TokenPrimary) 会报 0x542，不能直接拿来建进程。
    // 可行做法：从同一用户的 medium IL 进程（典型是 explorer.exe）取主令牌 ——
    // 那就是 Windows 里真实运行着的标准用户令牌。
    HANDLE self = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self)) {
        if (error)
            *error = QStringLiteral("OpenProcessToken 失败：%1").arg(winError(GetLastError()));
        return nullptr;
    }
    const QString userSid = tokenUserSid(self);
    CloseHandle(self);
    if (userSid.isEmpty()) {
        if (error) *error = QStringLiteral("无法读取当前用户 SID");
        return nullptr;
    }

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error) *error = QStringLiteral("无法枚举进程");
        return nullptr;
    }

    HANDLE found = nullptr;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snapshot, &pe)) {
        do {
            HANDLE token = tokenFromPid(pe.th32ProcessID);
            if (!token)
                continue;
            if (tokenUserSid(token).compare(userSid, Qt::CaseInsensitive) == 0
                    && tokenIntegrityRid(token) == SECURITY_MANDATORY_MEDIUM_RID) {
                found = token;   // 已是可直接用于 CreateProcessWithTokenW 的主令牌
                break;
            }
            CloseHandle(token);
        } while (Process32NextW(snapshot, &pe));
    }
    CloseHandle(snapshot);

    if (!found && error)
        *error = QStringLiteral("找不到当前用户的 medium IL 进程（explorer.exe 是否在运行？）");
    return found;
}

// 提升管理员下选 Users：先用链接令牌启动标准用户助手，
// 再由它走 CreateProcessW（已在普通权限下实测通过）启动目标。
bool relayUsersViaLinked(const HelperParams& p)
{
    QString error;
    HANDLE linked = acquireLinkedUserToken(&error);
    if (!linked) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("Users 降权第一阶段失败：%1")
                        .arg(error.isEmpty() ? QStringLiteral("未知错误") : error),
                    -1, QString());
        return true;
    }

    XSudo::Options child = p.o;
    child.userViaLinked    = true;
    child.pauseAfterFinish = false;
    const QString childParam  = p.paramFile + QStringLiteral(".usr");
    const QString childStatus = p.statusFile + QStringLiteral(".usr");
    if (!writeParamFile(childParam, child, childStatus)) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("无法写入 Users 第二阶段参数文件"), -1, QString());
        CloseHandle(linked);
        return true;
    }

    const std::wstring app = QCoreApplication::applicationFilePath().toStdWString();
    const std::wstring pf = childParam.toStdWString();
    std::wstring cmd = L"\"" + app + L"\" --xsudo-run \"" + pf + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessWithTokenW(linked, 0, app.c_str(), cmd.data(),
                                 CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("以标准用户启动助手失败：%1")
                        .arg(winError(GetLastError())), -1, QString());
        CloseHandle(linked);
        QFile::remove(childParam);
        return true;
    }
    CloseHandle(linked);

    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    const StatusData st = readStatus(childStatus);
    if (!st.complete) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("Users 第二阶段助手没有返回结果"), -1, QString());
    } else {
        if (p.o.pauseAfterFinish) {
            const std::wstring title = QStringLiteral("XSudo - 执行完成").toStdWString();
            const std::wstring text = st.message.toStdWString();
            MessageBoxW(nullptr, text.c_str(), title.c_str(),
                        MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        }
        writeStatus(p.statusFile, st.ok, st.message, st.exitCode, st.identity);
    }
    QFile::remove(childStatus);
    QFile::remove(childParam);
    return true;
}

bool relayTiViaSystem(const HelperParams& p)
{
    QString note;
    QString error;
    HANDLE systemToken = acquireToken(XSudo::Identity::System, &note, &error);
    if (!systemToken) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("TI 第一级（取 SYSTEM 令牌）失败：%1")
                        .arg(error.isEmpty() ? QStringLiteral("未知错误") : error),
                    -1, QString());
        return true;
    }

    XSudo::Options child = p.o;
    child.tiViaSystem      = true;
    child.pauseAfterFinish = false;   // 暂停放在用户会话的本层，SYSTEM 的 MessageBox 用户看不到
    const QString childParam  = p.paramFile + QStringLiteral(".ti");
    const QString childStatus = p.statusFile + QStringLiteral(".ti");
    if (!writeParamFile(childParam, child, childStatus)) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("无法写入 TI 第二阶段参数文件：%1").arg(childParam),
                    -1, QString());
        CloseHandle(systemToken);
        return true;
    }

    const std::wstring app = QCoreApplication::applicationFilePath().toStdWString();
    const std::wstring pf = childParam.toStdWString();
    std::wstring cmd = L"\"" + app + L"\" --xsudo-run \"" + pf + L"\"";

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    const BOOL started = CreateProcessWithTokenW(systemToken, 0, app.c_str(), cmd.data(),
                                                 CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!started) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("以 SYSTEM 启动 TI 助手失败：%1")
                        .arg(winError(GetLastError())), -1, QString());
        CloseHandle(systemToken);
        QFile::remove(childParam);
        return true;
    }
    CloseHandle(systemToken);

    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    const StatusData st = readStatus(childStatus);
    if (!st.complete) {
        writeStatus(p.statusFile, false,
                    QStringLiteral("TI 第二阶段助手没有返回结果（可能崩溃或被拦截）"),
                    -1, QString());
    } else {
        if (p.o.pauseAfterFinish) {
            const std::wstring title = QStringLiteral("XSudo - 执行完成").toStdWString();
            const std::wstring text = st.message.toStdWString();
            MessageBoxW(nullptr, text.c_str(), title.c_str(),
                        MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
        }
        writeStatus(p.statusFile, st.ok, st.message, st.exitCode, st.identity);
    }

    QFile::remove(childStatus);
    QFile::remove(childParam);
    return true;
}

// -----------------------------------------------------------------------------
//  助手侧：真正启动目标进程
// -----------------------------------------------------------------------------
void runHelperImpl(const HelperParams& p)
{
    // 提升管理员下的 Users：走链接令牌两级启动，不在这里直接构造受限令牌。
    if (p.o.identity == XSudo::Identity::Users && !p.o.userViaLinked) {
        HANDLE self = nullptr;
        bool elevated = false;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self)) {
            elevated = isElevatedToken(self);
            CloseHandle(self);
        }
        if (elevated) {
            relayUsersViaLinked(p);
            return;
        }
    }

    if ((p.o.identity == XSudo::Identity::TrustedInstaller
         || p.o.identity == XSudo::Identity::TrustedInstallerFull)
            && !p.o.tiViaSystem) {
        relayTiViaSystem(p);
        return;
    }

    QString note;
    QString error;

    // 非提升态下的 Users：当前令牌本身已经 medium IL + Administrators deny-only，
    // "降权"目标已达成。此时进程没有 SeAssignPrimaryTokenPrivilege，
    // CreateProcessAsUser 会失败；直接用 CreateProcessW 沿用当前令牌即可。
    bool plainUsers = false;
    if (p.o.identity == XSudo::Identity::Users) {
        HANDLE self = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self)) {
            plainUsers = !isElevatedToken(self);
            CloseHandle(self);
        }
    }

    HANDLE token = nullptr;
    if (!plainUsers) {
        token = acquireToken(p.o.identity, &note, &error);
        if (!token) {
            writeStatus(p.statusFile, false,
                        error.isEmpty() ? QStringLiteral("取令牌失败") : error, -1, QString());
            return;
        }
    } else {
        note = QStringLiteral("Users：当前令牌已是非提升用户令牌（medium IL），按原令牌启动");
    }

    QString target = p.o.exe;
    std::wstring app = target.toStdWString();
    std::wstring cmd = L"\"" + app + L"\"";
    if (!p.o.args.isEmpty())
        cmd += L" " + p.o.args.toStdWString();

    // 交互模式下控制台程序若自行退出，窗口会立刻消失，看起来就是"黑框一闪而过"。
    // 这里套一层 cmd /c ... & pause 把窗口留住；真实退出码写进临时文件回读。
    QString ecPath;
    QString wrapperBatch;
    bool consoleWrapper = false;
    if (p.o.interactive && isConsoleTarget(target)) {
        ecPath = QDir::toNativeSeparators(QDir(QDir::tempPath()).filePath(
            QStringLiteral("xsudo-ec-%1.txt").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))));
        wrapperBatch = writeConsoleWrapperBatch(target, p.o.args, ecPath);
        if (!wrapperBatch.isEmpty()) {
            QString cmdExe = QDir::toNativeSeparators(
                QStandardPaths::findExecutable(QStringLiteral("cmd.exe")));
            if (cmdExe.isEmpty())
                cmdExe = QStringLiteral("C:\\Windows\\System32\\cmd.exe");
            cmd = L"\"" + cmdExe.toStdWString() + L"\" /d /c call \""
                  + wrapperBatch.toStdWString() + L"\"";
            app = cmdExe.toStdWString();
            consoleWrapper = true;
            appendXSudoLog(QStringLiteral("helper console wrapper=%1 | target=%2 | args=%3")
                               .arg(wrapperBatch, target, p.o.args));
        }
    }
    std::wstring mutableCmd = cmd;   // CreateProcess* 会改写这块缓冲

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = p.o.interactive ? SW_SHOW : SW_HIDE;
    if (p.o.interactive)
        si.lpDesktop = const_cast<wchar_t*>(L"winsta0\\default");

    PROCESS_INFORMATION pi{};
    DWORD flags = p.o.interactive ? 0u : CREATE_NO_WINDOW;
    // GUI 父进程直接拉控制台子进程时，标准输入可能不是有效控制台句柄，
    // pause 会立刻失败 → 黑框一闪、退出码 1。显式新建控制台把 stdin/out/err 接上。
    if (consoleWrapper)
        flags |= CREATE_NEW_CONSOLE;
    BOOL created = FALSE;

    // 用修改后的令牌创建进程时，继承调用者环境是不够的：
    // 缺失 USERPROFILE/APPDATA/SYSTEMROOT 一致性会让子进程 0xC0000142。
    // SYSTEM/TI 分支实测不需要，但 Users 降权令牌必须有独立环境块。
    LPVOID envBlock = nullptr;
    if (!plainUsers && p.o.identity == XSudo::Identity::Users
            && CreateEnvironmentBlock(&envBlock, token, FALSE)) {
        flags |= CREATE_UNICODE_ENVIRONMENT;
    }

    // 【关键】提升后的管理员令牌通常**没有** SeAssignPrimaryTokenPrivilege
    // （实测 AdjustTokenPrivileges 返回 1300=ERROR_NOT_ALL_ASSIGNED），
    // 而 CreateProcessAsUser 用 SYSTEM/TI 令牌创建进程时检查的是**调用线程**的特权。
    // 所以先短暂模拟 SYSTEM/TI 令牌，借它的 SeAssignPrimaryTokenPrivilege 创建进程，
    // 随后立刻 RevertToSelf。AdminBridge 也是同样的原理。
    HANDLE impersonation = nullptr;
    bool impersonating = false;
    HANDLE privilegeToken = nullptr;
    // 用 SYSTEM 令牌模拟当前线程，借它的 SeAssignPrimaryTokenPrivilege。
    // Users 分支尤其需要这样做：降权令牌本身没有这个特权，而且
    // CreateProcessWithTokenW 配受限令牌创建出的 cmd.exe 会 0xC0000142。
    if (!plainUsers) {
        if (p.o.identity == XSudo::Identity::Users) {
            QString n, e;
            privilegeToken = acquireToken(XSudo::Identity::System, &n, &e);
        }
        HANDLE src = privilegeToken ? privilegeToken : token;
        enablePrivilege(src, SE_ASSIGNPRIMARYTOKEN_NAME);
        enablePrivilege(src, SE_INCREASE_QUOTA_NAME);
        if (DuplicateTokenEx(src, TOKEN_ALL_ACCESS, nullptr,
                             SecurityImpersonation, TokenImpersonation, &impersonation)
                && SetThreadToken(nullptr, impersonation)) {
            impersonating = true;
        }
    }

    // 只有 SYSTEM / TI 的令牌默认在 Session 0，才需要改会话号。
    // SetTokenInformation(TokenSessionId) 同样要 SeAssignPrimaryTokenPrivilege，
    // 所以必须在上面的模拟生效之后做（在提升管理员身份下做会报 0x522）。
    const bool needSessionFix = (!plainUsers && p.o.identity == XSudo::Identity::Users)
                             || p.o.identity == XSudo::Identity::System
                             || p.o.identity == XSudo::Identity::TrustedInstaller
                             || p.o.identity == XSudo::Identity::TrustedInstallerFull;
    if (p.o.interactive && needSessionFix && !assignInteractiveSession(token)) {
        const DWORD err = GetLastError();
        if (impersonating)
            RevertToSelf();
        if (impersonation)
            CloseHandle(impersonation);
        if (privilegeToken)
            CloseHandle(privilegeToken);
        writeStatus(p.statusFile, false,
                    QStringLiteral("设置交互会话失败：%1").arg(winError(err)),
                    -1, QString());
        if (!ecPath.isEmpty())
            QFile::remove(ecPath);
        if (!wrapperBatch.isEmpty())
            QFile::remove(wrapperBatch);
        CloseHandle(token);
        return;
    }

    appendXSudoLog(QStringLiteral("create app=%1 | cmd=%2 | flags=0x%3")
                       .arg(QString::fromStdWString(app),
                            QString::fromStdWString(cmd),
                            QString::number(flags, 16)));
    DWORD createErr = 0;
    if (plainUsers) {
        created = CreateProcessW(app.c_str(), mutableCmd.data(),
                                 nullptr, nullptr, FALSE, flags,
                                 nullptr, nullptr, &si, &pi);
    } else {
        created = CreateProcessAsUserW(token, app.c_str(), mutableCmd.data(),
                                       nullptr, nullptr, FALSE, flags,
                                       envBlock, nullptr, &si, &pi);
        createErr = created ? 0 : GetLastError();
        if (!created) {
            // CreateProcessWithTokenW 只要求 SeImpersonatePrivilege，
            // 在部分系统上比 CreateProcessAsUser 少一道权限检查。
            std::wstring fallbackCmd = cmd;
            created = CreateProcessWithTokenW(token, 0, app.c_str(), fallbackCmd.data(),
                                              flags, envBlock, nullptr, &si, &pi);
            if (created)
                createErr = 0;
        }
    }

    if (envBlock)
        DestroyEnvironmentBlock(envBlock);
    if (impersonating)
        RevertToSelf();
    if (impersonation)
        CloseHandle(impersonation);
    if (privilegeToken)
        CloseHandle(privilegeToken);

    if (!created) {
        // 不能在这里再取 GetLastError()：RevertToSelf / CloseHandle 已经改写了它。
        const DWORD err = plainUsers ? GetLastError() : createErr;
        const QString detail = (err == ERROR_PRIVILEGE_NOT_HELD)
            ? QStringLiteral("调用令牌缺少 SeAssignPrimaryTokenPrivilege / SeIncreaseQuotaPrivilege：%1")
                  .arg(winError(err))
            : winError(err);
        QString elevated = QStringLiteral("?");
        HANDLE dbg = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &dbg)) {
            elevated = isElevatedToken(dbg) ? QStringLiteral("yes") : QStringLiteral("no");
            CloseHandle(dbg);
        }
        writeStatus(p.statusFile, false,
                    QStringLiteral("%1 失败：%2 | elevated=%3 | impersonating=%4 | 特权：%5")
                        .arg(plainUsers ? QStringLiteral("CreateProcessW")
                                        : QStringLiteral("CreateProcessAsUser"),
                             detail, elevated,
                             impersonating ? QStringLiteral("yes") : QStringLiteral("no"),
                             g_privDiag),
                    -1, QString());
        if (!ecPath.isEmpty())
            QFile::remove(ecPath);
        if (!wrapperBatch.isEmpty())
            QFile::remove(wrapperBatch);
        if (token)
            CloseHandle(token);
        return;
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);

    // cmd /c ... & pause 自己的退出码通常是 0；用包装前写下的真实退出码覆盖。
    if (!ecPath.isEmpty()) {
        QFile ef(ecPath);
        if (ef.open(QIODevice::ReadOnly)) {
            bool ok = false;
            const int real = QString::fromUtf8(ef.readAll()).trimmed().toInt(&ok);
            if (ok)
                exitCode = static_cast<DWORD>(real);
            ef.close();
        }
        QFile::remove(ecPath);
    }
    if (!wrapperBatch.isEmpty())
        QFile::remove(wrapperBatch);

    // 回读子进程的真实身份，而不是把"请求了什么"当作"得到了什么"。
    QString actual;
    HANDLE childToken = nullptr;
    if (OpenProcessToken(pi.hProcess, TOKEN_QUERY, &childToken)) {
        const DWORD rid = tokenIntegrityRid(childToken);
        actual = QStringLiteral("%1 · IL=%2")
                     .arg(tokenUserSid(childToken), integrityName(rid));
        CloseHandle(childToken);
    } else {
        actual = QStringLiteral("无法回读子进程令牌（%1）").arg(winError(GetLastError()));
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(token);

    const QString message = QStringLiteral("%1\n退出码：%2\n实际身份：%3")
                                .arg(note).arg(exitCode).arg(actual);

    if (p.o.pauseAfterFinish) {
        const std::wstring title = QStringLiteral("XSudo - 执行完成").toStdWString();
        const std::wstring text = message.toStdWString();
        MessageBoxW(nullptr, text.c_str(), title.c_str(), MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
    }

    appendXSudoLog(QStringLiteral("done exit=%1 | identity=%2 | note=%3")
                       .arg(exitCode).arg(actual, note));
    writeStatus(p.statusFile, true, message, static_cast<int>(exitCode), actual);
}

} // namespace

// =============================================================================
//  对外接口
// =============================================================================
namespace XSudo {

QString normalizeExePath(const QString& input)
{
    QString s = input.trimmed();

    // 从资源管理器"复制为路径"会带首尾引号；直接传给 QFileInfo::exists 会判不存在。
    while (s.size() >= 2
           && ((s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"')))
               || (s.startsWith(QLatin1Char('\'')) && s.endsWith(QLatin1Char('\''))))) {
        s = s.mid(1, s.size() - 2).trimmed();
    }

    s = expandEnv(s);
    if (s.startsWith(QLatin1String("~/")) || s.startsWith(QLatin1String("~\\")))
        s = QDir::homePath() + s.mid(2);

    // 光写 cmd.exe / notepad.exe：从 PATH 里找，而不是碰运气用当前目录。
    if (!s.contains(QLatin1Char('/')) && !s.contains(QLatin1Char('\\'))
            && !QFileInfo(s).isAbsolute()) {
        const QString found = QStandardPaths::findExecutable(s);
        if (!found.isEmpty())
            s = found;
    }

    if (!QFileInfo(s).isAbsolute())
        s = QDir::current().absoluteFilePath(s);

    // 顺序不能反：QDir::cleanPath 内部统一用 '/'，会把刚转好的反斜杠又改回正斜杠。
    // cmd / batch 执行 "C:/Windows/System32/cmd.exe" 会报“文件名、目录名或卷标语法不正确”
    // 并返回 1，所以必须最后一步再 toNativeSeparators。
    return QDir::toNativeSeparators(QDir::cleanPath(s));
}

QString identityName(Identity id)
{
    switch (id) {
    case Identity::Users:                return QStringLiteral("Users（真正降权）");
    case Identity::Administrator:        return QStringLiteral("Administrator（内置管理员）");
    case Identity::System:               return QStringLiteral("SYSTEM");
    case Identity::TrustedInstaller:     return QStringLiteral("TI（TrustedInstaller）");
    case Identity::TrustedInstallerFull: return QStringLiteral("TI 特权全开");
    }
    return QStringLiteral("未知身份");
}

QString identityHint(Identity id)
{
    switch (id) {
    case Identity::Users:
        return QStringLiteral("当前用户的非提升令牌：medium 完整性、Administrators 为 deny-only、全部特权禁用。");
    case Identity::Administrator:
        return QStringLiteral("提升后的管理员令牌；若系统里有内置 Administrator（RID 500）进程则取它的令牌。");
    case Identity::System:
        return QStringLiteral("LocalSystem。普通权限下点运行时会请求一次 UAC 确认，无需先手动提权本工具。");
    case Identity::TrustedInstaller:
        return QStringLiteral("启动（或复用）TrustedInstaller 服务并取其令牌，用于安装/替换受保护的系统文件。");
    case Identity::TrustedInstallerFull:
        return QStringLiteral("TI 令牌并把其中所有现存特权设为启用；权限最强，仅用于确实需要的场景。");
    }
    return QString();
}

bool isHelperArg(const QString& arg)
{
    return arg == QLatin1String("--xsudo-run");
}

int runHelper(const QString& paramFile)
{
    HelperParams p = readParamFile(paramFile);
    p.paramFile = paramFile;
    if (!p.error.isEmpty()) {
        writeStatus(p.statusFile, false, p.error, -1, QString());
        return 1;
    }
    runHelperImpl(p);
    return 0;
}

Result launch(const Options& o)
{
    Result r;
    if (o.exe.trimmed().isEmpty()) {
        r.message = QStringLiteral("请先填写程序路径。");
        return r;
    }

    // 助手可能在别的 CWD / 高完整性上下文里跑；必须把整理后的绝对路径写进参数文件，
    // 否则"对话框认得出、助手找不到"就表现为路径不被识别。
    Options actual = o;
    actual.exe = normalizeExePath(o.exe);
    appendXSudoLog(QStringLiteral("launch exe=%1 | args=%2 | identity=%3 | interactive=%4 | pause=%5")
                       .arg(actual.exe, actual.args,
                            QString::number(static_cast<int>(actual.identity)),
                            actual.interactive ? QStringLiteral("1") : QStringLiteral("0"),
                            actual.pauseAfterFinish ? QStringLiteral("1") : QStringLiteral("0")));
    if (!QFileInfo(actual.exe).isFile()) {
        r.message = QStringLiteral("程序不存在或不是文件：%1").arg(actual.exe);
        return r;
    }

    const QString tag = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString temp = QDir::tempPath();
    const QString paramFile  = QDir(temp).filePath(QStringLiteral("xsudo-%1.param").arg(tag));
    const QString statusFile = QDir(temp).filePath(QStringLiteral("xsudo-%1.status").arg(tag));

    if (!writeParamFile(paramFile, actual, statusFile)) {
        r.message = QStringLiteral("无法写入临时参数文件：%1").arg(paramFile);
        return r;
    }

    const QString self = QCoreApplication::applicationFilePath();

    HANDLE hHelper = nullptr;
    if (o.identity == Identity::Users) {
        // 降权不需要 UAC：助手以当前权限运行即可。
        // 参数拆成两个独立 argv，绝不把引号塞进单个参数 —— QProcess 在 Windows
        // 上会重新拼接命令行，内嵌引号会被二次转义，助手解析到的路径就带引号了。
        if (!QProcess::startDetached(self,
                                     QStringList{QStringLiteral("--xsudo-run"), paramFile})) {
            r.message = QStringLiteral("无法启动 XSudo 助手进程。");
            QFile::remove(paramFile);
            return r;
        }
    } else {
        // 一条 runas = 一次 UAC 确认。已是高完整性时 Windows 会直接放行，不再弹框。
        const std::wstring file = self.toStdWString();
        const std::wstring pf = QDir::toNativeSeparators(paramFile).toStdWString();
        std::wstring params = L"--xsudo-run \"" + pf + L"\"";
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = file.c_str();
        sei.lpParameters = params.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei)) {
            const DWORD err = GetLastError();
            if (err == ERROR_CANCELLED) {
                r.cancelled = true;
                r.message = QStringLiteral("已取消 UAC 提权请求。");
            } else {
                r.message = QStringLiteral("请求 UAC 提权失败：%1").arg(winError(err));
            }
            QFile::remove(paramFile);
            return r;
        }
        hHelper = sei.hProcess;    // SEE_MASK_NOCLOSEPROCESS：需要 CloseHandle
    }

    // 助手写状态文件是原子替换；看到完整的 END 才算数。
    // pause 打开时助手会等用户点确认，所以这里最多等 10 分钟，且持续处理事件。
    QElapsedTimer timer;
    timer.start();
    StatusData status;
    while (!status.complete && timer.elapsed() < 600000) {
        if (QFile::exists(statusFile)) {
            status = readStatus(statusFile);
            if (status.complete)
                break;
        }
        if (hHelper && WaitForSingleObject(hHelper, 0) == WAIT_OBJECT_0
                && !QFile::exists(statusFile)) {
            // 助手退出却没写状态（例如被杀软拦掉），不要空等到超时。
            break;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    if (hHelper)
        CloseHandle(hHelper);

    if (!status.complete) {
        r.message = QStringLiteral("等待 XSudo 助手超时或助手异常退出。\n"
                                   "参数文件：%1").arg(paramFile);
        QFile::remove(statusFile);
        return r;
    }

    r.ok = status.ok;
    r.exitCode = status.exitCode;
    r.message = status.message.isEmpty()
                    ? QStringLiteral("已完成，退出码 %1").arg(status.exitCode)
                    : status.message;

    QFile::remove(paramFile);
    QFile::remove(statusFile);
    return r;
}

} // namespace XSudo
