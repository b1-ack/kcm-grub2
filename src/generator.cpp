// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"
#include "menu.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QRegularExpression>
#include <utility>
#include <QSet>
#include <QTextStream>

using namespace Qt::StringLiterals;
using namespace BootMenu;

static int fail(const QString &error)
{
    QTextStream(stderr) << "kcm-grub2: " << error << Qt::endl;
    return 1;
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QFile policy(layoutPath(grubConfigPath()));
    if (!policy.open(QIODevice::ReadOnly)) return fail(policy.errorString());
    const auto bytes = policy.readAll();
    if (bytes.isEmpty() || !validLayout(bytes)) return fail(u"Invalid layout"_s);
    const auto layout = QJsonDocument::fromJson(bytes).object();
    QDir directory = QFileInfo(grubMemtestPath()).dir();
    QStringList available;
    for (const auto &file : directory.entryInfoList(QDir::Files | QDir::Executable, QDir::Name)) {
        const auto name = file.fileName();
        if (name.endsWith(u'~') || name.startsWith(u"README"_s) || name.contains(u".dpkg-"_s)
            || name.endsWith(u".rpmnew"_s) || name.endsWith(u".rpmsave"_s) || name.endsWith(u".sig"_s)
            || (name.startsWith(u'#') && name.endsWith(u'#'))) continue;
        available << name;
    }
    QStringList active;
    bool originals=false; // compatibility with earlier all-or-nothing policies
    QSet<QString> unfiltered;
    for (const auto &value : layout.value(u"scripts"_s).toArray()) {
        const auto script = value.toObject();
        originals |= script.value(u"original"_s).toBool();
        const auto name = script.value(u"name"_s).toString();
        if (name == u"00_header"_s || !available.removeOne(name)) continue;
        if (script.value(u"unfiltered"_s).toBool()) {
            const auto source=originalGenerator(directory.absoluteFilePath(name));
            if (!source.isEmpty()) unfiltered.insert(source);
        }
        if (!script.value(u"disabled"_s).toBool()) active << name;
    }
    if (available.removeOne(u"00_header"_s)) active.prepend(u"00_header"_s);
    active.append(available);
    QByteArray base;
    QSet<QString> ran;
    for (const auto &name : std::as_const(active)) {
        const auto path = directory.absoluteFilePath(name);
        const auto original=originalGenerator(path);
        const auto executable=!original.isEmpty() && (originals || unfiltered.contains(original)) ? original : path;
        if (ran.contains(executable)) continue;
        ran.insert(executable);
        QProcess proc;
        proc.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        proc.start(executable, {});
        if (!proc.waitForStarted() || !proc.waitForFinished(180000)
            || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return fail(path);
        base += "\n### BEGIN " + path.toUtf8() + " ###\n" + proc.readAllStandardOutput() + "\n### END " + path.toUtf8() + " ###\n";
    }
    if (!base.isValidUtf8()) return fail(u"Non-UTF-8 generator output"_s);
    auto doc = parse(QString::fromUtf8(base));
    QString error;
    const auto entries = merge(doc.items, layout.value(u"items"_s).toArray(), error);
    const auto text = render(doc, entries, error);
    if (!error.isEmpty()) return fail(error);
    const QRegularExpression linuxLine(u"^[ \\t]*linux(?:16|efi)?\\s+"_s, QRegularExpression::MultilineOption);
    if (QString::fromUtf8(base).contains(linuxLine) && !text.contains(linuxLine)) return fail(u"Cannot hide every Linux entry"_s);
    const auto syntax = validate(text, grubTool(u"script-check"_s));
    if (!syntax.isEmpty()) return fail(syntax);
    // Retain the latest generator output for reset, trash and subsequent edits.
    // This is data, not a shell fragment. Never put it in default/grub.d.
    QSaveFile source(sourcePath(grubConfigPath()));
    if (!source.open(QIODevice::WriteOnly) || !source.setPermissions(QFile::ReadOwner | QFile::WriteOwner)
        || source.write(base) != base.size() || !source.commit()) return fail(source.errorString());
    QFile out;
    const QByteArray data = "# kcm-grub2-layout " + digest(bytes) + "\n" + text.toUtf8();
    if (!out.open(stdout, QIODevice::WriteOnly) || out.write(data) != data.size() || !out.flush()) return fail(out.errorString());
    return 0;
}
