// SPDX-License-Identifier: GPL-3.0-or-later
#include "common.h"
#include "entry.h"
#include <QDebug>
#include <QTemporaryDir>
#include <QFile>

int main()
{
    const QString source = QStringLiteral(
        "# preserve this\nGRUB_DEFAULT='first>second'\n"
        "export GRUB_TIMEOUT=5  # seconds\n"
        "GRUB_CMDLINE_LINUX_DEFAULT=\"quiet splash x=a=b\"\n"
        "GRUB_DISTRIBUTOR=`lsb_release -i -s`\n"
        "UNRELATED=42\nGRUB_HIDDEN_TIMEOUT=4\nGRUB_HIDDEN_TIMEOUT=3\n");
    auto settings = readSettings(source);
    if (updateSettings(source, settings) != source
        || unquoteWord(settings.value(QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT"))) != QLatin1String("quiet splash x=a=b")
        || unquoteWord(settings.value(QStringLiteral("GRUB_TIMEOUT"))) != QLatin1String("5")) {
        qCritical() << "Cannot read simple assignments or preserve source";
        return 1;
    }
    settings.remove(QStringLiteral("GRUB_HIDDEN_TIMEOUT"));
    settings.insert(QStringLiteral("GRUB_TIMEOUT"), QStringLiteral("120"));
    settings.insert(QStringLiteral("GRUB_TIMEOUT_STYLE"), QStringLiteral("countdown"));
    const auto updated = updateSettings(source, settings);
    if (readSettings(updated) != settings || !updated.contains(QStringLiteral("export GRUB_TIMEOUT=120  # seconds"))
        || !updated.contains(QStringLiteral("GRUB_DISTRIBUTOR=`lsb_release -i -s`\nUNRELATED=42"))) {
        qCritical() << updated;
        return 2;
    }
    const QString literal = QStringLiteral("a'b $HOME `echo example`");
    if (unquoteWord(quoteWord(literal)) != literal || unquoteWord(QStringLiteral("`echo example`")) == QLatin1String("example")) {
        return 3;
    }
    Entry entry(QStringLiteral("'Kernel 1'"), 1);
    entry.setAncestors({{QStringLiteral("'More options'"), 2, QStringLiteral("sub")}});
    entry.setId(QStringLiteral("linux-1"));
    if (entry.fullId() != QLatin1String("sub>linux-1") || entry.fullNumTitle() != QLatin1String("2>1")
        || entry.fullTitle() != QLatin1String("More options>Kernel 1")) {
        return 4;
    }
    if (!entry.matchesPath(QStringLiteral("2>linux-1")) || !entry.matchesPath(QStringLiteral("sub>Kernel 1"))
        || entry.matchesPath(QStringLiteral("sub>")) || entry.matchesPath(QStringLiteral("linux-1"))) return 17;
    const auto running = QStringLiteral("6.12.1-amd64");
    for (const auto &name : {QStringLiteral("/boot/vmlinuz-6.12.1-amd64"), QStringLiteral("/vmlinuz-6.12.1-amd64"),
                             QStringLiteral("/vmlinuz"), QStringLiteral("/other/vmlinuz-6.1"), QStringLiteral("/boot/initrd.img-6.1")}) {
        entry.setKernel(name);
        if (!entry.removableKernel(running).isEmpty()) return 18;
    }
    entry.setKernel(QStringLiteral("'/vmlinuz-6.1.0-amd64'"));
    if (entry.removableKernel(running) != QStringLiteral("/boot/vmlinuz-6.1.0-amd64")
        || !entry.removableKernel(QString()).isEmpty()) return 19;
    QTemporaryDir dir;
    if (!dir.isValid()) return 5;
    const auto path = dir.filePath(QStringLiteral("grub"));
    if (!QDir().mkdir(path + QStringLiteral(".d"))) return 6;
    auto write = [](const QString &file, const QByteArray &bytes) {
        QFile output(file);
        return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size();
    };
    const auto pkg = path + QStringLiteral(".d/67theme.cfg");
    if (!write(pkg, "GRUB_THEME=\"/boot/grub/themes/poly/theme.txt\"\nGRUB_CMDLINE_LINUX_DEFAULT='quiet splash'\n")
        || !write(path + QStringLiteral(".d/eac.cfg"), "GRUB_CMDLINE_LINUX_DEFAULT=\"$GRUB_CMDLINE_LINUX_DEFAULT a=b\"\n")) return 7;
    auto config = GrubSettings::load(path, source);
    const auto theme = QStringLiteral("GRUB_THEME");
    const auto cmdline = QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT");
    if (unquoteWord(config.values.value(cmdline)) != QLatin1String("quiet splash a=b") || config.origins.value(theme) != pkg
        || !config.changes(config.values).isEmpty()) return 8;
    const auto fragment = QStringLiteral("90-test.cfg");
    if (!config.validFragments({{fragment, config.fragments.value(QStringLiteral("eac.cfg"))}}, {})
        || !config.validFragments({{fragment, QStringLiteral("# local\nexport GRUB_TIMEOUT=5 # seconds\n")}}, {})
        || !config.validFragments({{QStringLiteral("67theme.cfg"), QJsonValue::Null}}, {})
        || config.validFragments({{fragment, QJsonValue::Null}}, {})
        || config.validFragments({{fragment, QStringLiteral("GRUB_TIMEOUT=4")}}, {{QStringLiteral("GRUB_TIMEOUT"), QStringLiteral("3")}})
        || config.validFragments({{QStringLiteral("67theme.cfg"), QJsonValue::Null}}, {{theme, QJsonValue::Null}})) return 20;
    for (const auto &name : {QStringLiteral("../file.cfg"), QStringLiteral("x/y.cfg"), QStringLiteral("file"),
                             QStringLiteral("eac.cfg"), QStringLiteral("09_kcm_grub2_menu.cfg"), QStringLiteral("zzzz-kcm-grub2.cfg")}) {
        if (GrubSettings::editableFragment(name)) return 21;
    }
    for (const auto &line : {QStringLiteral("PATH=/tmp"), QStringLiteral("GRUB_THEME=\"$(command)\""),
                             QStringLiteral("GRUB_TIMEOUT=5; command"), QStringLiteral("GRUB_DEFAULT=`command`")}) {
        if (GrubSettings::invalidFragmentLine(QStringLiteral("# test\n") + line) != 2) return 22;
    }
    GrubSettings::FragmentIssue issue;
    if (GrubSettings::invalidFragmentLine(QStringLiteral("# test\nGRUB_TIMEOUT=oops"), &issue) != 2
        || issue != GrubSettings::FragmentIssue::Timeout
        || GrubSettings::invalidFragmentLine(QStringLiteral("GRUB_TIMEOUT_STYLE=bad"), &issue) != 1
        || issue != GrubSettings::FragmentIssue::Style) return 23;
    QByteArray main, local;
    auto changed = config.values;
    changed[QStringLiteral("GRUB_TIMEOUT")] = QStringLiteral("0");
    changed[QStringLiteral("GRUB_TIMEOUT_STYLE")] = QStringLiteral("hidden");
    if (!config.render(config.changes(changed), main, local) || !local.isEmpty()
        || main.contains("GRUB_THEME") || !main.contains("GRUB_TIMEOUT=0") || !main.contains("GRUB_TIMEOUT_STYLE=hidden")) return 9;
    changed.remove(theme);
    if (!config.render(config.changes(changed), main, local) || !local.contains("GRUB_THEME=")
        || local.contains("GRUB_CMDLINE") || !write(config.overridePath, local)) return 10;
    auto masked = GrubSettings::load(path, source);
    if (!unquoteWord(masked.values.value(theme)).isEmpty() || masked.revision == config.revision) return 11;
    if (!masked.render(masked.changes(config.values), main, local) || !local.isEmpty() || main != source.toUtf8()) return 12;
    if (config.render({{theme, QStringLiteral("foo\nbar")}}, main, local)
        || config.render({{QStringLiteral("OTHER"), QStringLiteral("x")}}, main, local)) return 13;
    const auto uuid=QStringLiteral("ABCD-1234");
    const auto efi=QStringLiteral("/dev/nvme0n1p1@/EFI/Microsoft/Boot/bootmgfw.efi");
    if (proberKey(efi,uuid)!=QStringLiteral("ABCD-1234@/EFI/Microsoft/Boot/bootmgfw.efi")
        || !proberKey(efi,QString()).isEmpty()
        || proberKey(QStringLiteral("/dev/sda2"),uuid)!=uuid
        || !proberKey(efi,QStringLiteral("bad;key")).isEmpty()) return 16;
    QByteArray burg;
    if (!burgDefaults(source.toUtf8(),{{theme,QStringLiteral("winter")}},burg)
        || !burg.contains("GRUB_THEME=winter") || !burg.contains("UNRELATED=42")) return 14;
    if (burgDefaults(source.toUtf8(),{{QStringLiteral("GRUB_TIMEOUT"),QStringLiteral("-2")}},burg)
        || burgDefaults(source.toUtf8(),{{QStringLiteral("PATH"),QStringLiteral("x")}},burg)
        || burgDefaults(source.toUtf8(),{{theme,QStringLiteral("one\ntwo")}},burg)) return 15;
    return 0;
}
