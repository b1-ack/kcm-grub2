// SPDX-License-Identifier: GPL-3.0-or-later
#include "kcm_grub2.h"
#include "assets.h"
#include "config.h"
#include "ui_kcm_grub2.h"
#include <KLocalizedString>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>

using namespace Qt::StringLiterals;

static QDir themeRoot()
{
    return QDir(QFileInfo(grubMenuPath()).dir().filePath(u"themes"_s));
}

static QString managedKey(const QString &file, const QJsonObject &pending)
{
    const auto dir = QFileInfo(file).dir();
    const auto key = dir.dirName();
    if (dir.absolutePath()==themeRoot().absoluteFilePath(key) && key.startsWith(u"kcm-"_s)
        && (pending.contains(key) || dir.exists(u".kcm-grub2"_s))) return key;
    return {};
}

static QString newAsset(const QString &name)
{
    QString id = name.left(52);
    id.replace(QRegularExpression(u"[^A-Za-z0-9_-]"_s),u"-"_s);
    return u"kcm-"_s + id + u"-"_s + QUuid::createUuid().toString(QUuid::Id128).left(10);
}

void KCMGRUB2::setupThemeTools()
{
    auto *row = new QHBoxLayout;
    ui->themeLayout->addLayout(row,3,0,1,2);
    auto add = [row,this](const QString &label, auto fn) {
        auto *button = new QPushButton(label);
        row->addWidget(button);
        connect(button,&QPushButton::clicked,this,fn);
    };
    add(i18n("Import archive…"),[this]{editTheme(true);});
    add(i18n("Edit theme…"),[this]{editTheme(false);});
    add(i18n("Remove theme"),[this]{removeAsset(false);});
    add(i18n("Import font…"),[this]{manageFont();});
    add(i18n("Clear font"),[this]{removeAsset(true);});
}

void KCMGRUB2::editTheme(bool importing)
{
    QString path = ui->kurlrequester_theme->text();
    QString key;
    QString error;
    Assets::Files files;
    if (importing) {
        path = QFileDialog::getOpenFileName(widget(),i18n("Import archive…"),{},u"*.zip *.tar *.tar.gz *.tar.xz *.tar.bz2 *.tgz *.tar.zst"_s);
        if (path.isEmpty()) return;
        files = Assets::readArchive(path,error);
    } else {
        if (path.isEmpty()) {
            files.insert(u"theme.txt"_s,"title-text: \"GRUB\"\n+ boot_menu {\n  left = 10%\n  top = 15%\n  width = 80%\n  height = 70%\n}\n");
        } else {
            key = managedKey(path,m_assets);
            files = m_assets.contains(key) ? Assets::decode(m_assets.value(key).toObject().value(u"files"_s).toObject(),error)
                                          : Assets::readDirectory(QFileInfo(path).absolutePath(),error);
        }
    }
    if (!error.isEmpty() || !files.contains(u"theme.txt"_s)) {
        QMessageBox::warning(widget(),i18n("Cannot read the selected theme."),error.isEmpty()?path:error);
        return;
    }
    if (key.isEmpty()) key = newAsset(importing ? QFileInfo(path).baseName() : QFileInfo(path).dir().dirName());
    const QString dir = themeRoot().filePath(key);
    const auto revision = m_assets.contains(key) ? m_assets.value(key).toObject().value(u"revision"_s).toString() : Assets::revision(dir);
    if (!revision.isEmpty() && !m_assets.contains(key) && files!=Assets::readDirectory(dir,error)) return;
    QDialog dialog(widget());
    dialog.setWindowTitle(i18n("Edit theme…"));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(i18n("Changes will be saved in %1",dir)));
    auto *row = new QHBoxLayout;
    auto *list = new QListWidget;
    auto *text = new QPlainTextEdit;
    auto *image = new QLabel;
    row->addWidget(list,1);
    row->addWidget(text,3);
    row->addWidget(image,3);
    layout->addLayout(row);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&]{
        QString problem;
        Assets::decode(Assets::encode(files),problem);
        if (files.value(u"theme.txt"_s).trimmed().isEmpty() || !problem.isEmpty()) {
            QMessageBox::warning(&dialog,i18n("Invalid theme"),problem.isEmpty()?u"theme.txt"_s:problem);
        } else dialog.accept();
    });
    auto selected = [&]() -> QString { return list->currentItem()?list->currentItem()->text():QString(); };
    connect(list,&QListWidget::currentTextChanged,&dialog,[&](const QString &name){
        const QSignalBlocker guard(text);
        const bool editable = name.endsWith(u".txt"_s) && files.value(name).isValidUtf8();
        text->setVisible(editable);
        image->setVisible(!editable);
        if (editable) text->setPlainText(QString::fromUtf8(files.value(name)));
        else {
            QPixmap pixmap;
            if (pixmap.loadFromData(files.value(name))) image->setPixmap(pixmap.scaled(440,320,Qt::KeepAspectRatio,Qt::SmoothTransformation));
            else image->setText(i18n("%1 bytes",files.value(name).size()));
        }
    });
    connect(text,&QPlainTextEdit::textChanged,&dialog,[&]{files[selected()]=text->toPlainText().toUtf8();});
    auto refresh = [&](const QString &name){list->clear();list->addItems(files.keys());list->setCurrentRow(files.keys().indexOf(name));};
    auto replace = [&](bool existing) {
        const auto source = QFileDialog::getOpenFileName(&dialog);
        if (source.isEmpty()) return;
        const auto name = existing ? selected() : QInputDialog::getText(&dialog,i18n("Add file"),i18n("Relative path"),QLineEdit::Normal,QFileInfo(source).fileName());
        if (name.isEmpty()) return;
        QFile f(source);
        if (!Assets::validPath(name) || (!existing && files.contains(name)) || !f.open(QIODevice::ReadOnly) || f.size()>Assets::maxBytes) {
            QMessageBox::warning(&dialog,i18n("Invalid theme"),name);
            return;
        }
        files[name]=f.readAll();
        refresh(name);
    };
    auto action = [&](const QString &label, auto fn) {connect(buttons->addButton(label,QDialogButtonBox::ActionRole),&QPushButton::clicked,&dialog,fn);};
    action(i18n("Add file"),[&]{replace(false);});
    action(i18n("Replace file"),[&]{replace(true);});
    action(i18n("Remove file"),[&]{if (selected()!=u"theme.txt"_s) {files.remove(selected());refresh(u"theme.txt"_s);}});
    refresh(u"theme.txt"_s);
    dialog.resize(800,500);
    if (!dialog.exec()) return;
    m_assets.insert(key,QJsonObject{{u"revision"_s,revision},{u"files"_s,Assets::encode(files)}});
    const QString target = dir + u"/theme.txt"_s;
    if (ui->themes->findData(target)<0) ui->themes->insertItem(ui->themes->count()-1,key,target);
    ui->kurlrequester_theme->setText(target);
    refreshTheme();
    markAsChanged();
}

