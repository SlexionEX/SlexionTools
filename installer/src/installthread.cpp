#include "installthread.h"

InstallThread::InstallThread(const InstallTask::Options& options, QObject* parent)
    : QThread(parent)
    , m_options(options)
{
}

void InstallThread::run()
{
    InstallTask::Result r = InstallTask::run(
        m_options,
        [this](int done, int total, const QString& detail) {
            emit tick(done, total, detail);
        },
        &m_cancel);

    m_result = r;
    emit completed(r.ok, r.error, r.warnings, r.files, r.bytes);
}

UninstallThread::UninstallThread(const UninstallTask::Options& options, QObject* parent)
    : QThread(parent)
    , m_options(options)
{
}

void UninstallThread::run()
{
    UninstallTask::Result r = UninstallTask::run(
        m_options,
        [this](int done, int total, const QString& detail) {
            emit tick(done, total, detail);
        },
        &m_cancel);

    m_result = r;
    emit completed(r.ok, r.files, r.leftovers);
}
