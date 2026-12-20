// SPDX-License-Identifier: GPL-3.0-or-later
#include "common.h"
#include "entry.h"
#include <QDebug>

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
    return 0;
}
