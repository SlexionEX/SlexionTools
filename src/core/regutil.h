// =============================================================================
//  SlexionTools - RegUtil 注册表工具类 (regutil.h)
// -----------------------------------------------------------------------------
//  纯 Windows 原生 API（advapi32.dll）封装，不引入任何第三方库 / 额外 DLL。
//
//  【功能清单】
//   1. 注册表读写        readDword / writeDword / readString / writeString / ...
//   2. 键与值的存在性判断 keyExists / valueExists / queryValueType
//   3. 导出 .reg 备份    exportKey / exportTargets   （自写 .reg 序列化，UTF-16LE）
//   4. .reg 恢复         importFile                  （自写解析器，无需调用 reg.exe）
//   5. 权限检测与提权    isRunningAsAdmin / relaunchAsAdministrator
//
//  【为什么不用 reg.exe】
//   需求要求"纯 Windows 原生 API，不引入额外 DLL"。调用 reg.exe 属于外部进程，
//   会被杀软拦截、无法拿到细粒度错误码、也无法做原子性控制，因此这里全部走
//   RegOpenKeyExW / RegEnumValueW / RegSetValueExW / RegDeleteTreeW 等原生接口。
//
//  【32/64 位注册表视图】
//   Windows 64 位上，HKLM\Software 存在两份数据（32 位视图与 64 位视图）。
//   64 位程序默认访问 64 位视图；32 位程序默认访问 32 位视图。
//   本类通过 View 参数显式控制：Auto（跟随进程）/ Force32 / Force64。
//   注意：HKEY_CLASSES_ROOT 等部分根键不允许叠加 WOW64 标志，会返回
//   ERROR_INVALID_PARAMETER，此时请使用 View::Auto。
//
//  ！！风险警告！！
//   修改注册表存在系统风险，高危操作可能导致系统异常（无法启动、登录失败、
//   更新异常、资源管理器崩溃、安全功能失效等）。修改前务必备份注册表！
//   建议流程：exportKey() 备份 → 二次确认 → 写入 → 失败时 importFile() 回滚。
// =============================================================================

#pragma once

#include <QString>
#include <QStringList>
#include <QByteArray>
#include <QVector>

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

class RegUtil
{
public:
    // -------------------------------------------------------------------------
    // 注册表视图（32 位 / 64 位）
    // -------------------------------------------------------------------------
    enum class View {
        Auto = 0,    // 跟随当前进程默认视图（推荐默认值）
        Force32,     // 强制读取/写入 32 位视图（KEY_WOW64_32KEY）
        Force64      // 强制读取/写入 64 位视图（KEY_WOW64_64KEY）
    };

    // -------------------------------------------------------------------------
    // 备份目标描述：一次备份可能包含多个键
    // -------------------------------------------------------------------------
    struct Target {
        HKEY    root = HKEY_CURRENT_USER;
        QString subKey;
        View    view = View::Auto;
    };

    // ========================== 基础工具 =====================================
    //
    // 把 "HKEY_CURRENT_USER\Software\Foo" 拆成根键 + 子键路径。
    // 无法识别时返回 nullptr。
    static HKEY    rootFromName(const QString& name, QString* rest = nullptr);
    // 根键转回字符串名称（用于生成 .reg 文件头）
    static QString rootName(HKEY root);
    // 最近一次失败的原因（中文 + 错误码）
    static QString lastError();
    // 值类型 DWORD -> 可读字符串（REG_DWORD / REG_SZ ...）
    static const char* typeName(DWORD type);

    // ========================== 权限 ========================================
    //
    // 判断当前进程是否以管理员身份运行（通过令牌 TokenElevation 判断，
    // 比已废弃的 IsUserAnAdmin() 更准确，且不受 UAC 虚拟化影响）。
    static bool isRunningAsAdmin();

