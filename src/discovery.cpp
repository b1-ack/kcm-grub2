// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include <algorithm>
#include <QFormLayout>
#include <QDialog>
#include "ui_kcm_grub2.h"
#include "menueditor.h"
#include <QVBoxLayout>
#include <QLineEdit>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <KAuth/Action>
#include <KAuth/ExecuteJob>
#include <KLocalizedString>
#include <QDialogButtonBox>
#include <QDir>
#include <QJsonDocument>
#include <QMessageBox>
#include <QProgressDialog>
#include <QRegularExpression>
#include <QTreeWidget>

using namespace Qt::StringLiterals;

void KCMGRUB2::discoverSystems()
{
    if (!QFileInfo(u"/usr/bin/os-prober"_s).isExecutable() || !QFileInfo(u"/usr/bin/linux-boot-prober"_s).isExecutable()) {
        QMessageBox::warning(widget(),u"os-prober"_s,i18n("Install the os-prober package first."));
        return;
    }
    if (!m_menuEditor->generatorEnabled(u"os-prober"_s)) {
        QMessageBox::warning(widget(),u"os-prober"_s,i18n("Enable the os-prober generator in Boot menu before scanning."));
        return;
    }
    if (QMessageBox::question(widget(),u"os-prober"_s,
            i18n("Scan attached disks now? Probing may temporarily mount filesystems. Only scan trusted drives."),
            QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
    KAuth::Action action(u"org.kde.kcontrol.kcmgrub2.probe"_s);
    action.setHelperId(u"org.kde.kcontrol.kcmgrub2"_s);
    action.setParentWindow(widget()->window()->windowHandle());
    action.setTimeout(200000);
    QProgressDialog progress(i18n("Detecting operating systems…"),QString(),0,0,widget());
    progress.setCancelButton(nullptr);
    progress.setWindowModality(Qt::WindowModal);
    progress.show();
    auto *job=action.execute();
    const bool ok=job->exec();
    progress.hide();
    if (!ok) {
        QMessageBox::warning(widget(),u"os-prober"_s,job->errorText());
        return;
    }
    const auto results=QJsonDocument::fromJson(job->data().value(u"systems"_s).toByteArray()).toVariant().toList();
    if (results.isEmpty()) {
        QMessageBox::information(widget(),u"os-prober"_s,i18n("No other operating systems detected."));
        return;
    }
    QDialog dialog(widget());
    dialog.setWindowTitle(u"os-prober"_s);
    auto *layout=new QVBoxLayout(&dialog);
    auto *hint=new QLabel(i18n("Checked systems are included on Apply. Systems without a filesystem UUID cannot be excluded individually."));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *list=new QTreeWidget;
    list->setRootIsDecorated(false);
    list->setHeaderLabels({i18n("Operating system"),i18n("Partition"),i18n("Bootloader"),u"UUID"_s});
    layout->addWidget(list);
    auto *skip=qobject_cast<QLineEdit *>(m_advanced.value(u"GRUB_OS_PROBER_SKIP_LIST"_s));
    auto *first=qobject_cast<QLineEdit *>(m_advanced.value(u"GRUB_TOP_LEVEL_OS_PROBER"_s));
    auto excluded=skip->text().split(QRegularExpression(u"[\\s,;]+"_s),Qt::SkipEmptyParts);
    auto *priority=new QComboBox;
    priority->addItem(i18n("Default"),QString());
    auto aliases=[](const QString &value,const QString &id){
        return !id.isEmpty() && (value.compare(id,Qt::CaseInsensitive)==0
            || value.startsWith(id+u"@/dev/"_s,Qt::CaseInsensitive));
    };
    for (const auto &result:results) {
        const auto row=result.toMap();
        const auto fields=row.value(u"record"_s).toString().split(u':');
        if (fields.size()<4) continue;
        const auto id=row.value(u"uuid"_s).toString();
        auto *item=new QTreeWidgetItem(list,{fields[1],fields[0],fields[3],id});
        item->setData(0,Qt::UserRole,id);
        const bool hidden=std::any_of(excluded.cbegin(),excluded.cend(),[&](const auto &v){return aliases(v,id);});
        item->setCheckState(0,hidden?Qt::Unchecked:Qt::Checked);
        if (id.isEmpty()) item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
        priority->addItem(fields[1]+u" ("_s+fields[0]+u")"_s,row.value(u"record"_s).toString().replace(u' ',u'^'));
    }
    connect(list,&QTreeWidget::itemChanged,&dialog,[list](QTreeWidgetItem *item,int){
        QSignalBlocker block(list);
        for (int i=0;i<list->topLevelItemCount();++i) {
            auto *peer=list->topLevelItem(i);
            if (peer->text(3)==item->text(3)) peer->setCheckState(0,item->checkState(0));
        }
    });
    for (int i=0;i<3;++i) list->resizeColumnToContents(i);
    if (priority->findData(first->text())<0) priority->addItem(first->text(),first->text());
    priority->setCurrentIndex(priority->findData(first->text()));
    auto *form=new QFormLayout;
    form->addRow(i18n("List first"),priority);
    layout->addLayout(form);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        const int selected=priority->currentIndex()-1;
        if (selected>=0 && selected<list->topLevelItemCount() && list->topLevelItem(selected)->checkState(0)==Qt::Unchecked) {
            QMessageBox::warning(&dialog,u"os-prober"_s,i18n("The first system cannot be excluded."));
            return;
        }
        dialog.accept();
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    dialog.resize(820,380);
    if (!dialog.exec()) return;
    for (int i=0;i<list->topLevelItemCount();++i) {
        auto *item=list->topLevelItem(i);
        const auto id=item->text(3);
        if (id.isEmpty()) continue;
        excluded.removeIf([&](const auto &v){return aliases(v,id);});
        if (item->checkState(0)==Qt::Unchecked) excluded.append(id);
    }
    skip->setText(excluded.join(u' '));
    first->setText(priority->currentData().toString());
    ui->checkBox_osProber->setChecked(true);
    slotGrubDisableOsProberChanged();
    m_regenerate=true;
}
