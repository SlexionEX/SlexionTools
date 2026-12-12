// =============================================================================
//  SlexionTools - RegUtil 注册表工具类实现 (regutil.cpp)
// -----------------------------------------------------------------------------
//  全部使用 advapi32 原生 API 实现，无第三方依赖。
//
//  ！！风险警告！！
//   修改注册表存在系统风险，高危操作可能导致系统异常，修改前务必备份。
//   错误使用（例如删除 System\CurrentControlSet 下的键）可能导致系统无法启动。
//   本文件所有写操作都带有明确的错误返回，调用方必须检查返回值。
// =============================================================================

#include "regutil.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QStandardPaths>
#include <QStringConverter>
#include <QStringList>
#include <QRegularExpression>

#include <string>
#include <vector>
#include <cstring>

// WIN32_LEAN_AND_MEAN 会把 shellapi.h 排除在 windows.h 之外，
// 而 ShellExecuteExW（提权重启）需要它，这里显式包含。
#include <shellapi.h>
// SetEntriesInAclW / GetSecurityDescriptorDacl / BuildTrusteeWithSidW
// 都在 aclapi.h 里，windows.h 不包含它。
#include <aclapi.h>
// ConvertSidToStringSidW
#include <sddl.h>

// =============================================================================
//  匿名命名空间：内部小工具
// =============================================================================
namespace {

// 最后一次错误信息（本类只在 GUI 主线程使用，无需加锁）
QString g_lastError;

QString lstatusToString(LSTATUS st)
{
    if (st == ERROR_SUCCESS)
        return QStringLiteral("成功");

    LPWSTR buffer = nullptr;
    const DWORD len = ::FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        static_cast<DWORD>(st),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr);

    QString message;
    if (len > 0 && buffer) {
        message = QString::fromWCharArray(buffer, static_cast<int>(len)).trimmed();
        ::LocalFree(buffer);
    }
    if (message.isEmpty())
        message = QStringLiteral("系统未提供错误描述");

    return QStringLiteral("%1 (错误码 0x%2)")
            .arg(message, QString::number(static_cast<quint32>(st), 16)
                              .rightJustified(8, QLatin1Char('0')));
}

// 规范化子键路径：统一分隔符、去掉首尾反斜杠
QString normalizeSubKey(const QString& path)
{
    QString s = path;
    s.replace(QLatin1Char('/'), QLatin1Char('\\'));
    while (s.startsWith(QLatin1Char('\\')))
        s.remove(0, 1);
    while (s.endsWith(QLatin1Char('\\')))
        s.chop(1);
    return s;
}

// ".reg" 文件里字符串的转义：\ 和 " 需要加反斜杠
QString escapeForRegFile(const QString& s)
{
    QString out;
    out.reserve(s.size() + 8);
    for (const QChar c : s) {
        if (c == QLatin1Char('\\'))
            out += QStringLiteral("\\\\");
        else if (c == QLatin1Char('"'))
            out += QStringLiteral("\\\"");
        else
            out += c;
    }
    return out;
}

// -----------------------------------------------------------------------------
//  权限诊断用的小工具
// -----------------------------------------------------------------------------
// SID → "DOMAIN\Name"，查不到就返回 SID 字符串
QString sidToAccountName(PSID sid)
{
    if (!sid || !::IsValidSid(sid))
        return QString();

    wchar_t name[256]  = { 0 };
    wchar_t domain[256] = { 0 };
    DWORD nameLen = 256, domainLen = 256;
    SID_NAME_USE use = SidTypeUnknown;

    if (::LookupAccountSidW(nullptr, sid, name, &nameLen, domain, &domainLen, &use)) {
        if (domain[0] != L'\0')
            return QString::fromWCharArray(domain) + QLatin1Char('\\')
                   + QString::fromWCharArray(name);
        return QString::fromWCharArray(name);
    }

    // 查不到（例如已删除的账户）时退化为 SID 字符串
    LPWSTR str = nullptr;
    if (::ConvertSidToStringSidW(sid, &str)) {
        const QString s = QString::fromWCharArray(str);
        ::LocalFree(str);
        return s;
    }
    return QString();
}

// 读键的所有者（仅需 READ_CONTROL 权限）
QString keyOwnerName(HKEY key)
{
    DWORD size = 0;
    ::RegGetKeySecurity(key, OWNER_SECURITY_INFORMATION, nullptr, &size);
    if (size == 0)
        return QString();

    std::vector<BYTE> buffer(size, 0);
    auto* sd = reinterpret_cast<PSECURITY_DESCRIPTOR>(buffer.data());
    if (::RegGetKeySecurity(key, OWNER_SECURITY_INFORMATION, sd, &size) != ERROR_SUCCESS)
        return QString();

    PSID owner = nullptr;
    BOOL defaulted = FALSE;
    if (!::GetSecurityDescriptorOwner(sd, &owner, &defaulted))
        return QString();
    return sidToAccountName(owner);
}

// 当前进程用户的 SID（拷贝进 out；失败返回 false）
bool currentUserSid(std::vector<BYTE>* out)
{
    out->assign(SECURITY_MAX_SID_SIZE, 0);
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;

    DWORD need = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &need);
    std::vector<BYTE> info(need, 0);
    const BOOL ok = ::GetTokenInformation(token, TokenUser, info.data(), need, &need);
    ::CloseHandle(token);
    if (!ok)
        return false;

    const auto* user = reinterpret_cast<const TOKEN_USER*>(info.data());
    const DWORD len = ::GetLengthSid(user->User.Sid);
    if (len == 0 || len > out->size())
        return false;
    std::memcpy(out->data(), user->User.Sid, len);
    return true;
}

// 往 EXPLICIT_ACCESS 列表里追加一条授权 ACE
void addGrant(std::vector<EXPLICIT_ACCESS_W>* list, PSID sid, DWORD rights)
{
    if (!sid || !::IsValidSid(sid))
        return;
    EXPLICIT_ACCESS_W e{};
    e.grfAccessPermissions = rights;
    e.grfAccessMode        = GRANT_ACCESS;
    e.grfInheritance       = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    ::BuildTrusteeWithSidW(&e.Trustee, sid);
    list->push_back(e);
}

// 键的默认读权限：KEY_READ = READ_CONTROL | QUERY_VALUE | ENUMERATE_SUB_KEYS | NOTIFY
const DWORD kReadRights = KEY_READ;

// 访问掩码 → 人读得懂的描述。够用即可，不追求覆盖每一个位。
QString rightsText(DWORD mask)
{
    if (mask == KEY_ALL_ACCESS)
        return QStringLiteral("全权");
    // 单项权限写成具体名字，否则"拒绝 0x00000002"没人看得懂
    switch (mask) {
    case KEY_SET_VALUE:      return QStringLiteral("写值");
    case KEY_QUERY_VALUE:    return QStringLiteral("读值");
    case KEY_CREATE_SUB_KEY: return QStringLiteral("建子键");
    case WRITE_DAC:          return QStringLiteral("改权限");
    case DELETE:             return QStringLiteral("删除");
    default: break;
    }
    const bool r = (mask & KEY_READ) == KEY_READ;
    const bool w = (mask & KEY_WRITE) == KEY_WRITE;
    if (r && w)
        return QStringLiteral("读写");
    if (w)
        return QStringLiteral("写");
    if (r)
        return QStringLiteral("读");
    return QStringLiteral("0x%1")
        .arg(QString::number(mask, 16).rightJustified(8, QLatin1Char('0')));
}

