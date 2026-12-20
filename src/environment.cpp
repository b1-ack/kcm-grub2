// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"
#include "kcm_grub2.h"
#include "menueditor.h"
#include <KLocalizedString>
#include <KAuth/Action>
#include "autherror.h"
#include <Solid/Block>
#include <Solid/Device>
#include <Solid/StorageVolume>
#include <Solid/StorageAccess>
#include <QDialog>
#include <QEventLoop>
#include <QLineEdit>
#include <QJsonDocument>
#include <QMap>
#include <QWindow>
#include <QTimer>
#include <QVBoxLayout>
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
#include <utility>
#include <QStorageInfo>
#include <QTabWidget>

using namespace Qt::StringLiterals;

namespace {
bool store(const QString &path,const QByteArray &data)
{
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && (!path.endsWith(u".kcm-backup"_s) || out.setPermissions(QFile::ReadOwner|QFile::WriteOwner)) && out.write(data)==data.size() && out.commit();
}

bool request(QWidget *parent, const QVariantMap &args,QVariantMap &reply)
{
    KAuth::Action action(u"org.kde.kcontrol.kcmgrub2.environment"_s);
    action.setHelperId(u"org.kde.kcontrol.kcmgrub2"_s);
    action.setArguments(args);
    action.setParentWindow(parent->window()->windowHandle());
    action.setTimeout(180000);
    auto *job=action.execute();
    if (!job->exec()) {
        QMessageBox::warning(parent,i18n("Bootloader"),authErrorText(job));
        return false;
    }
    reply=job->data();
    return true;
}

void editFile(QWidget *parent,const QString &base,const QString &relative,bool menu,bool burg)
{
    const auto root = QFileInfo(base).canonicalFilePath();
    const auto path = QDir(root).filePath(relative);
    const bool local=root==u"/"_s && burg;
    if (base.isEmpty() || root.isEmpty() || (root==u"/"_s && !local) || root==u"/boot"_s || root==u"/boot/efi"_s) {
        QMessageBox::warning(parent,i18n("Cannot open file"),path);
        return;
    }
    const QVariantMap target{{u"root"_s,root},{u"relative"_s,relative}};
    const QString backup=path+u".kcm-backup"_s;
    const bool privileged=local || (!QFileInfo(path).isWritable() || !QFileInfo(QFileInfo(path).absolutePath()).isWritable());
    QByteArray original,previous;
    QFile file(path);
    if (privileged) {
        QVariantMap result;
        if (!request(parent,target,result)) return;
        original=result.value(u"data"_s).toByteArray();
        previous=result.value(u"backup"_s).toByteArray();
    } else {
        if (QFileInfo(path).canonicalFilePath()!=path || !QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(parent,i18n("Cannot open file"),path);
            return;
        }
        original=file.read(32*1024*1024+1);
        file.close();
        QFile old(backup);
        if (QFileInfo(backup).canonicalFilePath()==backup && QFileInfo(backup).isFile()
            && old.open(QIODevice::ReadOnly) && old.size()<=32*1024*1024) previous=old.readAll();
    }
    if (original.isEmpty() || original.size()>32*1024*1024 || !original.isValidUtf8() || original.contains('\0')) {
        QMessageBox::warning(parent,i18n("Cannot open file"),path);
        return;
    }
    const auto checker=burg && QFileInfo(u"/usr/bin/burg-script-check"_s).isExecutable()
        ? u"/usr/bin/burg-script-check"_s : u"/usr/bin/"_s + grubTool(u"script-check"_s);
    QDialog dialog(parent);
    dialog.setWindowTitle(path);
    dialog.resize(890,630);
    auto *layout = new QVBoxLayout(&dialog);
    auto *notice = new QLabel(menu ? i18n("A system update may regenerate this menu. Save a layout copy to keep your changes.")
                                    : i18n("After changing defaults, regenerate the menu from within the target system."));
    if (local) notice->setText(menu?i18n("Generate a BURG menu from local settings, review it and save to apply.")
                                  :i18n("After saving defaults, open the BURG menu and regenerate it."));
    notice->setWordWrap(true);
    layout->addWidget(notice);
    auto *raw = new QPlainTextEdit(QString::fromUtf8(original));
    raw->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    raw->setLineWrapMode(QPlainTextEdit::NoWrap);
    QMap<QString,QLineEdit *> settings;
    auto showDefaults=[&](const QByteArray &bytes) {
        const auto values=readSettings(QString::fromUtf8(bytes));
        for (auto it=settings.begin();it!=settings.end();++it) it.value()->setText(unquoteWord(values.value(it.key())));
    };
    MenuEditor *tree = nullptr;
    if (menu) {
        auto *tabs = new QTabWidget;
        layout->addWidget(tabs);
        tree = new MenuEditor;
        tree->setChecker(checker);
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
    } else if (local) {
        raw->setParent(&dialog);
        raw->hide();
        auto *form=new QFormLayout;
        layout->addLayout(form);
        for (const auto &key:burgFields()) {
            auto *field=new QLineEdit;
            field->setClearButtonEnabled(true);
            settings.insert(key,field);
            form->addRow(key,field);
        }
        showDefaults(original);
    } else layout->addWidget(raw);

    auto *box = new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    layout->addWidget(box);
    auto *restore=box->addButton(i18n("Load backup"),QDialogButtonBox::ActionRole);
    auto loadText=[&](const QByteArray &bytes) {
        raw->setPlainText(QString::fromUtf8(bytes));
        if (!settings.isEmpty()) showDefaults(bytes);
        if (tree) tree->load(raw->toPlainText(),{},{});
    };
    restore->setEnabled(!previous.isEmpty());
    QObject::connect(restore,&QPushButton::clicked,&dialog,[&]{loadText(previous);});
    if (local && menu) {
        auto *generate=box->addButton(i18n("Regenerate BURG…"),QDialogButtonBox::ActionRole);
        QObject::connect(generate,&QPushButton::clicked,&dialog,[&]{
            auto args=target;
            args.insert(u"generate"_s,true);
            QVariantMap result;
            if (request(&dialog,args,result)) loadText(result.value(u"data"_s).toByteArray());
        });
    }
    QObject::connect(box,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    QObject::connect(box,&QDialogButtonBox::accepted,&dialog,[&]{
        QString error;
        auto text=raw->toPlainText();
        QJsonObject changes;
        if (!settings.isEmpty()) {
            const auto old=readSettings(QString::fromUtf8(original));
            for (auto it=settings.cbegin();it!=settings.cend();++it) {
                if (it.value()->text()!=unquoteWord(old.value(it.key()))) changes.insert(it.key(),it.value()->text());
            }
            QByteArray updated;
            if (!burgDefaults(original,changes,updated)) {
                QMessageBox::warning(&dialog,u"BURG"_s,i18n("Invalid GRUB settings."));
                return;
            }
            text=QString::fromUtf8(updated);
        }
        if (tree && tree->changed() && !raw->document()->isModified()) text=tree->preview(error);
        if (text.toUtf8()==original) { dialog.accept(); return; }
        const auto bytes = text.toUtf8();
        if (bytes.trimmed().isEmpty() || bytes.size() > 32*1024*1024 || bytes.contains('\0'))
            error = i18n("Invalid GRUB settings.");
        if (error.isEmpty()) error=BootMenu::validate(text,menu?checker:u"/bin/sh"_s);
        const QRegularExpression kernel(u"^[ \\t]*linux(?:efi|16)?\\s+"_s,QRegularExpression::MultilineOption);
        if (menu && error.isEmpty()) {
            const auto doc = BootMenu::parse(text);
            error = doc.error;
            if (error.isEmpty() && (doc.items.isEmpty() || (QString::fromUtf8(original).contains(kernel) && !text.contains(kernel))))
                error = i18n("No boot entries left");
        }
        if (!error.isEmpty()) {QMessageBox::warning(&dialog,i18n("Invalid GRUB settings."),error);return;}
        if (QMessageBox::question(&dialog,i18n("Review GRUB changes"),i18n("Replace %1 and keep the previous file in %2?",path,backup),
            QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
        if (privileged) {
            auto args=target;
            args.insert(u"data"_s,text.toUtf8());
            if (!settings.isEmpty()) args.insert(u"changes"_s,QJsonDocument(changes).toJson());
            args.insert(u"revision"_s,BootMenu::digest(original));
            QVariantMap result;
            if (request(&dialog,args,result)) dialog.accept();
            return;
        }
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

namespace {
bool accessVolume(QWidget *parent,Solid::StorageAccess *access,bool mount)
{
    QEventLoop loop;
    QString problem;
    bool success=false;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline,&QTimer::timeout,&loop,&QEventLoop::quit);
    QObject::connect(access,&QObject::destroyed,&loop,&QEventLoop::quit);
    QObject::connect(access,mount?&Solid::StorageAccess::setupDone:&Solid::StorageAccess::teardownDone,
        &loop,[&](Solid::ErrorType error,const QVariant &data,const QString &){
            success=error==Solid::NoError;
            problem=data.toString();
            loop.quit();
        },Qt::QueuedConnection);
    deadline.start(120000);
    if (mount?access->setup():access->teardown()) loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!success) QMessageBox::warning(parent,i18n("Bootloader"),problem.isEmpty()?i18n("Volume operation failed or timed out."):problem);
    return success;
}
}

void KCMGRUB2::openEnvironment()
{
    QDialog dialog(widget());
    dialog.setWindowTitle(i18n("Other systems and BURG"));
    auto *layout=new QVBoxLayout(&dialog);
    auto *form=new QFormLayout;
    layout->addLayout(form);
    QMap<QString,QString> mounted;
    auto volumes=Solid::Device::listFromType(Solid::DeviceInterface::StorageAccess);
    QStringList mountOrder;
    auto location=[&](const QString &label){
        auto *row=new QHBoxLayout;
        auto *combo=new QComboBox;
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);
        combo->addItem(QString());
        for (auto &device:volumes) {
            auto *access=device.as<Solid::StorageAccess>();
            auto *volume=device.as<Solid::StorageVolume>();
            auto *block=device.as<Solid::Block>();
            if (!access || !volume || !block || volume->usage()!=Solid::StorageVolume::FileSystem) continue;
            const auto path=access->filePath();
            if (path==u"/"_s || path==u"/boot"_s || path==u"/boot/efi"_s) continue;
            const QString description=block->device()+u"  "_s+volume->label()+u"  "_s+path;
            combo->addItem(description,device.udi());
            combo->setItemData(combo->count()-1,volume->uuid(),Qt::UserRole+1);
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
    loader->addItems({u"GRUB 2 (/boot/grub)"_s,u"GRUB 2 (/boot/grub2)"_s,u"BURG"_s,i18n("Local BURG")});
    form->addRow(i18n("Bootloader"),loader);
    connect(loader,&QComboBox::currentIndexChanged,&dialog,[=](int index){
        root->setEnabled(index!=3);
        boot->setEnabled(index!=3);
    });
    connect(root,&QComboBox::currentTextChanged,&dialog,[boot]{boot->setCurrentIndex(0);});
    auto *info=new QLabel(i18n("Selected partitions are mounted when opened. Leave /boot empty to detect it by UUID in fstab. Only volumes mounted here are released on close. Without burg-script-check only GRUB syntax is checked."));
    info->setWordWrap(true);
    layout->addWidget(info);
    auto resolve=[&](QComboBox *combo)->QString{
        const auto index=combo->findText(combo->currentText());
        if (index<=0) return combo->currentText().trimmed();
        const auto id=combo->itemData(index).toString();
        Solid::Device dev(id);
        auto *access=dev.as<Solid::StorageAccess>();
        if (!access) return {};
        if (!access->isAccessible()) {
            if (!accessVolume(&dialog,access,true)) return {};
            access=dev.as<Solid::StorageAccess>();
            if (!access || !access->isAccessible()) return {};
            mounted.insert(id,access->filePath());
            // A later manual unmount/remount belongs to the user.
            connect(access,&Solid::StorageAccess::accessibilityChanged,&dialog,
                [&mounted,id](bool available,const QString &){ if (!available) mounted.remove(id); });
            mountOrder.removeAll(id);
            mountOrder.prepend(id);
        }
        access=dev.as<Solid::StorageAccess>();
        return access?access->filePath():QString();
    };
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    for (const bool menu : {true,false}) {
        auto *button=buttons->addButton(menu?i18n("Boot menu"):i18n("Edit defaults"),QDialogButtonBox::ActionRole);
        connect(button,&QPushButton::clicked,&dialog,[&,menu]{
            const bool local=loader->currentIndex()==3;
            const bool burg=loader->currentIndex()>=2;
            const QString prefix=burg?u"burg"_s:u"grub"_s;
            const QString folder=loader->currentIndex()==1?u"grub2"_s:prefix;
            QString base=local?u"/"_s:resolve(root);
            if (!local && (base.isEmpty() || QFileInfo(base).canonicalFilePath()==u"/"_s)) {
                QMessageBox::warning(&dialog,i18n("System root"),i18n("Select a different system root."));
                return;
            }
            if (!local && menu && boot->currentText().isEmpty()) {
                QFile fstab(QDir(base).filePath(u"etc/fstab"_s));
                if (QFileInfo(fstab).isFile() && QFileInfo(fstab).canonicalFilePath()==fstab.fileName() && fstab.open(QIODevice::ReadOnly)) {
                    const auto lines=QString::fromUtf8(fstab.read(1024*1024)).split(u'\n');
                    for (const auto &line:lines) {
                        const auto fields=line.simplified().split(u' ');
                        if (fields.size()<2 || fields[1]!=u"/boot"_s || fields[0].startsWith(u'#')) continue;
                        const auto uuid=fields[0].startsWith(u"UUID="_s)?fields[0].mid(5):QString();
                        const int index=uuid.isEmpty()?-1:boot->findData(uuid,Qt::UserRole+1,Qt::MatchFixedString);
                        if (index<1) {
                            QMessageBox::warning(&dialog,i18n("Bootloader"),i18n("Select the separate boot volume manually."));
                            return;
                        }
                        if (QMessageBox::question(&dialog,i18n("Bootloader"),i18n("Use %1 for /boot?",boot->itemText(index)))!=QMessageBox::Yes) return;
                        boot->setCurrentIndex(index);
                        break;
                    }
                }
            }
            const bool separate=!local && menu && !boot->currentText().isEmpty();
            if (separate) base=resolve(boot);
            const QString relative=menu ? QString((separate?QString():u"boot/"_s)+folder+u"/"_s+prefix+u".cfg"_s)
                                        : QString(u"etc/default/"_s+prefix);
            editFile(&dialog,base,relative,menu,burg);
        });
    }
    dialog.exec();
    for (const auto &id:std::as_const(mountOrder)) {
        Solid::Device dev(id);
        auto *access=dev.as<Solid::StorageAccess>();
        if (mounted.contains(id) && access && access->isAccessible() && access->filePath()==mounted.value(id)) accessVolume(widget(),access,false);
    }
}