    // 以管理员身份重新启动自身（ShellExecuteEx + runas）。
    // 返回 true 表示已成功拉起新进程，调用方应立即退出当前进程。
    // 返回 false 表示用户取消了 UAC 或调用失败（lastError() 有原因）。
    static bool relaunchAsAdministrator();

    // 权限诊断：逐项探测该键的"读 / 写值 / 建子键 / 改权限"哪一项被拒，
    // 并给出键的所有者。写入失败时拼进错误信息，避免只看到"拒绝访问"。
    static QString describeKeyAccess(HKEY root, const QString& subKey, View view = View::Auto);

    // ========================== 查询 ========================================
    static bool keyExists(HKEY root, const QString& subKey, View view = View::Auto);
    static bool valueExists(HKEY root, const QString& subKey, const QString& valueName,
                            View view = View::Auto);
    // 查询值的类型；值不存在返回 false
    static bool queryValueType(HKEY root, const QString& subKey, const QString& valueName,
                               DWORD* type, View view = View::Auto);

    // ========================== 读取 ========================================
    static bool readDword(HKEY root, const QString& subKey, const QString& valueName,
                          quint32* out, View view = View::Auto);
    static bool readQword(HKEY root, const QString& subKey, const QString& valueName,
                          quint64* out, View view = View::Auto);
    // expandEnv=true 时对 REG_EXPAND_SZ 调用 ExpandEnvironmentStringsW
    static bool readString(HKEY root, const QString& subKey, const QString& valueName,
                           QString* out, bool expandEnv = false, View view = View::Auto);
    static bool readMultiString(HKEY root, const QString& subKey, const QString& valueName,
                                QStringList* out, View view = View::Auto);
    static bool readBinary(HKEY root, const QString& subKey, const QString& valueName,
                           QByteArray* out, View view = View::Auto);
    // 通用读取：拿到原始类型 + 原始字节
    static bool readRawValue(HKEY root, const QString& subKey, const QString& valueName,
                             DWORD* type, QByteArray* data, View view = View::Auto);

    // ========================== 写入 ========================================
    // createIfMissing=false 时，若子键不存在则直接失败（用于严格模式）
    static bool writeDword(HKEY root, const QString& subKey, const QString& valueName,
                           quint32 value, View view = View::Auto, bool createIfMissing = true);
    static bool writeQword(HKEY root, const QString& subKey, const QString& valueName,
                           quint64 value, View view = View::Auto, bool createIfMissing = true);
    static bool writeString(HKEY root, const QString& subKey, const QString& valueName,
                            const QString& value, bool expand = false,
                            View view = View::Auto, bool createIfMissing = true);
    static bool writeMultiString(HKEY root, const QString& subKey, const QString& valueName,
                                 const QStringList& value,
                                 View view = View::Auto, bool createIfMissing = true);
    static bool writeBinary(HKEY root, const QString& subKey, const QString& valueName,
                            const QByteArray& value,
                            View view = View::Auto, bool createIfMissing = true);
    // 通用写入
    static bool writeRawValue(HKEY root, const QString& subKey, const QString& valueName,
                              DWORD type, const QByteArray& data,
                              View view = View::Auto, bool createIfMissing = true);
    // 创建键（存在则打开，不做修改）
    static bool createKey(HKEY root, const QString& subKey, View view = View::Auto);

    // ========================== 删除 ========================================
    // 删除某个值。删除后很多系统项回到"未设置"状态，这是最干净的还原方式。
    static bool deleteValue(HKEY root, const QString& subKey, const QString& valueName,
                            View view = View::Auto);
    // 删除键。recursive=true 时连同所有子键、值一起删除（等价 reg delete /f）。
    // 出于安全考虑，禁止删除根键本身，subKey 不得为空。
    static bool deleteKey(HKEY root, const QString& subKey, bool recursive = true,
                          View view = View::Auto);

    // 把键的修改立刻刷入磁盘（可选，重要操作后调用）
    static bool flushKey(HKEY root, const QString& subKey, View view = View::Auto);

