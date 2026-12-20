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
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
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

static bool isMenuColor(const QString &key)
{
    return key == QLatin1String("GRUB_COLOR_NORMAL") || key == QLatin1String("GRUB_COLOR_HIGHLIGHT");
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
            auto prefix = match.captured(1);
            if (isMenuColor(key) && !prefix.trimmed().startsWith(QLatin1String("export"))) {
                prefix.prepend(QStringLiteral("export "));
            }
            line = prefix + values.value(key) + match.captured(4);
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
            if (isMenuColor(key)) {
                result += QStringLiteral("export ");
            }
            result += key + QLatin1Char('=') + values.value(key) + QLatin1Char('\n');
        }
    }
    return result;
}

// Debian sources grub.d/*.cfg in order. Interpret simple GRUB variable
// references in double quotes without ever sourcing a file in the desktop.
static void applyAssignments(Settings &values, Settings &origins, const QString &name, const QString &text)
{
    static const QRegularExpression reference(QStringLiteral(R"(\$(?:\{(GRUB_\w+)\}|(GRUB_\w+)))"));
    for (const auto &line : text.split(QLatin1Char('\n'))) {
        const auto match = assignment.match(line);
        if (!match.hasMatch()) {
            continue;
        }
        const auto key = match.captured(2);
        auto raw = match.captured(3);
        if (raw.startsWith(QLatin1Char('"')) && raw.endsWith(QLatin1Char('"'))
            && raw.count(QLatin1Char('"')) == 2 && !raw.contains(QLatin1Char('\\'))) {
            const auto inner = raw.mid(1, raw.size() - 2);
            auto refs = reference.globalMatch(inner);
            QString expanded;
            qsizetype pos = 0;
            while (refs.hasNext()) {
                const auto ref = refs.next();
                expanded += inner.mid(pos, ref.capturedStart() - pos);
                const auto variable = ref.captured(1).isEmpty() ? ref.captured(2) : ref.captured(1);
                expanded += unquoteWord(values.value(variable));
                pos = ref.capturedEnd();
            }
            if (pos) {
                raw = quoteWord(expanded + inner.mid(pos));
            }
        }
        values.insert(key, raw);
        origins.insert(key, name);
    }
}

static const QByteArray marker("# Managed by kcm-grub2\n");

GrubSettings GrubSettings::load(const QString &path, const QString &source)
{
    GrubSettings result;
    result.source = source;
    applyAssignments(result.values, result.origins, path, source);
    const QDir directory(path + QStringLiteral(".d"));
    const auto managed = QStringLiteral("zzzz-kcm-grub2.cfg");
    result.overridePath = directory.filePath(managed);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(source.toUtf8());
    if (directory.exists() && !directory.isReadable()) {
        result.errorPath = directory.path();
    }
    const auto names = directory.entryList({QStringLiteral("*.cfg")}, QDir::Files, QDir::Name);
    for (const auto &name : names) {
        QFile file(directory.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            result.errorPath = file.fileName();
            continue;
        }
        const auto bytes = file.readAll();
        if (file.error() != QFile::NoError || !bytes.isValidUtf8() || bytes.contains('\0')) {
            result.errorPath = file.fileName();
            continue;
        }
        hash.addData(QByteArray(1, '\0'));
        hash.addData(name.toUtf8());
        hash.addData(QByteArray(1, '\0'));
        hash.addData(bytes);
        if (name == managed) {
            if (!bytes.startsWith(marker) || QFileInfo(file).isSymLink()) {
                result.errorPath = file.fileName();
            }
            result.overrideData = bytes;
            result.overrides = readSettings(QString::fromUtf8(bytes));
            result.inherited = result.values;
        } else if (name > managed) {
            result.errorPath = file.fileName();
        }
        result.files << name;
        result.fragments.insert(name, QString::fromUtf8(bytes));
        applyAssignments(result.values, result.origins, file.fileName(), QString::fromUtf8(bytes));
    }
    if (result.overrideData.isEmpty()) {
        result.inherited = result.values;
    }
    result.revision = hash.result();
    return result;
}

