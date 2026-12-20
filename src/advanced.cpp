// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include "config.h"
#include "entry.h"
#include "menu.h"
#include "assets.h"
#include <QBuffer>
#include "ui_kcm_grub2.h"

#include <KLocalizedString>
#include <KMessageBox>
#include <QDir>
#include <QSignalBlocker>
#include <QLabel>
#include <QVBoxLayout>
#include <QFontDatabase>
#include <QFormLayout>
#include <QImageReader>
#include <QIntValidator>
#include <QInputDialog>
#include <QDialogButtonBox>
#include <QStackedWidget>
#include <QShortcut>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <utility>

static bool dedicated(const QString &key)
{
    static const QSet<QString> keys{
        QStringLiteral("GRUB_BACKGROUND"),
        QStringLiteral("GRUB_CMDLINE_LINUX"),
        QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT"),
        QStringLiteral("GRUB_COLOR_HIGHLIGHT"),
        QStringLiteral("GRUB_COLOR_NORMAL"),
        QStringLiteral("GRUB_DEFAULT"),
        QStringLiteral("GRUB_DISABLE_LINUX_UUID"),
        QStringLiteral("GRUB_DISABLE_OS_PROBER"),
        QStringLiteral("GRUB_DISABLE_RECOVERY"),
        QStringLiteral("GRUB_DISABLE_UUID"),
        QStringLiteral("GRUB_DISTRIBUTOR"),
        QStringLiteral("GRUB_GFXMODE"),
        QStringLiteral("GRUB_GFXPAYLOAD_LINUX"),
        QStringLiteral("GRUB_HIDDEN_TIMEOUT"),
        QStringLiteral("GRUB_HIDDEN_TIMEOUT_QUIET"),
        QStringLiteral("GRUB_INIT_TUNE"),
        QStringLiteral("GRUB_SAVEDEFAULT"),
        QStringLiteral("GRUB_SERIAL_COMMAND"),
        QStringLiteral("GRUB_TERMINAL"),
        QStringLiteral("GRUB_TERMINAL_INPUT"),
        QStringLiteral("GRUB_TERMINAL_OUTPUT"),
        QStringLiteral("GRUB_THEME"),
        QStringLiteral("GRUB_TIMEOUT"),
        QStringLiteral("GRUB_TIMEOUT_STYLE")
    };
    return keys.contains(key);
}

void KCMGRUB2::addVariable(const QString &key)
{
    if (dedicated(key) || m_advanced.contains(key) || !key.startsWith(QStringLiteral("GRUB_"))) return;
    auto *edit = new QLineEdit;
    edit->setClearButtonEnabled(true);
    edit->setObjectName(key);
    connect(edit,&QLineEdit::textEdited,this,&KCMGRUB2::markAsChanged);
    widget()->findChild<QFormLayout *>(QStringLiteral("variableForm"))->addRow(key,edit);
    m_advanced.insert(key,edit);
}