// 键 DACL 摘要：谁、允许还是拒绝、哪些权限、是不是继承来的。
//   ★ 诊断"提权了却仍被拒绝访问"时，这一行才是关键证据 ——
//     拒绝 ACE 优先于允许 ACE，所以"补了允许 ACE 也没用"只有它解释得清。
QString describeDacl(HKEY root, const std::wstring& wpath, REGSAM sam)
{
    HKEY key = nullptr;
    const LSTATUS openErr = ::RegOpenKeyExW(root, wpath.c_str(), 0, READ_CONTROL | sam, &key);
    if (openErr != ERROR_SUCCESS) {
        if (openErr == ERROR_FILE_NOT_FOUND)
            return QStringLiteral("键 DACL：键还不存在");
        return QStringLiteral("键 DACL：读不出来（连 READ_CONTROL 都被拒）");
    }

    DWORD size = 0;
    if (::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, nullptr, &size)
            != ERROR_INSUFFICIENT_BUFFER
        || size == 0) {
        ::RegCloseKey(key);
        return QStringLiteral("键 DACL：读不出来");
    }
    std::vector<BYTE> buffer(size, 0);
    auto* sd = reinterpret_cast<PSECURITY_DESCRIPTOR>(buffer.data());
    if (::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &size) != ERROR_SUCCESS) {
        ::RegCloseKey(key);
        return QStringLiteral("键 DACL：读不出来");
    }
    ::RegCloseKey(key);

    SECURITY_DESCRIPTOR_CONTROL ctrl = 0;
    DWORD revision = 0;
    ::GetSecurityDescriptorControl(sd, &ctrl, &revision);
    const bool prot = (ctrl & SE_DACL_PROTECTED) != 0;

    PACL acl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    if (!::GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted) || !present || !acl)
        return QStringLiteral("键 DACL：没有 DACL（等于所有人都能读写）");

    QStringList items;
    int denyCount = 0;
    const WORD count = acl->AceCount;
    for (WORD i = 0; i < count && items.size() < 6; ++i) {
        LPVOID raw = nullptr;
        if (!::GetAce(acl, i, &raw))
            continue;
        const auto* hdr = static_cast<const ACE_HEADER*>(raw);
        QString kind;
        DWORD  mask = 0;
        PSID   sid  = nullptr;
        if (hdr->AceType == ACCESS_ALLOWED_ACE_TYPE) {
            const auto* a = static_cast<const ACCESS_ALLOWED_ACE*>(raw);
            mask = a->Mask;
            sid  = reinterpret_cast<PSID>(const_cast<DWORD*>(&a->SidStart));
            kind = QStringLiteral("允许");
        } else if (hdr->AceType == ACCESS_DENIED_ACE_TYPE) {
            const auto* d = static_cast<const ACCESS_DENIED_ACE*>(raw);
            mask = d->Mask;
            sid  = reinterpret_cast<PSID>(const_cast<DWORD*>(&d->SidStart));
            kind = QStringLiteral("拒绝");
            ++denyCount;
        } else {
            continue;   // 审计类 ACE 与能否写入无关
        }
        items << QStringLiteral("%1 %2 %3%4")
                     .arg(sidToAccountName(sid), kind, rightsText(mask),
                          (hdr->AceFlags & INHERITED_ACE) ? QStringLiteral("(继承)")
                                                          : QString());
    }

    QString text = QStringLiteral("键 DACL（%1）：%2")
                       .arg(prot ? QStringLiteral("已保护，不继承父键")
                                 : QStringLiteral("可继承"),
                            items.join(QStringLiteral("；")));
    if (count > static_cast<WORD>(items.size()))
        text += QStringLiteral("；…共 %1 条").arg(count);
    if (denyCount > 0)
        text += QStringLiteral(" ← 含 %1 条拒绝 ACE").arg(denyCount);
    return text;
}

// 往同一把键里写一个临时值再删掉。
//   用途：区分"整把键的写入都被拦截"（安全软件/系统策略）与"只有目标值带独立保护"。
//   —— 键本身能带 DACL，单个值在主对象管理器里也是独立的安全对象，
//      所以"键能写、这个值不能写"是真实存在的情形，不能一概归为"没权限"。
bool probeValueWritable(HKEY root, const std::wstring& wpath, REGSAM sam)
{
    HKEY key = nullptr;
    if (::RegOpenKeyExW(root, wpath.c_str(), 0, KEY_SET_VALUE | KEY_QUERY_VALUE | sam, &key)
        != ERROR_SUCCESS)
        return false;

    static const wchar_t* kProbe = L"__SlexionWriteProbe";
    const DWORD value = 0x5EED1234u;
    const LSTATUS st = ::RegSetValueExW(key, kProbe, 0, REG_DWORD,
                                        reinterpret_cast<const BYTE*>(&value), sizeof(value));
    if (st == ERROR_SUCCESS)
        ::RegDeleteValueW(key, kProbe);
    ::RegCloseKey(key);
    return st == ERROR_SUCCESS;
}

// 把现有 DACL 导出成 SDDL 文本，供"重建权限"前留证
QString daclSddl(PSECURITY_DESCRIPTOR sd)
{
    LPWSTR text = nullptr;
    if (!::ConvertSecurityDescriptorToStringSecurityDescriptorW(
            sd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, nullptr))
        return QString();
    const QString out = QString::fromWCharArray(text);
    ::LocalFree(text);
    return out;
}

} // namespace

// =============================================================================
//  View / 路径工具
// =============================================================================
REGSAM RegUtil::samForView(View view)
{
    switch (view) {
    case View::Force32: return KEY_WOW64_32KEY;   // 0x0200
    case View::Force64: return KEY_WOW64_64KEY;   // 0x0100
    case View::Auto:
    default:            return 0;                 // 跟随进程默认视图
    }
}

void RegUtil::splitParent(const QString& path, QString* parent, QString* leaf)
{
    const int pos = path.lastIndexOf(QLatin1Char('\\'));
    if (pos < 0) {
        if (parent) parent->clear();
        if (leaf)   *leaf = path;
        return;
    }
    if (parent) *parent = path.left(pos);
    if (leaf)   *leaf = path.mid(pos + 1);
}

HKEY RegUtil::rootFromName(const QString& name, QString* rest)
{
    const QString upper = name.trimmed().toUpper();
    static const struct { const wchar_t* text; HKEY key; } kRoots[] = {
        { L"HKEY_CLASSES_ROOT",     HKEY_CLASSES_ROOT     },
        { L"HKEY_CURRENT_USER",     HKEY_CURRENT_USER     },
        { L"HKEY_LOCAL_MACHINE",    HKEY_LOCAL_MACHINE    },
        { L"HKEY_USERS",            HKEY_USERS            },
        { L"HKEY_CURRENT_CONFIG",   HKEY_CURRENT_CONFIG   },
        { L"HKCR",                  HKEY_CLASSES_ROOT     },
        { L"HKCU",                  HKEY_CURRENT_USER     },
        { L"HKLM",                  HKEY_LOCAL_MACHINE    },
        { L"HKU",                   HKEY_USERS            },
        { L"HKCC",                  HKEY_CURRENT_CONFIG   }
    };

    for (const auto& entry : kRoots) {
        const QString keyName = QString::fromWCharArray(entry.text);
        if (upper == keyName) {
            if (rest) rest->clear();
            return entry.key;
        }
        if (upper.startsWith(keyName + QLatin1Char('\\'))) {
            if (rest) *rest = normalizeSubKey(name.trimmed().mid(keyName.size() + 1));
            return entry.key;
        }
    }
    return nullptr;
}

QString RegUtil::rootName(HKEY root)
{
    if (root == HKEY_CLASSES_ROOT)   return QStringLiteral("HKEY_CLASSES_ROOT");
    if (root == HKEY_CURRENT_USER)   return QStringLiteral("HKEY_CURRENT_USER");
    if (root == HKEY_LOCAL_MACHINE)  return QStringLiteral("HKEY_LOCAL_MACHINE");
    if (root == HKEY_USERS)          return QStringLiteral("HKEY_USERS");
    if (root == HKEY_CURRENT_CONFIG) return QStringLiteral("HKEY_CURRENT_CONFIG");
    if (root == HKEY_PERFORMANCE_DATA) return QStringLiteral("HKEY_PERFORMANCE_DATA");
    return QStringLiteral("HKEY_UNKNOWN");
}

QString RegUtil::lastError()
{
    return g_lastError;
}

void RegUtil::setLastError(const QString& message)
{
    g_lastError = message;
}

const char* RegUtil::typeName(DWORD type)
{
    switch (type) {
    case REG_SZ:                  return "REG_SZ";
    case REG_EXPAND_SZ:           return "REG_EXPAND_SZ";
    case REG_MULTI_SZ:            return "REG_MULTI_SZ";
    case REG_DWORD:               return "REG_DWORD";
    case REG_QWORD:               return "REG_QWORD";
    case REG_BINARY:              return "REG_BINARY";
    case REG_NONE:                return "REG_NONE";
    case REG_DWORD_BIG_ENDIAN:    return "REG_DWORD_BIG_ENDIAN";
    case REG_LINK:                return "REG_LINK";
    case REG_RESOURCE_LIST:       return "REG_RESOURCE_LIST";
    default:                      return "REG_UNKNOWN";
    }
}

// =============================================================================
//  权限检测 / 提权
// =============================================================================
bool RegUtil::isRunningAsAdmin()
{
    HANDLE token = nullptr;
    // TOKEN_QUERY 就够，不需要 TOKEN_ADJUST_PRIVILEGES
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token)) {
        setLastError(QStringLiteral("OpenProcessToken 失败：%1")
                         .arg(lstatusToString(::GetLastError())));
        return false;
    }

    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    const BOOL ok = ::GetTokenInformation(token, TokenElevation,
                                          &elevation, sizeof(elevation), &returned);
    const DWORD lastErr = ::GetLastError();
    ::CloseHandle(token);

    if (!ok) {
        setLastError(QStringLiteral("GetTokenInformation 失败：%1")
                         .arg(lstatusToString(lastErr)));
        return false;
    }

    // TokenIsElevated != 0 表示管理员权限。注意：即使"管理员账户"，
    // 在 UAC 未提升的情况下该值依然是 0，这正是我们需要的结果。
    return elevation.TokenIsElevated != 0;
}

