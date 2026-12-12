#include "sxpackage.h"

#include <QByteArray>
#include <QDir>
#include <QStringList>
#include <QFile>
#include <QFileInfo>

#include <cstring>

namespace {

const char kArchiveMagic[8] = { 'S', 'X', 'P', 'K', 'G', '0', '1', '\0' };
const char kFooterMagic[8]  = { 'S', 'X', 'P', 'K', 'G', 'E', '1', '\0' };

constexpr int    kFooterSize    = 32;
constexpr int    kHeaderSize    = 32;
constexpr quint32 kFormatVersion = 1;

quint32 readU32(const char* p)
{
    const auto* b = reinterpret_cast<const uchar*>(p);
    return static_cast<quint32>(b[0])
         | (static_cast<quint32>(b[1]) << 8)
         | (static_cast<quint32>(b[2]) << 16)
         | (static_cast<quint32>(b[3]) << 24);
}

quint64 readU64(const char* p)
{
    const auto* b = reinterpret_cast<const uchar*>(p);
    quint64 v = 0;
    for (int i = 7; i >= 0; --i)
        v = (v << 8) | b[i];
    return v;
}

// 路径规范化：拒绝绝对路径与 ".."，否则一份被篡改的安装包可以往
// C:\Windows 里写文件。这类检查必须在解包前做，而不是依赖"包是我们自己打的"。
bool isSafeRelativePath(const QString& path)
{
    if (path.isEmpty())
        return false;
    if (path.startsWith(QLatin1Char('/')) || path.startsWith(QLatin1Char('\\')))
        return false;
    if (path.size() > 1 && path.at(1) == QLatin1Char(':'))
        return false;

    const QStringList parts = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString& part : parts) {
        if (part == QLatin1String("..") || part == QLatin1String("."))
            return false;
    }
    return !parts.isEmpty();
}

} // namespace

quint32 SxPackage::crc32(const char* data, qint64 length, quint32 seed)
{
    static quint32 table[256];
    static bool    ready = false;
    if (!ready) {
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }

    quint32 crc = seed ^ 0xFFFFFFFFu;
    const auto* p = reinterpret_cast<const uchar*>(data);
    for (qint64 i = 0; i < length; ++i)
        crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

bool SxPackage::open(const QString& filePath, QString* error)
{
    m_open = false;
    m_entries.clear();
    m_path = filePath;

    auto fail = [error](const QString& text) {
        if (error)
            *error = text;
        return false;
    };

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("无法打开安装包自身：%1").arg(file.errorString()));

    const qint64 fileSize = file.size();
    if (fileSize < kFooterSize + kHeaderSize)
        return fail(QStringLiteral("文件太小，不含安装数据（%1 字节）").arg(fileSize));

    // ---------------- 文件尾 ----------------
    if (!file.seek(fileSize - kFooterSize))
        return fail(QStringLiteral("无法定位文件尾"));
    const QByteArray footer = file.read(kFooterSize);
    if (footer.size() != kFooterSize)
        return fail(QStringLiteral("读取文件尾失败"));
    if (std::memcmp(footer.constData() + 24, kFooterMagic, 8) != 0) {
        return fail(QStringLiteral(
            "这不是一个完整的 SlexionTools 安装包（缺少附加数据）。\n"
            "如果你是从压缩包里直接双击运行的，请先把整个压缩包解压再运行。"));
    }

    const quint64 archiveOffset = readU64(footer.constData());
    const quint64 archiveSize   = readU64(footer.constData() + 8);
    const quint32 entryCount    = readU32(footer.constData() + 16);
    const quint32 tocCrc        = readU32(footer.constData() + 20);

    if (archiveOffset + archiveSize > static_cast<quint64>(fileSize))
        return fail(QStringLiteral("安装数据长度越界，文件可能已损坏（被截断？）"));

    // ---------------- 归档头 ----------------
    if (!file.seek(static_cast<qint64>(archiveOffset)))
        return fail(QStringLiteral("无法定位归档头"));
    const QByteArray header = file.read(kHeaderSize);
    if (header.size() != kHeaderSize)
        return fail(QStringLiteral("读取归档头失败"));
    if (std::memcmp(header.constData(), kArchiveMagic, 8) != 0)
        return fail(QStringLiteral("归档魔数不匹配，安装数据已损坏"));

    const quint32 version = readU32(header.constData() + 8);
    const quint32 count   = readU32(header.constData() + 12);
    const quint64 tocSize = readU64(header.constData() + 16);

    if (version != kFormatVersion) {
        return fail(QStringLiteral("安装包格式版本为 %1，本程序只支持 %2 —— "
                                   "请使用随包提供的安装程序。")
                        .arg(version)
                        .arg(kFormatVersion));
    }
    if (count == 0 || count != entryCount)
        return fail(QStringLiteral("条目数不一致（头 %1 / 尾 %2），文件可能已损坏")
                        .arg(count)
                        .arg(entryCount));
    // 每条 TOC 记录至少 4+1+28 = 33 字节。先按体积给条目数封顶，
    // 否则一份伪造的包（count 写成 40 亿、TOC 为空）会让下面的 reserve() 直接抛 bad_alloc。
    if (static_cast<quint64>(count) > tocSize / 33 + 1)
        return fail(QStringLiteral("条目数 %1 与 TOC 长度 %2 不匹配，文件可能已损坏")
                        .arg(count)
                        .arg(tocSize));

    // ---------------- TOC ----------------
    if (!file.seek(static_cast<qint64>(archiveOffset + kHeaderSize)))
        return fail(QStringLiteral("无法定位 TOC"));
    const QByteArray toc = file.read(static_cast<qint64>(tocSize));
    if (static_cast<quint64>(toc.size()) != tocSize)
        return fail(QStringLiteral("读取 TOC 失败"));
    if (crc32(toc.constData(), toc.size()) != tocCrc)
        return fail(QStringLiteral("TOC 校验失败，安装数据已损坏"));

    m_entries.reserve(static_cast<int>(count));
    qint64 pos = 0;
    for (quint32 i = 0; i < count; ++i) {
        if (pos + 4 > toc.size())
            return fail(QStringLiteral("TOC 在解析第 %1 条时意外结束").arg(i + 1));

        const quint32 pathLen = readU32(toc.constData() + pos);
        pos += 4;
        if (pathLen == 0 || pathLen > 4096 || pos + pathLen + 28 > toc.size())
            return fail(QStringLiteral("TOC 第 %1 条记录非法").arg(i + 1));

        SxEntry e;
        e.path   = QString::fromUtf8(toc.constData() + pos, static_cast<int>(pathLen));
        pos += pathLen;
        e.offset = readU64(toc.constData() + pos);
        e.packed = readU64(toc.constData() + pos + 8);
        e.raw    = readU64(toc.constData() + pos + 16);
        e.crc    = readU32(toc.constData() + pos + 24);
        pos += 28;

        if (!isSafeRelativePath(e.path))
            return fail(QStringLiteral("安装包内含非法路径：%1").arg(e.path));
        if (e.offset + e.packed > static_cast<quint64>(fileSize))
            return fail(QStringLiteral("%1 的数据范围越界").arg(e.path));

        m_entries.push_back(e);
    }

    m_open = true;
    if (error)
        error->clear();
    return true;
}