void KCMGRUB2::setupAdvanced()
{
    auto *probe = new QPushButton(i18n("Detect systems…"));
    ui->formLayout_6->addRow(probe);
    connect(probe,&QPushButton::clicked,this,&KCMGRUB2::discoverSystems);
    auto *other = new QPushButton(i18n("Other systems and BURG"));
    ui->gridLayout_8->addWidget(other,1,0);
    connect(other,&QPushButton::clicked,this,&KCMGRUB2::openEnvironment);
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *filter = new QLineEdit;
    filter->setClearButtonEnabled(true);
    filter->setPlaceholderText(i18n("Search GRUB variables"));
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    row->addWidget(filter);
    auto *create = new QPushButton(i18n("Add variable…"));
    row->addWidget(create);
    connect(create,&QPushButton::clicked,this,[this,filter]{
        const auto key = QInputDialog::getText(widget(),i18n("Add variable…"),i18n("Variable name"),QLineEdit::Normal,QStringLiteral("GRUB_")).trimmed();
        if (key.isEmpty()) return;
        if (!QRegularExpression(QStringLiteral("^GRUB_[A-Z0-9_]+$")).match(key).hasMatch() || m_config.values.contains(key)
            || m_advanced.contains(key) || dedicated(key)) {
            KMessageBox::error(widget(),i18n("Use a new GRUB_ variable without a dedicated control."));
            return;
        }
        addVariable(key);
        filter->setText(key);
        m_advanced.value(key)->setFocus();
    });
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    auto *content = new QWidget;
    auto *form = new QFormLayout(content);
    form->setObjectName(QStringLiteral("variableForm"));
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    area->setWidget(content);
    layout->addWidget(area);
    ui->tabwidget->addTab(page, i18n("GRUB variables"));

    // Empty fields inherit the defaults from grub-mkconfig and its scripts.
    const auto add = [this, form](const char *name, const QStringList &choices = {}) {
        const auto key = QStringLiteral("GRUB_") + QString::fromLatin1(name);
        QWidget *field;
        if (choices.isEmpty()) {
            auto *edit = new QLineEdit;
            edit->setPlaceholderText(i18n("Default"));
            edit->setClearButtonEnabled(true);
            if (key == QLatin1String("GRUB_RECORDFAIL_TIMEOUT") || key == QLatin1String("GRUB_TIMEOUT_BUTTON")
                || key == QLatin1String("GRUB_HIDDEN_TIMEOUT_BUTTON")) {
                auto *validator = new QIntValidator(-1, INT_MAX, edit);
                auto locale = QLocale::c();
                locale.setNumberOptions(QLocale::RejectGroupSeparator);
                validator->setLocale(locale);
                edit->setValidator(validator);
                edit->setPlaceholderText(i18n("Seconds, −1 to wait indefinitely"));
            }
            connect(edit, &QLineEdit::textEdited, this, &KCMGRUB2::markAsChanged);
            field = edit;
        } else {
            auto *combo = new QComboBox;
            combo->addItem(i18n("Default"), QStringLiteral(""));
            for (const auto &choice : choices) {
                combo->addItem(choice, choice);
            }
            connect(combo, &QComboBox::activated, this, &KCMGRUB2::markAsChanged);
            field = combo;
        }
        field->setObjectName(key);
        form->addRow(key, field);
        m_advanced.insert(key, field);
    };
    const QStringList boolean{QStringLiteral("true"), QStringLiteral("false")};
    add("DISABLE_SUBMENU", boolean);
    add("DISABLE_UUID", boolean);
    add("DISABLE_LINUX_PARTUUID", boolean);
    add("ENABLE_CRYPTODISK", boolean);
    add("FORCE_EFI_ALL_VIDEO", {QStringLiteral("1"), QStringLiteral("0")});
    add("OS_PROBER_SKIP_LIST");
    add("TOP_LEVEL");
    add("TOP_LEVEL_OS_PROBER");
    add("RECOVERY_TITLE");
    add("CMDLINE_LINUX_RECOVERY");
    add("RECORDFAIL_TIMEOUT");
    add("EARLY_INITRD_LINUX_CUSTOM");
    add("EARLY_INITRD_LINUX_STOCK");
    add("PRELOAD_MODULES");
    add("BADRAM");
    add("FONT");
    add("VIDEO_BACKEND");
    add("TOP_LEVEL_XEN");
    add("CMDLINE_XEN");
    add("CMDLINE_XEN_DEFAULT");
    add("CMDLINE_LINUX_XEN_REPLACE");
    add("CMDLINE_LINUX_XEN_REPLACE_DEFAULT");
    add("CMDLINE_NETBSD");
    add("CMDLINE_NETBSD_DEFAULT");
    add("CMDLINE_GNUMACH");
    add("BUTTON_CMOS_ADDRESS");
    add("BUTTON_CMOS_CLEAN", {QStringLiteral("yes"), QStringLiteral("no")});
    add("DEFAULT_BUTTON");
    add("TIMEOUT_BUTTON");
    add("HIDDEN_TIMEOUT_BUTTON");
    add("TIMEOUT_STYLE_BUTTON", {QStringLiteral("menu"), QStringLiteral("hidden"), QStringLiteral("countdown")});
    connect(filter, &QLineEdit::textChanged, page, [this, form](const QString &query) {
        for (auto it = m_advanced.cbegin(); it != m_advanced.cend(); ++it) {
            form->setRowVisible(it.value(), it.key().contains(query.trimmed(), Qt::CaseInsensitive));
        }
    });
}

