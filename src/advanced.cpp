// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include "entry.h"
#include "ui_kcm_grub2.h"

#include <KLocalizedString>
#include <QFormLayout>
#include <QScrollArea>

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
    add("TIMEOUT_STYLE_BUTTON", {QStringLiteral("menu"), QStringLiteral("hidden"), QStringLiteral("countdown")});
    connect(filter, &QLineEdit::textChanged, page, [this, form](const QString &query) {
        for (auto it = m_advanced.cbegin(); it != m_advanced.cend(); ++it) {
            form->setRowVisible(it.value(), it.key().contains(query.trimmed(), Qt::CaseInsensitive));
        }
    });
}
