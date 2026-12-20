// SPDX-License-Identifier: GPL-3.0-or-later
#include <KPluginFactory>
#include <KCModule>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QKeyEvent>
#include <QPlainTextEdit>
#include <QTimer>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QMenu>
#include <QPushButton>
#include <QTabWidget>
#include <QStackedWidget>
#include <QLayout>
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
    kcm->load();
    auto *fragment = w->findChild<QPlainTextEdit *>(u"fragmentEditor"_s);
    const auto themeFile = read(u"grub.d/67theme.cfg"_s);
    CHECK(fragment && fragment->toPlainText().toUtf8() == themeFile);
    auto *page = fragment->parentWidget();
    auto *toolbar = page->findChild<QStackedWidget *>();
    CHECK(toolbar);
    page->ensurePolished();
    page->layout()->setGeometry(QRect(0, 0, 1120, 810));
    CHECK(toolbar->height() <= toolbar->sizeHint().height() && fragment->height() > 540);
    const auto invalid = u"GRUB_THEME='unfinished"_s;
    fragment->setPlainText(invalid);
    bool warned = false;
    QTimer validationTimer;
    QObject::connect(&validationTimer, &QTimer::timeout, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog) return;
        validationTimer.stop();
        for (auto *label : dialog->findChildren<QLabel *>())
            warned |= label->text().contains(u"67theme.cfg"_s);
        dialog->reject();
    });
    validationTimer.start(10);
    kcm->save();
    validationTimer.stop();
    CHECK(warned && kcm->needsSave() && fragment->toPlainText() == invalid);
    fragment->setPlainText(u"GRUB_THEME=other"_s);
    CHECK(kcm->needsSave() && read(u"grub.d/67theme.cfg"_s) == themeFile);
    auto *nameInput = w->findChild<QLineEdit *>(u"fragmentName"_s);
    auto *confirm = w->findChild<QPushButton *>(u"confirmFragmentName"_s);
    auto *rename = w->findChild<QPushButton *>(u"renameFragment"_s);
    CHECK(nameInput && confirm && rename);
    rename->click();
    CHECK(!QApplication::activeModalWidget() && nameInput->selectedText() == u"67theme"_s);
    nameInput->setText(u"77plymouth.cfg"_s);
    confirm->click();
    CHECK(!fragment->isEnabled() && !QApplication::activeModalWidget());
    qobject_cast<QDialogButtonBox *>(confirm->parentWidget())->button(QDialogButtonBox::Cancel)->click();
    CHECK(fragment->isEnabled());
    rename->click();
    CHECK(nameInput->text() == u"67theme.cfg"_s);
    nameInput->setText(u"68theme.cfg"_s);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(nameInput, &enter);
    CHECK(fragment->isEnabled() && fragment->toPlainText() == u"GRUB_THEME=other"_s);
    CHECK(!QFile::exists(u"grub.d/68theme.cfg"_s) && read(u"grub.d/67theme.cfg"_s) == themeFile);
    w->findChild<QPushButton *>(u"removeFragment"_s)->click();
    w->findChild<QPushButton *>(u"createFragment"_s)->click();
    CHECK(!QApplication::activeModalWidget() && nameInput->text() == u"90-local.cfg"_s);
    CHECK(nameInput->selectedText() == u"90-local"_s);
    nameInput->insert(u"91-test"_s);
    CHECK(nameInput->text() == u"91-test.cfg"_s);
    nameInput->clear();
    CHECK(!nameInput->placeholderText().isEmpty() && !nameInput->placeholderText().contains(u"90-local"_s));
    nameInput->setText(u"90-local"_s);
    confirm->click();
    CHECK(fragment->toPlainText().isEmpty() && !fragment->isReadOnly());
    fragment->setPlainText(u"GRUB_TIMEOUT=9"_s);
    CHECK(!QFile::exists(u"grub.d/90-local.cfg"_s) && read(u"grub.d/67theme.cfg"_s) == themeFile);
    kcm->load();
    CHECK(!kcm->needsSave() && fragment->toPlainText().toUtf8() == themeFile);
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
    kcm->load();
    CHECK(!kcm->needsSave());
    auto *tabs = w->findChild<QTabWidget *>(u"tabwidget"_s);
    CHECK(tabs && tabs->count() > 1);
    for (int i = 0; i < tabs->count(); ++i) {
        tabs->setCurrentIndex(i);
        CHECK(tabs->currentWidget() == tabs->widget(i));
    }
    CHECK(!kcm->needsSave());
    for (const auto &name : {u"checkBox_savedefault"_s, u"checkBox_osProber"_s,
                             u"checkBox_recovery"_s, u"checkBox_uuid"_s, u"checkBox_memtest"_s}) {
        auto *box = w->findChild<QCheckBox *>(name);
        CHECK(box && box->isEnabled());
        const bool original = box->isChecked();
        box->click();
        CHECK(box->isChecked() != original && kcm->needsSave());
        kcm->load();
        CHECK(box->isChecked() == original && !kcm->needsSave());
    }
    auto *autoBoot = w->findChild<QCheckBox *>(u"checkBox_timeout"_s);
    auto *style = w->findChild<QComboBox *>(u"timeoutStyle"_s);
    auto *seconds = w->findChild<QSpinBox *>(u"spinBox_timeout"_s);
    auto *hide = w->findChild<QCheckBox *>(u"hideMenu"_s);
    for (int index = 0; index < style->count(); ++index) {
        for (int value : {-1, 0, 1, 60, seconds->maximum()}) {
            kcm->load();
            hide->click();
            style->setCurrentIndex(index);
            style->activated(index);
            if (value < 0) autoBoot->click();
            else seconds->setValue(value);
            const bool hidden = value == 0 && style->currentData() == u"hidden"_s;
            CHECK(hide->isChecked() == hidden && style->isEnabled() != hidden);
            CHECK(autoBoot->isChecked() == (value >= 0));
            CHECK(seconds->isEnabled() == (value >= 0 && !hidden));
            if (!hidden) {
                hide->click();
                hide->click();
                CHECK(style->currentIndex() == index);
                CHECK((autoBoot->isChecked() ? seconds->value() : -1) == value);
            }
        }
    }
    kcm->load();
    for (auto *field : w->findChildren<QLineEdit *>()) {
        const auto name = field->objectName();
        if (!name.startsWith(u"GRUB_"_s) && !name.startsWith(u"lineedit_"_s)) continue;
        const auto original = field->text();
        field->setText(u"42"_s);
        field->textEdited(field->text());
        CHECK(kcm->needsSave());
        kcm->load();
        CHECK(field->text() == original && !kcm->needsSave());
    }
    for (auto *combo : w->findChildren<QComboBox *>()) {
        const auto name = combo->objectName();
        if (!name.startsWith(u"GRUB_"_s) && !name.startsWith(u"combobox_normal"_s)
            && !name.startsWith(u"combobox_highlight"_s)) continue;
        const int original = combo->currentIndex();
        CHECK(combo->count() > 1);
        for (int i = 0; i < combo->count(); ++i) {
            if (i == original) continue;
            combo->setCurrentIndex(i);
            combo->activated(i);
            CHECK(kcm->needsSave());
        }
        kcm->load();
        CHECK(combo->currentIndex() == original && !kcm->needsSave());
    }
    auto *terminal = w->findChild<QLineEdit *>(u"lineedit_terminal"_s);
    auto *input = w->findChild<QLineEdit *>(u"lineedit_terminalInput"_s);
    input->setText(u"serial"_s);
    input->textEdited(input->text());
    terminal->setText(u"console"_s);
    terminal->textEdited(terminal->text());
    CHECK(input->isReadOnly() && input->text() == u"console"_s);
    terminal->clear();
    terminal->textEdited({});
    CHECK(!input->isReadOnly() && input->text() == u"serial"_s);
    kcm->load();
    auto *suggestions = w->findChild<QPushButton *>(u"pushbutton_terminalSuggestions"_s)->menu();
    suggestions->actions().first()->trigger();
    CHECK(kcm->needsSave() && terminal->text() == u"console"_s);
    auto *cmdline = w->findChild<QLineEdit *>(u"lineedit_cmdlineDefault"_s);
    auto *options = w->findChild<QPushButton *>(u"pushbutton_cmdlineDefaultSuggestions"_s)->menu();
    cmdline->setText(u"foo=quiet quiet test=\"a  quiet b\" quiet"_s);
    options->aboutToShow();
    CHECK(options->actions().first()->isChecked());
    options->actions().first()->trigger();
    CHECK(cmdline->text() == u"foo=quiet test=\"a  quiet b\""_s);
    kcm->load();
    auto *tree=w->findChild<QTreeWidget *>(u"bootTree"_s);
    CHECK(tree && tree->isEnabled() && tree->topLevelItemCount()==2);
    bool checkedEditor = false;
    QTimer::singleShot(0, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        CHECK(dialog);
        auto *type = dialog->findChild<QComboBox *>(u"entryType"_s);
        auto *root = dialog->findChild<QLineEdit *>(u"entryRoot"_s);
        auto *image = dialog->findChild<QLineEdit *>(u"entryImage"_s);
        auto *editor = dialog->findChild<QPlainTextEdit *>(u"entryCode"_s);
        CHECK(type && root && image && editor);
        type->setCurrentIndex(3);
        root->setText(u"ABCD-1234"_s);
        image->setText(u"/EFI/Microsoft/Boot/bootmgfw.efi"_s);
        const auto code = editor->toPlainText();
        CHECK(code.startsWith(u"insmod part_gpt\ninsmod fat\ninsmod chain\nsearch "_s));
        CHECK(code.contains(u"ABCD-1234"_s) && code.contains(u"chainloader "_s));
        image->clear();
        CHECK(!editor->toPlainText().contains(u"insmod fat"_s));
        CHECK(editor->toPlainText().endsWith(u"chainloader +1"_s));
        checkedEditor = true;
        dialog->reject();
    });
    tree->parentWidget()->findChild<QAction *>(u"list-add"_s)->trigger();
    CHECK(checkedEditor && tree->topLevelItemCount() == 2);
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
    CHECK(once->sizePolicy().horizontalPolicy() == QSizePolicy::Expanding);
    CHECK(once->minimumSizeHint().width() >= once->fontMetrics().horizontalAdvance(u"Use the default entry"_s));
    CHECK(once->view()->minimumWidth() >= once->fontMetrics().horizontalAdvance(once->itemText(0)));
    once->setCurrentIndex(once->findData(u"Advanced options>entry"_s));
    CHECK(once->toolTip() == once->currentText());
    tree->setCurrentItem(tree->topLevelItem(0)->child(0));
    tree->parentWidget()->findChild<QAction *>(u"go-previous"_s)->trigger();
    CHECK(once->currentData().toString()==u"entry"_s);
    CHECK(w->findChild<QComboBox *>(u"combobox_default"_s)->currentData(Qt::UserRole+1).toString()==u"entry"_s);
    tree->parentWidget()->findChild<QAction *>(u"edit-undo"_s)->trigger();
    CHECK(once->currentData().toString()==u"Advanced options>entry"_s);
    tree->setCurrentItem(tree->topLevelItem(0));
    tree->parentWidget()->findChild<QAction *>(u"user-trash"_s)->trigger();
    CHECK(once->currentData().toString().isEmpty());
    tree->parentWidget()->findChild<QAction *>(u"edit-undo"_s)->trigger();
    CHECK(once->currentData().toString()==u"Advanced options>entry"_s);
    Helper helper;
    CHECK(helper.install({{u"partition"_s,u"/no-such-device"_s}}).failed());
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
    const auto permissions = QFile::permissions(grubMemtestPath());
    const auto plymouth = read(u"grub.d/77plymouth.cfg"_s);
    auto protectedArgs = args;
    protectedArgs[u"fragments"_s] = QByteArray(R"({"eac.cfg":null})");
    CHECK(helper.save(protectedArgs).failed());
    CHECK(read(u"grub.d/eac.cfg"_s) == "# protected\n");
    const auto localData = read(u"grub.d/local.cfg"_s);
    CHECK(QFile::setPermissions(u"grub.d/local.cfg"_s, QFile::ReadOwner | QFile::WriteOwner));
    args[u"renames"_s] = QByteArray(R"({"local.cfg":"95-local.cfg"})");
    args[u"fragments"_s] = QJsonDocument(QJsonObject{
        {u"95-local.cfg"_s, QString::fromUtf8(localData)},
        {u"90-local.cfg"_s, u"GRUB_RECORDFAIL_TIMEOUT=7\n"_s},
        {u"77plymouth.cfg"_s, u"# disabled\n"_s}, {u"local.cfg"_s, QJsonValue::Null}}).toJson();
    args[u"memtest"_s] = true;
    for (const auto *mode : {"fail", "crash", "broken", "empty", "lost", "env", "ok"}) {
        QFile file(QStringLiteral("mode"));
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(mode);
        file.close();
        if (QByteArray(mode) == "ok") break;
        args[QStringLiteral("rawDefaultEntry")] = QByteArray(mode) == "env" ? QByteArray("Advanced options>entry") : QByteArray();
        CHECK(helper.save(args).failed());
        CHECK(QFile::remove(u"draft-checked"_s));
        CHECK(!QFile::exists(u"grub.d/90-local.cfg"_s) && read(u"grub.d/77plymouth.cfg"_s) == plymouth
              && read(u"grub.d/local.cfg"_s) == localData);
        CHECK(original == read(grubConfigPath()) && menu == read(grubMenuPath()));
        CHECK(!QFile::exists(settings.overridePath));
        CHECK(QFile::permissions(grubMemtestPath()) == permissions);
    }
    args.remove(u"memtest"_s);
    args.remove(QStringLiteral("rawDefaultEntry"));
    CHECK(!helper.save(args).failed());
    CHECK(QFile::remove(u"draft-checked"_s));
    CHECK(read(u"grub.d/90-local.cfg"_s) == "GRUB_RECORDFAIL_TIMEOUT=7\n"
          && read(u"grub.d/77plymouth.cfg"_s) == "# disabled\n" && !QFile::exists(u"grub.d/local.cfg"_s));
    CHECK(read(u"grub.d/95-local.cfg"_s) == localData && !(QFile::permissions(u"grub.d/95-local.cfg"_s) & QFile::ReadOther));
    CHECK(QFile::remove(u"grub.d/95-local.cfg"_s));
    args.remove(u"renames"_s);
    args.remove(u"fragments"_s);
    CHECK(QFile::remove(u"grub.d/90-local.cfg"_s));
    for (const auto &name : {u"77plymouth.cfg"_s, u"local.cfg"_s}) {
        QFile file(u"grub.d/"_s + name);
        CHECK(file.open(QIODevice::WriteOnly));
        const auto bytes = settings.fragments.value(name).toString().toUtf8();
        CHECK(file.write(bytes) == bytes.size());
    }
    CHECK(read(grubConfigPath()).contains("GRUB_TIMEOUT=5") && read(grubMenuPath()) != menu);
    CHECK(read(settings.overridePath).contains("GRUB_THEME=") && read(QStringLiteral("grub.d/67theme.cfg")) == vendor);
    CHECK(helper.save(args).failed());
    args[QStringLiteral("revision")] = GrubSettings::load(grubConfigPath(), QString::fromUtf8(read(grubConfigPath()))).revision;
    args[u"layoutRevision"_s] = BootMenu::digest({});
    args[u"menuRevision"_s] = BootMenu::digest(read(grubMenuPath()));
    CHECK(!helper.defaults(args).failed());
    CHECK(original == read(grubConfigPath()) && !QFile::exists(settings.overridePath));
    args[QStringLiteral("changes")] = QByteArray("{}");
    args[QStringLiteral("revision")] = settings.revision;
    auto themeArgs = args;
    themeArgs[u"changes"_s] = QJsonDocument(QJsonObject{{u"GRUB_THEME"_s,QDir::current().filePath(u"themes/poly/theme.txt"_s)}}).toJson();
    for (const auto *mode : {"wrongtheme", "theme", "ok"}) {
        QFile file(u"mode"_s);
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(mode);
        file.close();
        if (QByteArray(mode) == "ok") break;
        const auto previous = read(grubMenuPath());
        CHECK(helper.save(themeArgs).failed() == (QByteArray(mode) == "wrongtheme"));
        if (QByteArray(mode) == "wrongtheme") CHECK(read(grubMenuPath()) == previous);
    }
    args[u"nextEntry"_s]=u"Advanced options>first"_s;
    CHECK(helper.save(args).failed());
    args[QStringLiteral("nextEntry")] = QStringLiteral("Advanced options>entry");
    const auto beforeNext = read(grubEnvPath());
    const auto beforeMenu = read(grubMenuPath());
    for (const auto *mode : {"lvm", "diskfilter", "cryptodisk", "btrfs", "zfs", "probeerror", "noclear", "ok"}) {
        QFile file(u"mode"_s);
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(mode);
        file.close();
        if (QByteArray(mode) == "ok") break;
        CHECK(helper.save(args).failed());
        CHECK(read(grubEnvPath()) == beforeNext && read(grubMenuPath()) == beforeMenu);
    }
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
    CHECK(helper.defaults({{u"revision"_s,settings.revision},{u"layoutRevision"_s,BootMenu::digest({})},
                           {u"menuRevision"_s,BootMenu::digest(edited)}}).failed());
    CHECK(read(BootMenu::layoutPath(grubConfigPath())) == layout());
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
