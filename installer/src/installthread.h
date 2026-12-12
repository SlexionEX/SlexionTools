// =============================================================================
//  SlexionSetup - 后台任务线程
//  ----------------------------------------------------------------------------
//  解包 70 MB / 27 个文件时如果在 UI 线程里跑，窗口会假死、进度条也不刷新。
//  这里把 InstallTask / UninstallTask 放到 QThread 里，进度通过信号回主线程。
//  取消用 atomic 标志：任务在文件边界检查，不会把某个文件写到一半就退。
// =============================================================================
#pragma once

#include <QThread>

#include "installtask.h"

#include <atomic>

class InstallThread : public QThread
{
    Q_OBJECT

public:
    explicit InstallThread(const InstallTask::Options& options, QObject* parent = nullptr);

    void cancel() { m_cancel.store(true); }
    const InstallTask::Result& result() const { return m_result; }

signals:
    void tick(int done, int total, const QString& detail);
    void completed(bool ok, const QString& error,
                   const QStringList& warnings, int files, qint64 bytes);

protected:
    void run() override;

private:
    InstallTask::Options m_options;
    InstallTask::Result  m_result;
    std::atomic_bool     m_cancel { false };
};

class UninstallThread : public QThread
{
    Q_OBJECT

public:
    explicit UninstallThread(const UninstallTask::Options& options, QObject* parent = nullptr);

    void cancel() { m_cancel.store(true); }
    const UninstallTask::Result& result() const { return m_result; }

signals:
    void tick(int done, int total, const QString& detail);
    void completed(bool ok, int files, int leftovers);

protected:
    void run() override;

private:
    UninstallTask::Options m_options;
    UninstallTask::Result  m_result;
    std::atomic_bool       m_cancel { false };
};
