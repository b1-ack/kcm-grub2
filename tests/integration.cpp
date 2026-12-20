// SPDX-License-Identifier: GPL-3.0-or-later
#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QTabWidget>
#include "src/helper/helper.h"
#include "src/menu.h"
#include "src/assets.h"
#include <QTreeWidget>
#include <QAction>
using namespace Qt::StringLiterals;
#include "src/common.h"
#include "src/config.h"

#define CHECK(cond) do { if (!(cond)) qFatal("Check failed at line %d: %s", __LINE__, #cond); } while (false)

static QByteArray read(const QString &name)
{
    QFile f(name);
    CHECK(f.open(QFile::ReadOnly));
    return f.readAll();
}

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    CHECK(argc == 2);
    CHECK(grubConfigPath() == QDir::current().filePath(QStringLiteral("grub")));
    CHECK(grubMenuPath() == QDir::current().filePath(QStringLiteral("menu")));
    CHECK(grubEnvPath() == QDir::current().filePath(QStringLiteral("env")));
    CHECK(grubMkconfigExePath() == QDir::current().filePath(QStringLiteral("mkconfig")));
    const auto module = KPluginFactory::instantiatePlugin<KCModule>(KPluginMetaData(QString::fromLocal8Bit(argv[1])));
    CHECK(module);
    auto *kcm = module.plugin;
    auto *w = kcm->widget();
    for (int i = 0; i < 2; ++i) {
        kcm->load();
        CHECK(w->findChild<QComboBox *>(QStringLiteral("combobox_default"))->currentData(Qt::UserRole+1).toString() == QLatin1String("Advanced options>entry"));
        auto *style = w->findChild<QComboBox *>(QStringLiteral("timeoutStyle"));
        auto *seconds = w->findChild<QSpinBox *>(QStringLiteral("spinBox_timeout"));
        auto *hide = w->findChild<QCheckBox *>(QStringLiteral("hideMenu"));
        CHECK(hide->isChecked() && !style->isEnabled() && !seconds->isEnabled() && seconds->value() == 0);
        CHECK(style->currentData().toString() == QLatin1String("hidden") && style->count() == 3);
        hide->click();
        CHECK(style->isEnabled() && seconds->value() == 5 && style->currentData().toString() == QLatin1String("menu"));
        style->setCurrentIndex(style->findData(QStringLiteral("countdown")));
        seconds->setValue(125);
        hide->click();
        CHECK(seconds->value() == 0 && style->currentData().toString() == QLatin1String("hidden"));
        hide->click();
        CHECK(seconds->value() == 125 && style->currentData().toString() == QLatin1String("countdown"));
        CHECK(w->findChild<QComboBox *>(QStringLiteral("themes"))->currentData().toString().endsWith(QLatin1String("/poly/theme.txt")));
        CHECK(!w->findChild<QLabel *>(QStringLiteral("themePreview"))->pixmap().isNull());
        CHECK(w->findChild<QLineEdit *>(QStringLiteral("lineedit_cmdlineDefault"))->text() == QLatin1String("quiet splash a=b"));
    }
    auto *tree=w->findChild<QTreeWidget *>(u"bootTree"_s);
    CHECK(tree && tree->isEnabled() && tree->topLevelItemCount()==2);
    CHECK(tree->topLevelItem(1)->childCount()==1);
    CHECK(w->findChild<QComboBox *>(u"nextEntry"_s)->isEnabled());
    CHECK(w->findChild<QCheckBox *>(u"checkBox_savedefault"_s)->isEnabled());
    tree->setCurrentItem(tree->topLevelItem(0));
    tree->parentWidget()->findChild<QAction *>(u"go-down"_s)->trigger();
    CHECK(tree->topLevelItem(0)->childCount()==1);
    tree->parentWidget()->findChild<QAction *>(u"edit-undo"_s)->trigger();
    CHECK(tree->topLevelItem(0)->text(0)==u"First"_s);
    tree->parentWidget()->findChild<QAction *>(u"edit-redo"_s)->trigger();
    CHECK(tree->topLevelItem(0)->text(0)==u"Advanced options"_s);
    tree->parentWidget()->findChild<QAction *>(u"view-refresh"_s)->trigger();
    CHECK(tree->topLevelItem(0)->text(0)==u"Advanced options"_s);
    tree->setCurrentItem(tree->topLevelItem(1));
    tree->parentWidget()->findChild<QAction *>(u"user-trash"_s)->trigger();
    CHECK(tree->topLevelItem(1)->isHidden());
    tree->parentWidget()->findChild<QAction *>(u"edit-undo"_s)->trigger();
    CHECK(!tree->topLevelItem(1)->isHidden());
    auto *once=w->findChild<QComboBox *>(u"nextEntry"_s);
    once->setCurrentIndex(once->findData(u"Advanced options>entry"_s));
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    tree->parentWidget()->findChild<QAction *>(u"go-previous"_s)->trigger();
    CHECK(once->currentData().toString()==u"entry"_s);
    CHECK(w->findChild<QComboBox *>(u"combobox_default"_s)->currentData(Qt::UserRole+1).toString()==u"entry"_s);
    tree->parentWidget()->findChild<QAction *>(u"edit-undo"_s)->trigger();
    CHECK(once->currentData().toString()==u"Advanced options>entry"_s);
    Helper helper;
    CHECK(helper.environment({{u"root"_s,u"/"_s},{u"relative"_s,u"etc/default/grub"_s}}).failed());
    CHECK(helper.environment({{u"root"_s,QDir::currentPath()},{u"relative"_s,u"../etc/default/burg"_s}}).failed());
    const auto original = read(grubConfigPath());
    const auto menu = read(grubMenuPath());
    const auto settings = GrubSettings::load(grubConfigPath(), QString::fromUtf8(original));
    const auto vendor = read(QStringLiteral("grub.d/67theme.cfg"));
    const QJsonObject changes{{QStringLiteral("GRUB_TIMEOUT_STYLE"), QStringLiteral("menu")},
                              {QStringLiteral("GRUB_TIMEOUT"), QStringLiteral("5")},
                              {QStringLiteral("GRUB_THEME"), QJsonValue::Null}};
    QVariantMap args{{QStringLiteral("revision"), settings.revision},
                     {QStringLiteral("changes"), QJsonDocument(changes).toJson()}};
    for (const auto *mode : {"fail", "broken", "empty", "lost", "env", "ok"}) {
        QFile file(QStringLiteral("mode"));
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(mode);
        file.close();
        if (QByteArray(mode) == "ok") break;
        args[QStringLiteral("rawDefaultEntry")] = QByteArray(mode) == "env" ? QByteArray("Advanced options>entry") : QByteArray();
        CHECK(helper.save(args).failed());
        CHECK(original == read(grubConfigPath()) && menu == read(grubMenuPath()));
        CHECK(!QFile::exists(settings.overridePath));
    }
    args.remove(QStringLiteral("rawDefaultEntry"));
    CHECK(!helper.save(args).failed());
    CHECK(read(grubConfigPath()).contains("GRUB_TIMEOUT=5") && read(grubMenuPath()) != menu);
    CHECK(read(settings.overridePath).contains("GRUB_THEME=") && read(QStringLiteral("grub.d/67theme.cfg")) == vendor);
    CHECK(helper.save(args).failed());
    args[QStringLiteral("revision")] = GrubSettings::load(grubConfigPath(), QString::fromUtf8(read(grubConfigPath()))).revision;
    CHECK(!helper.defaults(args).failed());
    CHECK(original == read(grubConfigPath()) && !QFile::exists(settings.overridePath));
    args[QStringLiteral("changes")] = QByteArray("{}");
    args[QStringLiteral("revision")] = settings.revision;
    args[u"nextEntry"_s]=u"Advanced options>first"_s;
    CHECK(helper.save(args).failed());
    args[QStringLiteral("nextEntry")] = QStringLiteral("Advanced options>entry");
    CHECK(!helper.save(args).failed());
    CHECK(read(grubEnvPath()).contains("next_entry=Advanced options>entry"));
    args[QStringLiteral("previousNext")] = QStringLiteral("Advanced options>entry");
    args[QStringLiteral("nextEntry")] = QStringLiteral("");
    CHECK(!helper.save(args).failed());
    CHECK(!read(grubEnvPath()).contains("next_entry="));
    auto rules = BootMenu::rules(BootMenu::parse(QString::fromUtf8(menu)).items);
    auto first = rules.takeAt(0).toObject();
    first.insert(u"rename"_s,u"Test's OS"_s);
    rules.append(first);
    auto layout = [&]{return QJsonDocument(QJsonObject{{u"version"_s,1},{u"items"_s,rules},{u"scripts"_s,QJsonArray{}}}).toJson();};
    args.remove(u"nextEntry"_s);
    args.remove(u"previousNext"_s);
    args[u"layout"_s] = layout();
    args[u"layoutRevision"_s] = BootMenu::digest({});
    args[u"menuRevision"_s] = BootMenu::digest(read(grubMenuPath()));
    CHECK(!helper.save(args).failed());
    const auto edited = read(grubMenuPath());
    CHECK(edited.contains("kcm-grub2-layout") && edited.contains("UEFI") && edited.indexOf("Advanced options")<edited.indexOf("Test"));
    CHECK(helper.save(args).failed());
    QFile base(u"base"_s);
    CHECK(base.open(QIODevice::WriteOnly));
    base.write(QByteArray(menu).replace("/vmlinuz","/newkernel"));
    base.close();
    args[u"layoutRevision"_s] = BootMenu::digest(layout());
    args[u"menuRevision"_s] = BootMenu::digest(edited);
    CHECK(!helper.save(args).failed());
    const auto updated = read(grubMenuPath());
    CHECK(updated.contains("/newkernel") && updated.contains("Test") && !updated.contains("/vmlinuz"));
    args[u"menuRevision"_s] = BootMenu::digest(updated);
    first.insert(u"edit"_s,u"if then"_s);
    rules[1]=first;
    args[u"layout"_s]=layout();
    const QJsonObject asset{{u"files"_s,Assets::encode({{u"theme.txt"_s,"test"}})}};
    args[u"assets"_s] = QJsonDocument(QJsonObject{{u"kcm-test"_s,asset}}).toJson();
    CHECK(helper.save(args).failed());
    CHECK(read(grubMenuPath())==updated && !QFileInfo::exists(u"themes/kcm-test"_s));
    args[u"layout"_s]=QByteArray();
    CHECK(!helper.save(args).failed());
    CHECK(!QFileInfo::exists(BootMenu::layoutPath(grubConfigPath())));
    CHECK(read(u"themes/kcm-test/theme.txt"_s)=="test");
    qDebug() << "Integration OK";
}
