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
        CHECK(w->findChild<QComboBox *>(QStringLiteral("combobox_default"))->currentData(Qt::UserRole+1).toString() == QLatin1String("sub>entry"));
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
    Helper helper;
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
        args[QStringLiteral("rawDefaultEntry")] = QByteArray(mode) == "env" ? QByteArray("sub>entry") : QByteArray();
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
    args[QStringLiteral("nextEntry")] = QStringLiteral("sub>entry");
    CHECK(!helper.save(args).failed());
    CHECK(read(grubEnvPath()).contains("next_entry=sub>entry"));
    args[QStringLiteral("previousNext")] = QStringLiteral("sub>entry");
    args[QStringLiteral("nextEntry")] = QStringLiteral("");
    CHECK(!helper.save(args).failed());
    CHECK(!read(grubEnvPath()).contains("next_entry="));
    qDebug() << "Integration OK";
}
