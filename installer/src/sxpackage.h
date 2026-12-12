// =============================================================================
//  SlexionSetup - 自解包归档读取（SxPackage）
//  ----------------------------------------------------------------------------
//  安装程序只是一枚 exe：真正的文件内容以"附加数据"（overlay）的形式追加在
//  PE 映像末尾。Windows 加载器不关心这段数据，因此无需额外 DLL、也无需
//  第三方压缩库。
//
//  【归档格式】小端序，全部字段手工按字节解析（不依赖 QDataStream 的默认大端）
//
//    文件布局：
//      [PE 映像][归档头][TOC][数据区][32 字节文件尾]
//
//    归档头（32 字节）
//       0   char[8]  魔数 "SXPKG01\0"
//       8   u32      版本（当前 1）
//      12   u32      条目数
//      16   u64      TOC 字节数
//      24   u64      数据区字节数
//
//    TOC 条目（连续排列，每条变长）
//       0   u32      路径字节数（UTF-8）
//       4   char[]   相对路径（正斜杠）
//       +   u64      数据绝对偏移
//       +   u64      压缩后字节数
//       +   u64      原始字节数
//       +   u32      原始数据 CRC32
//
//    文件尾（32 字节，位于文件最末尾）
//       0   u64      归档起始偏移
//       8   u64      归档总长度
//      16   u32      条目数
//      20   u32      TOC 的 CRC32（防止 TOC 被截断后仍能"解析成功"）
//      24   char[8]  魔数 "SXPKGE1\0"
//
//  【为什么数据要单独压缩】
//    Qt6 的 DLL 压缩比约 2.5:1，整套 70 MB 的安装内容压到 27 MB 左右。
//    压缩体用 qCompress 的格式（4 字节大端原长 + zlib 流），
//    因此打包脚本用 Python 的 zlib 直接产出，读取端用 qUncompress 解开，
//    两边都不需要额外的压缩库。
// =============================================================================
#pragma once

#include <QString>
#include <QVector>

struct SxEntry
{
    QString path;               // 相对路径（正斜杠），如 "platforms/qwindows.dll"
    quint64 offset   = 0;       // 压缩数据在文件中的绝对偏移
    quint64 packed   = 0;       // 压缩后字节数
    quint64 raw      = 0;       // 原始字节数
    quint32 crc      = 0;       // 原始数据 CRC32
};

class SxPackage
{
public:
    // 打开并解析"自身附加数据"。失败时 error 带具体原因（魔数、版本、CRC）。
    bool open(const QString& filePath, QString* error = nullptr);

    bool isOpen() const { return m_open; }
    const QVector<SxEntry>& entries() const { return m_entries; }

    int     fileCount() const { return static_cast<int>(m_entries.size()); }
    quint64 totalRawBytes() const;

    // 解压单个条目到 destRoot（自动建父目录，做 CRC 与长度校验）
    bool extract(const SxEntry& entry, const QString& destRoot, QString* error = nullptr);

    static quint32 crc32(const char* data, qint64 length, quint32 seed = 0);

private:
    bool                m_open = false;
    QString             m_path;
    QVector<SxEntry>    m_entries;
};