quint64 SxPackage::totalRawBytes() const
{
    quint64 sum = 0;
    for (const SxEntry& e : m_entries)
        sum += e.raw;
    return sum;
}

bool SxPackage::extract(const SxEntry& entry, const QString& destRoot, QString* error)
{
    auto fail = [error](const QString& text) {
        if (error)
            *error = text;
        return false;
    };

    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("无法读取安装包：%1").arg(file.errorString()));

    if (!file.seek(static_cast<qint64>(entry.offset)))
        return fail(QStringLiteral("定位 %1 的数据失败").arg(entry.path));

    const QByteArray packed = file.read(static_cast<qint64>(entry.packed));
    if (static_cast<quint64>(packed.size()) != entry.packed)
        return fail(QStringLiteral("读取 %1 的数据不完整").arg(entry.path));

    // qUncompress 接受 qCompress 格式（4 字节大端原长 + zlib 流），
    // 打包脚本用 Python zlib 产出同样的字节。
    const QByteArray raw = qUncompress(packed);
    if (raw.isEmpty() && entry.raw != 0)
        return fail(QStringLiteral("%1 解压失败（数据损坏）").arg(entry.path));
    if (static_cast<quint64>(raw.size()) != entry.raw) {
        return fail(QStringLiteral("%1 解压后长度不符（%2 / 应为 %3）")
                        .arg(entry.path)
                        .arg(raw.size())
                        .arg(entry.raw));
    }
    if (crc32(raw.constData(), raw.size()) != entry.crc)
        return fail(QStringLiteral("%1 校验失败，数据已损坏").arg(entry.path));

    const QString target = QDir(destRoot).filePath(entry.path);
    const QFileInfo info(target);
    if (!QDir().mkpath(info.absolutePath()))
        return fail(QStringLiteral("无法创建目录：%1").arg(info.absolutePath()));

    // 目标文件可能正被占用（例如覆盖安装时主程序还开着）：
    // 先尝试删除，删不掉就直接报错，而不是"写入失败但显示成功"。
    if (info.exists() && !QFile::remove(target)) {
        return fail(QStringLiteral(
            "%1 正在被占用，无法覆盖。\n请先关闭 SlexionTools（或重启后）再试。")
                        .arg(info.fileName()));
    }

    QFile out(target);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(QStringLiteral("无法写入 %1：%2").arg(target, out.errorString()));

    if (out.write(raw) != raw.size()) {
        const QString why = out.errorString();
        out.close();
        return fail(QStringLiteral("写入 %1 失败：%2").arg(target, why));
    }
    out.close();

    if (error)
        error->clear();
    return true;
}
