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

// Krazy
// krazy:excludeall=cpp

// Own
#include <algorithm>
#include <utility>
#include "kcm_grub2.h"

// Qt
#include <QDebug>
#include <QJsonDocument>
#include <QScrollArea>
#include <QIcon>
#include <QMenu>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QScreen>
#include <QStandardItemModel>
#include <QTreeView>

// KDE
#include <KAuth/Action>
#include <QProcess>
#include <QTemporaryFile>
#include "autherror.h"
#include <KLocalizedString>
#include <KMessageBox>
#include <KPluginFactory>

using namespace KAuth;

// Project
#include "common.h"
#include "menueditor.h"
#include "config.h"
#include "convertDlg.h"
#include "entry.h"
#include "installDlg.h"
#if HAVE_QAPT || HAVE_QPACKAGEKIT
#include "removeDlg.h"
#endif
#include "textinputdialog.h"

// Ui
#include "ui_kcm_grub2.h"

K_PLUGIN_CLASS_WITH_JSON(KCMGRUB2, "kcm_grub2.json")

KCMGRUB2::KCMGRUB2(QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data)
{
    // Request authorization in save() only after the user confirms the review.

    ui = new Ui::KCMGRUB2;
    ui->setupUi(widget());
    setupObjects();
    setupConnections();
}
KCMGRUB2::~KCMGRUB2()
{
    delete ui;
}

void KCMGRUB2::defaults()
{
    if (QMessageBox::question(widget(), i18n("Restore GRUB settings"),
                              i18n("Restore the original configuration, remove local overrides and regenerate the menu now?")) != QMessageBox::Yes) {
        return;
    }
    Action defaultsAction(QStringLiteral("org.kde.kcontrol.kcmgrub2.defaults"));
    defaultsAction.addArgument(QStringLiteral("revision"), m_config.revision);
    defaultsAction.addArgument(QStringLiteral("layoutRevision"), BootMenu::digest(m_layout));
    defaultsAction.addArgument(QStringLiteral("menuRevision"), BootMenu::digest(m_menuText.toUtf8()));
    defaultsAction.setTimeout(300000);
    defaultsAction.setHelperId(QStringLiteral("org.kde.kcontrol.kcmgrub2"));
    defaultsAction.setParentWindow(widget()->window()->windowHandle());

    KAuth::ExecuteJob *defaultsJob = defaultsAction.execute();
    if (defaultsJob->exec()) {
        reloadFromDisk();
        KMessageBox::information(widget(), i18nc("@info", "Successfully restored the default values."));
    } else {
        KMessageBox::detailedError(widget(), i18nc("@info", "Failed to restore the default values."), authErrorText(defaultsJob));
    }
}
void KCMGRUB2::load()
{
    // System Settings also calls load() to discard pending edits.
    if (needsSave() && m_hasSnapshot) {
        readEntryTree(m_menuText);
        restoreForm();
        return;
    }
    reloadFromDisk();
}

void KCMGRUB2::reloadFromDisk()
{
    m_source = QString();
    m_menuTheme.clear();
    m_menuText.clear();
    m_layout.clear();
    m_rawMenu.clear();
    m_settings.clear();
    m_entries.clear();
    m_env.clear();
    m_memtest = m_memtestOn = false;
    readAll();
    m_config = GrubSettings::load(grubConfigPath(), m_source);
    m_hasSnapshot = true;
    restoreForm();
}

