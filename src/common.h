/*******************************************************************************
 * Copyright (C) 2008-2013 Konstantinos Smanis <konstantinos.smanis@gmail.com> *
 *                                                                             *
 * This program is free software: you can redistribute it and/or modify it     *
 * under the terms of the GNU General Public License as published by the Free  *
 * Software Foundation, either version 3 of the License, or (at your option)   *
 * any later version.                                                          *
 *                                                                             *
 * This program is distributed in the hope that it will be useful, but WITHOUT *
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or       *
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for    *
 * more details.                                                               *
 *                                                                             *
 * You should have received a copy of the GNU General Public License along     *
 * with this program. If not, see <http://www.gnu.org/licenses/>.              *
 *******************************************************************************/

#ifndef COMMON_H
#define COMMON_H

//Qt
#include <QFlags>
#include <QJsonObject>
#include <QStringList>
#include <QHash>
#include <QString>

using Settings = QHash<QString, QString>;
Settings readSettings(const QString &source);
QString updateSettings(const QString &source, const Settings &values);

struct GrubSettings {
    QString source;
    QString overridePath;
    QByteArray overrideData;
    QByteArray revision;
    Settings values;
    Settings origins;
    Settings inherited;
    Settings overrides;
    QStringList files;
    QJsonObject fragments;
    static bool editableFragment(const QString &name);
    enum class FragmentIssue { None, Assignment, Timeout, Style };
    static int invalidFragmentLine(const QString &text, FragmentIssue *issue = nullptr);
    bool validFragments(const QJsonObject &edits, const QJsonObject &changes) const;
    QString errorPath;

    static GrubSettings load(const QString &path, const QString &source);
    QJsonObject changes(const Settings &edited) const;
    bool render(const QJsonObject &changes, QByteArray &mainFile, QByteArray &dropIn) const;
};

enum LoadOperation {
    NoOperation = 0x0,
    MenuFile = 0x1,
    ConfigurationFile = 0x2,
    EnvironmentFile = 0x4,
    MemtestFile = 0x8,
    Vbe = 0x10,
    LayoutFiles = 0x40,
    Locales = 0x20
};
Q_DECLARE_FLAGS(LoadOperations, LoadOperation)
Q_DECLARE_OPERATORS_FOR_FLAGS(LoadOperations)

QString proberKey(const QString &device,const QString &uuid);
QStringList burgFields();
bool burgDefaults(const QByteArray &original,const QJsonObject &changes,QByteArray &output);
QString quoteWord(const QString &word);
QString unquoteWord(const QString &word);

#endif