bool RegUtil::relaunchAsAdministrator()
{
    wchar_t exePath[MAX_PATH * 2] = { 0 };
    const DWORD len = ::GetModuleFileNameW(nullptr, exePath, MAX_PATH * 2);
    if (len == 0 || len >= MAX_PATH * 2) {
        setLastError(QStringLiteral("GetModuleFileNameW 失败"));
        return false;
    }

    // 透传原有命令行参数（跳过第 0 个 argv，即程序自身路径）
    QString params;
    const QStringList args = QCoreApplication::arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (i > 1)
            params += QLatin1Char(' ');
        // 简单引号包裹，避免带空格路径被拆开
        params += (args.at(i).contains(QLatin1Char(' '))
                       ? QLatin1String("\"") + args.at(i) + QLatin1String("\"")
                       : args.at(i));
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    sei.lpVerb       = L"runas";          // 请求 UAC 提升
    sei.lpFile       = exePath;
    sei.lpParameters = params.isEmpty() ? nullptr
                                        : reinterpret_cast<LPCWSTR>(params.utf16());
    sei.nShow        = SW_SHOWNORMAL;

    if (!::ShellExecuteExW(&sei)) {
        const DWORD err = ::GetLastError();
        // ERROR_CANCELLED = 用户点了 UAC 的"否"
        if (err == ERROR_CANCELLED)
            setLastError(QStringLiteral("用户取消了 UAC 提权请求"));
        else
            setLastError(QStringLiteral("ShellExecuteExW(runas) 失败：%1")
                             .arg(lstatusToString(err)));
        return false;
    }

    if (sei.hProcess)
        ::CloseHandle(sei.hProcess);

    setLastError(QString());
    return true;
}

// =============================================================================
//  权限诊断 / 修复
// -----------------------------------------------------------------------------
//  【为什么需要】
//   真实案例：往 HKLM\SOFTWARE\Policies\Microsoft\Dsh 写值，返回"拒绝访问"，
//   但进程明明是提权的。原因不是"没管理员权限"，而是**新建出来的键继承了父键
//   被削弱过的 DACL** —— 当前进程只能在父键下建子键，建出来的子键却没有写权限。
//   这类失败如果只报"拒绝访问"，使用者和开发者都无从下手，因此这里做两件事：
//     1) describeKeyAccess()：逐项探测"读/写值/建子键/改权限"到底哪项被拒；
//     2) repairKeyDacl()：仅在被拒后，把 SYSTEM / Administrators / 当前用户
//        三条"完全控制"ACE **追加**进该键的 DACL，然后由调用方重试一次。
//   注意是"追加"而不是"替换"：原有一条都不删，避免影响其它读取者。
// =============================================================================
QString RegUtil::describeKeyAccess(HKEY root, const QString& subKey, View view)
{
    const QString path = normalizeSubKey(subKey);
    const REGSAM  sam  = samForView(view);
    const std::wstring wpath = path.toStdWString();

    struct Probe { const char* label; REGSAM right; };
    const Probe probes[] = {
        { "读",     KEY_READ },
        { "写值",   KEY_SET_VALUE },
        { "建子键", KEY_CREATE_SUB_KEY },
        { "改权限", WRITE_DAC },
    };

    QStringList access;
    for (const Probe& p : probes) {
        HKEY k = nullptr;
        const LSTATUS st = ::RegOpenKeyExW(root, wpath.c_str(), 0, p.right | sam, &k);
        const QString label = QString::fromUtf8(p.label);
        if (st == ERROR_SUCCESS) {
            access << QStringLiteral("%1=可").arg(label);
            ::RegCloseKey(k);
        } else if (st == ERROR_FILE_NOT_FOUND) {
            access << QStringLiteral("%1=键不存在").arg(label);
        } else {
            access << QStringLiteral("%1=否(0x%2)")
                          .arg(label,
                               QString::number(static_cast<quint32>(st), 16)
                                   .rightJustified(8, QLatin1Char('0')));
        }
    }

    QString owner;
    HKEY k = nullptr;
    if (::RegOpenKeyExW(root, wpath.c_str(), 0, READ_CONTROL | sam, &k) == ERROR_SUCCESS) {
        owner = keyOwnerName(k);
        ::RegCloseKey(k);
    }

    QString text = QStringLiteral("权限诊断：提权=%1；%2")
                       .arg(isRunningAsAdmin() ? QStringLiteral("是") : QStringLiteral("否"),
                            access.join(QStringLiteral("、")));
    if (!owner.isEmpty())
        text += QStringLiteral("；所有者=%1").arg(owner);

    // 光有"哪一项=否"还不够：拒绝 ACE 优先于允许 ACE，所以"补了权限也没用"
    // 只有把 DACL 原文列出来才解释得清。
    text += QLatin1Char('\n') + describeDacl(root, wpath, sam);
    return text;
}

bool RegUtil::repairKeyDacl(HKEY root, const QString& subKey, View view, QString* detail)
{
    const QString path = normalizeSubKey(subKey);
    const REGSAM  sam  = samForView(view);
    const std::wstring wpath = path.toStdWString();

    // READ_CONTROL 用来读出现有 DACL，WRITE_DAC 用来写回去。
    // 只要当前进程是该键的所有者，即使 DACL 里没给它写权限，这两项也是隐含允许的。
    HKEY key = nullptr;
    LSTATUS st = ::RegOpenKeyExW(root, wpath.c_str(), 0, READ_CONTROL | WRITE_DAC | sam, &key);
    if (st != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("无法打开该键的权限（%1）").arg(lstatusToString(st));
        return false;
    }

    DWORD size = 0;
    st = ::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, nullptr, &size);
    if (st != ERROR_INSUFFICIENT_BUFFER || size == 0) {
        if (detail)
            *detail = QStringLiteral("读不出该键的 DACL（%1）").arg(lstatusToString(st));
        ::RegCloseKey(key);
        return false;
    }

    std::vector<BYTE> buffer(size, 0);
    auto* sd = reinterpret_cast<PSECURITY_DESCRIPTOR>(buffer.data());
    st = ::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &size);
    if (st != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("读不出该键的 DACL（%1）").arg(lstatusToString(st));
        ::RegCloseKey(key);
        return false;
    }

    PACL oldAcl        = nullptr;
    BOOL daclPresent   = FALSE;
    BOOL daclDefaulted = FALSE;
    if (!::GetSecurityDescriptorDacl(sd, &daclPresent, &oldAcl, &daclDefaulted)) {
        if (detail)
            *detail = QStringLiteral("DACL 解析失败");
        ::RegCloseKey(key);
        return false;
    }

    std::vector<EXPLICIT_ACCESS_W> entries;

    // 补齐顺序照着 Windows 默认 ACL 来：三类主体给完全控制，两类给只读。
    // ⚠ 只读那两条不能省：小组件这类功能由 UWP 宿主（Widgets.exe 等）读策略，
    //   如果新建的键只剩管理员能读，策略写进去了也没人读得到，等于"写了没用"。
    BYTE sidBuffer[SECURITY_MAX_SID_SIZE] = { 0 };
    DWORD sidLen = sizeof(sidBuffer);

    // 1) SYSTEM
    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinLocalSystemSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, KEY_ALL_ACCESS);

    // 2) BUILTIN\Administrators
    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, KEY_ALL_ACCESS);

    // 3) 当前进程用户（降权后仍可用）
    std::vector<BYTE> userSid;
    if (currentUserSid(&userSid))
        addGrant(&entries, userSid.data(), KEY_ALL_ACCESS);

    // 4) Authenticated Users（普通用户进程读策略）
    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinAuthenticatedUserSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, kReadRights);

    // 5) ALL APPLICATION PACKAGES（UWP / 打包应用读策略）
    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, kReadRights);

    if (entries.empty()) {
        if (detail)
            *detail = QStringLiteral("没有可用的受托人 SID");
        ::RegCloseKey(key);
        return false;
    }

    PACL newAcl = nullptr;
    const DWORD aclErr = ::SetEntriesInAclW(static_cast<ULONG>(entries.size()), entries.data(),
                                            daclPresent ? oldAcl : nullptr, &newAcl);
    if (aclErr != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("合并 DACL 失败（%1）").arg(lstatusToString(aclErr));
        ::RegCloseKey(key);
        return false;
    }

    const DWORD setErr = ::SetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION,
                                           nullptr, nullptr, newAcl, nullptr);
    ::LocalFree(newAcl);
    ::RegCloseKey(key);

    if (setErr != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("写回 DACL 失败（%1）").arg(lstatusToString(setErr));
        return false;
    }

    if (detail)
        detail->clear();
    return true;
}

