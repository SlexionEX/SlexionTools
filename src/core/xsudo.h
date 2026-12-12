// =============================================================================
//  SlexionTools - XSudo 身份启动引擎 (xsudo.h)
// -----------------------------------------------------------------------------
//  让用户以五种身份启动任意程序：
//    Users            —— 真正降权（medium IL + Administrators 拒绝-only + 特权清零）
//    Administrator    —— 提升后的管理员令牌（优先内置 Administrator/RID 500）
//    SYSTEM           —— LocalSystem 令牌
//    TrustedInstaller —— TrustedInstaller 服务令牌
//    TI 特权全开      —— 同上，但把令牌里所有特权逐项置为 SE_PRIVILEGE_ENABLED
//
//  【普通权限下怎么拿到 SYSTEM / TI】
//  Medium IL 进程按设计拿不到 SYSTEM/TI 令牌（SeDebugPrivilege 只在提升后的
//  管理员令牌里）。因此 XSudo 不尝试绕过 UAC，而是：
//    1) 主进程把参数写进 %TEMP% 的参数文件；
//    2) 用 ShellExecuteExW(verb="runas") 启动**本 exe 自己**的助手模式
//       （--xsudo-run=<参数文件>）→ 一次 UAC 确认；
//    3) 助手在高完整性管理员令牌里取 SYSTEM/TI 令牌并 CreateProcessAsUserW；
//    4) 助手把结果写回状态文件，主进程读取后显示。
//  所以用户在普通权限下点一次就能用，不需要先手动"以管理员身份运行"本工具。
//  标准用户仍会要求输入管理员凭据 —— 这是 Windows 的安全边界，不是工具缺陷。
//
//  ！！风险警告！！
//    SYSTEM / TI / TI 特权全开拥有对系统的完全控制权。请以可信程序为启动目标。
// =============================================================================

#pragma once

#include <QString>

namespace XSudo {

enum class Identity : int {
    Users = 0,
    Administrator,
    System,
    TrustedInstaller,
    TrustedInstallerFull
};

struct Options
{
    QString  exe;
    QString  args;
    Identity identity          = Identity::Users;
    bool     interactive       = true;   // 交互模式：分配用户会话 + winsta0\default
    bool     pauseAfterFinish  = false;  // 完成后弹窗显示退出码并等待确认

    // 内部字段：TI 需要两级启动（管理员 → SYSTEM → TI）。
    // SYSTEM 进程才能打开 TrustedInstaller.exe（PPL）的令牌。
    bool     tiViaSystem       = false;
    // 内部字段：提升管理员下的 Users 也走两级（管理员 → 标准用户助手 → 目标），
    // 因为用受限令牌直接 CreateProcessAsUser 会让 cmd.exe 0xC0000142。
    bool     userViaLinked     = false;
};

struct Result
{
    bool    ok        = false;
    bool    cancelled = false;
    QString message;
    int     exitCode  = -1;
};

// 把用户输入的目标路径整理成助手能直接用的绝对路径：
//   去首尾空白与引号、展开 %VAR%、展开 ~、相对路径转绝对、统一分隔符。
// 对话框和 launch 都会调用，避免"对话框认得出、助手认不出"。
QString normalizeExePath(const QString& input);

// 主进程侧：启动助手、等待结果（期间保持 Qt 事件循环可响应）
Result launch(const Options& o);

// 助手侧：读参数文件 → 执行 → 写状态文件，返回进程退出码
int runHelper(const QString& paramFile);

// main.cpp 用于识别 --xsudo-run <参数文件>（两个独立参数，避免引号被二次转义）
bool isHelperArg(const QString& arg);

// UI 文案：身份的可读名称
QString identityName(Identity id);
QString identityHint(Identity id);

} // namespace XSudo