void KCMGRUB2::restoreForm()
{
    m_resetFragments();
    m_missingDefault.clear();
    m_missingNext.clear();
    m_regenerate = false;
    m_menuEditor->load(m_layout.isEmpty() ? m_menuText : QString::fromUtf8(m_rawMenu),
                       m_layout, QFileInfo(grubMemtestPath()).absolutePath());
    m_settings = m_config.values;
    ui->overrides->setVisible(!m_config.errorPath.isEmpty() || !m_config.files.isEmpty());
    ui->overrides->setText(!m_config.errorPath.isEmpty()
        ? i18n("Cannot safely merge %1. Saving is disabled.", m_config.errorPath)
        : i18n("Additional settings from %1", m_config.files.join(QStringLiteral(", "))));
    for (const auto &key : m_settings.keys()) addVariable(key);
    for (auto it = m_advanced.cbegin(); it != m_advanced.cend(); ++it) {
        const auto value = unquoteWord(m_settings.value(it.key()));
        if (auto *combo = qobject_cast<QComboBox *>(it.value())) {
            if (combo->findData(value) < 0) {
                combo->addItem(value, value);
            }
            combo->setCurrentIndex(combo->findData(value));
        } else {
            qobject_cast<QLineEdit *>(it.value())->setText(value);
        }
    }

    QString grubDefault = unquoteWord(m_settings.value(QStringLiteral("GRUB_DEFAULT"), QStringLiteral("0")));
    if (grubDefault == QLatin1String("saved")) {
        grubDefault = (m_env.value(QStringLiteral("saved_entry")).isEmpty() ? QString(QLatin1Char('0')) : m_env.value(QStringLiteral("saved_entry")));
    }

    refreshChoices(grubDefault, m_env.value(QStringLiteral("next_entry")));
    ui->checkBox_savedefault->setChecked(unquoteWord(m_settings.value(QStringLiteral("GRUB_SAVEDEFAULT"))).compare(QLatin1String("true")) == 0);

    QString style = unquoteWord(m_settings.value(QStringLiteral("GRUB_TIMEOUT_STYLE")));
    const int legacy = unquoteWord(m_settings.value(QStringLiteral("GRUB_HIDDEN_TIMEOUT"))).toInt();
    bool ok = true;
    int grubTimeout = unquoteWord(m_settings.value(QStringLiteral("GRUB_TIMEOUT"), QStringLiteral("5"))).toInt(&ok);
    if (style.isEmpty() && legacy > 0) {
        style = unquoteWord(m_settings.value(QStringLiteral("GRUB_HIDDEN_TIMEOUT_QUIET"))) == QLatin1String("true")
            ? QStringLiteral("hidden") : QStringLiteral("countdown");
        grubTimeout = legacy;
        ok = true;
    }
    m_previousStyle = QStringLiteral("menu");
    m_previousTimeout = 5;
    showTimer(style, ok && grubTimeout >= -1 ? grubTimeout : 5);

    showLocales();
    int languageIndex = ui->combobox_language->findData(unquoteWord(m_settings.value(QStringLiteral("LANGUAGE"))));
    if (languageIndex != -1) {
        ui->combobox_language->setCurrentIndex(languageIndex);
    } else {
        qWarning() << "Invalid LANGUAGE value";
    }
    ui->checkBox_recovery->setChecked(unquoteWord(m_settings.value(QStringLiteral("GRUB_DISABLE_RECOVERY"))).compare(QLatin1String("true")) != 0);
    ui->checkBox_memtest->setVisible(m_memtest);
    ui->checkBox_memtest->setChecked(m_memtestOn);
    ui->checkBox_osProber->setChecked(unquoteWord(m_settings.value(QStringLiteral("GRUB_DISABLE_OS_PROBER"))) == QLatin1String("false"));

    QString grubGfxmode = unquoteWord(m_settings.value(QStringLiteral("GRUB_GFXMODE")));
    if (grubGfxmode.isEmpty()) {
        grubGfxmode = QStringLiteral("auto");
    }
    if (grubGfxmode != QLatin1String("auto") && !m_resolutions.contains(grubGfxmode)) {
        m_resolutions.append(grubGfxmode);
    }
    QString grubGfxpayloadLinux = unquoteWord(m_settings.value(QStringLiteral("GRUB_GFXPAYLOAD_LINUX")));
    if (!grubGfxpayloadLinux.isEmpty() && grubGfxpayloadLinux != QLatin1String("text") && grubGfxpayloadLinux != QLatin1String("keep")
        && !m_resolutions.contains(grubGfxpayloadLinux)) {
        m_resolutions.append(grubGfxpayloadLinux);
    }
    m_resolutions.removeDuplicates();
    sortResolutions();
    showResolutions();
    ui->combobox_gfxmode->setCurrentIndex(ui->combobox_gfxmode->findData(grubGfxmode));
    ui->toolButton_refreshGfxmode->setVisible(HAVE_HD && m_resolutionsEmpty);
    ui->combobox_gfxpayload->setCurrentIndex(ui->combobox_gfxpayload->findData(grubGfxpayloadLinux));
    ui->toolButton_refreshGfxpayload->setVisible(HAVE_HD && m_resolutionsEmpty);

    QString grubColorNormal = unquoteWord(m_settings.value(QStringLiteral("GRUB_COLOR_NORMAL"), QStringLiteral("light-gray/black")));
    if (!grubColorNormal.isEmpty()) {
        int normalForegroundIndex = ui->combobox_normalForeground->findData(grubColorNormal.section(QLatin1Char('/'), 0, 0));
        int normalBackgroundIndex = ui->combobox_normalBackground->findData(grubColorNormal.section(QLatin1Char('/'), 1));
        if (normalForegroundIndex == -1 || normalBackgroundIndex == -1) {
            qWarning() << "Invalid GRUB_COLOR_NORMAL value";
        }
        if (normalForegroundIndex != -1) {
            ui->combobox_normalForeground->setCurrentIndex(normalForegroundIndex);
        }
        if (normalBackgroundIndex != -1) {
            ui->combobox_normalBackground->setCurrentIndex(normalBackgroundIndex);
        }
    }
    QString grubColorHighlight = unquoteWord(m_settings.value(QStringLiteral("GRUB_COLOR_HIGHLIGHT"), QStringLiteral("black/light-gray")));
    if (!grubColorHighlight.isEmpty()) {
        int highlightForegroundIndex = ui->combobox_highlightForeground->findData(grubColorHighlight.section(QLatin1Char('/'), 0, 0));
        int highlightBackgroundIndex = ui->combobox_highlightBackground->findData(grubColorHighlight.section(QLatin1Char('/'), 1));
        if (highlightForegroundIndex == -1 || highlightBackgroundIndex == -1) {
            qWarning() << "Invalid GRUB_COLOR_HIGHLIGHT value";
        }
        if (highlightForegroundIndex != -1) {
            ui->combobox_highlightForeground->setCurrentIndex(highlightForegroundIndex);
        }
        if (highlightBackgroundIndex != -1) {
            ui->combobox_highlightBackground->setCurrentIndex(highlightBackgroundIndex);
        }
    }

    QString grubBackground = unquoteWord(m_settings.value(QStringLiteral("GRUB_BACKGROUND")));
    ui->kurlrequester_background->setText(grubBackground);
    ui->pushbutton_preview->setEnabled(!grubBackground.isEmpty());
    m_assets = {};
    loadThemes();

    ui->lineedit_cmdlineDefault->setText(unquoteWord(m_settings.value(QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT"))));
    ui->lineedit_cmdline->setText(unquoteWord(m_settings.value(QStringLiteral("GRUB_CMDLINE_LINUX"))));

    QString grubTerminal = unquoteWord(m_settings.value(QStringLiteral("GRUB_TERMINAL")));
    m_terminalInput = unquoteWord(m_settings.value(QStringLiteral("GRUB_TERMINAL_INPUT")));
    m_terminalOutput = unquoteWord(m_settings.value(QStringLiteral("GRUB_TERMINAL_OUTPUT")));
    ui->lineedit_terminal->setText(grubTerminal);
    ui->lineedit_terminalInput->setReadOnly(!grubTerminal.isEmpty());
    ui->pushbutton_terminalInputSuggestions->setEnabled(grubTerminal.isEmpty());
    ui->lineedit_terminalOutput->setReadOnly(!grubTerminal.isEmpty());
    ui->pushbutton_terminalOutputSuggestions->setEnabled(grubTerminal.isEmpty());
    ui->lineedit_terminalInput->setText(!grubTerminal.isEmpty() ? grubTerminal : m_terminalInput);
    ui->lineedit_terminalOutput->setText(!grubTerminal.isEmpty() ? grubTerminal : m_terminalOutput);

    ui->lineedit_distributor->setText(unquoteWord(m_settings.value(QStringLiteral("GRUB_DISTRIBUTOR"))));
    ui->lineedit_serial->setText(unquoteWord(m_settings.value(QStringLiteral("GRUB_SERIAL_COMMAND"))));
    ui->lineedit_initTune->setText(unquoteWord(m_settings.value(QStringLiteral("GRUB_INIT_TUNE"))));
    const auto disableUuid = m_settings.value(QStringLiteral("GRUB_DISABLE_UUID"));
    ui->checkBox_uuid->setChecked(unquoteWord(m_settings.value(QStringLiteral("GRUB_DISABLE_LINUX_UUID"), disableUuid)) != QLatin1String("true"));

    m_refreshDiagnostics();
    m_dirtyBits.fill(0);
    setNeedsSave(false);
}
void KCMGRUB2::refreshChoices(const QString &grubDefault, const QString &next)
{
    ui->nextEntry->clear();
    ui->nextEntry->addItem(i18n("Use the default entry"), QStringLiteral(""));
    for (const auto &entry : std::as_const(m_entries)) {
        if (entry.type() == Entry::Menuentry) {
            ui->nextEntry->addItem(entry.fullTitle(), entry.fullId());
        }
    }
    if (!next.isEmpty() && ui->nextEntry->findData(next) < 0) {
        ui->nextEntry->addItem(next, next);
    }
    auto *popup = ui->nextEntry->view();
    const int padding = ui->nextEntry->fontMetrics().horizontalAdvance(QStringLiteral("MMMM"));
    popup->setMinimumWidth(qMin(popup->sizeHintForColumn(0) + padding,
                                ui->nextEntry->screen()->availableGeometry().width() - padding));
    for (int i = 0; i < ui->nextEntry->count(); ++i)
        ui->nextEntry->setItemData(i, ui->nextEntry->itemText(i), Qt::ToolTipRole);
    ui->nextEntry->setCurrentIndex(qMax(0, ui->nextEntry->findData(next)));
    ui->nextEntry->setEnabled(!m_entries.isEmpty() || !next.isEmpty());
    ui->combobox_default->clear();
    if (!m_entries.isEmpty()) {
        int maxLen = 0, maxLvl = 0;
        QStandardItemModel *model = new QStandardItemModel(ui->combobox_default);
        QTreeView *view = qobject_cast<QTreeView *>(ui->combobox_default->view());
        QList<QStandardItem *> ancestors;
        ancestors.append(model->invisibleRootItem());
        for (int i = 0; i < m_entries.size(); i++) {
            const Entry &entry = m_entries.at(i);
            const QString &prettyTitle = entry.prettyTitle();
            if (prettyTitle.length() > maxLen) {
                maxLen = prettyTitle.length();
            }
            if (entry.level() > maxLvl) {
                maxLvl = entry.level();
            }
            QStandardItem *item = new QStandardItem(prettyTitle);
            if (entry.type() == Entry::Menuentry) {
                item->setData(entry.fullId());
            }
            item->setSelectable(entry.type() == Entry::Menuentry);
            ancestors.last()->appendRow(item);
            if (i + 1 < m_entries.size()) {
                int n = m_entries.at(i + 1).level() - entry.level();
                if (n == 1) {
                    ancestors.append(item);
                } else if (n < 0) {
                    for (int j = 0; j > n; j--) {
                        ancestors.removeLast();
                    }
                }
            }
        }
        view->setModel(model);
        view->expandAll();
        ui->combobox_default->setModel(model);
        ui->combobox_default->setMinimumContentsLength(qMin(36, maxLen + maxLvl * 3));

        int entryIndex = -1;
        for (int i = 0; i < m_entries.size(); i++) {
            const auto &candidate = m_entries.at(i);
            if (candidate.type() == Entry::Menuentry && candidate.matchesPath(grubDefault)) {
                entryIndex = i;
                break;
            }
        }
        if (entryIndex != -1) {
            const Entry &entry = m_entries.at(entryIndex);
            if (entry.level() == 0) {
                ui->combobox_default->setCurrentIndex(entry.title().num);
            } else {
                QStandardItem *item = model->item(entry.ancestors().at(0).num);
                for (int i = 1; i < entry.level(); i++) {
                    item = item->child(entry.ancestors().at(i).num);
                }
                ui->combobox_default->setRootModelIndex(model->indexFromItem(item));
                ui->combobox_default->setCurrentIndex(entry.title().num);
                ui->combobox_default->setRootModelIndex(model->indexFromItem(model->invisibleRootItem()));
            }
        } else {
            ui->combobox_default->setCurrentIndex(-1);
        }
    }
    ui->checkBox_savedefault->setEnabled(!m_entries.isEmpty());
    ui->pushbutton_remove->setEnabled(!m_entries.isEmpty());
}

void KCMGRUB2::save()
{
    QString grubDefault;
    if (m_source.isNull()) {
        KMessageBox::error(widget(), i18n("Reload the GRUB configuration before saving."));
        return;
    }
    if (!m_config.errorPath.isEmpty()) {
        KMessageBox::error(widget(), ui->overrides->text());
        return;
    }
    m_settings = m_config.values;
    if (m_dirtyBits.testBit(grubDefaultDirty) || m_dirtyBits.testBit(grubSavedefaultDirty)) {
        const QString selected = ui->combobox_default->currentData(Qt::UserRole + 1).toString();
        if (selected.isEmpty()) {
            KMessageBox::error(widget(), i18n("Select a boot entry first."));
            return;
        }
        const bool keepSaved = !m_dirtyBits.testBit(grubSavedefaultDirty)
            && unquoteWord(m_config.values.value(QStringLiteral("GRUB_DEFAULT"))) == QLatin1String("saved");
        if (ui->checkBox_savedefault->isChecked() || keepSaved) {
            m_settings[QStringLiteral("GRUB_DEFAULT")] = QStringLiteral("saved");
            grubDefault = selected;
        } else {
            m_settings[QStringLiteral("GRUB_DEFAULT")] = quoteWord(selected);
        }
    }
    if (m_dirtyBits.testBit(grubSavedefaultDirty)) {
        if (ui->checkBox_savedefault->isChecked()) {
            m_settings[QStringLiteral("GRUB_SAVEDEFAULT")] = QStringLiteral("true");
        } else {
            m_settings.remove(QStringLiteral("GRUB_SAVEDEFAULT"));
        }
    }
    if (m_dirtyBits.testBit(grubTimeoutDirty)) {
        m_settings.remove(QStringLiteral("GRUB_HIDDEN_TIMEOUT"));
        m_settings.remove(QStringLiteral("GRUB_HIDDEN_TIMEOUT_QUIET"));
        m_settings[QStringLiteral("GRUB_TIMEOUT_STYLE")] = ui->timeoutStyle->currentData().toString();
        m_settings[QStringLiteral("GRUB_TIMEOUT")] = QString::number(timeout());
    }
    if (m_dirtyBits.testBit(grubLocaleDirty)) {
        int langIndex = ui->combobox_language->currentIndex();
        if (langIndex > 0) {
            m_settings[QStringLiteral("LANGUAGE")] = ui->combobox_language->itemData(langIndex).toString();
        } else {
            m_settings.remove(QStringLiteral("LANGUAGE"));
        }
    }
    if (m_dirtyBits.testBit(grubDisableRecoveryDirty)) {
        if (ui->checkBox_recovery->isChecked()) {
            m_settings.remove(QStringLiteral("GRUB_DISABLE_RECOVERY"));
        } else {
            m_settings[QStringLiteral("GRUB_DISABLE_RECOVERY")] = QStringLiteral("true");
        }
    }
    if (m_dirtyBits.testBit(grubDisableOsProberDirty)) {
        if (ui->checkBox_osProber->isChecked()) {
            m_settings[QStringLiteral("GRUB_DISABLE_OS_PROBER")] = QStringLiteral("false");
        } else {
            m_settings[QStringLiteral("GRUB_DISABLE_OS_PROBER")] = QStringLiteral("true");
        }
    }
    if (m_dirtyBits.testBit(grubGfxmodeDirty)) {
        if (ui->combobox_gfxmode->currentIndex() <= 0) {
            qCritical() << "Something went terribly wrong!";
        } else {
            m_settings[QStringLiteral("GRUB_GFXMODE")] = quoteWord(ui->combobox_gfxmode->itemData(ui->combobox_gfxmode->currentIndex()).toString());
        }
    }
    if (m_dirtyBits.testBit(grubGfxpayloadLinuxDirty)) {
        if (ui->combobox_gfxpayload->currentIndex() <= 0) {
            qCritical() << "Something went terribly wrong!";
        } else if (ui->combobox_gfxpayload->currentData().toString().isEmpty()) {
            m_settings.remove(QStringLiteral("GRUB_GFXPAYLOAD_LINUX"));
        } else if (ui->combobox_gfxpayload->currentIndex() > 0) {
            m_settings[QStringLiteral("GRUB_GFXPAYLOAD_LINUX")] =
                quoteWord(ui->combobox_gfxpayload->itemData(ui->combobox_gfxpayload->currentIndex()).toString());
        }
    }
    if (m_dirtyBits.testBit(grubColorNormalDirty)) {
        QString normalForeground = ui->combobox_normalForeground->itemData(ui->combobox_normalForeground->currentIndex()).toString();
        QString normalBackground = ui->combobox_normalBackground->itemData(ui->combobox_normalBackground->currentIndex()).toString();
        if (normalForeground.compare(QLatin1String("light-gray")) != 0 || normalBackground.compare(QLatin1String("black")) != 0) {
            m_settings[QStringLiteral("GRUB_COLOR_NORMAL")] = normalForeground + QLatin1Char('/') + normalBackground;
        } else {
            m_settings.remove(QStringLiteral("GRUB_COLOR_NORMAL"));
        }
    }
    if (m_dirtyBits.testBit(grubColorHighlightDirty)) {
        QString highlightForeground = ui->combobox_highlightForeground->itemData(ui->combobox_highlightForeground->currentIndex()).toString();
        QString highlightBackground = ui->combobox_highlightBackground->itemData(ui->combobox_highlightBackground->currentIndex()).toString();
        if (highlightForeground.compare(QLatin1String("black")) != 0 || highlightBackground.compare(QLatin1String("light-gray")) != 0) {
            m_settings[QStringLiteral("GRUB_COLOR_HIGHLIGHT")] = highlightForeground + QLatin1Char('/') + highlightBackground;
        } else {
            m_settings.remove(QStringLiteral("GRUB_COLOR_HIGHLIGHT"));
        }
    }
    if (m_dirtyBits.testBit(grubBackgroundDirty)) {
        QString background = ui->kurlrequester_background->url().toLocalFile();
        if (!background.isEmpty()) {
            m_settings[QStringLiteral("GRUB_BACKGROUND")] = quoteWord(background);
        } else {
            m_settings.remove(QStringLiteral("GRUB_BACKGROUND"));
        }
    }
    if (m_dirtyBits.testBit(grubThemeDirty)) {
        QString theme = ui->kurlrequester_theme->url().toLocalFile();
        if (!theme.isEmpty()) {
            m_settings[QStringLiteral("GRUB_THEME")] = quoteWord(theme);
        } else {
            m_settings.remove(QStringLiteral("GRUB_THEME"));
        }
    }
    if (m_dirtyBits.testBit(grubCmdlineLinuxDefaultDirty)) {
        QString cmdlineLinuxDefault = ui->lineedit_cmdlineDefault->text();
        if (!cmdlineLinuxDefault.isEmpty()) {
            m_settings[QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT")] = quoteWord(cmdlineLinuxDefault);
        } else {
            m_settings.remove(QStringLiteral("GRUB_CMDLINE_LINUX_DEFAULT"));
        }
    }
    if (m_dirtyBits.testBit(grubCmdlineLinuxDirty)) {
        QString cmdlineLinux = ui->lineedit_cmdline->text();
        if (!cmdlineLinux.isEmpty()) {
            m_settings[QStringLiteral("GRUB_CMDLINE_LINUX")] = quoteWord(cmdlineLinux);
        } else {
            m_settings.remove(QStringLiteral("GRUB_CMDLINE_LINUX"));
        }
    }
    if (m_dirtyBits.testBit(grubTerminalDirty)) {
        QString terminal = ui->lineedit_terminal->text();
        if (!terminal.isEmpty()) {
            m_settings[QStringLiteral("GRUB_TERMINAL")] = quoteWord(terminal);
        } else {
            m_settings.remove(QStringLiteral("GRUB_TERMINAL"));
        }
    }
    if (m_dirtyBits.testBit(grubTerminalInputDirty)) {
        const auto &terminalInput = m_terminalInput;
        if (!terminalInput.isEmpty()) {
            m_settings[QStringLiteral("GRUB_TERMINAL_INPUT")] = quoteWord(terminalInput);
        } else {
            m_settings.remove(QStringLiteral("GRUB_TERMINAL_INPUT"));
        }
    }
    if (m_dirtyBits.testBit(grubTerminalOutputDirty)) {
        const auto &terminalOutput = m_terminalOutput;
        if (!terminalOutput.isEmpty()) {
            m_settings[QStringLiteral("GRUB_TERMINAL_OUTPUT")] = quoteWord(terminalOutput);
        } else {
            m_settings.remove(QStringLiteral("GRUB_TERMINAL_OUTPUT"));
        }
    }
    if (m_dirtyBits.testBit(grubDistributorDirty)) {
        QString distributor = ui->lineedit_distributor->text();
        if (!distributor.isEmpty()) {
            m_settings[QStringLiteral("GRUB_DISTRIBUTOR")] = quoteWord(distributor);
        } else {
            m_settings.remove(QStringLiteral("GRUB_DISTRIBUTOR"));
        }
    }
    if (m_dirtyBits.testBit(grubSerialCommandDirty)) {
        QString serialCommand = ui->lineedit_serial->text();
        if (!serialCommand.isEmpty()) {
            m_settings[QStringLiteral("GRUB_SERIAL_COMMAND")] = quoteWord(serialCommand);
        } else {
            m_settings.remove(QStringLiteral("GRUB_SERIAL_COMMAND"));
        }
    }
    if (m_dirtyBits.testBit(grubInitTuneDirty)) {
        QString initTune = ui->lineedit_initTune->text();
        if (!initTune.isEmpty()) {
            m_settings[QStringLiteral("GRUB_INIT_TUNE")] = quoteWord(initTune);
        } else {
            m_settings.remove(QStringLiteral("GRUB_INIT_TUNE"));
        }
    }
    if (m_dirtyBits.testBit(grubDisableLinuxUuidDirty)) {
        if (ui->checkBox_uuid->isChecked()) {
            m_settings[QStringLiteral("GRUB_DISABLE_LINUX_UUID")] = QStringLiteral("false");
        } else {
            m_settings[QStringLiteral("GRUB_DISABLE_LINUX_UUID")] = QStringLiteral("true");
        }
    }

    for (auto it = m_advanced.cbegin(); it != m_advanced.cend(); ++it) {
        auto *combo = qobject_cast<QComboBox *>(it.value());
        const auto value = combo ? combo->currentData().toString() : qobject_cast<QLineEdit *>(it.value())->text();
        if (value != unquoteWord(m_settings.value(it.key()))) {
            if (value.isEmpty()) {
                m_settings.remove(it.key());
            } else {
                m_settings[it.key()] = quoteWord(value);
            }
        }
    }
    const auto changes = m_config.changes(m_settings);
    QStringList details;
    QJsonObject renames;
    for (auto it = m_fragmentRenames.constBegin(); it != m_fragmentRenames.constEnd(); ++it) {
        if (m_fragmentEdits.value(it.value().toString()).isNull() && !m_config.fragments.contains(it.key())) {
            renames.insert(it.value().toString(), it.key());
            details << i18n("Rename %1 to %2", it.value().toString(), it.key());
        }
    }
    for (auto it = m_fragmentEdits.constBegin(); it != m_fragmentEdits.constEnd(); ++it) {
        if (it.value().isNull() && renames.contains(it.key())) continue;
        if (it.value().isString()) {
            QTemporaryFile draft;
            const auto bytes = it.value().toString().toUtf8();
            if (!draft.open() || draft.write(bytes) != bytes.size() || !draft.flush()) {
                KMessageBox::error(widget(), draft.errorString());
                return;
            }
            QProcess shell;
            shell.start(QStringLiteral("/bin/sh"), {QStringLiteral("-n"), draft.fileName()});
            if (!shell.waitForFinished() || shell.exitStatus() != QProcess::NormalExit || shell.exitCode()) {
                auto reason = QString::fromLocal8Bit(shell.readAllStandardError()).trimmed();
                reason.replace(draft.fileName(), it.key());
                KMessageBox::error(widget(), i18n("Cannot validate %1: %2", it.key(), reason.isEmpty() ? shell.errorString() : reason));
                return;
            }
        }
        using Issue = GrubSettings::FragmentIssue;
        Issue issue = Issue::None;
        const int line = GrubSettings::invalidFragmentLine(it.value().toString(), &issue);
        if (line) {
            const auto reason = issue == Issue::Timeout ? i18n("The timeout must be an integer greater than or equal to -1.")
                : issue == Issue::Style ? i18n("The timeout style must be menu, hidden or countdown.")
                : i18n("Use GRUB_* or LANGUAGE assignments and comments only. Quote values containing spaces. Shell commands are not allowed.");
            KMessageBox::error(widget(), i18n("Invalid assignment in %1 on line %2.", it.key(), line) + QLatin1Char('\n') + reason);
            return;
        }
        if (renames.contains(m_fragmentRenames.value(it.key()).toString())
            && m_config.fragments.value(m_fragmentRenames.value(it.key()).toString()) == it.value()) continue;
        details << (it.value().isNull() ? i18n("Remove %1", it.key())
            : (m_config.fragments.contains(it.key()) || m_fragmentRenames.contains(it.key())) ? i18n("Edit %1", it.key()) : i18n("Create %1", it.key()));
    }
    if (!m_config.validFragments(m_fragmentEdits, changes)) {
        KMessageBox::error(widget(), i18n("The same variable is being edited in a file and in the form. Apply these changes separately."));
        return;
    }
    QByteArray plannedMain, plannedOverride;
    if (!m_config.render(changes, plannedMain, plannedOverride)) {
        KMessageBox::error(widget(), i18n("Invalid GRUB settings."));
        return;
    }
    const auto next = ui->nextEntry->currentData().toString();
    const bool changeNext = next != m_env.value(QStringLiteral("next_entry"));
    const auto policy = m_menuEditor->policy();
    const bool menuChanged = policy != m_layout;
    if (menuChanged && !policy.isEmpty()) {
        QString error;
        const auto text = m_menuEditor->preview(error);
        if (error.isEmpty()) error = BootMenu::validate(text, grubTool(QStringLiteral("script-check")));
        if (!error.isEmpty()) {
            KMessageBox::detailedError(widget(), i18n("Invalid boot entry"), error);
            return;
        }
    }
    if (!m_regenerate && m_fragmentEdits.isEmpty() && changes.isEmpty() && m_assets.isEmpty() && !menuChanged && !changeNext && grubDefault.isEmpty() && !m_dirtyBits.testBit(memtestDirty)) {
        setNeedsSave(false);
        return;
    }
    if (m_regenerate) details << i18n("Regenerate menu…");
    for (const auto &key : m_assets.keys()) details << (m_assets.value(key).toObject().value(QStringLiteral("remove")).toBool() ? i18n("Remove %1", key) : i18n("Install %1", key));
    if (menuChanged) {
        details << (policy.isEmpty() ? i18n("Restore generator order") : i18n("Apply the edited boot menu and generator rules"));
    }
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        const auto target = m_config.origins.value(it.key()).endsWith(QLatin1String(".cfg")) ? m_config.overridePath : grubConfigPath();
        details << QStringLiteral("%1  •  %2 = %3").arg(QFileInfo(target).fileName(), it.key(), it.value().isNull() ? i18n("Clear value") : it.value().toString());
    }
    if (changeNext) {
        details << QStringLiteral("next_entry = ") + next;
    }
    if (!grubDefault.isEmpty()) {
        details << QStringLiteral("saved_entry = ") + grubDefault;
    }
    if (m_dirtyBits.testBit(memtestDirty)) {
        details << QStringLiteral("memtest = ") + (ui->checkBox_memtest->isChecked() ? QStringLiteral("on") : QStringLiteral("off"));
    }
    QMessageBox review(QMessageBox::Question, i18n("Review GRUB changes"), i18n("Apply these changes and regenerate the GRUB menu?"),
                       QMessageBox::Apply | QMessageBox::Cancel, widget());
    review.setTextFormat(Qt::PlainText);
    review.setDefaultButton(QMessageBox::Cancel);
    if (m_fragmentEdits.isEmpty() && plannedOverride != m_config.overrideData) {
        details.prepend(i18n("Package files stay unchanged. Local overrides: %1", m_config.overridePath));
    }
    review.setDetailedText(details.join(QLatin1Char('\n')));
    review.setInformativeText(details.mid(0, 5).join(QLatin1Char('\n')) + (details.size() > 5 ? QStringLiteral("\n…") : QString()));
    if (review.exec() != QMessageBox::Apply) {
        return;
    }
    Action saveAction(QStringLiteral("org.kde.kcontrol.kcmgrub2.save"));
    if (menuChanged) {
        saveAction.addArgument(QStringLiteral("layout"), policy);
        saveAction.addArgument(QStringLiteral("layoutRevision"), BootMenu::digest(m_layout));
        saveAction.addArgument(QStringLiteral("menuRevision"), BootMenu::digest(m_menuText.toUtf8()));
    }
    if (!m_assets.isEmpty()) saveAction.addArgument(QStringLiteral("assets"), QJsonDocument(m_assets).toJson(QJsonDocument::Compact));
    saveAction.setHelperId(QStringLiteral("org.kde.kcontrol.kcmgrub2"));
    if (!renames.isEmpty())
        saveAction.addArgument(QStringLiteral("renames"), QJsonDocument(renames).toJson(QJsonDocument::Compact));
    if (!m_fragmentEdits.isEmpty())
        saveAction.addArgument(QStringLiteral("fragments"), QJsonDocument(m_fragmentEdits).toJson(QJsonDocument::Compact));
    saveAction.addArgument(QStringLiteral("changes"), QJsonDocument(changes).toJson(QJsonDocument::Compact));
    saveAction.addArgument(QStringLiteral("revision"), m_config.revision);
    saveAction.addArgument(QStringLiteral("rawDefaultEntry"), grubDefault.toUtf8());
    if (changeNext || !grubDefault.isEmpty()) {
        saveAction.addArgument(QStringLiteral("previousNext"), m_env.value(QStringLiteral("next_entry")));
        saveAction.addArgument(QStringLiteral("nextEntry"), next);
    }
    if (ui->combobox_language->currentIndex() > 0) {
        saveAction.addArgument(QStringLiteral("LANGUAGE"), ui->combobox_language->currentData().toString());
    }
    if (m_dirtyBits.testBit(memtestDirty)) {
        saveAction.addArgument(QStringLiteral("memtest"), ui->checkBox_memtest->isChecked());
    }
    saveAction.setParentWindow(widget()->window()->windowHandle());
    saveAction.setTimeout(300000);

    KAuth::ExecuteJob *saveJob = saveAction.execute(KAuth::Action::AuthorizeOnlyMode);
    if (!saveJob->exec()) {
        KMessageBox::detailedError(widget(), i18nc("@info", "Failed to save GRUB settings."), authErrorText(saveJob));
        return;
    }
    saveJob = saveAction.execute();

    QProgressDialog progressDlg(widget());
    progressDlg.setWindowTitle(i18nc("@title:window Verb (gerund). Refers to current status.", "Saving"));
    progressDlg.setLabelText(i18nc("@info:progress", "Saving GRUB settings..."));
    progressDlg.setCancelButton(nullptr);
    progressDlg.setModal(true);
    progressDlg.setMinimum(0);
    progressDlg.setMaximum(0);
    progressDlg.show();
    connect(saveJob, &KJob::finished, &progressDlg, &QWidget::hide);

    if (saveJob->exec()) {
        QDialog *dialog = new QDialog(widget());
        dialog->setWindowTitle(i18nc("@title:window", "Information"));
        dialog->setModal(true);
        dialog->setAttribute(Qt::WA_DeleteOnClose);

        QPushButton *detailsButton = new QPushButton;
        detailsButton->setObjectName(QStringLiteral("detailsButton"));
        detailsButton->setText(QApplication::translate("KMessageBox", "&Details") + QStringLiteral(" >>"));
        detailsButton->setIcon(QIcon::fromTheme(QStringLiteral("help-about")));

        QDialogButtonBox *buttonBox = new QDialogButtonBox(dialog);
        buttonBox->addButton(detailsButton, QDialogButtonBox::HelpRole);
        buttonBox->addButton(QDialogButtonBox::Ok);
        buttonBox->button(QDialogButtonBox::Ok)->setFocus();

        KMessageBox::createKMessageBox(dialog,
                                       buttonBox,
                                       QMessageBox::Information,
                                       i18nc("@info", "Successfully saved GRUB settings."),
                                       QStringList(),
                                       QString(),
                                       nullptr,
                                       KMessageBox::Notify,
                                       QString::fromUtf8(saveJob->data().value(QStringLiteral("output")).toByteArray().constData())); // krazy:exclude=qclasses
        reloadFromDisk();
    } else {
        KMessageBox::detailedError(widget(), i18nc("@info", "Failed to save GRUB settings."), authErrorText(saveJob));
    }
}

void KCMGRUB2::slotRemoveOldEntries()
{
#if HAVE_QAPT || HAVE_QPACKAGEKIT
    if (needsSave()) {
        KMessageBox::information(widget(), i18n("Apply or discard your pending changes before removing kernels."));
        return;
    }
    QPointer<RemoveDialog> removeDlg = new RemoveDialog(m_entries, widget());
    if (removeDlg->exec()) {
        reloadFromDisk();
    }
    delete removeDlg;
#endif
}
void KCMGRUB2::slotGrubSavedefaultChanged()
{
    m_dirtyBits.setBit(grubSavedefaultDirty);
    markAsChanged();
}
int KCMGRUB2::timeout() const
{
    return ui->checkBox_timeout->isChecked() ? ui->spinBox_timeout->value() : -1;
}

void KCMGRUB2::showTimer(const QString &style, int seconds)
{
    ui->timeoutStyle->setCurrentIndex(qMax(0, ui->timeoutStyle->findData(style)));
    ui->checkBox_timeout->setChecked(seconds >= 0);
    ui->spinBox_timeout->setValue(seconds >= 0 ? seconds : 5);
    updateTimerControls();
}

void KCMGRUB2::updateTimerControls()
{
    const auto style = ui->timeoutStyle->currentData().toString();
    const bool hidden = style == QLatin1String("hidden") && timeout() == 0;
    ui->hideMenu->setChecked(hidden);
    ui->timeoutStyle->setEnabled(!hidden);
    ui->checkBox_timeout->setEnabled(!hidden);
    ui->spinBox_timeout->setEnabled(!hidden && ui->checkBox_timeout->isChecked());
    if (timeout() == 0) {
        ui->timerHelp->setText(i18n("The default entry starts immediately. The menu and theme may not be visible."));
    } else if (timeout() < 0) {
        ui->timerHelp->setText(i18n("Wait indefinitely for a selection."));
    } else if (style == QLatin1String("menu")) {
        ui->timerHelp->setText(i18n("Show the menu while the timer runs."));
    } else {
        ui->timerHelp->setText(i18n("Press Esc during the timeout to show the menu."));
    }
}

void KCMGRUB2::slotGrubTimeoutChanged()
{
    updateTimerControls();
    m_dirtyBits.setBit(grubTimeoutDirty);
    markAsChanged();
}

void KCMGRUB2::slotGrubLanguageChanged()
{
    m_dirtyBits.setBit(grubLocaleDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubDisableRecoveryChanged()
{
    m_dirtyBits.setBit(grubDisableRecoveryDirty);
    markAsChanged();
}
void KCMGRUB2::slotMemtestChanged()
{
    m_dirtyBits.setBit(memtestDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubDisableOsProberChanged()
{
    m_dirtyBits.setBit(grubDisableOsProberDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubGfxmodeChanged()
{
    if (ui->combobox_gfxmode->currentIndex() == 0) {
        bool ok;
        QRegularExpressionValidator regExp(QRegularExpression(QStringLiteral("(?:auto|\\d{3,5}x\\d{3,5}(?:x\\d{1,2})?)(?:[,;](?:auto|\\d{3,5}x\\d{3,5}(?:x\\d{1,2})?))*")), this);
        QString resolution = TextInputDialog::getText(widget(),
                                                      i18nc("@title:window", "Enter screen resolution"),
                                                      i18nc("@label:textbox", "Please enter a GRUB resolution:"),
                                                      QString(),
                                                      &regExp,
                                                      &ok);
        if (ok) {
            if (!m_resolutions.contains(resolution) && resolution != QLatin1String("auto")) {
                QString gfxpayload = ui->combobox_gfxpayload->itemData(ui->combobox_gfxpayload->currentIndex()).toString();
                m_resolutions.append(resolution);
                sortResolutions();
                showResolutions();
                ui->combobox_gfxpayload->setCurrentIndex(ui->combobox_gfxpayload->findData(gfxpayload));
            }
            ui->combobox_gfxmode->setCurrentIndex(ui->combobox_gfxmode->findData(resolution));
        } else {
            ui->combobox_gfxmode->setCurrentIndex(ui->combobox_gfxmode->findData(unquoteWord(m_config.values.value(QStringLiteral("GRUB_GFXMODE"), QStringLiteral("auto")))));
            return;
        }
    }
    m_dirtyBits.setBit(grubGfxmodeDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubGfxpayloadLinuxChanged()
{
    if (ui->combobox_gfxpayload->currentIndex() == 0) {
        bool ok;
        QRegularExpressionValidator regExp(QRegularExpression(QLatin1String("\\d{3,4}x\\d{3,4}(x\\d{1,2})?")), this);
        QString resolution = TextInputDialog::getText(widget(),
                                                      i18nc("@title:window", "Enter screen resolution"),
                                                      i18nc("@label:textbox", "Please enter a Linux boot resolution:"),
                                                      QString(),
                                                      &regExp,
                                                      &ok);
        if (ok) {
            if (!m_resolutions.contains(resolution) && resolution != QLatin1String("auto")) {
                QString gfxmode = ui->combobox_gfxmode->itemData(ui->combobox_gfxmode->currentIndex()).toString();
                m_resolutions.append(resolution);
                sortResolutions();
                showResolutions();
                ui->combobox_gfxmode->setCurrentIndex(ui->combobox_gfxmode->findData(gfxmode));
            }
            ui->combobox_gfxpayload->setCurrentIndex(ui->combobox_gfxpayload->findData(resolution));
        } else {
            ui->combobox_gfxpayload->setCurrentIndex(ui->combobox_gfxpayload->findData(unquoteWord(m_config.values.value(QStringLiteral("GRUB_GFXPAYLOAD_LINUX")))));
            return;
        }
    }
    m_dirtyBits.setBit(grubGfxpayloadLinuxDirty);
    markAsChanged();
}
void KCMGRUB2::slotResolutionsRefresh()
{
    Action action(QStringLiteral("org.kde.kcontrol.kcmgrub2.load"));
    action.setHelperId(QStringLiteral("org.kde.kcontrol.kcmgrub2"));
    action.addArgument(QStringLiteral("operations"), int(Vbe));
    action.setParentWindow(widget()->window()->windowHandle());
    auto *job = action.execute();
    if (!job->exec()) {
        KMessageBox::error(widget(), authErrorText(job));
        return;
    }
    const auto mode = ui->combobox_gfxmode->currentData();
    const auto payload = ui->combobox_gfxpayload->currentData();
    m_resolutions.append(job->data().value(QStringLiteral("gfxmodes")).toStringList());
    m_resolutions.removeDuplicates();
    sortResolutions();
    showResolutions();
    ui->combobox_gfxmode->setCurrentIndex(ui->combobox_gfxmode->findData(mode));
    ui->combobox_gfxpayload->setCurrentIndex(ui->combobox_gfxpayload->findData(payload));
    m_resolutionsEmpty = false;
    ui->toolButton_refreshGfxmode->hide();
    ui->toolButton_refreshGfxpayload->hide();
}
void KCMGRUB2::slotGrubColorNormalChanged()
{
    m_dirtyBits.setBit(grubColorNormalDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubColorHighlightChanged()
{
    m_dirtyBits.setBit(grubColorHighlightDirty);
    markAsChanged();
}
void KCMGRUB2::slowGrubBackgroundChanged()
{
    ui->pushbutton_preview->setEnabled(!ui->kurlrequester_background->text().isEmpty());
    m_dirtyBits.setBit(grubBackgroundDirty);
    markAsChanged();
}
void KCMGRUB2::slotPreviewGrubBackground()
{
    QFile file(ui->kurlrequester_background->url().toLocalFile());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }

    // TODO: Need something more elegant.
    QDialog *dialog = new QDialog(widget());
    QLabel *label = new QLabel(dialog);
    label->setPixmap(QPixmap::fromImage(QImage::fromData(file.readAll())).scaled(widget()->screen()->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->showFullScreen();
    KMessageBox::information(dialog,
                             i18nc("@info", "Press <shortcut>Escape</shortcut> to exit fullscreen mode."),
                             QString(),
                             QStringLiteral("GRUBFullscreenPreview"));
}
void KCMGRUB2::slotCreateGrubBackground()
{
    QPointer<ConvertDialog> convertDlg = new ConvertDialog(widget());
    QString resolution = ui->combobox_gfxmode->itemData(ui->combobox_gfxmode->currentIndex()).toString();
    convertDlg->setResolution(resolution.section(QLatin1Char('x'), 0, 0).toInt(), resolution.section(QLatin1Char('x'), 1, 1).toInt());
    connect(convertDlg.data(), &ConvertDialog::splashImageCreated, ui->kurlrequester_background, &KUrlRequester::setText);
    convertDlg->exec();
    delete convertDlg;
}
void KCMGRUB2::slotGrubThemeChanged()
{
    refreshTheme();
    m_dirtyBits.setBit(grubThemeDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubCmdlineLinuxDefaultChanged()
{
    m_dirtyBits.setBit(grubCmdlineLinuxDefaultDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubCmdlineLinuxChanged()
{
    m_dirtyBits.setBit(grubCmdlineLinuxDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubTerminalChanged()
{
    QString grubTerminal = ui->lineedit_terminal->text();
    ui->lineedit_terminalInput->setReadOnly(!grubTerminal.isEmpty());
    ui->pushbutton_terminalInputSuggestions->setEnabled(grubTerminal.isEmpty());
    ui->lineedit_terminalOutput->setReadOnly(!grubTerminal.isEmpty());
    ui->pushbutton_terminalOutputSuggestions->setEnabled(grubTerminal.isEmpty());
    ui->lineedit_terminalInput->setText(!grubTerminal.isEmpty() ? grubTerminal : m_terminalInput);
    ui->lineedit_terminalOutput->setText(!grubTerminal.isEmpty() ? grubTerminal : m_terminalOutput);
    m_dirtyBits.setBit(grubTerminalDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubTerminalInputChanged()
{
    m_terminalInput = ui->lineedit_terminalInput->text();
    m_dirtyBits.setBit(grubTerminalInputDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubTerminalOutputChanged()
{
    m_terminalOutput = ui->lineedit_terminalOutput->text();
    m_dirtyBits.setBit(grubTerminalOutputDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubDistributorChanged()
{
    m_dirtyBits.setBit(grubDistributorDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubSerialCommandChanged()
{
    m_dirtyBits.setBit(grubSerialCommandDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubInitTuneChanged()
{
    m_dirtyBits.setBit(grubInitTuneDirty);
    markAsChanged();
}
void KCMGRUB2::slotGrubDisableLinuxUuidChanged()
{
    m_dirtyBits.setBit(grubDisableLinuxUuidDirty);
    markAsChanged();
}
void KCMGRUB2::slotInstallBootloader()
{
    QPointer<InstallDialog> installDlg = new InstallDialog(widget());
    installDlg->exec();
    delete installDlg;
}

void KCMGRUB2::setupColors(std::initializer_list<ColorInfo> colorInfos)
{
    for (const auto &ci : colorInfos) {
        QPixmap colorPixmap(16, 16);
        colorPixmap.fill(ci.color);
        const QIcon color(colorPixmap);
        ui->combobox_normalForeground->addItem(color, ci.text, ci.grubColor);
        ui->combobox_highlightForeground->addItem(color, ci.text, ci.grubColor);
        ui->combobox_normalBackground->addItem(color, ci.text, ci.grubColor);
        ui->combobox_highlightBackground->addItem(color, ci.text, ci.grubColor);
    }
}

void KCMGRUB2::setupObjects()
{
    setButtons(Default | Apply);

    m_dirtyBits.resize(lastDirtyBit);
    ui->timeoutStyle->addItem(i18n("Show menu") + QStringLiteral(" (menu)"), QStringLiteral("menu"));
    ui->timeoutStyle->addItem(i18n("Hidden") + QStringLiteral(" (hidden)"), QStringLiteral("hidden"));
    ui->timeoutStyle->addItem(i18n("Countdown") + QStringLiteral(" (countdown)"), QStringLiteral("countdown"));
    setupAdvanced();
    setupFragments();
    setupThemeTools();
    setupDiagnostics();
    // Keep every control reachable in compact System Settings windows.
    for (int i = 0; i < 3; ++i) {
        auto *page = ui->tabwidget->widget(i);
        const auto title = ui->tabwidget->tabText(i);
        ui->tabwidget->removeTab(i);
        auto *area = new QScrollArea;
        area->setFrameShape(QFrame::NoFrame);
        area->setWidgetResizable(true);
        area->setWidget(page);
        ui->tabwidget->insertTab(i, area, title);
    }
    m_menuEditor = new MenuEditor;
    m_menuEditor->setChecker(grubTool(QStringLiteral("script-check")));
    ui->tabwidget->insertTab(1, m_menuEditor, i18n("Boot menu"));
    ui->tabwidget->setCurrentIndex(0);
    m_resolutionsEmpty = true;

    QTreeView *view = new QTreeView(ui->combobox_default);
    view->setHeaderHidden(true);
    view->setItemsExpandable(false);
    view->setRootIsDecorated(false);
    ui->combobox_default->setView(view);
    ui->combobox_default->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);

    ui->pushbutton_remove->setIcon(QIcon::fromTheme(QStringLiteral("list-remove")));
    ui->pushbutton_remove->setVisible(HAVE_QAPT || HAVE_QPACKAGEKIT);

    ui->toolButton_refreshGfxmode->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));
    ui->toolButton_refreshGfxpayload->setIcon(QIcon::fromTheme(QStringLiteral("view-refresh")));

    QPixmap black(16, 16), transparent(16, 16);
    black.fill(Qt::black);
    transparent.fill(Qt::transparent);
    ui->combobox_normalForeground->addItem(QIcon(black), i18nc("@item:inlistbox Refers to color.", "Black"), QLatin1String("black"));
    ui->combobox_highlightForeground->addItem(QIcon(black), i18nc("@item:inlistbox Refers to color.", "Black"), QLatin1String("black"));
    ui->combobox_normalBackground->addItem(QIcon(transparent), i18nc("@item:inlistbox Refers to color.", "Transparent"), QLatin1String("black"));
    ui->combobox_highlightBackground->addItem(QIcon(transparent), i18nc("@item:inlistbox Refers to color.", "Transparent"), QLatin1String("black"));

    setupColors({
        {QStringLiteral("blue"), i18nc("@item:inlistbox Refers to color.", "Blue"), QColorConstants::Svg::blue},
        {QStringLiteral("brown"), i18n("Brown"), QColorConstants::Svg::brown},
        {QStringLiteral("cyan"), i18nc("@item:inlistbox Refers to color.", "Cyan"), QColorConstants::Svg::cyan},
        {QStringLiteral("dark-gray"), i18nc("@item:inlistbox Refers to color.", "Dark Gray"), QColorConstants::Svg::darkgray},
        {QStringLiteral("green"), i18nc("@item:inlistbox Refers to color.", "Green"), QColorConstants::Svg::green},
        {QStringLiteral("light-cyan"), i18nc("@item:inlistbox Refers to color.", "Light Cyan"), QColorConstants::Svg::lightcyan},
        {QStringLiteral("light-blue"), i18nc("@item:inlistbox Refers to color.", "Light Blue"), QColorConstants::Svg::lightblue},
        {QStringLiteral("light-green"), i18nc("@item:inlistbox Refers to color.", "Light Green"), QColorConstants::Svg::lightgreen},
        {QStringLiteral("light-gray"), i18nc("@item:inlistbox Refers to color.", "Light Gray"), QColorConstants::Svg::lightgray},
        {QStringLiteral("light-magenta"), i18nc("@item:inlistbox Refers to color.", "Light Magenta"), QColorConstants::Svg::magenta},
        {QStringLiteral("light-red"), i18nc("@item:inlistbox Refers to color.", "Light Red"), QColorConstants::Svg::orangered},
        {QStringLiteral("magenta"), i18nc("@item:inlistbox Refers to color.", "Magenta"), QColorConstants::Svg::darkmagenta},
        {QStringLiteral("red"), i18nc("@item:inlistbox Refers to color.", "Red"), QColorConstants::Svg::red},
        {QStringLiteral("white"), i18nc("@item:inlistbox Refers to color.", "White"), QColorConstants::Svg::white},
        {QStringLiteral("yellow"), i18nc("@item:inlistbox Refers to color.", "Yellow"), QColorConstants::Svg::yellow},
    });

    ui->combobox_normalForeground->setCurrentIndex(ui->combobox_normalForeground->findData(QLatin1String("light-gray")));
    ui->combobox_normalBackground->setCurrentIndex(ui->combobox_normalBackground->findData(QLatin1String("black")));
    ui->combobox_highlightForeground->setCurrentIndex(ui->combobox_highlightForeground->findData(QLatin1String("black")));
    ui->combobox_highlightBackground->setCurrentIndex(ui->combobox_highlightBackground->findData(QLatin1String("light-gray")));

    ui->pushbutton_preview->setIcon(QIcon::fromTheme(QStringLiteral("image-png")));
    ui->pushbutton_create->setIcon(QIcon::fromTheme(QStringLiteral("insert-image")));

    ui->pushbutton_cmdlineDefaultSuggestions->setIcon(QIcon::fromTheme(QStringLiteral("tools-wizard")));
    ui->pushbutton_cmdlineDefaultSuggestions->setMenu(new QMenu(ui->pushbutton_cmdlineDefaultSuggestions));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Quiet Boot"))->setData(QLatin1String("quiet"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Show Splash Screen"))->setData(QLatin1String("splash"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Disable Plymouth"))->setData(QLatin1String("noplymouth"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off ACPI"))->setData(QLatin1String("acpi=off"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off APIC"))->setData(QLatin1String("noapic"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off Local APIC"))->setData(QLatin1String("nolapic"));
    ui->pushbutton_cmdlineDefaultSuggestions->menu()->addAction(i18nc("@action:inmenu", "Single User Mode"))->setData(QLatin1String("single"));
    ui->pushbutton_cmdlineSuggestions->setIcon(QIcon::fromTheme(QStringLiteral("tools-wizard")));
    ui->pushbutton_cmdlineSuggestions->setMenu(new QMenu(ui->pushbutton_cmdlineSuggestions));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Quiet Boot"))->setData(QLatin1String("quiet"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Show Splash Screen"))->setData(QLatin1String("splash"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Disable Plymouth"))->setData(QLatin1String("noplymouth"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off ACPI"))->setData(QLatin1String("acpi=off"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off APIC"))->setData(QLatin1String("noapic"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Turn Off Local APIC"))->setData(QLatin1String("nolapic"));
    ui->pushbutton_cmdlineSuggestions->menu()->addAction(i18nc("@action:inmenu", "Single User Mode"))->setData(QLatin1String("single"));
    ui->pushbutton_terminalSuggestions->setIcon(QIcon::fromTheme(QStringLiteral("tools-wizard")));
    ui->pushbutton_terminalSuggestions->setMenu(new QMenu(ui->pushbutton_terminalSuggestions));
    ui->pushbutton_terminalSuggestions->menu()->addAction(i18nc("@action:inmenu", "PC BIOS && EFI Console"))->setData(QLatin1String("console"));
    ui->pushbutton_terminalSuggestions->menu()->addAction(i18nc("@action:inmenu", "Serial Terminal"))->setData(QLatin1String("serial"));
    ui->pushbutton_terminalSuggestions->menu()
        ->addAction(i18nc("@action:inmenu 'Open' is an adjective here, not a verb. 'Open Firmware' is a former IEEE standard.", "Open Firmware Console"))
        ->setData(QLatin1String("ofconsole"));
    ui->pushbutton_terminalInputSuggestions->setIcon(QIcon::fromTheme(QStringLiteral("tools-wizard")));
    ui->pushbutton_terminalInputSuggestions->setMenu(new QMenu(ui->pushbutton_terminalInputSuggestions));
    ui->pushbutton_terminalInputSuggestions->menu()->addAction(i18nc("@action:inmenu", "PC BIOS && EFI Console"))->setData(QLatin1String("console"));
    ui->pushbutton_terminalInputSuggestions->menu()->addAction(i18nc("@action:inmenu", "Serial Terminal"))->setData(QLatin1String("serial"));
    ui->pushbutton_terminalInputSuggestions->menu()
        ->addAction(i18nc("@action:inmenu 'Open' is an adjective here, not a verb. 'Open Firmware' is a former IEEE standard.", "Open Firmware Console"))
        ->setData(QLatin1String("ofconsole"));
    ui->pushbutton_terminalInputSuggestions->menu()->addAction(i18nc("@action:inmenu", "PC AT Keyboard (Coreboot)"))->setData(QLatin1String("at_keyboard"));
    ui->pushbutton_terminalInputSuggestions->menu()
        ->addAction(i18nc("@action:inmenu", "USB Keyboard (HID Boot Protocol)"))
        ->setData(QLatin1String("usb_keyboard"));
    ui->pushbutton_terminalOutputSuggestions->setIcon(QIcon::fromTheme(QStringLiteral("tools-wizard")));
    ui->pushbutton_terminalOutputSuggestions->setMenu(new QMenu(ui->pushbutton_terminalOutputSuggestions));
    ui->pushbutton_terminalOutputSuggestions->menu()->addAction(i18nc("@action:inmenu", "PC BIOS && EFI Console"))->setData(QLatin1String("console"));
    ui->pushbutton_terminalOutputSuggestions->menu()->addAction(i18nc("@action:inmenu", "Serial Terminal"))->setData(QLatin1String("serial"));
    ui->pushbutton_terminalOutputSuggestions->menu()
        ->addAction(i18nc("@action:inmenu 'Open' is an adjective here, not a verb. 'Open Firmware' is a former IEEE standard.", "Open Firmware Console"))
        ->setData(QLatin1String("ofconsole"));
    ui->pushbutton_terminalOutputSuggestions->menu()->addAction(i18nc("@action:inmenu", "Graphics Mode Output"))->setData(QLatin1String("gfxterm"));
    ui->pushbutton_terminalOutputSuggestions->menu()->addAction(i18nc("@action:inmenu", "VGA Text Output (Coreboot)"))->setData(QLatin1String("vga_text"));

    ui->pushbutton_install->setIcon(QIcon::fromTheme(QStringLiteral("system-software-update")));
}
void KCMGRUB2::setupConnections()
{
    connect(m_menuEditor, &MenuEditor::regenerateRequested, this, [this] {
        if (!m_fragmentEdits.isEmpty()) {
            KMessageBox::information(widget(), i18n("Apply or discard pending grub.d changes before regenerating the menu."));
            return;
        }
        m_regenerate = true;
        markAsChanged();
        save();
        m_regenerate = false;
    });
    connect(m_menuEditor, &MenuEditor::reloadRequested, this, [this] {
        QByteArray menu, layout, source;
        const auto path = BootMenu::layoutPath(grubConfigPath());
        if (!readFile(grubMenuPath(),menu) || (QFileInfo::exists(path)
            && (!readFile(path,layout) || !readFile(BootMenu::sourcePath(grubConfigPath()),source)))) {
            Action action(QStringLiteral("org.kde.kcontrol.kcmgrub2.load"));
            action.setHelperId(QStringLiteral("org.kde.kcontrol.kcmgrub2"));
            action.addArgument(QStringLiteral("operations"), int(MenuFile|LayoutFiles));
            action.setParentWindow(widget()->window()->windowHandle());
            auto *job=action.execute();
            if (!job->exec()) {
                KMessageBox::error(widget(),authErrorText(job));
                return;
            }
            menu=job->data().value(QStringLiteral("menuContents")).toByteArray();
            layout=job->data().value(QStringLiteral("layout")).toByteArray();
            source=job->data().value(QStringLiteral("baseMenu")).toByteArray();
        }
        if (layout!=m_layout || menu.isEmpty() || !m_menuEditor->rebase(QString::fromUtf8(layout.isEmpty()?menu:source))) {
            KMessageBox::error(widget(),i18n("GRUB settings changed on disk. Reload before saving."));
            return;
        }
        m_menuText=QString::fromUtf8(menu);
        m_rawMenu=source;
        m_refreshDiagnostics();
    });
    connect(m_menuEditor, &MenuEditor::edited, this, [this] {
        QString error;
        const auto text = m_menuEditor->preview(error);
        if (error.isEmpty()) {
            const auto previous = ui->combobox_default->currentData(Qt::UserRole+1).toString();
            auto next = ui->nextEntry->currentData().toString();
            // Resolve numeric and mixed paths against the old order before moving entries.
            for (const auto &entry : std::as_const(m_entries)) {
                if (entry.type() == Entry::Menuentry && entry.matchesPath(next)) {
                    next = entry.fullId();
                    break;
                }
            }
            readEntryTree(text);
            const auto relocated = [this](const QString &path) {
                if (path.isEmpty()) return QString();
                const auto id = path.section(QLatin1Char('>'),-1);
                QString match;
                int matches=0;
                for (const auto &entry : std::as_const(m_entries)) {
                    if (entry.type()!=Entry::Menuentry) continue;
                    if (entry.fullId()==path) return path;
                    if (entry.title().id==id || (entry.title().id.isEmpty() && entry.prettyTitle()==id)) {
                        match=entry.fullId();
                        ++matches;
                    }
                }
                return matches==1 ? match : QString();
            };
            const auto selected=relocated(previous.isEmpty()?m_missingDefault:previous);
            m_missingDefault = selected.isEmpty() && !previous.isEmpty() ? previous : selected.isEmpty()?m_missingDefault:QString();
            const auto nextPath = next.isEmpty() ? m_missingNext : next;
            const auto newNext = relocated(nextPath);
            m_missingNext = newNext.isEmpty() ? nextPath : QString();
            refreshChoices(selected, newNext);
            auto configured = unquoteWord(m_config.values.value(QStringLiteral("GRUB_DEFAULT"), QStringLiteral("0")));
            if (configured == QLatin1String("saved")) configured = m_env.value(QStringLiteral("saved_entry"), QStringLiteral("0"));
            const auto matches = [&](const Entry &entry) {
                return entry.type() == Entry::Menuentry && entry.fullId() == selected && entry.matchesPath(configured);
            };
            if (!selected.isEmpty()) {
                m_dirtyBits.setBit(grubDefaultDirty, std::none_of(m_entries.cbegin(), m_entries.cend(), matches));
            } else if (!previous.isEmpty()) {
                m_dirtyBits.setBit(grubDefaultDirty);
            }
        }
        markAsChanged();
    });
    connect(m_menuEditor, &MenuEditor::chooseDefault, this, [this](const QString &id) {
        refreshChoices(id,ui->nextEntry->currentData().toString());
        m_dirtyBits.setBit(grubDefaultDirty);
        markAsChanged();
    });
    connect(ui->nextEntry, &QComboBox::currentTextChanged, ui->nextEntry, &QWidget::setToolTip);
    connect(ui->nextEntry, &QComboBox::activated, this, [this] {
        m_missingNext.clear();
        markAsChanged();
    });
    connect(ui->combobox_default, &QComboBox::activated, this, [this] {
        m_dirtyBits.setBit(grubDefaultDirty);
        markAsChanged();
    });
    connect(ui->pushbutton_remove, &QAbstractButton::clicked, this, &KCMGRUB2::slotRemoveOldEntries);
    connect(ui->checkBox_savedefault, &QAbstractButton::clicked, this, &KCMGRUB2::slotGrubSavedefaultChanged);

    connect(ui->hideMenu, &QCheckBox::clicked, this, [this](bool hide) {
        if (hide) {
            m_previousStyle = ui->timeoutStyle->currentData().toString();
            m_previousTimeout = timeout();
            showTimer(QStringLiteral("hidden"), 0);
        } else {
            showTimer(m_previousStyle, m_previousTimeout);
        }
        slotGrubTimeoutChanged();
    });
    connect(ui->timeoutStyle, &QComboBox::activated, this, &KCMGRUB2::slotGrubTimeoutChanged);
    connect(ui->checkBox_timeout, &QAbstractButton::clicked, this, &KCMGRUB2::slotGrubTimeoutChanged);
    connect(ui->spinBox_timeout, &QSpinBox::valueChanged, this, &KCMGRUB2::slotGrubTimeoutChanged);

    connect(ui->combobox_language, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubLanguageChanged);
    connect(ui->checkBox_recovery, &QAbstractButton::clicked, this, &KCMGRUB2::slotGrubDisableRecoveryChanged);
    connect(ui->checkBox_memtest, &QAbstractButton::clicked, this, &KCMGRUB2::slotMemtestChanged);
    connect(ui->checkBox_osProber, &QAbstractButton::clicked, this, &KCMGRUB2::slotGrubDisableOsProberChanged);

    connect(ui->combobox_gfxmode, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubGfxmodeChanged);
    connect(ui->toolButton_refreshGfxmode, &QAbstractButton::clicked, this, &KCMGRUB2::slotResolutionsRefresh);
    connect(ui->combobox_gfxpayload, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubGfxpayloadLinuxChanged);
    connect(ui->toolButton_refreshGfxpayload, &QAbstractButton::clicked, this, &KCMGRUB2::slotResolutionsRefresh);

    connect(ui->combobox_normalForeground, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubColorNormalChanged);
    connect(ui->combobox_normalBackground, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubColorNormalChanged);
    connect(ui->combobox_highlightForeground, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubColorHighlightChanged);
    connect(ui->combobox_highlightBackground, qOverload<int>(&QComboBox::activated), this, &KCMGRUB2::slotGrubColorHighlightChanged);

    connect(ui->kurlrequester_background, &KUrlRequester::textChanged, this, &KCMGRUB2::slowGrubBackgroundChanged);
    connect(ui->pushbutton_preview, &QAbstractButton::clicked, this, &KCMGRUB2::slotPreviewGrubBackground);
    connect(ui->pushbutton_create, &QAbstractButton::clicked, this, &KCMGRUB2::slotCreateGrubBackground);
    connect(ui->themes, &QComboBox::activated, this, [this](int index) {
        if (index == ui->themes->count() - 1) {
            ui->kurlrequester_theme->setFocus();
            return;
        }
        ui->kurlrequester_theme->setText(ui->themes->itemData(index).toString());
        refreshTheme();
    });
    connect(ui->kurlrequester_theme, &KUrlRequester::textChanged, this, &KCMGRUB2::slotGrubThemeChanged);

    auto bindSuggestions = [this](QMenu *menu, QLineEdit *field, auto changed) {
        connect(field, &QLineEdit::textEdited, this, changed);
        for (auto *action : menu->actions()) {
            action->setCheckable(true);
            const auto option = action->data().toString();
            // Match whole arguments. Preserve values such as foo=quiet and quoted strings.
            const auto positions = [field, option] {
                static const QRegularExpression token(QStringLiteral(R"rx((?:[^\s"'\\]|\\.|"[^"]*"|'[^']*')+)rx"));
                QList<qsizetype> starts;
                auto matches = token.globalMatch(field->text());
                while (matches.hasNext()) {
                    const auto match = matches.next();
                    if (match.captured() == option) starts.prepend(match.capturedStart());
                }
                return starts;
            };
            connect(menu, &QMenu::aboutToShow, this, [action, positions] {
                action->setChecked(!positions().isEmpty());
            });
            connect(action, &QAction::triggered, this, [this, field, changed, option, positions](bool checked) {
                auto text = field->text();
                const auto starts = positions();
                if (checked && starts.isEmpty()) {
                    if (!text.isEmpty() && !text.back().isSpace()) text += QLatin1Char(' ');
                    text += option;
                } else if (!checked) {
                    for (const auto start : starts) {
                        auto length = option.size();
                        while (start + length < text.size() && text.at(start + length).isSpace()) ++length;
                        text.remove(start, length);
                    }
                    text = text.trimmed();
                }
                field->setText(text);
                (this->*changed)();
            });
        }
    };
    bindSuggestions(ui->pushbutton_cmdlineDefaultSuggestions->menu(), ui->lineedit_cmdlineDefault, &KCMGRUB2::slotGrubCmdlineLinuxDefaultChanged);
    bindSuggestions(ui->pushbutton_cmdlineSuggestions->menu(), ui->lineedit_cmdline, &KCMGRUB2::slotGrubCmdlineLinuxChanged);
    bindSuggestions(ui->pushbutton_terminalSuggestions->menu(), ui->lineedit_terminal, &KCMGRUB2::slotGrubTerminalChanged);
    bindSuggestions(ui->pushbutton_terminalInputSuggestions->menu(), ui->lineedit_terminalInput, &KCMGRUB2::slotGrubTerminalInputChanged);
    bindSuggestions(ui->pushbutton_terminalOutputSuggestions->menu(), ui->lineedit_terminalOutput, &KCMGRUB2::slotGrubTerminalOutputChanged);

    connect(ui->lineedit_distributor, &QLineEdit::textEdited, this, &KCMGRUB2::slotGrubDistributorChanged);
    connect(ui->lineedit_serial, &QLineEdit::textEdited, this, &KCMGRUB2::slotGrubSerialCommandChanged);
    connect(ui->lineedit_initTune, &QLineEdit::textEdited, this, &KCMGRUB2::slotGrubInitTuneChanged);
    connect(ui->checkBox_uuid, &QAbstractButton::clicked, this, &KCMGRUB2::slotGrubDisableLinuxUuidChanged);

    connect(ui->pushbutton_install, &QAbstractButton::clicked, this, &KCMGRUB2::slotInstallBootloader);
}

bool KCMGRUB2::readFile(const QString &fileName, QByteArray &fileContents)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        qDebug() << "Failed to open file for reading:" << fileName;
        qDebug() << "Error code:" << file.error();
        qDebug() << "Error description:" << file.errorString();
        qDebug() << "The helper will now attempt to read this file.";
        return false;
    }
    fileContents = file.readAll();
    return file.error() == QFile::NoError;
}
void KCMGRUB2::readAll()
{
    QByteArray fileContents;
    LoadOperations operations = NoOperation;
    const auto layoutFile = BootMenu::layoutPath(grubConfigPath());
    if (QFile::exists(layoutFile) && (!readFile(layoutFile,m_layout) || !readFile(BootMenu::sourcePath(grubConfigPath()),m_rawMenu))) {
        operations |= LayoutFiles;
    }

    if (readFile(grubMenuPath(), fileContents)) {
        parseEntries(QString::fromUtf8(fileContents.constData()));
    } else {
        operations |= MenuFile;
    }
    if (readFile(grubConfigPath(), fileContents)) {
        parseSettings(QString::fromUtf8(fileContents.constData()));
    } else {
        operations |= ConfigurationFile;
    }
    if (readFile(grubEnvPath(), fileContents)) {
        parseEnv(QString::fromUtf8(fileContents.constData()));
    } else {
        operations |= EnvironmentFile;
    }
    if (QFile::exists(grubMemtestPath())) {
        m_memtest = true;
        m_memtestOn = (bool)(QFile::permissions(grubMemtestPath()) & (QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther));
    } else {
        operations |= MemtestFile;
    }
#if HAVE_HD
    if (m_resolutionsEmpty) {
        operations |= Vbe;
    }
#endif
    if (QFileInfo(grubLocalePath()).isReadable()) {
        m_locales = QDir(grubLocalePath())
                        .entryList(QStringList() << QStringLiteral("*.mo"), QDir::Files)
                        .replaceInStrings(QRegularExpression(QLatin1String("\\.mo$")), QString());
    } else {
        operations |= Locales;
    }

    // Do not prompt for password if only the VBE operation is required.
    if (operations & ~Vbe) {
        Action loadAction(QStringLiteral("org.kde.kcontrol.kcmgrub2.load"));
        loadAction.setHelperId(QStringLiteral("org.kde.kcontrol.kcmgrub2"));
        loadAction.addArgument(QStringLiteral("operations"), (int)(operations));
        loadAction.setParentWindow(widget()->window()->windowHandle());

        KAuth::ExecuteJob *loadJob = loadAction.execute();
        if (!loadJob->exec()) {
            qCritical() << "KAuth error!";
            qCritical() << "Error code:" << loadJob->error();
            qCritical() << "Error description:" << authErrorText(loadJob);
            return;
        }

        if (operations.testFlag(LayoutFiles)) {
            m_layout = loadJob->data().value(QStringLiteral("layout")).toByteArray();
            m_rawMenu = loadJob->data().value(QStringLiteral("baseMenu")).toByteArray();
        }
        if (operations.testFlag(MenuFile)) {
            if (loadJob->data().value(QStringLiteral("menuSuccess")).toBool()) {
                parseEntries(QString::fromUtf8(loadJob->data().value(QStringLiteral("menuContents")).toByteArray().constData()));
            } else {
                qCritical() << "Helper failed to read file:" << grubMenuPath();
                qCritical() << "Error code:" << loadJob->data().value(QStringLiteral("menuError")).toInt();
                qCritical() << "Error description:" << loadJob->data().value(QStringLiteral("menuErrorString")).toString();
            }
        }
        if (operations.testFlag(ConfigurationFile)) {
            if (loadJob->data().value(QStringLiteral("configSuccess")).toBool()) {
                parseSettings(QString::fromUtf8(loadJob->data().value(QStringLiteral("configContents")).toByteArray().constData()));
            } else {
                qCritical() << "Helper failed to read file:" << grubConfigPath();
                qCritical() << "Error code:" << loadJob->data().value(QStringLiteral("configError")).toInt();
                qCritical() << "Error description:" << loadJob->data().value(QStringLiteral("configErrorString")).toString();
            }
        }
        if (operations.testFlag(EnvironmentFile)) {
            if (loadJob->data().value(QStringLiteral("envSuccess")).toBool()) {
                parseEnv(QString::fromUtf8(loadJob->data().value(QStringLiteral("envContents")).toByteArray().constData()));
            } else {
                qCritical() << "Helper failed to read file:" << grubEnvPath();
                qCritical() << "Error code:" << loadJob->data().value(QStringLiteral("envError")).toInt();
                qCritical() << "Error description:" << loadJob->data().value(QStringLiteral("envErrorString")).toString();
            }
        }
        if (operations.testFlag(MemtestFile)) {
            m_memtest = loadJob->data().value(QStringLiteral("memtest")).toBool();
            if (m_memtest) {
                m_memtestOn = loadJob->data().value(QStringLiteral("memtestOn")).toBool();
            }
        }
        if (operations.testFlag(Vbe)) {
            m_resolutions = loadJob->data().value(QStringLiteral("gfxmodes")).toStringList();
            m_resolutionsEmpty = false;
        }
        if (operations.testFlag(Locales)) {
            m_locales = loadJob->data().value(QStringLiteral("locales")).toStringList();
        }
    }
}

void KCMGRUB2::showLocales()
{
    ui->combobox_language->clear();
    ui->combobox_language->addItem(i18nc("@item:inlistbox", "No translation"), QString());

    for (const QString &locale : std::as_const(m_locales)) {
        QString language = QLocale(locale).nativeLanguageName();
        if (language.isEmpty()) {
            language = QLocale(locale.split(QLatin1Char('@')).first()).nativeLanguageName();
            if (language.isEmpty()) {
                language = QLocale(locale.split(QLatin1Char('@')).first().split(QLatin1Char('_')).first()).nativeLanguageName();
            }
        }
        ui->combobox_language->addItem(QStringLiteral("%1 (%2)").arg(language, locale), locale);
    }
}
void KCMGRUB2::sortResolutions()
{
    for (int i = 0; i < m_resolutions.size(); i++) {
        if (m_resolutions.at(i).contains(QRegularExpression(QLatin1String("^\\d{3,4}x\\d{3,4}$")))) {
            m_resolutions[i] = QStringLiteral("%1x%2x0").arg(m_resolutions.at(i).section(QLatin1Char('x'), 0, 0).rightJustified(4, QLatin1Char('0')),
                                                             m_resolutions.at(i).section(QLatin1Char('x'), 1).rightJustified(4, QLatin1Char('0')));
        } else if (m_resolutions.at(i).contains(QRegularExpression(QLatin1String("^\\d{3,4}x\\d{3,4}x\\d{1,2}$")))) {
            m_resolutions[i] = QStringLiteral("%1x%2x%3")
                                   .arg(m_resolutions.at(i).section(QLatin1Char('x'), 0, 0).rightJustified(4, QLatin1Char('0')),
                                        m_resolutions.at(i).section(QLatin1Char('x'), 1, 1).rightJustified(4, QLatin1Char('0')),
                                        m_resolutions.at(i).section(QLatin1Char('x'), 2).rightJustified(2, QLatin1Char('0')));
        }
    }
    m_resolutions.sort();
    for (int i = 0; i < m_resolutions.size(); i++) {
        if (!m_resolutions.at(i).contains(QRegularExpression(QLatin1String("^\\d{3,4}x\\d{3,4}x\\d{1,2}$")))) {
            continue;
        }
        if (m_resolutions.at(i).startsWith(QLatin1Char('0'))) {
            m_resolutions[i].remove(0, 1);
        }
        m_resolutions[i].replace(QLatin1String("x0"), QLatin1String("x"));
        if (m_resolutions.at(i).endsWith(QLatin1Char('x'))) {
            m_resolutions[i].remove(m_resolutions.at(i).length() - 1, 1);
        }
    }
}
void KCMGRUB2::showResolutions()
{
    ui->combobox_gfxmode->clear();
    ui->combobox_gfxmode->addItem(i18nc("@item:inlistbox Refers to screen resolution.", "Custom..."), QLatin1String("custom"));
    ui->combobox_gfxmode->addItem(i18nc("@item:inlistbox Refers to screen resolution.", "Auto"), QLatin1String("auto"));

    ui->combobox_gfxpayload->clear();
    ui->combobox_gfxpayload->addItem(i18nc("@item:inlistbox Refers to screen resolution.", "Custom..."), QLatin1String("custom"));
    ui->combobox_gfxpayload->addItem(i18nc("@item:inlistbox Refers to screen resolution.", "Auto"), QLatin1String("auto"));
    ui->combobox_gfxpayload->addItem(i18nc("@item:inlistbox Refers to screen resolution.", "Unspecified"), QString());
    ui->combobox_gfxpayload->addItem(i18nc("@item:inlistbox", "Boot in Text Mode"), QLatin1String("text"));
    ui->combobox_gfxpayload->addItem(i18nc("@item:inlistbox", "Keep GRUB's Resolution"), QLatin1String("keep"));

    for (const QString &resolution : std::as_const(m_resolutions)) {
        ui->combobox_gfxmode->addItem(resolution, resolution);
        ui->combobox_gfxpayload->addItem(resolution, resolution);
    }
}

void KCMGRUB2::parseEntries(const QString &config)
{
    m_menuText = config;
    const QRegularExpression theme(QStringLiteral("^[ \t]*set theme=(.+)$"), QRegularExpression::MultilineOption);
    m_menuTheme = theme.match(config).captured(1).trimmed();
    readEntryTree(config);
}

void KCMGRUB2::readEntryTree(const QString &config)
{
    const auto doc = BootMenu::parse(config);
    m_entries.clear();
    if (!doc.error.isEmpty()) {
        qWarning() << doc.error;
        return;
    }
    const QRegularExpression kernel(QStringLiteral("^[ \\t]*linux(?:efi|16)?\\s+(\\S+)"), QRegularExpression::MultilineOption);
    QList<Entry::Title> parents;
    std::function<void(const QJsonArray &)> visit = [&](const QJsonArray &items) {
        int index = 0;
        for (const auto &value : items) {
            const auto node = value.toObject();
            const bool folder = node.contains(QStringLiteral("children"));
            Entry entry(node.value(QStringLiteral("token")).toString(), index++, folder ? Entry::Submenu : Entry::Menuentry, parents.size());
            entry.setId(node.value(QStringLiteral("id")).toString());
            entry.setAncestors(parents);
            entry.setKernel(kernel.match(BootMenu::code(node)).captured(1));
            m_entries.append(entry);
            if (folder) {
                parents.append(entry.title());
                visit(node.value(QStringLiteral("children")).toArray());
                parents.removeLast();
            }
        }
    };
    visit(doc.items);
}
void KCMGRUB2::parseSettings(const QString &config)
{
    m_source = config;
    m_settings = readSettings(config);
}
void KCMGRUB2::parseEnv(const QString &config)
{
    QString line, configStr = config;
    QTextStream stream(&configStr, QIODevice::ReadOnly | QIODevice::Text);

    m_env.clear();
    while (!stream.atEnd()) {
        line = stream.readLine().trimmed();
        if (line.startsWith(QLatin1Char('#')) || !line.contains(QLatin1Char('='))) {
            continue;
        }
        m_env[line.section(QLatin1Char('='), 0, 0)] = line.section(QLatin1Char('='), 1);
    }
}

#include "kcm_grub2.moc"