bool GrubSettings::editableFragment(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral(R"(^[A-Za-z0-9_+-][A-Za-z0-9_.+-]*\.cfg\z)"));
    return name.size() <= 255 && pattern.match(name).hasMatch()
        && name < QLatin1String("zzzz-kcm-grub2.cfg") && name != QLatin1String("09_kcm_grub2_menu.cfg")
        && name != QLatin1String("eac.cfg");
}

using FragmentIssue = GrubSettings::FragmentIssue;

static FragmentIssue valueIssue(const QString &key, const QString &value)
{
    if (value.isEmpty()) return FragmentIssue::None;
    if (key == QLatin1String("GRUB_TIMEOUT") || key == QLatin1String("GRUB_RECORDFAIL_TIMEOUT")
        || key == QLatin1String("GRUB_TIMEOUT_BUTTON") || key == QLatin1String("GRUB_HIDDEN_TIMEOUT_BUTTON")) {
        bool ok = false;
        const auto seconds = value.toInt(&ok);
        if (!ok || seconds < -1 || QString::number(seconds) != value) return FragmentIssue::Timeout;
    }
    if ((key == QLatin1String("GRUB_TIMEOUT_STYLE") || key == QLatin1String("GRUB_TIMEOUT_STYLE_BUTTON"))
        && value != QLatin1String("hidden") && value != QLatin1String("menu") && value != QLatin1String("countdown"))
        return FragmentIssue::Style;
    return FragmentIssue::None;
}

