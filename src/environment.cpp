// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include "menueditor.h"
#include <KLocalizedString>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTabWidget>

using namespace Qt::StringLiterals;

namespace {
bool store(const QString &path,const QByteArray &data)
{
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && (!path.endsWith(u".kcm-backup"_s) || out.setPermissions(QFile::ReadOwner|QFile::WriteOwner)) && out.write(data)==data.size() && out.commit();
}

// Operate only on files the current user can access. Never execute code
// or select binaries from a foreign installation.
void editFile(QWidget *parent,const QString &base,const QString &relative,bool menu,bool burg)
{
    const auto root = QFileInfo(base).canonicalFilePath();
    const auto path = QDir(root).filePath(relative);
    QFile file(path);
    if (base.isEmpty() || root.isEmpty() || root==u"/"_s || root==u"/boot"_s
        || QFileInfo(path).canonicalFilePath()!=path || !QFileInfo(path).isFile()
        || !file.open(QIODevice::ReadOnly) || file.size()>32*1024*1024) {
        QMessageBox::warning(parent,i18n("Cannot open file"),path);
        return;
    }
    const auto original = file.readAll();
    if (file.error()!=QFile::NoError || !original.isValidUtf8() || original.contains('\0')) {
        QMessageBox::warning(parent,i18n("Cannot open file"),path);
        return;
    }
    file.close();
    QDialog dialog(parent);
    dialog.setWindowTitle(path);
    dialog.resize(890,630);
    auto *layout = new QVBoxLayout(&dialog);
    auto *notice = new QLabel(menu ? i18n("A system update may regenerate this menu. Save a layout copy to keep your changes.")
                                    : i18n("After changing defaults, regenerate the menu from within the target system."));
    notice->setWordWrap(true);
    layout->addWidget(notice);
    auto *raw = new QPlainTextEdit(QString::fromUtf8(original));
    raw->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    MenuEditor *tree = nullptr;
    if (menu) {
        auto *tabs = new QTabWidget;
        layout->addWidget(tabs);
        tree = new MenuEditor;
        tree->load(raw->toPlainText(),{},{});
        tabs->addTab(tree,i18n("Boot menu"));
        tabs->addTab(raw,i18n("GRUB code"));
        QObject::connect(tabs,&QTabWidget::currentChanged,&dialog,[&,tabs](int index){
            if (index==1 && tree->changed()) {
                QString error;
                const auto output=tree->preview(error);
                if (!error.isEmpty()) {
                    QSignalBlocker block(tabs);
                    tabs->setCurrentIndex(0);
                    QMessageBox::warning(&dialog,i18n("Invalid boot entry"),error);
                    return;
                }
                raw->setPlainText(output);
            } else if (index==0 && raw->document()->isModified()) {
                tree->load(raw->toPlainText(),{},{});
                raw->document()->setModified(false);
            }
        });
    } else layout->addWidget(raw);
    const QString backup=path+u".kcm-backup"_s;
    auto *box = new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    layout->addWidget(box);
    auto *restore=box->addButton(i18n("Load backup"),QDialogButtonBox::ActionRole);
    restore->setEnabled(QFileInfo(backup).isFile() && !QFileInfo(backup).isSymLink());
    QObject::connect(restore,&QPushButton::clicked,&dialog,[&]{
        QFile old(backup);
        if (!old.open(QIODevice::ReadOnly) || old.size()>32*1024*1024) return;
        raw->setPlainText(QString::fromUtf8(old.readAll()));
        if (tree) tree->load(raw->toPlainText(),{},{});
    });
    QObject::connect(box,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(box,&QDialogButtonBox::accepted,&dialog,[&]{
        QString error;
        auto text=raw->toPlainText();
        if (tree && tree->changed() && !raw->document()->isModified()) text=tree->preview(error);
        if (text.toUtf8()==original) { dialog.accept(); return; }
        const auto checker = burg && !QStandardPaths::findExecutable(u"burg-script-check"_s).isEmpty()
            ? u"burg-script-check"_s : u"grub-script-check"_s;
        if (error.isEmpty()) error=BootMenu::validate(text,menu?checker:u"/bin/sh"_s);
        const QRegularExpression kernel(u"^[ \\t]*linux(?:efi|16)?\\s+"_s,QRegularExpression::MultilineOption);
        if (menu && error.isEmpty() && (BootMenu::parse(text).items.isEmpty()
            || (QString::fromUtf8(original).contains(kernel) && !text.contains(kernel)))) error=i18n("No boot entries left");
        if (!error.isEmpty()) {QMessageBox::warning(&dialog,i18n("Invalid GRUB settings."),error);return;}
        if (QMessageBox::question(&dialog,i18n("Review GRUB changes"),i18n("Replace %1 and keep the previous file in %2?",path,backup),
            QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
        if (QFileInfo(path).canonicalFilePath()!=path || QFileInfo(backup).isSymLink()
            || !file.open(QIODevice::ReadOnly) || file.readAll()!=original || file.error()!=QFile::NoError
            || !store(backup,original) || !store(path,text.toUtf8())) {
            file.close();
            QMessageBox::warning(&dialog,i18n("Cannot save file"),path);
            return;
        }
        dialog.accept();
    });
    dialog.exec();
}
}

void KCMGRUB2::openEnvironment()
{
    QDialog dialog(widget());
    dialog.setWindowTitle(i18n("Open mounted system…"));
    auto *layout=new QVBoxLayout(&dialog);
    auto *form=new QFormLayout;
    layout->addLayout(form);
    auto location=[&](const QString &label){
        auto *row=new QHBoxLayout;
        auto *combo=new QComboBox;
        combo->setEditable(true);
        combo->addItem(QString());
        for (const auto &storage:QStorageInfo::mountedVolumes()) {
            if (storage.isValid() && storage.isReady() && !storage.isRoot() && storage.device().startsWith("/dev/")) combo->addItem(storage.rootPath());
        }
        row->addWidget(combo);
        auto *choose=new QPushButton(i18n("Choose…"));
        row->addWidget(choose);
        form->addRow(label,row);
        connect(choose,&QPushButton::clicked,&dialog,[combo,&dialog]{
            const auto path=QFileDialog::getExistingDirectory(&dialog);
            if (!path.isEmpty()) combo->setCurrentText(path);
        });
        return combo;
    };
    auto *root=location(i18n("System root"));
    auto *boot=location(i18n("Separate /boot (optional)"));
    auto *loader=new QComboBox;
    loader->addItems({u"GRUB 2 (/boot/grub)"_s,u"GRUB 2 (/boot/grub2)"_s,u"BURG"_s});
    form->addRow(i18n("Bootloader"),loader);
    auto *info=new QLabel(i18n("Only mounted directories accessible to your account are used. BURG files are checked with grub-script-check if burg-script-check is unavailable."));
    info->setWordWrap(true);
    layout->addWidget(info);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    for (const bool menu : {true,false}) {
        auto *button=buttons->addButton(menu?i18n("Boot menu"):i18n("Edit defaults"),QDialogButtonBox::ActionRole);
        connect(button,&QPushButton::clicked,&dialog,[&,menu]{
            const bool burg=loader->currentIndex()==2;
            const QString prefix=burg?u"burg"_s:u"grub"_s;
            const QString folder=loader->currentIndex()==1?u"grub2"_s:prefix;
            const bool separate=menu && !boot->currentText().isEmpty();
            const QString relative=menu ? QString((separate?QString():u"boot/"_s)+folder+u"/"_s+prefix+u".cfg"_s)
                                        : QString(u"etc/default/"_s+prefix);
            editFile(&dialog,separate?boot->currentText():root->currentText(),relative,menu,burg);
        });
    }
    dialog.exec();
}
