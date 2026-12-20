// SPDX-License-Identifier: GPL-3.0-or-later
#include "menu.h"
#include "common.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

using namespace Qt::StringLiterals;
namespace BootMenu
{
// Recognize the simple Grub Customizer wrapper without evaluating shell text.
// Only accept a sibling generator referenced by the installed wrapper itself.
QString originalGenerator(const QString &path)
{
    if (!path.endsWith(u"_proxy"_s)) return {};
    QFile wrapper(path);
    if (!wrapper.open(QIODevice::ReadOnly)) return {};
    const QString header=QString::fromUtf8(wrapper.read(16384));
    if (!header.contains(u"#THIS IS A GRUB PROXY SCRIPT"_s)) return {};
    const auto root=QFileInfo(path).absolutePath();
    const QString prefix=root+u"/proxifiedScripts/"_s;
    // Recognize simple literal paths only. A wrapper with additional
    // shell logic is still usable through normal distribution execution.
    static const QRegularExpression pipe(QStringLiteral(
        R"rx(^[ \t]*(?:exec[ \t]+)?(['"]?)(/[^'"|\s]+)\1[ \t]*\|[ \t]*(['"]?)(/[^'"|\s]+)\3(?:\s|$))rx"),
        QRegularExpression::MultilineOption);
    const auto match=pipe.match(header);
    if (!match.hasMatch() || match.captured(4)!=root+u"/bin/grubcfg_proxy"_s) return {};
    const auto file=match.captured(2);
    if (!file.startsWith(prefix)) return {};
    const auto name=file.mid(prefix.size());
    const QFileInfo info(file);
    if (name.contains(u'/') || name.startsWith(u'.') || !info.isFile() || !info.isExecutable()
        || info.canonicalFilePath()!=file) return {};
    return file;
}

