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
#include <utility>
#include <QRegularExpression>
#include "entry.h"

//Project
#include "common.h"

Entry::Entry(const QString &strTitle, int numTitle, Entry::Type type, int level)
{
    m_title.str = strTitle;
    m_title.num = numTitle;
    m_type = type;
    m_level = level;
}

Entry::Title Entry::title() const
{
    return m_title;
}
QString Entry::prettyTitle() const
{
    return unquoteWord(m_title.str);
}
QString Entry::fullTitle() const
{
    QString fullTitle;
    for (const Entry::Title &ancestor : std::as_const(m_ancestors)) {
        fullTitle += unquoteWord(ancestor.str) += QLatin1Char('>');
    }
    return fullTitle + unquoteWord(m_title.str);
}
QString Entry::fullId() const
{
    QString result;
    for (const auto &parent : m_ancestors) {
        result += (parent.id.isEmpty() ? unquoteWord(parent.str) : parent.id);
        result += QLatin1Char('>');
    }
    return result + (m_title.id.isEmpty() ? prettyTitle() : m_title.id);
}

QString Entry::fullNumTitle() const
{
    QString fullNumTitle;
    for (const Entry::Title &ancestor : std::as_const(m_ancestors)) {
        fullNumTitle += QString::number(ancestor.num) += QLatin1Char('>');
    }
    return fullNumTitle + QString::number(m_title.num);
}
Entry::Type Entry::type() const
{
    return m_type;
}
int Entry::level() const
{
    return m_level;
}
QList<Entry::Title> Entry::ancestors() const
{
    return m_ancestors;
}
QString Entry::kernel() const
{
    return m_kernel;
}

bool Entry::matchesPath(const QString &path) const
{
    const auto parts = path.split(QLatin1Char('>'));
    if (parts.size() != m_ancestors.size() + 1) return false;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const auto &part = parts.at(i);
        const auto &item = i < m_ancestors.size() ? m_ancestors.at(i) : m_title;
        if (part.isEmpty() || (part != item.id && part != QString::number(item.num)
            && part != unquoteWord(item.str))) return false;
    }
    return true;
}

QString Entry::removableKernel(const QString &runningRelease) const
{
    // A separate /boot appears as / in GRUB. Ignore unversioned aliases,
    // custom paths and the running kernel even when BOOT_IMAGE is absent.
    static const QRegularExpression image(QStringLiteral(
        R"(^/(?:boot/)?((?:vmlinuz|vmlinux|bzImage)-([0-9][a-zA-Z0-9._+-]*))\z)"));
    const auto match = image.match(unquoteWord(m_kernel));
    if (runningRelease.isEmpty() || !match.hasMatch() || match.captured(2) == runningRelease) return {};
    return QStringLiteral("/boot/") + match.captured(1);
}

void Entry::setTitle(const Entry::Title &title)
{
    m_title = title;
}
void Entry::setTitle(const QString &strTitle, int numTitle)
{
    m_title.str = strTitle;
    m_title.id.clear();
    m_title.num = numTitle;
}
void Entry::setType(Entry::Type type)
{
    m_type = type;
}
void Entry::setLevel(int level)
{
    m_level = level;
}
void Entry::setAncestors(const QList<Entry::Title> &ancestors)
{
    m_ancestors = ancestors;
}
void Entry::setKernel(const QString &kernel)
{
    m_kernel = kernel;
}

void Entry::clear()
{
    m_title.str.clear();
    m_title.id.clear();
    m_title.num = -1;
    m_type = Entry::Invalid;
    m_level = -1;
    m_ancestors.clear();
    m_kernel.clear();
}
