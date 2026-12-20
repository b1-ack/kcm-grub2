// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets.h"
#include <archive.h>
#include <archive_entry.h>
#include <QFile>
#include <memory>

using namespace Qt::StringLiterals;
Assets::Files Assets::readArchive(const QString &path, QString &error)
{
    std::unique_ptr<archive,decltype(&archive_read_free)> input(archive_read_new(),archive_read_free);
    auto *ar = input.get();
    archive_read_support_format_zip(ar);
    archive_read_support_format_tar(ar);
    archive_read_support_filter_gzip(ar);
    archive_read_support_filter_bzip2(ar);
    archive_read_support_filter_xz(ar);
    archive_read_support_filter_zstd(ar);
    if (archive_read_open_filename(ar,QFile::encodeName(path).constData(),65536)!=ARCHIVE_OK) {
        error = QString::fromLocal8Bit(archive_error_string(ar));
        return {};
    }
    Files files;
    QStringList themes;
    qsizetype total=0;
    archive_entry *entry=nullptr;
    int status;
    while ((status=archive_read_next_header(ar,&entry))==ARCHIVE_OK) {
        auto name=QString::fromUtf8(archive_entry_pathname_utf8(entry));
        while (name.startsWith(u"./"_s)) name.remove(0,2);
        if (archive_entry_filetype(entry)==AE_IFDIR) continue;
        if (archive_entry_filetype(entry)!=AE_IFREG || archive_entry_symlink(entry) || archive_entry_hardlink(entry)
            || !validPath(name) || files.contains(name) || files.size()>=2048) {
            error = u"Unsupported archive member: "_s + name;
            return {};
        }
        QByteArray data;
        char buffer[65536];
        for (;;) {
            const auto n=archive_read_data(ar,buffer,sizeof buffer);
            if (!n) break;
            if (n<0 || (total+=n)>maxBytes) {
                error = u"Invalid or oversized theme"_s;
                return {};
            }
            data.append(buffer,n);
        }
        files.insert(name,data);
        if (name.section(u'/',-1)==u"theme.txt"_s) themes << name;
    }
    if (status!=ARCHIVE_EOF || themes.size()!=1) {
        error = u"Expected one theme.txt"_s;
        return {};
    }
    const auto prefix = themes.first().chopped(9);
    Files result;
    for (auto it=files.cbegin();it!=files.cend();++it) {
        if (it.key().startsWith(prefix)) result.insert(it.key().mid(prefix.size()), it.value());
    }
    return result;
}