void KCMGRUB2::manageFont()
{
    const auto path = QFileDialog::getOpenFileName(widget(),i18n("Import font…"),{},u"*.pf2 *.ttf *.otf *.ttc"_s);
    if (path.isEmpty()) return;
    QTemporaryDir temp;
    if (!temp.isValid()) return;
    QFile font(path);
    if (!path.endsWith(u".pf2"_s,Qt::CaseInsensitive)) {
        bool ok;
        const int size = QInputDialog::getInt(widget(),i18n("Import font…"),i18n("Font size"),18,6,128,1,&ok);
        if (!ok) return;
        font.setFileName(temp.filePath(u"font.pf2"_s));
        QProcess proc;
        proc.start(grubTool(u"mkfont"_s),{u"-s"_s,QString::number(size),u"-o"_s,font.fileName(),path});
        if (!proc.waitForFinished() || proc.exitCode()!=0 || proc.exitStatus()!=QProcess::NormalExit) {
            QMessageBox::warning(widget(),grubTool(u"mkfont"_s),proc.error()==QProcess::UnknownError?QString::fromLocal8Bit(proc.readAllStandardError()):proc.errorString());
            return;
        }
    }
    QByteArray data;
    if (!font.open(QIODevice::ReadOnly) || font.size()>Assets::maxBytes || !Assets::validFont(data=font.readAll())) {
        QMessageBox::warning(widget(),i18n("Invalid GRUB font"),path);
        return;
    }
    const auto key = newAsset(u"font-"_s+QFileInfo(path).baseName());
    m_assets.insert(key,QJsonObject{{u"files"_s,Assets::encode({{u"font.pf2"_s,data}})}});
    qobject_cast<QLineEdit *>(m_advanced.value(u"GRUB_FONT"_s))->setText(themeRoot().filePath(key+u"/font.pf2"_s));
    markAsChanged();
}

void KCMGRUB2::removeAsset(bool font)
{
    auto *field = qobject_cast<QLineEdit *>(m_advanced.value(u"GRUB_FONT"_s));
    const auto path = font?field->text():ui->kurlrequester_theme->text();
    if (path.isEmpty()) return;
    const auto key = managedKey(path,m_assets);
    if (!key.isEmpty()) {
        if (QMessageBox::question(widget(),i18n("Remove %1",key),i18n("Delete this local copy when applying changes?"),QMessageBox::Yes|QMessageBox::Cancel,QMessageBox::Cancel)!=QMessageBox::Yes) return;
        const auto revision = m_assets.contains(key)?m_assets.value(key).toObject().value(u"revision"_s).toString():Assets::revision(themeRoot().filePath(key));
        if (revision.isEmpty()) m_assets.remove(key);
        else m_assets.insert(key,QJsonObject{{u"revision"_s,revision},{u"remove"_s,true}});
        if (!font) ui->themes->removeItem(ui->themes->findData(path));
    }
    if (font) field->clear();
    else ui->kurlrequester_theme->setText(QString());
    markAsChanged();
}
