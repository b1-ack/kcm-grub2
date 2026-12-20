// SPDX-License-Identifier: GPL-3.0-or-later
#include "assets.h"
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUuid>

using namespace Qt::StringLiterals;
namespace Assets
{
static const QString marker = u".kcm-grub2"_s;
bool validPath(const QString &name)
{
    static const QRegularExpression safe(u"^[\\p{L}\\p{N}_][\\p{L}\\p{N}_.+@ -]*\\z"_s);
    if (name.isEmpty() || name.size()>512 || name.count(u'/')>12) return false;
    for (const auto &part : name.split(u'/')) if (!safe.match(part).hasMatch()) return false;
    return true;
}

bool validFont(const QByteArray &bytes)
{
    return bytes.size()>20 && bytes.startsWith(QByteArray("FILE\0\0\0\4PFF2",12)) && bytes.contains("CHIX");
}

Files readDirectory(const QString &path, QString &error)
{
    Files result;
    QDir dir(path);
    if (!dir.isReadable() || QFileInfo(path).isSymLink()) {
        error = path;
        return {};
    }
    QDirIterator it(path, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    qsizetype total = 0;
    while (it.hasNext()) {
        it.next();
        const auto info = it.fileInfo();
        const auto name = dir.relativeFilePath(info.filePath());
        if (info.isSymLink() || (!info.isFile() && !info.isDir())) {
            error = name;
            return {};
        }
        if (info.isDir() || name == marker) continue;
        QFile file(info.filePath());
        if (!validPath(name) || result.size() >= 2048 || !file.open(QIODevice::ReadOnly)) {
            error = name;
            return {};
        }
        const auto bytes = file.read(maxBytes-total+1);
        total += bytes.size();
        if (file.error() != QFile::NoError || total>maxBytes) {
            error = name;
            return {};
        }
        result.insert(name,bytes);
    }
    return result;
}

QJsonObject encode(const Files &files)
{
    QJsonObject out;
    for (auto it=files.cbegin(); it!=files.cend(); ++it) out.insert(it.key(),QString::fromLatin1(it.value().toBase64()));
    return out;
}

Files decode(const QJsonObject &object, QString &error)
{
    Files result;
    qsizetype total = 0;
    for (auto it=object.begin(); it!=object.end(); ++it) {
        auto decoded = QByteArray::fromBase64Encoding(it.value().toString().toLatin1(),QByteArray::AbortOnBase64DecodingErrors);
        if (!it.value().isString() || !validPath(it.key()) || !decoded || object.size()>2048
            || (total += decoded.decoded.size())>maxBytes) {
            error = u"Invalid theme resource: "_s + it.key();
            return {};
        }
        result.insert(it.key(),decoded.decoded);
    }
    return result;
}

QString revision(const QString &dir)
{
    if (!QFileInfo::exists(dir)) return {};
    QString error;
    const auto files = readDirectory(dir,error);
    if (!error.isEmpty()) return u"unreadable"_s;
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(encode(files)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
}

Transaction::~Transaction()
{
    for (auto it=changes.crbegin(); it!=changes.crend(); ++it) {
        if (it->installed) QDir(it->path).removeRecursively();
        if (!it->backup.isEmpty()) QDir().rename(it->backup,it->path);
    }
}

void Transaction::commit()
{
    for (const auto &change : std::as_const(changes)) {
        if (!change.backup.isEmpty()) QDir(change.backup).removeRecursively();
    }
    changes.clear();
}

QString Transaction::apply(const QString &root, const QByteArray &payload)
{
    if (payload.isEmpty()) return {};
    const auto doc = QJsonDocument::fromJson(payload);
    if (!doc.isObject() || payload.size()>40*1024*1024 || QFileInfo(root).isSymLink() || !QDir().mkpath(root)) return u"Invalid asset request"_s;
    const auto pending = doc.object();
    for (auto it=pending.begin();it!=pending.end();++it) {
        static const QRegularExpression safe(u"^kcm-[A-Za-z0-9_-]{1,80}\\z"_s);
        if (!safe.match(it.key()).hasMatch()) return u"Invalid destination"_s;
        const QString path = QDir(root).filePath(it.key());
        const auto request = it.value().toObject();
        const bool exists = QFileInfo::exists(path);
        const bool remove = request.value(u"remove"_s).toBool();
        const QFileInfo owner(QDir(path).filePath(marker));
        if (request.value(u"revision"_s).toString()==u"unreadable"_s || QFileInfo(path).isSymLink() || (exists && (!owner.isFile() || owner.isSymLink()))
            || request.value(u"revision"_s).toString()!=revision(path) || (remove && !exists)) return path;
        QString error;
        auto files = decode(request.value(u"files"_s).toObject(),error);
        if (!error.isEmpty()) return error;
        QTemporaryDir staging(root + u"/.stage-XXXXXX"_s);
        if (!staging.isValid()) return staging.errorString();
        if (!remove) {
            if (files.value(u"theme.txt"_s).trimmed().isEmpty() && !validFont(files.value(u"font.pf2"_s))) return path;
            files.insert(marker,"1\n");
            for (auto f=files.cbegin();f!=files.cend();++f) {
                QFile file(staging.filePath(f.key()));
                if (!QDir().mkpath(QFileInfo(file).absolutePath()) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
                    || file.write(f.value())!=f.value().size() || !file.flush()) return f.key();
            }
            if (!QFile::setPermissions(staging.path(),QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner|
                    QFile::ReadGroup|QFile::ExeGroup|QFile::ReadOther|QFile::ExeOther)) return path;
        }
        QString backup;
        if (exists) {
            backup = root + u"/.backup-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
            if (!QDir().rename(path,backup)) return path;
        }
        changes.append(Change{path,backup,false});
        if (!remove) {
            if (!QDir().rename(staging.path(),path)) return path;
            staging.setAutoRemove(false);
            changes.last().installed = true;
        }
    }
    return {};
}
}