bool RegUtil::rebuildKeyDacl(HKEY root, const QString& subKey, View view, QString* detail,
                             QString* sddlBackupPath)
{
    const QString path = normalizeSubKey(subKey);
    const REGSAM  sam  = samForView(view);
    const std::wstring wpath = path.toStdWString();

    HKEY key = nullptr;
    LSTATUS st = ::RegOpenKeyExW(root, wpath.c_str(), 0, READ_CONTROL | WRITE_DAC | sam, &key);
    if (st != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("拿不到改权限的权限（%1）").arg(lstatusToString(st));
        return false;
    }

    // 1) 先把现有 DACL 存成 SDDL 文本 —— 重建是不可逆的，必须留证。
    DWORD size = 0;
    st = ::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, nullptr, &size);
    if (st != ERROR_INSUFFICIENT_BUFFER || size == 0) {
        if (detail)
            *detail = QStringLiteral("读不出该键的 DACL（%1）").arg(lstatusToString(st));
        ::RegCloseKey(key);
        return false;
    }
    std::vector<BYTE> buffer(size, 0);
    auto* sd = reinterpret_cast<PSECURITY_DESCRIPTOR>(buffer.data());
    st = ::RegGetKeySecurity(key, DACL_SECURITY_INFORMATION, sd, &size);
    if (st != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("读不出该键的 DACL（%1）").arg(lstatusToString(st));
        ::RegCloseKey(key);
        return false;
    }

    const QString sddl = daclSddl(sd);
    if (!sddl.isEmpty()) {
        QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        dir += QStringLiteral("/SlexionTools-backups");
        if (QDir().mkpath(dir)) {
            QString leaf = path;
            leaf.replace(QLatin1Char('\\'), QLatin1Char('_'));
            const QString file =
                QStringLiteral("%1/%2_dacl_%3.txt")
                    .arg(dir, leaf,
                         QDateTime::currentDateTime()
                             .toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
            QFile out(file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                const QString body =
                    QStringLiteral("# SlexionTools 重建注册表键权限前的原始 DACL\n"
                                   "# 键      : %1\\%2\n"
                                   "# 时间    : %3\n"
                                   "# SDDL    : %4\n")
                        .arg(rootName(root), path,
                             QDateTime::currentDateTime().toString(Qt::ISODate), sddl);
                out.write(body.toUtf8());
                out.close();
                if (sddlBackupPath)
                    *sddlBackupPath = file;
            }
        }
    }

    // 2) 以 Windows 默认形态重建整条 DACL（不传 oldAcl ⇒ 一条旧 ACE 都不保留）。
    //    ⚠ 这是"确认键权限已被收紧到写不进去"之后的最后一步，会覆盖而非合并原有 ACE，
    //      所以调用点必须严格把关（见 writeRaw 里的证据判定）。
    std::vector<EXPLICIT_ACCESS_W> entries;
    BYTE sidBuffer[SECURITY_MAX_SID_SIZE] = { 0 };
    DWORD sidLen = sizeof(sidBuffer);

    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinLocalSystemSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, KEY_ALL_ACCESS);

    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, KEY_ALL_ACCESS);

    std::vector<BYTE> userSid;
    if (currentUserSid(&userSid))
        addGrant(&entries, userSid.data(), KEY_ALL_ACCESS);

    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinAuthenticatedUserSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, kReadRights);

    sidLen = sizeof(sidBuffer);
    if (::CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, sidBuffer, &sidLen))
        addGrant(&entries, sidBuffer, kReadRights);

    PACL newAcl = nullptr;
    const DWORD aclErr = ::SetEntriesInAclW(static_cast<ULONG>(entries.size()), entries.data(),
                                            nullptr, &newAcl);
    if (aclErr != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("重建 DACL 失败（%1）").arg(lstatusToString(aclErr));
        ::RegCloseKey(key);
        return false;
    }

    // 不传 UNPROTECTED_DACL_SECURITY_INFORMATION ⇒ 新 DACL 被标记为"受保护"，
    // 父键的继承 ACE（包括把我们挡在外面的那条）就此失效。
    const DWORD setErr = ::SetSecurityInfo(key, SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION,
                                           nullptr, nullptr, newAcl, nullptr);
    ::LocalFree(newAcl);
    ::RegCloseKey(key);

    if (setErr != ERROR_SUCCESS) {
        if (detail)
            *detail = QStringLiteral("写回重建后的 DACL 失败（%1）").arg(lstatusToString(setErr));
        return false;
    }

    if (detail)
        detail->clear();
    return true;
}

// =============================================================================
//  底层读写
// =============================================================================
bool RegUtil::readRaw(HKEY root, const QString& subKey, const QString& valueName,
                      DWORD* type, QByteArray* data, View view)
{
    const QString path = normalizeSubKey(subKey);
    HKEY key = nullptr;
    LSTATUS st = ::RegOpenKeyExW(root,
                                 reinterpret_cast<LPCWSTR>(path.utf16()),
                                 0,
                                 KEY_QUERY_VALUE | samForView(view),
                                 &key);
    if (st != ERROR_SUCCESS) {
        setLastError(QStringLiteral("打开键 [%1\\%2] 失败：%3")
                         .arg(rootName(root), path, lstatusToString(st)));
        return false;
    }

    DWORD valueType = 0;
    DWORD size = 0;
    // 第一步：查询类型与大小
    st = ::RegQueryValueExW(key,
                            valueName.isEmpty() ? nullptr
                                                : reinterpret_cast<LPCWSTR>(valueName.utf16()),
                            nullptr, &valueType, nullptr, &size);
    if (st != ERROR_SUCCESS) {
        ::RegCloseKey(key);
        setLastError(QStringLiteral("读取值 [%1] 失败：%2")
                         .arg(valueName.isEmpty() ? QStringLiteral("(默认)") : valueName,
                              lstatusToString(st)));
        return false;
    }

    QByteArray buffer;
    buffer.resize(static_cast<int>(size));
    if (size > 0) {
        DWORD readSize = size;
        // 第二步：真正读取数据
        st = ::RegQueryValueExW(key,
                                valueName.isEmpty() ? nullptr
                                                    : reinterpret_cast<LPCWSTR>(valueName.utf16()),
                                nullptr, &valueType,
                                reinterpret_cast<LPBYTE>(buffer.data()), &readSize);
        if (st != ERROR_SUCCESS) {
            ::RegCloseKey(key);
            setLastError(QStringLiteral("读取值数据 [%1] 失败：%2")
                             .arg(valueName, lstatusToString(st)));
            return false;
        }
        buffer.resize(static_cast<int>(readSize));
    }

    ::RegCloseKey(key);

    if (type) *type = valueType;
    if (data) *data = buffer;
    setLastError(QString());
    return true;
}

bool RegUtil::readRawValue(HKEY root, const QString& subKey, const QString& valueName,
                           DWORD* type, QByteArray* data, View view)
{
    return readRaw(root, subKey, valueName, type, data, view);
}

