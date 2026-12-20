// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include "config.h"
#include "entry.h"
#include "ui_kcm_grub2.h"

#include <KLocalizedString>
#include <KMessageBox>
#include <QDir>
#include <QFontDatabase>
#include <QFormLayout>
#include <QImageReader>
#include <QIntValidator>
#include <QPlainTextEdit>
#include <QProcess>
#include <QScrollArea>
#include <utility>

void KCMGRUB2::setupAdvanced()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *filter = new QLineEdit;
    filter->setClearButtonEnabled(true);
    filter->setPlaceholderText(i18n("Search GRUB variables"));
    layout->addWidget(filter);
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    auto *content = new QWidget;
    auto *form = new QFormLayout(content);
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
        if (!QFileInfo(file).isFile() || !file.open(QIODevice::ReadOnly)) {
            status << i18n("Cannot read the selected theme.");
        } else {
            static const QRegularExpression image(QStringLiteral(
                R"re(^\s*desktop-image\s*:\s*["']?([^"'\r\n]+))re"), QRegularExpression::MultilineOption);
            const auto name = image.match(QString::fromUtf8(file.read(1024 * 1024))).captured(1).trimmed();
            const auto background = QFileInfo(file).dir().filePath(name);
            if (!name.isEmpty() && QFileInfo(background).isFile()) {
                QImageReader reader(background);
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
        QProcess process;
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.start(grubMkconfigExePath().endsWith(QLatin1String("grub2-mkconfig"))
                          ? QStringLiteral("grub2-script-check") : QStringLiteral("grub-script-check"), {});
        if (!process.waitForStarted()) {
            KMessageBox::error(widget(), process.errorString());
            return;
        }
        process.write(m_menuText.toUtf8());
        process.closeWriteChannel();
        if (process.waitForFinished(10000) && process.exitStatus() == QProcess::NormalExit && !process.exitCode()) {
            KMessageBox::information(widget(), i18n("No syntax errors in the loaded grub.cfg."));
        } else {
            KMessageBox::detailedError(widget(), i18n("Could not validate grub.cfg."), QString::fromUtf8(process.readAll()));
        }
    });
}
