// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <QMap>
#include <QStringList>

namespace Assets
{
using Files = QMap<QString,QByteArray>;
constexpr qsizetype maxBytes = 24 * 1024 * 1024;
bool validPath(const QString &name);
bool validFont(const QByteArray &bytes);
Files readArchive(const QString &path, QString &error);
Files readDirectory(const QString &path, QString &error);
QJsonObject encode(const Files &files);
Files decode(const QJsonObject &object, QString &error);
QString revision(const QString &dir);

class Transaction
{
public:
    Transaction() = default;
    Q_DISABLE_COPY(Transaction)
    ~Transaction();
    QString apply(const QString &root, const QByteArray &payload);
    void commit();
private:
    struct Change { QString path, backup; bool installed; };
    QList<Change> changes;
};
}