bool RegUtil::writeRaw(HKEY root, const QString& subKey, const QString& valueName,
                       DWORD type, const void* data, DWORD size, View view,
                       bool createIfMissing)
{
    const QString path = normalizeSubKey(subKey);
    if (path.isEmpty()) {
        setLastError(QStringLiteral("子键路径为空，拒绝写入"));
        return false;
    }

    auto openKey = [&](HKEY* out) -> LSTATUS {
        if (createIfMissing) {
            DWORD disposition = 0;
            // REG_OPTION_NON_VOLATILE：重启后保留（绝大多数系统设置都是这个）
            return ::RegCreateKeyExW(root,
                                     reinterpret_cast<LPCWSTR>(path.utf16()),
                                     0, nullptr, REG_OPTION_NON_VOLATILE,
                                     KEY_SET_VALUE | samForView(view),
                                     nullptr, out, &disposition);
        }
        return ::RegOpenKeyExW(root,
                               reinterpret_cast<LPCWSTR>(path.utf16()),
                               0, KEY_SET_VALUE | samForView(view), out);
    };

    auto setValue = [&](HKEY h) {
        return ::RegSetValueExW(h,
                                valueName.isEmpty() ? nullptr
                                                    : reinterpret_cast<LPCWSTR>(valueName.utf16()),
                                0, type,
                                reinterpret_cast<const BYTE*>(data), size);
    };

    // ------------------------------------------------------------------
    //  写入：最多三轮，每一轮都对应一种**有证据**的失败原因
    //    ① 直写。
    //    ② 键打不开（拒绝访问）→ 追加允许 ACE 再试。典型成因：新建的子键继承了
    //       父键上被削弱（或显式拒绝）的 DACL。
    //    ③ 仍被拒、且键本身已经能打开 ⇒ 键级权限不是瓶颈：要么这个值带着独立的
    //       安全描述符（注册表的值在对象管理器里也是独立的安全对象），要么写入被
    //       安全软件/系统策略在驱动层拦截。先用"往同一键写个临时值"把两者分开。
    //  只有拿到证据才动手，避免把"没权限"的误判升级成乱改安全策略。
    // ------------------------------------------------------------------
    HKEY    key        = nullptr;
    LSTATUS st         = ERROR_SUCCESS;
    QString repairNote;
    QString probeNote;
    bool    opened     = false;

    for (int attempt = 0; attempt < 3; ++attempt) {
        key    = nullptr;
        opened = false;
        st     = openKey(&key);

        if (st == ERROR_SUCCESS) {
            opened = true;
            st     = setValue(key);
            ::RegCloseKey(key);
        }

        if (st != ERROR_ACCESS_DENIED || attempt == 2)
            break;

        // 键根本不存在时补权限没有意义（那是"没权限建键"，不是"建出来的键只读"）。
        if (!keyExists(root, path, view))
            break;

        QString detail;
        if (attempt == 0) {
            if (!repairKeyDacl(root, path, view, &detail)) {
                if (!detail.isEmpty())
                    repairNote = QStringLiteral("；补齐键权限失败：%1").arg(detail);
                break;
            }
            repairNote = QStringLiteral("（该键权限不足，已补齐后重试）");
            continue;
        }

        // attempt == 1：键既然能用 KEY_SET_VALUE 打开，键级 ACL 就是达标的，
        // 再去重建 DACL 只会白白覆盖别人的安全设置。
        if (opened)
            break;

        QString sddlFile;
        if (!rebuildKeyDacl(root, path, view, &detail, &sddlFile)) {
            if (!detail.isEmpty())
                repairNote = QStringLiteral("；重建键权限失败：%1").arg(detail);
            break;
        }
        repairNote = QStringLiteral("（该键权限被收紧到无法写入，已按系统默认形态重建后重试）");
        if (!sddlFile.isEmpty())
            repairNote += QStringLiteral("，原权限已存 %1").arg(QDir::toNativeSeparators(sddlFile));
    }

    // ------------------------------------------------------------------
    //  键级权限已达标、值却仍写不进去 —— 说明拦截不在 ACL 这一层
    //    ★ 关键推理：句柄既然是用 KEY_SET_VALUE 打开的，说明打开时的访问检查已经通过；
    //      之后对同一个句柄写值不会再走一遍键的 DACL。所以这里仍然报"拒绝访问"，
    //      只可能是有东西在 **驱动层拦截写入**（安全软件的"系统加固"、策略保护、
    //      EDR 的注册表回调等）。
    //    再用"往同一键写个临时值"分清是"整把键被拦"还是"按值名拦截"。
    //    这两种都不该由本工具去绕过 —— 绕过安全产品是另一回事，不属于调优工具。
    // ------------------------------------------------------------------
    if (st == ERROR_ACCESS_DENIED && opened) {
        const std::wstring wpath = path.toStdWString();
        const REGSAM rsam = samForView(view);
        if (probeValueWritable(root, wpath, rsam)) {
            probeNote = QStringLiteral(
                "往同一键写临时值成功 → 拦截是按**值名**做的（安全软件的系统加固常见做法），"
                "不是权限问题，本工具不会绕过");
        } else {
            probeNote = QStringLiteral(
                "往同一键写临时值也失败 → 拦截是针对整个路径的（安全软件 / 系统策略），"
                "不是权限问题，本工具不会绕过");
        }
    }

    if (st != ERROR_SUCCESS) {
        // 光给"拒绝访问"没法排查：把卡在哪一步、键的权限与 DACL 原文、
        // 以及写入探测的结论一并带出去。
        const QString target =
            valueName.isEmpty()
                ? QStringLiteral("%1\\%2（默认值）").arg(rootName(root), path)
                : QStringLiteral("%1\\%2 → %3").arg(rootName(root), path, valueName);

        QStringList lines;
        lines << QStringLiteral("%1失败：%2%3")
                     .arg(opened ? QStringLiteral("写入值") : QStringLiteral("打开/创建键"),
                          lstatusToString(st), repairNote);
        lines << QStringLiteral("目标：%1").arg(target);
        lines << describeKeyAccess(root, path, view);   // 内含 DACL 原文摘要
        if (!probeNote.isEmpty())
            lines << QStringLiteral("写入探测：%1").arg(probeNote);

        QString text = lines.join(QLatin1Char('\n'));
        text.replace(QLatin1Char('\n'), QStringLiteral("\n   "));
        setLastError(text);
        return false;
    }

    // 成功就是成功：lastError 只在失败时有意义。
    // 上面若发生过"补权限后重试"，已经没有必要再告诉使用者了（目的已达成），
    // 留一句非空文本反而会让上层误以为是残留错误。
    setLastError(QString());
    return true;
}

// =============================================================================
//  查询
// =============================================================================
bool RegUtil::keyExists(HKEY root, const QString& subKey, View view)
{
    const QString path = normalizeSubKey(subKey);
    HKEY key = nullptr;
    const LSTATUS st = ::RegOpenKeyExW(root,
                                       reinterpret_cast<LPCWSTR>(path.utf16()),
                                       0, KEY_READ | samForView(view), &key);
    if (st == ERROR_SUCCESS) {
        ::RegCloseKey(key);
        return true;
    }
    return false;
}

bool RegUtil::queryValueType(HKEY root, const QString& subKey, const QString& valueName,
                             DWORD* type, View view)
{
    DWORD  t = 0;
    QByteArray d;
    if (!readRaw(root, subKey, valueName, &t, &d, view))
        return false;
    if (type) *type = t;
    return true;
}

bool RegUtil::valueExists(HKEY root, const QString& subKey, const QString& valueName,
                          View view)
{
    return queryValueType(root, subKey, valueName, nullptr, view);
}

// =============================================================================
//  读取
// =============================================================================
bool RegUtil::readDword(HKEY root, const QString& subKey, const QString& valueName,
                        quint32* out, View view)
{
    DWORD type = 0;
    QByteArray data;
    if (!readRaw(root, subKey, valueName, &type, &data, view))
        return false;
    if (out)
        *out = (data.size() >= 4) ? *reinterpret_cast<const quint32*>(data.constData()) : 0;
    return true;
}

bool RegUtil::readQword(HKEY root, const QString& subKey, const QString& valueName,
                        quint64* out, View view)
{
    DWORD type = 0;
    QByteArray data;
    if (!readRaw(root, subKey, valueName, &type, &data, view))
        return false;
    if (out)
        *out = (data.size() >= 8) ? *reinterpret_cast<const quint64*>(data.constData()) : 0;
    return true;
}

bool RegUtil::readString(HKEY root, const QString& subKey, const QString& valueName,
                         QString* out, bool expandEnv, View view)
{
    DWORD type = 0;
    QByteArray data;
    if (!readRaw(root, subKey, valueName, &type, &data, view))
        return false;

    QString text = utf16FromBytes(data);
    if (expandEnv && !text.isEmpty()) {
        std::vector<wchar_t> buffer(32768, L'\0');
        const DWORD n = ::ExpandEnvironmentStringsW(
            reinterpret_cast<LPCWSTR>(text.utf16()),
            buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n > 0 && n <= buffer.size())
            text = QString::fromWCharArray(buffer.data(), static_cast<int>(n) - 1);
    }

    if (out) *out = text;
    return true;
}

bool RegUtil::readMultiString(HKEY root, const QString& subKey, const QString& valueName,
                              QStringList* out, View view)
{
    DWORD type = 0;
    QByteArray data;
    if (!readRaw(root, subKey, valueName, &type, &data, view))
        return false;

    QStringList list;
    const int count = data.size() / 2;
    QString current;
    for (int i = 0; i < count; ++i) {
        const char16_t ch = reinterpret_cast<const char16_t*>(data.constData())[i];
        if (ch == u'\0') {
            if (!current.isEmpty())
                list << current;
            current.clear();
        } else {
            current += QChar(ch);
        }
    }
    if (out) *out = list;
    return true;
}

bool RegUtil::readBinary(HKEY root, const QString& subKey, const QString& valueName,
                         QByteArray* out, View view)
{
    DWORD type = 0;
    QByteArray data;
    if (!readRaw(root, subKey, valueName, &type, &data, view))
        return false;
    if (out) *out = data;
    return true;
}

// =============================================================================
//  写入
// =============================================================================
bool RegUtil::writeDword(HKEY root, const QString& subKey, const QString& valueName,
                         quint32 value, View view, bool createIfMissing)
{
    // 注册表 DWORD 是小端序，x86/x64 上直接取地址即可
    return writeRaw(root, subKey, valueName, REG_DWORD, &value, sizeof(value),
                    view, createIfMissing);
}

bool RegUtil::writeQword(HKEY root, const QString& subKey, const QString& valueName,
                         quint64 value, View view, bool createIfMissing)
{
    return writeRaw(root, subKey, valueName, REG_QWORD, &value, sizeof(value),
                    view, createIfMissing);
}

bool RegUtil::writeString(HKEY root, const QString& subKey, const QString& valueName,
                          const QString& value, bool expand, View view, bool createIfMissing)
{
    // REG_SZ 必须带结尾的 UTF-16 NUL，长度为 (字符数 + 1) * 2
    const QByteArray bytes = bytesFromUtf16(value);
    return writeRaw(root, subKey, valueName,
                    expand ? REG_EXPAND_SZ : REG_SZ,
                    bytes.constData(), static_cast<DWORD>(bytes.size()),
                    view, createIfMissing);
}