void KCMGRUB2::loadThemes()
{
    ui->themes->clear();
    ui->themes->addItem(i18n("No theme"), QStringLiteral(""));
    const auto key = QStringLiteral("GRUB_THEME");
    const auto inherited = unquoteWord(m_config.inherited.value(key));
    const auto configured = unquoteWord(m_settings.value(key));
    const QStringList roots{QFileInfo(grubMenuPath()).dir().filePath(QStringLiteral("themes")),
                            QStringLiteral("/boot/grub/themes"), QStringLiteral("/boot/grub2/themes"),
                            QStringLiteral("/usr/share/grub/themes"), QStringLiteral("/usr/share/grub2/themes")};
    auto addTheme = [this, &inherited](const QString &path) {
        if (path.isEmpty() || ui->themes->findData(path) >= 0) {
            return;
        }
        const auto name = QFileInfo(path).dir().dirName();
        ui->themes->addItem(path == inherited ? i18n("%1 (system)", name) : name, path);
        ui->themes->setItemData(ui->themes->count() - 1, path, Qt::ToolTipRole);
    };
    for (const auto &root : roots) {
        const QDir dir(root);
        for (const auto &name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
            const QString path = dir.filePath(name + QStringLiteral("/theme.txt"));
            if (QFileInfo(path).isFile()) {
                addTheme(path);
            }
        }
    }
    addTheme(inherited);
    addTheme(configured);
    ui->themes->addItem(i18n("Custom theme file…"));
    ui->kurlrequester_theme->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    ui->kurlrequester_theme->setNameFilters({QStringLiteral("GRUB (theme.txt *.txt)"), QStringLiteral("(*)")});
    ui->kurlrequester_theme->setText(configured);
    refreshTheme();
}

void KCMGRUB2::refreshTheme()
{
    const auto key = QStringLiteral("GRUB_THEME");
    const auto path = ui->kurlrequester_theme->text();
    const int index = ui->themes->findData(path);
    ui->themes->setCurrentIndex(index < 0 ? ui->themes->count() - 1 : index);
    ui->themePreview->clear();
    ui->themePreview->hide();
    QStringList status;
    const auto origin = m_config.origins.value(key);
    if (!origin.isEmpty()) {
        status << i18n("Configured in %1", origin);
    }
    if (!m_menuTheme.isEmpty()) {
        status << i18n("Current grub.cfg: %1", m_menuTheme);
    }
    if (!path.isEmpty()) {
        status << i18n("A theme takes precedence over the wallpaper and menu colors.");
        QFile file(path);
        QString error;
        const auto pending = Assets::decode(m_assets.value(QFileInfo(path).dir().dirName()).toObject().value(QStringLiteral("files")).toObject(),error);
        if (pending.isEmpty() && (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly))) {
            status << i18n("Cannot read the selected theme.");
        } else {
            static const QRegularExpression image(QStringLiteral(
                R"re(^\s*desktop-image\s*:\s*["']?([^"'\r\n]+))re"), QRegularExpression::MultilineOption);
            const auto name = image.match(QString::fromUtf8(pending.isEmpty() ? file.read(1024 * 1024) : pending.value(QStringLiteral("theme.txt")))).captured(1).trimmed();
            const auto background = QFileInfo(file).dir().filePath(name);
            if (!name.isEmpty() && (pending.isEmpty() ? QFileInfo(background).isFile() : pending.contains(name))) {
                QImageReader reader(background);
                QBuffer buffer;
                if (!pending.isEmpty()) {
                    buffer.setData(pending.value(name));
                    buffer.open(QIODevice::ReadOnly);
                    reader.setDevice(&buffer);
                }
                const auto size = reader.size();
                if (size.isValid()) {
                    reader.setScaledSize(size.scaled(150, 86, Qt::KeepAspectRatio));
                }
                const auto preview = reader.read();
                if (!preview.isNull()) {
                    ui->themePreview->setPixmap(QPixmap::fromImage(preview).scaled(150, 86, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                    ui->themePreview->setToolTip(i18n("Theme background: %1", background));
                    ui->themePreview->show();
                }
            }
        }
    }
    ui->themeStatus->setText(status.join(QLatin1Char('\n')));
}