QString layoutPath(const QString &config) { return config + u".kcm-menu.json"_s; }
QString sourcePath(const QString &config) { return config + u".kcm-source"_s; }
QByteArray digest(const QByteArray &bytes) { return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(); }
QString newKey() { return u"custom:"_s + QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString quote(QString word)
{
    return u"'"_s + word.replace(u"'"_s, u"'\\''"_s) + u"'"_s;
}

QString title(const QJsonObject &item)
{
    return item.value(u"rename"_s).toString(item.value(u"title"_s).toString());
}

QString code(const QJsonObject &item)
{
    return item.value(u"edit"_s).toString(item.value(u"body"_s).toString());
}

bool validLayout(const QByteArray &bytes)
{
    if (bytes.isEmpty()) return true;
    if (bytes.size() > 4 * 1024 * 1024) return false;
    const auto doc = QJsonDocument::fromJson(bytes).object();
    if (doc.value(u"version"_s).toInt() != 1 || !doc.value(u"items"_s).isArray()
        || !doc.value(u"scripts"_s).isArray()) return false;

    QSet<QString> scripts;
    for (const auto &value : doc.value(u"scripts"_s).toArray()) {
        const auto script = value.toObject();
        const auto name = script.value(u"name"_s).toString();
        if (name.isEmpty() || name.contains(u'/') || scripts.contains(name)) return false;
        scripts.insert(name);
        for (const auto &flag : {u"disabled"_s, u"original"_s, u"unfiltered"_s})
            if (script.contains(flag) && !script.value(flag).isBool()) return false;
    }
    QSet<QString> keys;
    const auto validItems = [&](auto &self, const QJsonArray &items, int depth) -> bool {
        if (depth > 32) return false;
        for (const auto &value : items) {
            const auto item = value.toObject();
            const auto key = item.value(u"key"_s).toString();
            const bool folder = item.contains(u"children"_s);
            if (keys.contains(key) || key.contains(QChar::Null) || key.contains(u'\n')) return false;
            keys.insert(key);
            if (key.startsWith(u"incoming:"_s)) {
                if (key.size() == 9 || folder) return false;
            } else if (key.startsWith(u"custom:"_s)) {
                if (key.size() == 7 || !item.contains(u"rename"_s) || (!folder && !item.contains(u"edit"_s))) return false;
            } else if (!key.startsWith(folder ? u"submenu:"_s : u"menuentry:"_s)) return false;
            for (const auto &flag : {u"hidden"_s, u"discard"_s})
                if (item.contains(flag) && !item.value(flag).isBool()) return false;
            if (item.contains(u"rename"_s)) {
                const auto name = item.value(u"rename"_s).toString();
                if (name.trimmed().isEmpty() || name.contains(u'\n') || name.contains(QChar::Null)) return false;
            }
            if (item.contains(u"edit"_s) && (folder || item.value(u"edit"_s).toString().trimmed().isEmpty()
                || item.value(u"edit"_s).toString().contains(QChar::Null))) return false;
            if (folder && (!item.value(u"children"_s).isArray()
                || !self(self, item.value(u"children"_s).toArray(), depth + 1))) return false;
        }
        return true;
    };
    return validItems(validItems, doc.value(u"items"_s).toArray(), 0);
}

// Skip quoted options and parameter expansions, including on one-line entries.
static qsizetype openingBrace(const QString &text, qsizetype start)
{
    QChar quoted;
    for (auto i = start; i < text.size() && text.at(i) != u'\n'; ++i) {
        const auto c = text.at(i);
        if (c == u'\\' && quoted != u'\'') {
            if (++i >= text.size() || text.at(i) == u'\n') return -1;
        } else if (!quoted.isNull()) {
            if (quoted == c) quoted = QChar();
        } else if (c == u'"' || c == u'\'') {
            quoted = c;
        } else if (c == u'#' && text.at(i - 1).isSpace()) {
            return -1;
        } else if (c == u'{' && text.at(i - 1) != u'$') {
            return i;
        }
    }
    return -1;
}

// Ignore quoted braces, escaped characters and comments. Balanced parameter
// expansions such as ${root} must not terminate a menuentry.
static qsizetype closingBrace(const QString &text, qsizetype open)
{
    int level = 0;
    QChar quoted;
    for (auto i = open; i < text.size(); ++i) {
        const auto c = text.at(i);
        if (c == u'\\' && quoted != u'\'') {
            ++i;
        } else if (!quoted.isNull()) {
            if (quoted == c) quoted = QChar();
        } else if (c == u'"' || c == u'\'') {
            quoted = c;
        } else if (c == u'#' && (i == 0 || text.at(i-1).isSpace())) {
            i = text.indexOf(u'\n', i);
            if (i < 0) return -1;
        } else if (c == u'{') {
            ++level;
        } else if (c == u'}' && --level == 0) {
            return i;
        }
    }
    return -1;
}

struct Parser {
    QHash<QString, int> occurrences;
    QString error;

    QJsonArray read(const QString &text, const QString &script, QString &before, QString &after, int depth)
    {
        QJsonArray result;
        if (depth > 32) {
            error = u"Too many submenu levels"_s;
            return result;
        }
        static const QRegularExpression start(u"^[ \\t]*(menuentry|submenu)[ \\t]+"_s, QRegularExpression::MultilineOption);
        // grubcfg_proxy emits submenu "Advanced options"{ without a space.
        // A literal brace can still occur inside a quoted or escaped title.
        static const QRegularExpression word(QStringLiteral(R"rx((?:'[^']*'|"(?:\\.|[^"\\])*"|\\.|[^\s'"\\{}])+)rx"));
        static const QRegularExpression id(QStringLiteral(R"rx((?:\$(?:menuentry_id_option|\{menuentry_id_option\})\s+|--id(?:=|\s+))(?:'([^']+)'|"([^"]+)"|([^'"\s{}]+)))rx"));
        qsizetype offset = 0;
        while (offset < text.size()) {
            const auto match = start.match(text, offset);
            if (!match.hasMatch()) break;
            const auto name = word.match(text, match.capturedEnd(), QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            const auto brace = name.hasMatch() ? openingBrace(text, name.capturedEnd()) : -1;
            if (brace < 0) {
                error = u"Unsupported GRUB header: "_s + text.mid(match.capturedStart(), 100);
                return {};
            }
            const auto close = closingBrace(text, brace);
            if (close < 0) {
                error = u"Unclosed entry: "_s + name.captured();
                return {};
            }
            const auto options = text.mid(name.capturedEnd(), brace - name.capturedEnd());
            const auto idMatch = id.match(options);
            const auto identifier = idMatch.hasMatch() ? idMatch.captured(idMatch.lastCapturedIndex()) : QString();
            const auto label = unquoteWord(name.captured());
            const bool folder = match.captured(1) == u"submenu"_s;
            const QString base = match.captured(1) + u":"_s + (identifier.isEmpty() ? script + u":"_s + label : identifier);
            const QString key = base + u":"_s + QString::number(occurrences[base]++);
            QJsonObject node{{u"key"_s,key}, {u"title"_s,label}, {u"id"_s,identifier},
                             {u"token"_s,name.captured()}, {u"options"_s,options}, {u"script"_s,script}};
            const auto body = text.mid(brace+1, close-brace-1);
            if (folder) {
                QString prologue, tail;
                node.insert(u"children"_s, read(body, script, prologue, tail, depth+1));
                node.insert(u"before"_s, prologue);
                node.insert(u"after"_s, tail);
            } else {
                node.insert(u"body"_s, body);
            }
            auto gap = text.mid(offset, match.capturedStart()-offset);
            if (result.isEmpty()) before = gap;
            else node.insert(u"lead"_s, gap);
            result.append(node);
            offset = close+1;
        }
        after = text.mid(offset);
        if (result.isEmpty()) {
            before = text;
            after.clear();
        }
        return result;
    }
};

Document parse(const QString &text)
{
    Document out;
    Parser parser;
    auto section = [&](const QString &source, const QString &script) {
        if (source.isEmpty()) return;
        QString before, after;
        auto entries = parser.read(source, script, before, after, 0);
        if (!parser.error.isEmpty()) out.error = parser.error;
        // Keep firmware/platform checks around their own entries when moved.
        const QRegularExpression condition(u"^[ \\t]*if[ \\t]"_s, QRegularExpression::MultilineOption);
        const QRegularExpression endIf(u"^[ \\t]*fi(?:[ \\t;]|$)"_s, QRegularExpression::MultilineOption);
        if (!entries.isEmpty() && before.count(condition) > before.count(endIf) && after.contains(endIf)) {
            if (entries.size() != 1) {
                out.error = u"Cannot separate a shared conditional in "_s + script;
                return;
            }
            auto node = entries.first().toObject();
            node.insert(u"lead"_s, before);
            node.insert(u"tail"_s, after);
            entries[0] = node;
            before.clear();
            after.clear();
        }
        if (entries.isEmpty() && !out.items.isEmpty()) {
            out.epilogue += source;
            return;
        }
        out.preamble += before;
        for (const auto &node : std::as_const(entries)) out.items.append(node);
        out.epilogue += after;
    };
    static const QRegularExpression boundary(u"^### BEGIN ([^\\n]+) ###\\n"_s, QRegularExpression::MultilineOption);
    qsizetype offset = 0;
    while (offset < text.size()) {
        const auto m = boundary.match(text, offset);
        if (!m.hasMatch()) break;
        const QString end = u"### END "_s + m.captured(1) + u" ###"_s;
        const auto stop = text.indexOf(end, m.capturedEnd());
        if (stop < 0) {
            out.error = u"Missing script boundary: "_s + m.captured(1);
            return out;
        }
        section(text.mid(offset, m.capturedStart()-offset), {});
        const auto name = QFileInfo(m.captured(1)).fileName();
        out.scripts << name;
        section(text.mid(m.capturedEnd(), stop-m.capturedEnd()), name);
        offset = stop + end.size();
    }
    section(text.mid(offset), {});
    return out;
}

bool hasEntry(const QJsonArray &items,const QString &path)
{
    const auto parts=path.split(u'>');
    auto level=items;
    for (qsizetype i=0;i<parts.size();++i) {
        const auto &part=parts.at(i);
        if (part.isEmpty()) return false;
        QJsonObject found;
        for (qsizetype j=0;j<level.size();++j) {
            const auto node=level.at(j).toObject();
            if (node.value(u"id"_s)==part || title(node)==part || QString::number(j)==part) {
                found=node;
                break;
            }
        }
        if (found.isEmpty()) return false;
        if (i+1==parts.size()) return !found.contains(u"children"_s);
        level=found.value(u"children"_s).toArray();
    }
    return false;
}

QJsonArray rules(const QJsonArray &items)
{
    QJsonArray result;
    for (const auto &v : items) {
        const auto node = v.toObject();
        QJsonObject rule;
        for (const auto &field : {u"key"_s, u"rename"_s, u"edit"_s, u"hidden"_s, u"discard"_s, u"template"_s}) {
            if (node.contains(field)) rule.insert(field, node.value(field));
        }
        if (node.contains(u"children"_s)) rule.insert(u"children"_s, rules(node.value(u"children"_s).toArray()));
        result.append(rule);
    }
    return result;
}

struct Merger {
    QHash<QString, QJsonObject> current;
    QSet<QString> known;
    QHash<QString,QJsonArray> incoming;
    QString error;

    void index(const QJsonArray &nodes, bool saved, int depth = 0)
    {
        if (depth > 32) {
            error = u"Too many submenu levels"_s;
            return;
        }
        for (const auto &v : nodes) {
            const auto node = v.toObject();
            const auto key = node.value(u"key"_s).toString();
            if (key.isEmpty() || (saved && known.contains(key))) {
                error = u"Invalid or duplicate menu key"_s;
                return;
            }
            if (saved) known.insert(key);
            else current.insert(key, node);
            index(node.value(u"children"_s).toArray(), saved, depth+1);
        }
    }

    QJsonArray build(const QJsonArray &fresh, const QJsonArray &saved)
    {
        QJsonArray list;
        for (const auto &v : saved) {
            const auto rule = v.toObject();
            const auto key = rule.value(u"key"_s).toString();
            if (key.startsWith(u"incoming:"_s)) {
                const auto source = key.mid(9);
                list.append(QJsonObject{{u"key"_s,key},{u"script"_s,source}});
                const auto additions = incoming.take(source);
                for (const auto &value : additions) {
                    auto child=value.toObject();
                    if (child.contains(u"children"_s)) child.insert(u"children"_s,build(child.value(u"children"_s).toArray(),{}));
                    list.append(child);
                }
                continue;
            }
            auto node = current.value(key);
            if (node.isEmpty()) {
                if (!key.startsWith(u"custom:"_s)) {
                    // A generator may flatten its submenus or remove a parent.
                    // Keep surviving descendants and user-created entries.
                    if (rule.contains(u"children"_s)) {
                        const auto children = build({},rule.value(u"children"_s).toArray());
                        for (const auto &child : children) list.append(child);
                    }
                    continue;
                }
                node = {{u"key"_s,key}, {u"id"_s,key.mid(7)}, {u"options"_s,QString(u" --id "_s + quote(key.mid(7)) + u" "_s)}};
            }
            for (const auto &field : {u"rename"_s,u"edit"_s,u"hidden"_s,u"discard"_s,u"template"_s}) {
                if (rule.contains(field)) node.insert(field, rule.value(field));
            }
            if (rule.contains(u"children"_s)) {
                node.insert(u"children"_s, build(node.value(u"children"_s).toArray(), rule.value(u"children"_s).toArray()));
            }
            list.append(node);
        }
        // New kernels follow the generator's original neighbors inside their
        // submenu. Never revive missing kernel code from an earlier boot.
        int pos = 0;
        for (const auto &v : fresh) {
            auto node = v.toObject();
            const auto key = node.value(u"key"_s).toString();
            if (known.contains(key)) {
                for (int i = 0; i < list.size(); ++i) {
                    if (list.at(i).toObject().value(u"key"_s) == key) pos = i + 1;
                }
                continue;
            }
            if (node.contains(u"children"_s)) node.insert(u"children"_s, build(node.value(u"children"_s).toArray(), {}));
            list.insert(pos++, node);
        }
        return list;
    }
};

QJsonArray merge(const QJsonArray &fresh, const QJsonArray &saved, QString &error)
{
    Merger merger;
    merger.index(fresh, false);
    merger.index(saved, true);
    if (!merger.error.isEmpty()) {
        error = merger.error;
        return {};
    }
    for (const auto &value : fresh) {
        const auto node=value.toObject();
        const auto key=node.value(u"key"_s).toString();
        const auto source=node.value(u"script"_s).toString();
        if (!merger.known.contains(key) && merger.known.contains(u"incoming:"_s+source)) {
            merger.incoming[source].append(node);
            merger.known.insert(key);
        }
    }
    return merger.build(fresh, saved);
}

static QString output(const QJsonArray &nodes, QString &error, int &count)
{
    QString result;
    for (const auto &v : nodes) {
        const auto node = v.toObject();
        if (node.value(u"key"_s).toString().startsWith(u"incoming:"_s)) continue;
        if (node.value(u"hidden"_s).toBool() || node.value(u"discard"_s).toBool()) continue;
        const bool folder = node.contains(u"children"_s);
        const auto label = title(node);
        if (label.trimmed().isEmpty() || label.contains(u'\n') || label.contains(QChar::Null)) {
            error = u"Invalid menu title"_s;
            return {};
        }
        const QString token = node.contains(u"rename"_s) ? quote(label) : node.value(u"token"_s).toString();
        QString body;
        if (folder) {
            const auto nested = output(node.value(u"children"_s).toArray(), error, count);
            if (nested.isEmpty()) continue;
            body = node.value(u"before"_s).toString() + nested + node.value(u"after"_s).toString();
        } else {
            body = code(node);
            if (body.trimmed().isEmpty()) {
                error = u"Empty boot entry: "_s + label;
                return {};
            }
            ++count;
        }
        result += node.value(u"lead"_s).toString() + u"\n"_s + (folder ? u"submenu "_s : u"menuentry "_s)
            + token + node.value(u"options"_s).toString() + u"{\n"_s + body + u"\n}\n"_s + node.value(u"tail"_s).toString();
    }
    return result;
}

QString render(const Document &doc, const QJsonArray &items, QString &error)
{
    if (!doc.error.isEmpty()) error = doc.error;
    int count = 0;
    const QString menu = output(items, error, count);
    if (!count && error.isEmpty()) error = u"No boot entries left"_s;
    if (!error.isEmpty()) return {};
    return doc.preamble + u"\n"_s + menu + u"\n"_s + doc.epilogue;
}

QString validate(const QString &text, const QString &checker)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(checker, checker == u"/bin/sh"_s ? QStringList{u"-n"_s} : QStringList{});
    if (!process.waitForStarted()) return process.errorString();
    process.write(text.toUtf8());
    process.closeWriteChannel();
    if (!process.waitForFinished(15000)) return process.errorString();
    if (process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0) return {};
    const auto detail = QString::fromUtf8(process.readAll());
    return detail.isEmpty() ? checker + u" failed"_s : detail;
}
}