bool RegUtil::writeMultiString(HKEY root, const QString& subKey, const QString& valueName,
                               const QStringList& value, View view, bool createIfMissing)
{
    QByteArray bytes;
    for (const QString& line : value)
        bytes += bytesFromUtf16(line);   // 每项自带结尾 NUL
    bytes.append(char(0));
    bytes.append(char(0));               // 整体结束符

    return writeRaw(root, subKey, valueName, REG_MULTI_SZ,
                    bytes.constData(), static_cast<DWORD>(bytes.size()),
                    view, createIfMissing);
}

bool RegUtil::writeBinary(HKEY root, const QString& subKey, const QString& valueName,
                          const QByteArray& value, View view, bool createIfMissing)
{
    return writeRaw(root, subKey, valueName, REG_BINARY,
                    value.constData(), static_cast<DWORD>(value.size()),
                    view, createIfMissing);
}

bool RegUtil::writeRawValue(HKEY root, const QString& subKey, const QString& valueName,
                            DWORD type, const QByteArray& data,
                            View view, bool createIfMissing)
{
    return writeRaw(root, subKey, valueName, type,
                    data.constData(), static_cast<DWORD>(data.size()),
                    view, createIfMissing);
}

bool RegUtil::createKey(HKEY root, const QString& subKey, View view)
{
    const QString path = normalizeSubKey(subKey);
    if (path.isEmpty()) {
        setLastError(QStringLiteral("子键路径为空"));
        return false;
    }

    HKEY key = nullptr;
    DWORD disposition = 0;
    const LSTATUS st = ::RegCreateKeyExW(root,
                                         reinterpret_cast<LPCWSTR>(path.utf16()),
                                         0, nullptr, REG_OPTION_NON_VOLATILE,
                                         KEY_WRITE | samForView(view),
                                         nullptr, &key, &disposition);
    if (st != ERROR_SUCCESS) {
        setLastError(QStringLiteral("创建键 [%1\\%2] 失败：%3")
                         .arg(rootName(root), path, lstatusToString(st)));
        return false;
    }
    ::RegCloseKey(key);
    setLastError(QString());
    return true;
}

// =============================================================================
//  删除
// =============================================================================
bool RegUtil::deleteValue(HKEY root, const QString& subKey, const QString& valueName,
                          View view)
{
    const QString path = normalizeSubKey(subKey);

    // 与 writeRaw 同样的两轮策略：删除同样需要 KEY_SET_VALUE，
    // 遇到"键打得开但没写权限"（父键 ACE 不继承造成）时补权限后重试一次，
    // 否则会出现"能改、却还不回去"的不对称行为。
    HKEY    key        = nullptr;
    LSTATUS st         = ERROR_SUCCESS;
    QString repairNote;
    bool    opened     = false;

    for (int attempt = 0; attempt < 2; ++attempt) {
        key    = nullptr;
        st     = ::RegOpenKeyExW(root,
                                 reinterpret_cast<LPCWSTR>(path.utf16()),
                                 0, KEY_SET_VALUE | samForView(view), &key);
        opened = (st == ERROR_SUCCESS);

        if (opened) {
            st = ::RegDeleteValueW(key,
                                   valueName.isEmpty()
                                       ? nullptr
                                       : reinterpret_cast<LPCWSTR>(valueName.utf16()));
            ::RegCloseKey(key);
        }

        if (st != ERROR_ACCESS_DENIED || attempt == 1)
            break;
        if (!keyExists(root, path, view))
            break;

        QString detail;
        if (!repairKeyDacl(root, path, view, &detail)) {
            if (!detail.isEmpty())
                repairNote = QStringLiteral("；自动补齐权限未成功：%1").arg(detail);
            break;
        }
        repairNote = QStringLiteral("（该键权限缺失，已自动补齐）");
    }

    if (st != ERROR_SUCCESS) {
        const QString target = valueName.isEmpty()
                                   ? QStringLiteral("%1\\%2（默认值）").arg(rootName(root), path)
                                   : QStringLiteral("%1\\%2 → %3").arg(rootName(root), path, valueName);
        setLastError(QStringLiteral("%1失败：%2%3\n   目标：%4\n   %5")
                         .arg(opened ? QStringLiteral("删除值") : QStringLiteral("打开键"),
                              lstatusToString(st), repairNote, target,
                              describeKeyAccess(root, path, view)));
        return false;
    }

    // 成功就是成功：lastError 只在失败时有意义。
    // 上面若发生过"补权限后重试"，已经没有必要再告诉使用者了（目的已达成），
    // 留一句非空文本反而会让上层误以为是残留错误。
    setLastError(QString());
    return true;
}

bool RegUtil::deleteKey(HKEY root, const QString& subKey, bool recursive, View view)
{
    const QString path = normalizeSubKey(subKey);
    if (path.isEmpty()) {
        // 绝不允许删除根键，这里做硬性拦截
        setLastError(QStringLiteral("拒绝删除根键（subKey 为空）"));
        return false;
    }

    REGSAM sam = samForView(view);

    // 第一步：清空该键下的所有值与子键（RegDeleteTree 不会删除键自身）
    HKEY target = nullptr;
    LSTATUS st = ::RegOpenKeyExW(root,
                                 reinterpret_cast<LPCWSTR>(path.utf16()),
                                 0, KEY_ALL_ACCESS | sam, &target);
    if (st != ERROR_SUCCESS) {
        setLastError(QStringLiteral("打开待删除键 [%1\\%2] 失败：%3")
                         .arg(rootName(root), path, lstatusToString(st)));
        return false;
    }

    if (recursive) {
        // RegDeleteTreeW：递归删除所有子键与值，等价 reg delete /f
        st = ::RegDeleteTreeW(target, nullptr);
        if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND) {
            ::RegCloseKey(target);
            setLastError(QStringLiteral("递归清空键 [%1] 失败：%2")
                             .arg(path, lstatusToString(st)));
            return false;
        }
    }
    ::RegCloseKey(target);

    // 第二步：删除键自身（必须通过父键删除）
    QString parent;
    QString leaf;
    splitParent(path, &parent, &leaf);

    HKEY parentKey = nullptr;
    if (parent.isEmpty()) {
        parentKey = root;   // 直接挂在根键下
    } else {
        st = ::RegOpenKeyExW(root,
                             reinterpret_cast<LPCWSTR>(parent.utf16()),
                             0, KEY_ALL_ACCESS | sam, &parentKey);
        if (st != ERROR_SUCCESS) {
            setLastError(QStringLiteral("打开父键 [%1] 失败：%2")
                             .arg(parent, lstatusToString(st)));
            return false;
        }
    }

    st = ::RegDeleteKeyExW(parentKey,
                           reinterpret_cast<LPCWSTR>(leaf.utf16()),
                           sam, 0);

    if (parentKey != root)
        ::RegCloseKey(parentKey);

    if (st != ERROR_SUCCESS && st != ERROR_FILE_NOT_FOUND) {
        setLastError(QStringLiteral("删除键 [%1] 失败：%2")
                         .arg(path, lstatusToString(st)));
        return false;
    }

    setLastError(QString());
    return true;
}

bool RegUtil::flushKey(HKEY root, const QString& subKey, View view)
{
    const QString path = normalizeSubKey(subKey);
    HKEY key = nullptr;
    const LSTATUS st = ::RegOpenKeyExW(root,
                                       reinterpret_cast<LPCWSTR>(path.utf16()),
                                       0, KEY_READ | samForView(view), &key);
    if (st != ERROR_SUCCESS) {
        setLastError(QStringLiteral("打开键 [%1] 失败：%2").arg(path, lstatusToString(st)));
        return false;
    }
    // 重要操作后强制落盘，避免掉电/蓝屏导致设置丢失
    const LSTATUS flushSt = ::RegFlushKey(key);
    ::RegCloseKey(key);
    if (flushSt != ERROR_SUCCESS) {
        setLastError(QStringLiteral("RegFlushKey 失败：%1").arg(lstatusToString(flushSt)));
        return false;
    }
    return true;
}

// =============================================================================
//  编码转换
// =============================================================================
QString RegUtil::utf16FromBytes(const QByteArray& data)
{
    // 注册表字符串按 UTF-16LE 存储，去掉结尾的 NUL
    const int count = data.size() / 2;
    QString text = QString::fromUtf16(reinterpret_cast<const char16_t*>(data.constData()), count);
    while (text.endsWith(QChar(0)))
        text.chop(1);
    return text;
}

QByteArray RegUtil::bytesFromUtf16(const QString& s)
{
    // QString::utf16() 指向内部 UTF-16 缓冲区，且**自带结尾 NUL**，
    // 因此长度按 (字符数 + 1) * 2 计算，正好是注册表要求的 REG_SZ 格式。
    const char16_t* raw = reinterpret_cast<const char16_t*>(s.utf16());
    const int chars = s.size() + 1;
    return QByteArray(reinterpret_cast<const char*>(raw), chars * 2);
}