// grub-mkconfig sources these files as root. Accept data assignments only.
int GrubSettings::invalidFragmentLine(const QString &text, FragmentIssue *issue)
{
    static const QRegularExpression line(QStringLiteral(
        R"re(^[ \t]*(?:(?:export[ \t]+)?(?:GRUB_[A-Z0-9_]+|LANGUAGE)=(?:'[^']*'|"(?:[^"$`\\]|\\["\\$`]|\$(?:GRUB_[A-Z0-9_]+|\{GRUB_[A-Z0-9_]+\}))*"|[A-Za-z0-9_.,:/=@%+~-]*)(?:[ \t]+|$))?(?:#.*)?\z)re"));
    int number = 0;
    for (const auto &part : text.split(QLatin1Char('\n'))) {
        ++number;
        auto problem = FragmentIssue::None;
        if (part.contains(QChar::Null) || !line.match(part).hasMatch()) {
            problem = FragmentIssue::Assignment;
        } else {
            const auto match = assignment.match(part);
            if (match.hasMatch() && !match.captured(3).contains(QLatin1Char('$')))
                problem = valueIssue(match.captured(2), unquoteWord(match.captured(3)));
        }
        if (problem != FragmentIssue::None) {
            if (issue) *issue = problem;
            return number;
        }
    }
    return 0;
}

bool GrubSettings::validFragments(const QJsonObject &edits, const QJsonObject &changes) const
{
    for (auto it = edits.begin(); it != edits.end(); ++it) {
        const auto name = it.key();
        if (!editableFragment(name) || (it.value().isNull() ? !fragments.contains(name)
            : !it.value().isString() || invalidFragmentLine(it.value().toString()))) return false;
        const auto before = readSettings(fragments.value(name).toString());
        const auto after = readSettings(it.value().toString());
        for (const auto &key : changes.keys()) {
            if (before.contains(key) || after.contains(key)) return false;
        }
    }
    return true;
}

QJsonObject GrubSettings::changes(const Settings &edited) const
{
    QJsonObject delta;
    for (auto it = edited.cbegin(); it != edited.cend(); ++it) {
        if (!values.contains(it.key()) || unquoteWord(it.value()) != unquoteWord(values.value(it.key()))) {
            delta.insert(it.key(), unquoteWord(it.value()));
        }
    }
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (!edited.contains(it.key())) {
            delta.insert(it.key(), QJsonValue::Null);
        }
    }
    return delta;
}

bool GrubSettings::render(const QJsonObject &delta, QByteArray &mainFile, QByteArray &dropIn) const
{
    if (!errorPath.isEmpty()) {
        return false;
    }
    auto base = readSettings(source);
    auto local = overrides;
    static const QRegularExpression keyPattern(QStringLiteral("^(?:GRUB_[A-Z0-9_]+|LANGUAGE)\\z"));
    for (auto it = delta.begin(); it != delta.end(); ++it) {
        const auto key = it.key();
        const QString value = it.value().toString();
        if (!keyPattern.match(key).hasMatch() || (!it.value().isString() && !it.value().isNull())
            || value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r')) || value.contains(QChar::Null)) {
            return false;
        }
        if (valueIssue(key, value) != FragmentIssue::None) return false;
        const auto encoded = quoteWord(value);
        if (origins.value(key).endsWith(QLatin1String(".cfg"))) {
            // Never rewrite vendor files. A literal empty assignment masks a
            // package setting. Returning to the inherited value drops our copy.
            if (value == unquoteWord(inherited.value(key))) {
                local.remove(key);
            } else {
                local.insert(key, encoded);
            }
        } else if (it.value().isNull()) {
            base.remove(key);
        } else {
            base.insert(key, encoded);
        }
    }
    mainFile = updateSettings(source, base).toUtf8();
    if (local == overrides) {
        dropIn = overrideData;
    } else if (local.isEmpty()) {
        dropIn.clear();
    } else {
        dropIn = marker + updateSettings(QString(), local).toUtf8();
    }
    return true;
}

// A local BURG defaults file is sourced by burg-mkconfig. Only change
// literal assignments. Preserve all other shell lines byte for byte.
QStringList burgFields()
{
    return {QStringLiteral("GRUB_DEFAULT"),QStringLiteral("GRUB_TIMEOUT"),QStringLiteral("GRUB_THEME"),
            QStringLiteral("GRUB_FOLD"),QStringLiteral("GRUB_GFXMODE"),QStringLiteral("GRUB_CMDLINE_LINUX"),
            QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT"),QStringLiteral("GRUB_DISABLE_OS_PROBER"),
            QStringLiteral("GRUB_DISABLE_RECOVERY"),QStringLiteral("GRUB_SAVEDEFAULT")};
}

bool burgDefaults(const QByteArray &original,const QJsonObject &changes,QByteArray &output)
{
    const auto source=QString::fromUtf8(original);
    auto values=readSettings(source);
    const auto fields=burgFields();
    for (auto it=changes.begin();it!=changes.end();++it) {
        const auto value=it.value().toString();
        if (!fields.contains(it.key()) || !it.value().isString() || value.contains(QChar::Null)
            || value.contains(QLatin1Char('\n')) || value.contains(QLatin1Char('\r'))) return false;
        if (it.key()==QStringLiteral("GRUB_TIMEOUT") && !value.isEmpty()) {
            bool ok;
            const auto seconds=value.toInt(&ok);
            if (!ok || seconds < -1 || value!=QString::number(seconds)) return false;
        }
        if (value.isEmpty()) values.remove(it.key());
        else values.insert(it.key(),quoteWord(value));
    }
    output=updateSettings(source,values).toUtf8();
    return true;
}

QString proberKey(const QString &device,const QString &uuid)
{
    if (uuid.isEmpty()) return {};
    QString key=uuid;
    if (device.contains(QLatin1Char('@'))) key+=QLatin1Char('@')+device.section(QLatin1Char('@'),1);
    static const QRegularExpression separator(QStringLiteral("[\\s,;]"));
    return key.contains(separator)?QString():key;
}
