// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

namespace BootMenu
{
// A rule stores the source key and explicit edits. Kernel commands always come
// from the latest generator run unless the user actually edited their code.
struct Document {
    QJsonArray items;
    QString preamble;
    QString epilogue;
    QString error;
    QStringList scripts;
};
QString quote(QString word);
QString title(const QJsonObject &item);
QString code(const QJsonObject &item);
QString newKey();
Document parse(const QString &text);
bool hasEntry(const QJsonArray &items, const QString &path);
QJsonArray rules(const QJsonArray &items);
QJsonArray merge(const QJsonArray &fresh, const QJsonArray &rules, QString &error);
QString render(const Document &doc, const QJsonArray &items, QString &error);
QString validate(const QString &text, const QString &checker);
QByteArray digest(const QByteArray &bytes);
bool validLayout(const QByteArray &bytes);
QString originalGenerator(const QString &path);
QString layoutPath(const QString &config);
QString sourcePath(const QString &config);
}