// =============================================================================
//  .reg 序列化 / 解析
// =============================================================================
QString RegUtil::joinBytes(const QByteArray& bytes)
{
    QString out;
    out.reserve(bytes.size() * 3);
    for (int i = 0; i < bytes.size(); ++i) {
        if (i)
            out += QLatin1Char(',');
        out += QStringLiteral("%1").arg(static_cast<quint8>(bytes.at(i)),
                                        2, 16, QLatin1Char('0'));
    }
    return out;
}

QString RegUtil::escapeRegString(const QString& s) { return escapeForRegFile(s); }

QString RegUtil::unescapeRegString(const QString& s)
{
    QString out;
    out.reserve(s.size());
    for (int i = 0; i < s.size(); ++i) {
        const QChar c = s.at(i);
        if (c == QLatin1Char('\\') && i + 1 < s.size()) {
            out += s.at(++i);
        } else {
            out += c;
        }
    }
    return out;
}

QString RegUtil::formatValueLine(const QString& valueName, DWORD type, const QByteArray& data)
{
    const QString name = valueName.isEmpty()
                             ? QStringLiteral("@")
                             : QStringLiteral("\"%1\"").arg(escapeRegString(valueName));

    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ:
        return QStringLiteral("%1=\"%2\"\r\n").arg(name, escapeRegString(utf16FromBytes(data)));

    case REG_DWORD: {
        quint32 v = 0;
        if (data.size() >= 4)
            v = *reinterpret_cast<const quint32*>(data.constData());
        return QStringLiteral("%1=dword:%2\r\n")
                .arg(name, QString::number(v, 16).rightJustified(8, QLatin1Char('0')));
    }

    case REG_QWORD:
        // 注册表把 QWORD 写成 hex(b): 小端 8 字节
        return QStringLiteral("%1=hex(b):%2\r\n").arg(name, joinBytes(data.left(8)));

    case REG_MULTI_SZ:
        return QStringLiteral("%1=hex(7):%2\r\n").arg(name, joinBytes(data));

    case REG_BINARY:
        return QStringLiteral("%1=hex:%2\r\n").arg(name, joinBytes(data));

    default:
        // 其它冷门类型（LINK / RESOURCE_LIST 等）统一按二进制导出，保证可回滚
        return QStringLiteral("%1=hex:%2\r\n").arg(name, joinBytes(data));
    }
}