void KCMGRUB2::setupDiagnostics()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *selector = new QComboBox;
    selector->addItems({i18n("Settings and sources"), i18n("Menu generators"), i18n("Generated menu"), i18n("GRUB environment")});
    auto *view = new QPlainTextEdit;
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    auto *check = new QPushButton(i18n("Check menu syntax"));
    auto *tools = new QHBoxLayout;
    tools->addWidget(selector, 1);
    tools->addWidget(check);
    layout->addLayout(tools);
    layout->addWidget(view);
    ui->tabwidget->addTab(page, i18n("Diagnostics"));

    m_refreshDiagnostics = [this, selector, view, check] {
        check->setEnabled(!m_menuText.isEmpty());
        if (selector->currentIndex() == 2) {
            view->setPlainText(m_menuText);
            return;
        }
        QStringList rows;
        if (selector->currentIndex() == 1) {
            const auto dir = QFileInfo(grubMemtestPath()).dir();
            for (const auto &file : dir.entryInfoList(QDir::Files, QDir::Name)) {
                rows << QStringLiteral("%1  %2").arg(file.isExecutable() ? QStringLiteral("[x]") : QStringLiteral("[ ]"), file.fileName());
            }
        } else if (selector->currentIndex() == 3) {
            auto keys = m_env.keys();
            keys.sort();
            for (const auto &key : std::as_const(keys)) {
                rows << key + QLatin1Char('=') + m_env.value(key);
            }
        } else {
            auto keys = m_config.values.keys();
            keys.sort();
            for (const auto &key : std::as_const(keys)) {
                rows << QStringLiteral("%1=%2\n    %3\n").arg(key, unquoteWord(m_config.values.value(key)), m_config.origins.value(key));
            }
        }
        view->setPlainText(rows.join(QLatin1Char('\n')));
    };
    connect(selector, &QComboBox::currentIndexChanged, this, m_refreshDiagnostics);
    connect(check, &QPushButton::clicked, this, [this] {
        const auto error = BootMenu::validate(m_menuText, grubTool(QStringLiteral("script-check")));
        if (error.isEmpty()) {
            KMessageBox::information(widget(), i18n("No syntax errors in the loaded grub.cfg."));
        } else {
            KMessageBox::detailedError(widget(), i18n("Could not validate grub.cfg."), error);
        }
    });
}

