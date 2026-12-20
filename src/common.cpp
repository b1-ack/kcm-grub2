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

//Own
#include "common.h"

#include <utility>
#include <KShell>
#include <QRegularExpression>

QString quoteWord(const QString &word)
{
    return KShell::quoteArg(word);
}

QString unquoteWord(const QString &word)
{
    KShell::Errors error;
    const auto parts = KShell::splitArgs(word, KShell::NoOptions, &error);
    return error == KShell::NoError && parts.size() == 1 ? parts.first() : word;
}

// Match simple assignments only. Leave shell expressions in the source intact.
static const QRegularExpression assignment(QStringLiteral(
    R"re(^(\s*(?:export\s+)?(GRUB_\w+|LANGUAGE)=)((?:'[^']*'|"(?:\\.|[^"\\])*"|\\.|[^\s'"\\;&|()])*)(\s*(?:\s#.*)?)$)re"));

Settings readSettings(const QString &source)
{
    Settings values;
    for (const auto &line : source.split(QLatin1Char('\n'))) {
        const auto match = assignment.match(line);
        if (match.hasMatch()) {
            values.insert(match.captured(2), match.captured(3));
        }
    }
    return values;
}

QString updateSettings(const QString &source, const Settings &values)
{
    const auto original = readSettings(source);
    auto lines = source.split(QLatin1Char('\n'));
    for (auto &line : lines) {
        const auto match = assignment.match(line);
        if (!match.hasMatch()) {
            continue;
        }
        const auto key = match.captured(2);
        if (!values.contains(key)) {
            line = QStringLiteral("# ") + line;
        } else if (original.value(key) != values.value(key)) {
            line = match.captured(1) + values.value(key) + match.captured(4);
        }
    }
    QString result = lines.join(QLatin1Char('\n'));
    auto keys = values.keys();
    keys.sort();
    for (const auto &key : std::as_const(keys)) {
        if (!original.contains(key)) {
            if (!result.isEmpty() && !result.endsWith(QLatin1Char('\n'))) {
                result += QLatin1Char('\n');
            }
            result += key + QLatin1Char('=') + values.value(key) + QLatin1Char('\n');
        }
    }
    return result;
}