bool RegUtil::exportKeyRecursive(HKEY root, const QString& subPath, const QString& fullPath,
                                 View view, QString& out)
{
    const QString path = normalizeSubKey(subPath);
    HKEY key = nullptr;
    const LSTATUS st = ::RegOpenKeyExW(root,
                                       reinterpret_cast<LPCWSTR>(path.utf16()),
                                       0, KEY_READ | samForView(view), &key);
    if (st != ERROR_SUCCESS) {
        setLastError(QStringLiteral("导出时打开键 [%1] 失败：%2")
                         .arg(fullPath, lstatusToString(st)));
        return false;
    }

    // 先写入键头
    out += QStringLiteral("[%1]\r\n").arg(fullPath);

    // 查询容量信息，一次性分配缓冲区
    DWORD subKeyCount = 0, maxSubKeyLen = 0, maxClassLen = 0;
    DWORD valueCount = 0, maxValueNameLen = 0, maxValueLen = 0;
    const LSTATUS infoSt = ::RegQueryInfoKeyW(key, nullptr, nullptr, nullptr,
                                              &subKeyCount, &maxSubKeyLen, &maxClassLen,
                                              &valueCount, &maxValueNameLen, &maxValueLen,
                                              nullptr, nullptr);
    if (infoSt != ERROR_SUCCESS) {
        ::RegCloseKey(key);
        setLastError(QStringLiteral("RegQueryInfoKey 失败：%1").arg(lstatusToString(infoSt)));
        return false;
    }

    // ---- 枚举所有值 ----
    std::vector<wchar_t> nameBuffer(maxValueNameLen + 2, L'\0');
    std::vector<BYTE>    dataBuffer(maxValueLen + 8, 0);

    for (DWORD i = 0; i < valueCount; ++i) {
        DWORD nameLen  = maxValueNameLen + 1;
        DWORD dataLen  = maxValueLen + 8;
        DWORD type     = 0;
        const LSTATUS vst = ::RegEnumValueW(key, i,
                                            nameBuffer.data(), &nameLen,
                                            nullptr, &type,
                                            dataBuffer.data(), &dataLen);
        if (vst == ERROR_NO_MORE_ITEMS)
            break;
        if (vst != ERROR_SUCCESS)
            continue;   // 单个值读不到就跳过，尽量把能导的都导出去

        const QString valueName = (nameLen == 0)
                                      ? QString()
                                      : QString::fromWCharArray(nameBuffer.data(),
                                                                static_cast<int>(nameLen));
        QByteArray bytes(reinterpret_cast<const char*>(dataBuffer.data()),
                         static_cast<int>(dataLen));
        out += formatValueLine(valueName, type, bytes);
    }

    out += QStringLiteral("\r\n");

    // ---- 递归导出子键 ----
    std::vector<wchar_t> subKeyBuffer(maxSubKeyLen + 2, L'\0');
    for (DWORD i = 0; i < subKeyCount; ++i) {
        DWORD len = maxSubKeyLen + 1;
        if (::RegEnumKeyExW(key, i, subKeyBuffer.data(), &len,
                            nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            continue;
        const QString subName = QString::fromWCharArray(subKeyBuffer.data(),
                                                        static_cast<int>(len));
        const QString childSubPath = path.isEmpty() ? subName : path + QLatin1Char('\\') + subName;
        const QString childFullPath = fullPath + QLatin1Char('\\') + subName;
        if (!exportKeyRecursive(root, childSubPath, childFullPath, view, out)) {
            ::RegCloseKey(key);
            return false;
        }
    }

    ::RegCloseKey(key);
    return true;
}

bool RegUtil::exportKey(HKEY root, const QString& subKey, const QString& filePath,
                        View view)
{
    QVector<Target> targets;
    targets.append(Target{ root, normalizeSubKey(subKey), view });
    return exportTargets(targets, filePath);
}

bool RegUtil::exportTargets(const QVector<Target>& targets, const QString& filePath)
{
    if (targets.isEmpty()) {
        setLastError(QStringLiteral("没有指定要导出的注册表键"));
        return false;
    }

    // .reg v5.00 文件头，与 regedit 导出格式一致
    QString content = QStringLiteral("Windows Registry Editor Version 5.00\r\n\r\n");

    for (const Target& target : targets) {
        const QString sub = normalizeSubKey(target.subKey);
        QString fullPath = rootName(target.root);
        if (!sub.isEmpty())
            fullPath += QLatin1Char('\\') + sub;

        if (!exportKeyRecursive(target.root, sub, fullPath, target.view, content)) {
            // 某个键不存在不应该阻止整份备份，继续导出其它键
            content += QStringLiteral("; [跳过] %1 （%2）\r\n\r\n").arg(fullPath, lastError());
        }
    }

    // 写出 UTF-16LE + BOM 文本（regedit 能直接双击还原）
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setLastError(QStringLiteral("无法写入备份文件 [%1]：%2")
                         .arg(filePath, file.errorString()));
        return false;
    }

    QByteArray payload;
    // UTF-16LE BOM：用字符转义字面量而不是 char(0xFF) 强转，
    // 避免 MSVC 下 char 有符号导致的 C4310 截断警告。
    static const char kUtf16LeBom[2] = { '\xFF', '\xFE' };
    payload.append(kUtf16LeBom, 2);
    payload.append(reinterpret_cast<const char*>(content.utf16()),
                   content.size() * 2);

    if (file.write(payload) != payload.size()) {
        file.close();
        setLastError(QStringLiteral("写入备份文件不完整 [%1]").arg(filePath));
        return false;
    }
    file.close();

    setLastError(QString());
    return true;
}

QString RegUtil::defaultBackupFileName(const QString& prefix)
{
    return QStringLiteral("%1_%2.reg")
            .arg(prefix,
                 QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
}

bool RegUtil::parseHexPayload(const QString& text, QByteArray* out)
{
    QByteArray bytes;
    const QStringList parts = text.split(QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        const QString trimmed = part.trimmed();
        if (trimmed.isEmpty())
            continue;
        bool ok = false;
        const int value = trimmed.toInt(&ok, 16);
        if (!ok || value < 0 || value > 0xFF) {
            setLastError(QStringLiteral("非法十六进制字节：%1").arg(trimmed));
            return false;
        }
        bytes.append(static_cast<char>(value));
    }
    if (out) *out = bytes;
    return true;
}

bool RegUtil::importFile(const QString& filePath, QString* errorMessage)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        const QString msg = QStringLiteral("无法打开恢复文件 [%1]：%2")
                                .arg(filePath, file.errorString());
        setLastError(msg);
        if (errorMessage) *errorMessage = msg;
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    // ---- 编码识别：优先 UTF-16LE BOM（regedit 默认输出），其次 UTF-8，最后 ANSI ----
    QString text;
    if (raw.size() >= 2 && static_cast<quint8>(raw.at(0)) == 0xFF
                        && static_cast<quint8>(raw.at(1)) == 0xFE) {
        text = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData() + 2),
                                  (raw.size() - 2) / 2);
    } else if (raw.size() >= 2 && static_cast<quint8>(raw.at(0)) == 0xFE
                               && static_cast<quint8>(raw.at(1)) == 0xFF) {
        // UTF-16BE 比较少见，用解码器兜底
        QStringDecoder decoder(QStringDecoder::Utf16BE);
        text = decoder(QByteArray(raw.constData() + 2, raw.size() - 2));
    } else if (raw.size() >= 3 && static_cast<quint8>(raw.at(0)) == 0xEF
                               && static_cast<quint8>(raw.at(1)) == 0xBB
                               && static_cast<quint8>(raw.at(2)) == 0xBF) {
        text = QString::fromUtf8(raw.constData() + 3, raw.size() - 3);
    } else {
        // ANSI（老式 REGEDIT4 文件）——用本地 8 位编码还原
        text = QString::fromLocal8Bit(raw);
    }

    // ---- 拆行，并处理以 "\" 结尾的长行续行 ----
    QStringList rawLines = text.split(QRegularExpression(QStringLiteral("\r\n|\n|\r")),
                                      Qt::SkipEmptyParts);
    QStringList lines;
    QString pending;
    for (const QString& line : rawLines) {
        QString current = pending.isEmpty() ? line : pending + line;
        if (current.endsWith(QLatin1Char('\\'))) {
            current.chop(1);
            pending = current;
            continue;
        }
        pending.clear();
        lines << current;
    }
    if (!pending.isEmpty())
        lines << pending;

    // ---- 逐行解析 ----
    HKEY    currentRoot = nullptr;
    QString currentSubKey;
    View    currentView = View::Auto;
    int     applied = 0;
    QStringList errors;

    for (const QString& rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';')))
            continue;

        // 文件头，跳过
        if (line.startsWith(QStringLiteral("Windows Registry Editor"), Qt::CaseInsensitive)
            || line.startsWith(QStringLiteral("REGEDIT4"), Qt::CaseInsensitive)) {
            continue;
        }

        // ---------------- 键行：[Key] 或 [-Key] ----------------
        if (line.startsWith(QLatin1Char('['))) {
            const int close = line.lastIndexOf(QLatin1Char(']'));
            if (close < 0) {
                errors << QStringLiteral("键行缺少 ']'：%1").arg(line);
                continue;
            }
            QString keyPath = line.mid(1, close - 1);
            const bool deleteThisKey = keyPath.startsWith(QLatin1Char('-'));
            if (deleteThisKey)
                keyPath.remove(0, 1);
            keyPath.replace(QLatin1Char('/'), QLatin1Char('\\'));

            QString rest;
            currentRoot = rootFromName(keyPath, &rest);
            currentSubKey = rest;
            currentView = View::Auto;

            if (!currentRoot) {
                errors << QStringLiteral("无法识别的根键：%1").arg(keyPath);
                continue;
            }

            if (deleteThisKey) {
                // [-Key] 表示删除该键（含所有子键）
                if (deleteKey(currentRoot, currentSubKey, true, currentView))
                    ++applied;
                else
                    errors << QStringLiteral("删除键失败 [%1]：%2").arg(keyPath, lastError());
            } else {
                if (createKey(currentRoot, currentSubKey, currentView))
                    ++applied;
                else
                    errors << QStringLiteral("创建键失败 [%1]：%2").arg(keyPath, lastError());
            }
            continue;
        }

        // ---------------- 值行：名称=数据 ----------------
        if (!currentRoot) {
            errors << QStringLiteral("值行出现在键行之前，已忽略：%1").arg(line);
            continue;
        }

        QString valueName;
        QString rest;

        if (line.startsWith(QLatin1Char('@'))) {
            // @=... 表示默认值
            valueName.clear();
            rest = line.mid(1);
        } else if (line.startsWith(QLatin1Char('"'))) {
            QString parsed;
            int i = 1;
            bool closed = false;
            while (i < line.size()) {
                const QChar c = line.at(i);
                if (c == QLatin1Char('\\') && i + 1 < line.size()) {
                    parsed += line.at(++i);
                    ++i;
                    continue;
                }
                if (c == QLatin1Char('"')) {
                    ++i;
                    closed = true;
                    break;
                }
                parsed += c;
                ++i;
            }
            if (!closed) {
                errors << QStringLiteral("值名引号未闭合：%1").arg(line);
                continue;
            }
            valueName = parsed;
            rest = line.mid(i);
        } else {
            errors << QStringLiteral("无法解析的行：%1").arg(line);
            continue;
        }

        if (!rest.startsWith(QLatin1Char('='))) {
            errors << QStringLiteral("值行缺少 '='：%1").arg(line);
            continue;
        }
        const QString payload = rest.mid(1).trimmed();

        bool ok = false;

        // 删除值："Name"=-
        if (payload == QLatin1String("-")) {
            ok = deleteValue(currentRoot, currentSubKey, valueName, currentView);
        }
        // DWORD："Name"=dword:00000001
        else if (payload.startsWith(QStringLiteral("dword:"), Qt::CaseInsensitive)) {
            bool conv = false;
            const quint32 v = payload.mid(6).trimmed().toUInt(&conv, 16);
            ok = conv && writeDword(currentRoot, currentSubKey, valueName, v, currentView);
        }
        // QWORD："Name"=hex(b):xx,xx,...
        else if (payload.startsWith(QStringLiteral("hex(b):"), Qt::CaseInsensitive)) {
            QByteArray bytes;
            ok = parseHexPayload(payload.mid(7), &bytes)
                 && writeRawValue(currentRoot, currentSubKey, valueName, REG_QWORD,
                                  bytes.left(8), currentView);
        }
        // 二进制："Name"=hex:xx,xx,...
        else if (payload.startsWith(QStringLiteral("hex:"), Qt::CaseInsensitive)) {
            QByteArray bytes;
            ok = parseHexPayload(payload.mid(4), &bytes)
                 && writeBinary(currentRoot, currentSubKey, valueName, bytes, currentView);
        }
        // 多字符串："Name"=hex(7):xx,00,00,00,...
        else if (payload.startsWith(QStringLiteral("hex(7):"), Qt::CaseInsensitive)) {
            QByteArray bytes;
            if (parseHexPayload(payload.mid(7), &bytes)) {
                QStringList list;
                QString current;
                for (int i = 0; i + 1 < bytes.size(); i += 2) {
                    const char16_t ch = static_cast<char16_t>(
                        static_cast<quint8>(bytes.at(i))
                        | (static_cast<quint8>(bytes.at(i + 1)) << 8));
                    if (ch == u'\0') {
                        if (!current.isEmpty())
                            list << current;
                        current.clear();
                    } else {
                        current += QChar(ch);
                    }
                }
                ok = writeMultiString(currentRoot, currentSubKey, valueName, list, currentView);
            }
        }
        // 可扩展字符串："Name"=hex(2):xx,00,...
        else if (payload.startsWith(QStringLiteral("hex(2):"), Qt::CaseInsensitive)) {
            QByteArray bytes;
            if (parseHexPayload(payload.mid(7), &bytes)) {
                QString value;
                const int chars = bytes.size() / 2;
                value = QString::fromUtf16(
                    reinterpret_cast<const char16_t*>(bytes.constData()), chars);
                while (value.endsWith(QChar(0)))
                    value.chop(1);
                ok = writeString(currentRoot, currentSubKey, valueName, value, true, currentView);
            }
        }
        // 普通字符串："Name"="文本"
        else if (payload.startsWith(QLatin1Char('"'))) {
            QString value = payload;
            if (value.endsWith(QLatin1Char('"')))
                value.chop(1);
            value.remove(0, 1);
            ok = writeString(currentRoot, currentSubKey, valueName,
                             unescapeRegString(value), false, currentView);
        }
        else {
            errors << QStringLiteral("不支持的值格式：%1").arg(line);
            continue;
        }

        if (ok)
            ++applied;
        else
            errors << QStringLiteral("写入失败 [%1\\%2] %3：%4")
                          .arg(rootName(currentRoot), currentSubKey, valueName, lastError());
    }

    if (errorMessage)
        *errorMessage = errors.join(QLatin1Char('\n'));

    setLastError(errors.isEmpty() ? QString() : errors.join(QLatin1Char('\n')));
    return errors.isEmpty() && applied > 0;
}