void KCMGRUB2::setupFragments()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *hint = new QLabel(i18n("Edit GRUB_* and LANGUAGE assignments and comments in %1. Changes take effect on Apply. Package updates may replace these files.",
                                   grubConfigPath() + QStringLiteral(".d/")));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *bar = new QHBoxLayout;
    auto *files = new QComboBox;
    files->setAccessibleName(i18n("Configuration file"));
    auto *create = new QPushButton(QIcon::fromTheme(QStringLiteral("document-new")), i18n("New file…"));
    auto *remove = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-delete")), i18n("Delete file"));
    auto *rename = new QPushButton(QIcon::fromTheme(QStringLiteral("edit-rename")), i18n("Rename"));
    rename->setObjectName(QStringLiteral("renameFragment"));
    bar->addWidget(files, 1);
    bar->addWidget(rename);
    bar->addWidget(create);
    bar->addWidget(remove);
    auto *toolbar = new QStackedWidget;
    toolbar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *actions = new QWidget;
    bar->setContentsMargins(0, 0, 0, 0);
    actions->setLayout(bar);
    toolbar->addWidget(actions);

    auto *naming = new QWidget;
    auto *row = new QHBoxLayout(naming);
    row->setContentsMargins(0, 0, 0, 0);
    auto *input = new QLineEdit;
    input->setObjectName(QStringLiteral("fragmentName"));
    input->setPlaceholderText(i18n("File name"));
    input->setAccessibleName(input->placeholderText());
    input->setClearButtonEnabled(true);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *confirm = buttons->addButton(i18n("Create"), QDialogButtonBox::AcceptRole);
    confirm->setIcon(QIcon::fromTheme(QStringLiteral("dialog-ok-apply")));
    confirm->setObjectName(QStringLiteral("confirmFragmentName"));
    row->addWidget(input, 1);
    row->addWidget(buttons);
    toolbar->addWidget(naming);
    layout->addWidget(toolbar);
    auto *error = new QLabel(i18n("Invalid, reserved or duplicate file name."));
    error->setWordWrap(true);
    error->hide();
    layout->addWidget(error);
    auto *editor = new QPlainTextEdit;
    editor->setObjectName(QStringLiteral("fragmentEditor"));
    remove->setObjectName(QStringLiteral("removeFragment"));
    create->setObjectName(QStringLiteral("createFragment"));
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    layout->addWidget(editor, 1);
    auto *status = new QLabel;
    status->setWordWrap(true);
    layout->addWidget(status);
    ui->tabwidget->addTab(page, QStringLiteral("grub.d"));

    const auto display = [this, files, editor, remove, rename, status] {
        const auto name = files->currentData().toString();
        const bool writable = GrubSettings::editableFragment(name) && m_config.errorPath.isEmpty()
            && !QFileInfo(QFileInfo(m_config.overridePath).dir().filePath(name)).isSymLink();
        const QSignalBlocker blocked(editor);
        editor->setPlainText(m_fragmentEdits.value(name).isUndefined()
            ? m_config.fragments.value(name).toString() : m_fragmentEdits.value(name).toString());
        editor->setReadOnly(!writable);
        remove->setEnabled(writable);
        rename->setEnabled(writable);
        status->setText(name.isEmpty() ? i18n("No configuration files.") : writable ? QString() : i18n("This file is read-only."));
    };
    connect(files, &QComboBox::currentIndexChanged, this, display);
    const auto finishNaming = [toolbar, actions, editor, error, status] {
        toolbar->setCurrentWidget(actions);
        error->hide();
        status->show();
        editor->setEnabled(true);
    };
    connect(buttons, &QDialogButtonBox::rejected, this, [finishNaming, files] {
        finishNaming();
        files->setFocus();
    });
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), naming);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, buttons, &QDialogButtonBox::rejected);
    m_resetFragments = [this, files, create, display, finishNaming] {
        finishNaming();
        m_fragmentEdits = {};
        m_fragmentRenames = {};
        const QSignalBlocker blocked(files);
        files->clear();
        for (const auto &name : m_config.files) files->addItem(name, name);
        create->setEnabled(m_config.errorPath.isEmpty());
        display();
    };
    connect(editor, &QPlainTextEdit::textChanged, this, [this, editor, files] {
        const auto name = files->currentData().toString();
        const auto text = editor->toPlainText();
        if (m_config.fragments.value(name) == QJsonValue(text)) m_fragmentEdits.remove(name);
        else m_fragmentEdits.insert(name, text);
        files->setItemText(files->currentIndex(), name + (m_fragmentEdits.contains(name) ? QStringLiteral(" *") : QString()));
        markAsChanged();
    });
    const auto beginNaming = [=](bool renaming) {
        toolbar->setCurrentWidget(naming);
        editor->setEnabled(false);
        status->hide();
        input->setProperty("originalName", renaming ? files->currentData().toString() : QString());
        confirm->setText(renaming ? i18n("Rename") : i18n("Create"));
        input->setText(renaming ? files->currentData().toString() : QStringLiteral("90-local.cfg"));
        input->setFocus();
        input->setSelection(0, input->text().size() - 4);
    };
    connect(create, &QPushButton::clicked, this, [beginNaming] { beginNaming(false); });
    connect(rename, &QPushButton::clicked, this, [beginNaming] { beginNaming(true); });
    connect(input, &QLineEdit::textChanged, error, &QWidget::hide);
    connect(input, &QLineEdit::returnPressed, confirm, &QPushButton::click);
    connect(buttons, &QDialogButtonBox::accepted, this, [this, input, files, editor, error, finishNaming] {
        const auto old = input->property("originalName").toString();
        const bool renaming = !old.isEmpty();
        auto name = input->text().trimmed();
        if (!name.endsWith(QLatin1String(".cfg"))) name += QStringLiteral(".cfg");
        if (name == old) {
            finishNaming();
            editor->setFocus();
            return;
        }
        if (!GrubSettings::editableFragment(name) || files->findData(name) >= 0) {
            error->show();
            input->setFocus();
            return;
        }
        finishNaming();
        if (renaming) {
            const auto source = m_fragmentRenames.take(old).toString(old);
            const auto text = m_fragmentEdits.contains(old) ? m_fragmentEdits.take(old) : m_config.fragments.value(old);
            if (m_config.fragments.contains(old)) m_fragmentEdits.insert(old, QJsonValue::Null);
            if (m_config.fragments.contains(source) && source != name) m_fragmentRenames.insert(name, source);
            if (text == m_config.fragments.value(name)) m_fragmentEdits.remove(name);
            else m_fragmentEdits.insert(name, text);
            const int index = files->currentIndex();
            files->setItemData(index, name);
            files->setItemText(index, name + (m_fragmentEdits.contains(name) ? QStringLiteral(" *") : QString()));
        } else {
            m_fragmentEdits.insert(name, QStringLiteral(""));
            files->addItem(name + QStringLiteral(" *"), name);
            files->setCurrentIndex(files->count() - 1);
        }
        editor->setFocus();
        markAsChanged();
    });
    connect(remove, &QPushButton::clicked, this, [this, files] {
        const auto name = files->currentData().toString();
        m_fragmentRenames.remove(name);
        if (m_config.fragments.contains(name)) m_fragmentEdits.insert(name, QJsonValue::Null);
        else m_fragmentEdits.remove(name);
        files->removeItem(files->currentIndex());
        markAsChanged();
    });
}