    // ========================== 导出 / 恢复 ==================================
    //
    // 导出单个键到 .reg 文件（等价于 regedit 的"导出"）。
    // 生成格式："Windows Registry Editor Version 5.00" + UTF-16LE(BOM)，
    // 支持 REG_SZ / REG_EXPAND_SZ / REG_DWORD / REG_QWORD / REG_BINARY /
    // REG_MULTI_SZ，递归包含所有子键。
    static bool exportKey(HKEY root, const QString& subKey, const QString& filePath,
                          View view = View::Auto);
    // 一次导出多个键到同一个 .reg 文件（【备份注册表】按钮使用）
    static bool exportTargets(const QVector<Target>& targets, const QString& filePath);

    // 从 .reg 文件恢复（等价于 regedit 的"导入"/合并）。
    // 支持 [Key] 创建、[-Key] 删除、@= 默认值、dword:/hex:/hex(2)/hex(7)/hex(b) 等格式，
    // 自动识别 UTF-16LE BOM / UTF-8 / ANSI 编码。
    // 失败时通过 errorMessage 返回首条错误说明（其余错误继续执行，尽可能恢复）。
    static bool importFile(const QString& filePath, QString* errorMessage = nullptr);

    // 生成默认备份文件名：SlexionTools_backup_2026-10-13_18-30-00.reg
    static QString defaultBackupFileName(const QString& prefix = QStringLiteral("SlexionTools_backup"));

private:
    // ---- 内部控制：把 View 转换成 REGSAM 的 WOW64 标志位 ----
    static REGSAM samForView(View view);
    // ---- 内部：拆分路径为父路径 + 叶子名（删除键时使用）----
    static void splitParent(const QString& path, QString* parent, QString* leaf);

    // ---- 内部：底层读写 ----
    static bool writeRaw(HKEY root, const QString& subKey, const QString& valueName,
                         DWORD type, const void* data, DWORD size, View view,
                         bool createIfMissing);
    static bool readRaw(HKEY root, const QString& subKey, const QString& valueName,
                        DWORD* type, QByteArray* data, View view);
    // ---- 内部：写值被拒（ERROR_ACCESS_DENIED）时，把该键的 DACL 补上
    //      SYSTEM / Administrators / 当前用户 三条"完全控制"ACE（只追加不替换），
    //      成功则调用方重试一次写入。detail 带回失败原因 ----
    static bool repairKeyDacl(HKEY root, const QString& subKey, View view, QString* detail);

    // ---- 内部：第二级修复。"追加允许 ACE"解决不了被显式拒绝（或继承自被加固的父键）
    //      的情形 —— 拒绝 ACE 优先于允许 ACE。这时只能整条 DACL 重建：
    //      以 Windows 默认形态重写，并把原 DACL 的 SDDL 存到备份目录留证。
    //      仅在证据成立时才调用（详见 writeRaw 里的判定）----
    static bool rebuildKeyDacl(HKEY root, const QString& subKey, View view, QString* detail,
                              QString* sddlBackupPath);

    // ---- 内部：.reg 序列化 ----
    static bool    exportKeyRecursive(HKEY root, const QString& subPath,
                                      const QString& fullPath, View view, QString& out);
    static QString formatValueLine(const QString& valueName, DWORD type, const QByteArray& data);
    static QString escapeRegString(const QString& s);
    static QString unescapeRegString(const QString& s);
    static QString joinBytes(const QByteArray& bytes);

    // ---- 内部：编码转换 ----
    static QString    utf16FromBytes(const QByteArray& data);
    static QByteArray bytesFromUtf16(const QString& s);

    // ---- 内部：.reg 解析辅助 ----
    static bool parseHexPayload(const QString& text, QByteArray* out);

    // ---- 内部：错误记录 ----
    static void setLastError(const QString& message);
};
