// SPDX-License-Identifier: GPL-3.0-or-later
#include "menueditor.h"
#include <functional>
#include <QDropEvent>
#include "config.h"

#include <KLocalizedString>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMap>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QSaveFile>
#include <QToolBar>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

using namespace BootMenu;
using namespace Qt::StringLiterals;
namespace {
class BootTree final : public QTreeWidget
{
public:
    std::function<void()> moved;
    void dropEvent(QDropEvent *event) override
    {
        QTreeWidget::dropEvent(event);
        if (event->isAccepted()) moved();
    }
};

QJsonObject dataOf(QTreeWidgetItem *item)
{
    return item ? item->data(0, Qt::UserRole).toJsonObject() : QJsonObject{};
}
bool placeholder(QTreeWidgetItem *item) { return dataOf(item).value(u"key"_s).toString().startsWith(u"incoming:"_s); }
bool folder(QTreeWidgetItem *item) { return dataOf(item).contains(u"children"_s); }
QTreeWidgetItem *parentOf(QTreeWidgetItem *item)
{
    return item->parent() ? item->parent() : item->treeWidget()->invisibleRootItem();
}
void setNode(QTreeWidgetItem *item, const QJsonObject &node)
{
    item->setData(0, Qt::UserRole, node);
    item->setText(0, placeholder(item) ? i18n("New entries from %1",node.value(u"script"_s).toString()) : title(node));
    item->setText(1, node.value(u"script"_s).toString(i18n("Custom")));
    const bool removed = node.value(u"hidden"_s).toBool();
    auto font = item->font(0);
    font.setStrikeOut(removed);
    item->setFont(0, font);
    item->setIcon(0, QIcon::fromTheme(removed ? u"user-trash"_s : folder(item) ? u"folder"_s : u"system-run"_s));
    if (placeholder(item)) item->setIcon(0,QIcon::fromTheme(u"list-add"_s));
    item->setToolTip(0, node.value(u"id"_s).toString());
    item->setFlags(item->flags().setFlag(Qt::ItemIsDropEnabled, folder(item)));
}
QDialogButtonBox *buttons(QDialog &dialog, QVBoxLayout *layout)
{
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(box, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(box);
    return box;
}

// Build GRUB commands, never a shell command line. Custom code is only sent
// to the syntax checker, and never executed by the configuration tool.
bool editEntry(QWidget *parent, QJsonObject &node, const QString &checker)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(i18n("Boot entry editor"));
    dialog.resize(670, 540);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *label = new QLineEdit(title(node));
    label->setObjectName(u"entryName"_s);
    form->addRow(i18n("Name"), label);
    auto *type = new QComboBox;
    type->setObjectName(u"entryType"_s);
    type->addItems({i18n("GRUB code"), u"Linux"_s, u"Linux ISO"_s, u"Chainloader"_s, u"Memtest"_s});
    form->addRow(i18n("Entry type"), type);
    const auto fields = node.value(u"template"_s).toObject();
    auto *partitions = new QComboBox;
    partitions->setEditable(true);
    partitions->addItem(QString());
    for (const auto &uuid : QDir(u"/dev/disk/by-uuid"_s).entryInfoList(QDir::Files|QDir::System)) {
        partitions->addItem(uuid.fileName());
        partitions->setItemData(partitions->count()-1,uuid.canonicalFilePath(),Qt::ToolTipRole);
    }
    auto *root = partitions->lineEdit();
    root->setObjectName(u"entryRoot"_s);
    root->setText(fields.value(u"root"_s).toString());
    root->setPlaceholderText(i18n("Filesystem UUID or (hd0,gpt1)"));
    form->addRow(i18n("Partition"), partitions);
    auto fileField = [&](const QString &key, const QString &caption) {
        auto *row = new QWidget;
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0,0,0,0);
        auto *edit = new QLineEdit(fields.value(key).toString());
        line->addWidget(edit);
        auto *browse = new QPushButton(i18n("Choose…"));
        line->addWidget(browse);
        form->addRow(caption, row);
        QObject::connect(browse, &QPushButton::clicked, &dialog, [&,edit] {
            const auto file = QFileDialog::getOpenFileName(&dialog);
            if (file.isEmpty()) return;
            QStorageInfo storage(file);
            const auto mount = storage.rootPath();
            edit->setText(mount.size() > 1 ? file.mid(mount.size()) : file);
            const QDir uuids(u"/dev/disk/by-uuid"_s);
            for (const auto &info : uuids.entryInfoList(QDir::Files | QDir::System)) {
                if (info.canonicalFilePath() == QFileInfo(QFile::decodeName(storage.device())).canonicalFilePath()) {
                    root->setText(info.fileName());
                    break;
                }
            }
        });
        return edit;
    };
    auto *image = fileField(u"image"_s, i18n("Kernel, ISO, EFI or Memtest file"));
    image->setObjectName(u"entryImage"_s);
    auto *inside = new QLineEdit(fields.value(u"inside"_s).toString(u"/casper/vmlinuz"_s));
    form->addRow(i18n("Kernel inside ISO"), inside);
    auto *initrd = fileField(u"initrd"_s, i18n("Initial RAM disk"));
    auto *args = new QLineEdit(fields.value(u"args"_s).toString());
    form->addRow(i18n("Kernel parameters"), args);
    auto *editor = new QPlainTextEdit(code(node));
    editor->setObjectName(u"entryCode"_s);
    editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(editor);
    auto refresh = [&] {
        const int kind = type->currentIndex();
        form->setRowVisible(partitions, kind != 0);
        form->setRowVisible(image->parentWidget(), kind != 0);
        form->setRowVisible(inside, kind == 2);
        form->setRowVisible(initrd->parentWidget(), kind == 1 || kind == 2);
        form->setRowVisible(args, kind == 1 || kind == 2);
        editor->setReadOnly(kind != 0);
        if (!kind) return;
        const auto device = root->text().trimmed();
        const QString path = image->text().trimmed();
        QString body;
        // An EFI system partition can be on a different disk from GRUB.
        // Load partition and filesystem support before looking up its UUID.
        if ((kind == 3 || kind == 4) && path.endsWith(u".efi"_s, Qt::CaseInsensitive))
            body = u"insmod part_gpt\ninsmod fat\ninsmod chain\n"_s;
        if (device.startsWith(u'(')) body += u"set root="_s + quote(device.mid(1, device.size()-2)) + u"\n"_s;
        else if (!device.isEmpty()) body += u"search --no-floppy --fs-uuid --set=root "_s + quote(device) + u"\n"_s;
        if (kind == 2) body += u"loopback loop "_s + quote(path) + u"\n"_s;
        if (kind == 3) {
            body += u"chainloader "_s + (path.isEmpty() ? u"+1"_s : quote(path));
        } else if (kind == 4) {
            body += (path.endsWith(u".efi"_s, Qt::CaseInsensitive) ? u"chainloader "_s : u"linux16 "_s) + quote(path);
        } else {
            const QString prefix = kind == 2 ? u"(loop)"_s : QString();
            body += u"linux "_s + quote(kind == 2 ? QString(prefix + inside->text()) : path);
            if (kind == 2) body += u" iso-scan/filename="_s + quote(path);
            if (!args->text().isEmpty()) body += u" "_s + args->text();
            if (!initrd->text().isEmpty()) body += u"\ninitrd "_s + quote(prefix + initrd->text());
        }
        editor->setPlainText(body);
    };
    for (auto *edit : {root,image,inside,initrd,args}) QObject::connect(edit, &QLineEdit::textChanged, &dialog, refresh);
    QObject::connect(type, &QComboBox::currentIndexChanged, &dialog, [&](int index){
        if (index==2 && initrd->text().isEmpty()) initrd->setText(u"/casper/initrd"_s);
        if (index==2 && args->text().isEmpty()) args->setText(u"boot=casper"_s);
        if (index==1 && args->text()==u"boot=casper"_s) args->clear();
        if (index==1 && initrd->text()==u"/casper/initrd"_s) initrd->clear();
        refresh();
    });
    { const QSignalBlocker guard(type); type->setCurrentIndex(fields.value(u"kind"_s).toInt()); }
    refresh();
    auto *box = buttons(dialog, layout);
    QObject::connect(box, &QDialogButtonBox::accepted, &dialog, [&] {
        const auto name = label->text().trimmed();
        const int kind = type->currentIndex();
        const auto body = editor->toPlainText();
        if (name.isEmpty() || name.contains(u'>') || body.trimmed().isEmpty()
            || (kind && kind != 3 && !image->text().startsWith(u'/'))
            || (kind == 2 && !inside->text().startsWith(u'/'))
            || (kind && root->text().startsWith(u'(') && !root->text().endsWith(u')'))) {
            QMessageBox::warning(&dialog, i18n("Boot entry editor"), i18n("Check the name, partition, paths and boot commands."));
            return;
        }
        const QString sample = u"menuentry "_s + quote(name) + u" {\n"_s + body + u"\n}\n"_s;
        const auto syntax = validate(sample,checker);
        if (!syntax.isEmpty() || parse(sample).items.size() != 1) {
            QMessageBox::warning(&dialog, i18n("Invalid boot entry"), syntax);
            return;
        }
        if (name == node.value(u"title"_s).toString()) node.remove(u"rename"_s);
        else node.insert(u"rename"_s, name);
        if (body == node.value(u"body"_s).toString()) node.remove(u"edit"_s);
        else node.insert(u"edit"_s, body);
        if (!kind) node.remove(u"template"_s);
        else node.insert(u"template"_s, QJsonObject{{u"kind"_s,kind},{u"image"_s,image->text()},{u"inside"_s,inside->text()},
            {u"root"_s,root->text()},{u"initrd"_s,initrd->text()},{u"args"_s,args->text()}});
        dialog.accept();
    });
    return dialog.exec() == QDialog::Accepted;
}
}

MenuEditor::MenuEditor(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *tools = new QToolBar;
    tools->setIconSize(QSize(20,20));
    tools->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    layout->addWidget(tools);
    auto *tree = new BootTree;
    m_tree = tree;
    m_tree->setObjectName(u"bootTree"_s);
    m_tree->setHeaderLabels({i18n("Boot menu"),i18n("Generator")});
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->setDragDropMode(QAbstractItemView::InternalMove);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_tree->setDefaultDropAction(Qt::MoveAction);
    m_tree->setAlternatingRowColors(true);
    m_tree->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto action = [this,tools](const QString &icon, const QString &text, auto fn, bool main = true) {
        auto *a = new QAction(QIcon::fromTheme(icon), text, this);
        a->setObjectName(icon);
        connect(a, &QAction::triggered, this, fn);
        if (main) tools->addAction(a);
        m_tree->addAction(a);
        return a;
    };
    action(u"list-add"_s, i18n("Add entry"), [this]{edit(true);});
    action(u"folder-new"_s, i18n("Submenu"), [this]{createFolder();});
    action(u"document-edit"_s, i18n("Edit"), [this]{edit(false);});
    action(u"edit-rename"_s, i18n("Rename"), [this] {
        auto *item = m_tree->currentItem();
        if (!item || placeholder(item)) return;
        auto node = dataOf(item);
        const auto name = QInputDialog::getText(this, i18n("Rename"), i18n("Name"), QLineEdit::Normal, title(node)).trimmed();
        if (name.isEmpty() || name.contains(u'>')) return;
        if (name == node.value(u"title"_s).toString()) node.remove(u"rename"_s);
        else node.insert(u"rename"_s, name);
        setNode(item,node);
        record();
    },false);
    action(u"go-up"_s, i18n("Move up"), [this]{move(-1);});
    action(u"go-down"_s, i18n("Move down"), [this]{move(1);});
    action(u"go-previous"_s, i18n("Move out of submenu"), [this]{move(0);},false);
    action(u"user-trash"_s, i18n("Remove or restore"), [this] {
        const auto selected=m_tree->selectedItems();
        for (auto *item : selected) {
            if (placeholder(item)) {delete item;continue;}
            auto node = dataOf(item);
            if (node.value(u"hidden"_s).toBool()) node.remove(u"hidden"_s);
            else node.insert(u"hidden"_s,true);
            setNode(item,node);
        }
        filter();
        record();
    });
    action(u"edit-delete"_s, i18n("Delete from trash"), [this] {
        auto *item = m_tree->currentItem();
        auto node = dataOf(item);
        if (!node.value(u"hidden"_s).toBool()) return;
        if (node.value(u"key"_s).toString().startsWith(u"custom:"_s) && !item->childCount()) delete item;
        else {
            node.insert(u"discard"_s, true);
            setNode(item,node);
            item->setHidden(true);
        }
        record();
    },false);
    action(u"edit-undo"_s, i18n("Undo"), [this]{ if (m_position > 0) restore(m_history.at(--m_position)); },false);
    action(u"edit-redo"_s, i18n("Redo"), [this]{ if (m_position+1 < m_history.size()) restore(m_history.at(++m_position)); },false);
    action(u"emblem-default"_s, i18n("Set as default"), [this] {
        auto *item = m_tree->currentItem();
        if (!item || folder(item) || placeholder(item)) return;
        QStringList ids;
        for (;item;item = item->parent()) {
            const auto node = dataOf(item);
            if (node.value(u"hidden"_s).toBool()) return;
            const auto id = node.value(u"id"_s).toString();
            ids.prepend(id.isEmpty() ? title(node) : id);
        }
        Q_EMIT chooseDefault(ids.join(u'>'));
    }, false);
    action(u"edit-copy"_s, i18n("Duplicate entry"), [this]{
        auto *item = m_tree->currentItem();
        if (!item || folder(item) || placeholder(item)) return;
        auto node = dataOf(item);
        const auto key = newKey();
        QJsonObject copy{{u"key"_s,key},{u"id"_s,key.mid(7)},{u"rename"_s,title(node)},
            {u"edit"_s,code(node)},{u"options"_s,QString(u" --id "_s + quote(key.mid(7)) + u" "_s)}};
        if (node.contains(u"template"_s)) copy.insert(u"template"_s,node.value(u"template"_s));
        if (!editEntry(this,copy,m_checker)) return;
        auto *duplicate = new QTreeWidgetItem(parentOf(item),item);
        setNode(duplicate,copy);
        m_tree->setCurrentItem(duplicate);
        record();
    },false);
    action(u"document-revert"_s,i18n("Restore generated code"),[this]{
        auto *item = m_tree->currentItem();
        auto node = dataOf(item);
        if (!node.contains(u"body"_s)) return;
        node.remove(u"edit"_s);
        node.remove(u"template"_s);
        setNode(item,node);
        record();
    },false);
    action(u"document-save-as"_s,i18n("Export layout…"),[this]{
        const auto name = QFileDialog::getSaveFileName(this,i18n("Export layout…"),u"grub-menu.json"_s,u"*.json"_s);
        if (name.isEmpty()) return;
        const QJsonObject data{{u"version"_s,1},{u"scripts"_s,m_scripts},{u"items"_s,rules(nodes(m_tree->invisibleRootItem()))}};
        const auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
        QSaveFile file(name);
        if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
            || file.write(bytes)!=bytes.size() || !file.commit()) QMessageBox::warning(this,i18n("Cannot save file"),name);
    },false);
    action(u"document-open"_s,i18n("Import layout…"),[this]{
        const auto name = QFileDialog::getOpenFileName(this,i18n("Import layout…"),{},u"*.json"_s);
        if (name.isEmpty()) return;
        QFile file(name);
        QByteArray bytes;
        if (!file.open(QIODevice::ReadOnly) || (bytes=file.read(4*1024*1024+1)).isEmpty() || !validLayout(bytes)) {
            QMessageBox::warning(this,i18n("Invalid saved layout"),name);
            return;
        }
        auto data = QJsonDocument::fromJson(bytes).object();
        QString error;
        const auto list = merge(m_base.items,data.value(u"items"_s).toArray(),error);
        const auto menu = BootMenu::render(m_base,list,error);
        if (error.isEmpty()) error = validate(menu,m_checker);
        if (!error.isEmpty()) {
            QMessageBox::warning(this,i18n("Invalid saved layout"),error);
            return;
        }
        data.insert(u"items"_s,list);
        if (m_dir.isEmpty()) data.remove(u"scripts"_s);
        m_history.resize(m_position+1);
        m_history.append(data);
        restore(m_history.at(++m_position));
        displayPreview();
    },false);
    action(u"view-refresh"_s,i18n("Reload menu and keep edits"),[this]{Q_EMIT reloadRequested();},false);
    action(u"system-run"_s,i18n("Regenerate menu…"),[this]{Q_EMIT regenerateRequested();},false);
    action(u"insert-object"_s,i18n("Insert placeholder…"),[this]{
        auto sources=m_base.scripts;
        sources.removeAll(u"00_header"_s);
        sources.removeDuplicates();
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            if (placeholder(*it)) sources.removeAll(dataOf(*it).value(u"script"_s).toString());
        }
        if (sources.isEmpty()) {
            QMessageBox::information(this,i18n("Generators…"),i18n("No more generators available."));
            return;
        }
        const auto name=QInputDialog::getItem(this,i18n("Insert placeholder…"),i18n("Generator"),sources,0,false);
        if (name.isEmpty()) return;
        auto *selected=m_tree->currentItem();
        auto *item=selected?new QTreeWidgetItem(parentOf(selected),selected):new QTreeWidgetItem(m_tree);
        setNode(item,{{u"key"_s,QString(u"incoming:"_s+name)},{u"script"_s,name}});
        m_placeholders->setChecked(true);
        m_tree->setCurrentItem(item);
        record();
    },false);
    auto *row = new QHBoxLayout;
    m_search = new QLineEdit;
    m_search->setPlaceholderText(i18n("Find an entry or generator"));
    m_search->setClearButtonEnabled(true);
    row->addWidget(m_search,1);
    m_showHidden = new QCheckBox(i18n("Show trash"));
    row->addWidget(m_showHidden);
    m_placeholders = new QCheckBox(i18n("Show placeholders"));
    row->addWidget(m_placeholders);
    connect(m_placeholders,&QCheckBox::toggled,this,&MenuEditor::filter);
    layout->addLayout(row);
    layout->addWidget(m_tree,1);
    m_message = new QLabel;
    m_message->setWordWrap(true);
    m_message->setTextFormat(Qt::PlainText);
    layout->addWidget(m_message);
    auto *footer = new QHBoxLayout;
    auto button = [this,footer](const QString &text, auto fn) {
        auto *b = new QPushButton(text);
        if (text == i18n("Generators…")) b->setObjectName(u"generators"_s);
        footer->addWidget(b);
        connect(b, &QPushButton::clicked, this, fn);
    };
    button(i18n("Generators…"), [this]{manageScripts();});
    button(i18n("Reset order"), [this]{resetOrder();});
    button(i18n("Preview and check"), [this]{displayPreview();});
    layout->addLayout(footer);
    connect(m_search, &QLineEdit::textChanged, this, &MenuEditor::filter);
    connect(m_showHidden, &QCheckBox::toggled, this, &MenuEditor::filter);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item){if (!folder(item)) edit(false);});
    tree->moved = [this]{record();};
}

void MenuEditor::populate(const QJsonArray &list, QTreeWidgetItem *parent)
{
    for (const auto &value : list) {
        auto *item = new QTreeWidgetItem(parent);
        auto node = value.toObject();
        const auto children = node.value(u"children"_s).toArray();
        if (node.contains(u"children"_s)) node.insert(u"children"_s,QJsonArray{});
        setNode(item, node);
        populate(children,item);
    }
}

QJsonArray MenuEditor::nodes(QTreeWidgetItem *parent) const
{
    QJsonArray result;
    for (int i = 0; i < parent->childCount(); ++i) {
        auto *item = parent->child(i);
        auto node = dataOf(item);
        if (folder(item)) node.insert(u"children"_s, nodes(item));
        result.append(node);
    }
    return result;
}

void MenuEditor::load(const QString &original, const QByteArray &policyBytes, const QString &scriptDir)
{
    m_loading = true;
    m_initial = policyBytes;
    m_dir = scriptDir;
    findChild<QPushButton *>(u"generators"_s)->setVisible(!m_dir.isEmpty());
    for (const auto &action : {u"view-refresh"_s,u"system-run"_s,u"emblem-default"_s})
        findChild<QAction *>(action)->setVisible(!m_dir.isEmpty());
    m_base = parse(original);
    const auto layout = QJsonDocument::fromJson(policyBytes).object();
    if (!validLayout(policyBytes)) m_base.error = i18n("Invalid saved layout");
    const auto items = merge(m_base.items, layout.value(u"items"_s).toArray(), m_base.error);
    m_scripts = layout.value(u"scripts"_s).toArray();
    m_tree->clear();
    populate(items,m_tree->invisibleRootItem());
    m_tree->expandAll();
    m_search->clear();
    m_showHidden->setChecked(false);
    filter();
    m_reset = false;
    m_history = {snapshot()};
    m_dirty = m_loading = false;
    m_position = 0;
    setEnabled(m_base.error.isEmpty() && !original.isEmpty());
    updateButtons();
}

bool MenuEditor::rebase(const QString &source)
{
    auto fresh=parse(source);
    if (source.isEmpty() || !fresh.error.isEmpty()) return false;
    auto history=m_history;
    for (int i=0; i<history.size(); ++i) {
        auto &state=history[i];
        const auto changes=rules(state.value(u"items"_s).toArray());
        state.insert(u"items"_s,merge(fresh.items,changes,fresh.error));
        if (!fresh.error.isEmpty()) return false;
    }
    m_history=history;
    m_base=fresh;
    restore(m_history.at(m_position));
    return true;
}

void MenuEditor::filter()
{
    const auto search = m_search->text().trimmed();
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        auto *item = *it;
        const auto node = dataOf(item);
        const bool deleted = node.value(u"hidden"_s).toBool();
        const bool matches = item->text(0).contains(search, Qt::CaseInsensitive) || item->text(1).contains(search, Qt::CaseInsensitive);
        item->setHidden((placeholder(item) && !m_placeholders->isChecked()) || !matches || (deleted && !m_showHidden->isChecked()) || node.value(u"discard"_s).toBool());
        if (!item->isHidden() && !search.isEmpty()) {
            for (auto *p = item->parent(); p; p = p->parent()) {
                if (dataOf(p).value(u"hidden"_s).toBool() && !m_showHidden->isChecked()) break;
                if (dataOf(p).value(u"discard"_s).toBool()) break;
                p->setHidden(false);
                p->setExpanded(true);
            }
        }
    }
}

QJsonObject MenuEditor::snapshot() const
{
    return {{u"items"_s,nodes(m_tree->invisibleRootItem())},{u"scripts"_s,m_scripts},{u"reset"_s,m_reset}};
}

void MenuEditor::record()
{
    if (m_loading) return;
    m_reset = false;
    const auto state = snapshot();
    if (state == m_history.at(m_position)) return;
    m_history.resize(m_position + 1);
    m_history.append(state);
    ++m_position;
    m_dirty = true;
    updateButtons();
    Q_EMIT edited();
}

void MenuEditor::restore(const QJsonObject &state)
{
    m_loading = true;
    m_tree->clear();
    m_scripts = state.value(u"scripts"_s).toArray();
    m_reset = state.value(u"reset"_s).toBool();
    populate(state.value(u"items"_s).toArray(),m_tree->invisibleRootItem());
    m_tree->expandAll();
    filter();
    m_loading = false;
    m_dirty = m_position != 0;
    updateButtons();
    Q_EMIT edited();
}

void MenuEditor::updateButtons()
{
    findChild<QAction *>(u"edit-undo"_s)->setEnabled(m_position > 0);
    findChild<QAction *>(u"edit-redo"_s)->setEnabled(m_position+1 < m_history.size());
    m_message->setText(!m_base.error.isEmpty() ? m_base.error : i18n("Drag entries to reorder them. Right-click for more actions. Removing an entry does not uninstall its kernel."));
}

void MenuEditor::resetOrder()
{
    if (QMessageBox::question(this, i18n("Reset order"), i18n("Discard menu customizations and restore the generator order?")) != QMessageBox::Yes) return;
    m_history.resize(m_position + 1);
    m_history.append({{u"items"_s,m_base.items},{u"reset"_s,true}});
    restore(m_history.at(++m_position));
}

QByteArray MenuEditor::policy() const
{
    if (!m_dirty) return m_initial;
    if (m_reset) return {};
    const QJsonObject layout{{u"version"_s,1},{u"scripts"_s,m_scripts},{u"items"_s,rules(nodes(m_tree->invisibleRootItem()))}};
    return QJsonDocument(layout).toJson(QJsonDocument::Compact);
}

QString MenuEditor::preview(QString &error) const
{
    QSet<QString> disabled;
    for (const auto &value : m_scripts) {
        const auto script = value.toObject();
        if (script.value(u"disabled"_s).toBool()) disabled.insert(script.value(u"name"_s).toString());
    }
    auto visible = [&](auto &self, const QJsonArray &items) -> QJsonArray {
        QJsonArray result;
        for (const auto &value : items) {
            auto item = value.toObject();
            if (disabled.contains(item.value(u"script"_s).toString())) continue;
            if (item.contains(u"children"_s)) item.insert(u"children"_s,self(self,item.value(u"children"_s).toArray()));
            result.append(item);
        }
        return result;
    };
    return BootMenu::render(m_base, visible(visible,nodes(m_tree->invisibleRootItem())), error);
}

void MenuEditor::edit(bool create)
{
    auto *selected = m_tree->currentItem();
    if (!create && (!selected || placeholder(selected))) return;
    if (!create && folder(selected)) {
        findChild<QAction *>(u"edit-rename"_s)->trigger();
        return;
    }
    auto node = create ? QJsonObject{} : dataOf(selected);
    if (create) {
        const auto key = newKey();
        node.insert(u"key"_s,key);
        node.insert(u"id"_s,key.mid(7));
        node.insert(u"options"_s,QString(u" --id "_s + quote(key.mid(7)) + u" "_s));
    }
    if (!editEntry(this,node,m_checker)) return;
    auto *item = selected;
    if (create) {
        auto *parent = folder(selected) ? selected : selected ? parentOf(selected) : m_tree->invisibleRootItem();
        item = new QTreeWidgetItem(parent);
        parent->setExpanded(true);
    }
    setNode(item,node);
    m_tree->setCurrentItem(item);
    record();
}

void MenuEditor::createFolder()
{
    const auto name = QInputDialog::getText(this,i18n("Create submenu"),i18n("Name")).trimmed();
    if (name.isEmpty() || name.contains(u'>')) return;
    auto *selected = m_tree->currentItem();
    auto *parent = selected ? parentOf(selected) : m_tree->invisibleRootItem();
    auto *item = new QTreeWidgetItem;
    const auto key = newKey();
    setNode(item,{{u"key"_s,key},{u"id"_s,key.mid(7)},{u"rename"_s,name},{u"children"_s,QJsonArray{}},
                  {u"options"_s,QString(u" --id "_s + quote(key.mid(7)) + u" "_s)}});
    if (selected) {
        const int pos = parent->indexOfChild(selected);
        item->addChild(parent->takeChild(pos));
        parent->insertChild(pos,item);
    } else parent->addChild(item);
    m_tree->setCurrentItem(item);
    item->setExpanded(true);
    record();
}

void MenuEditor::move(int step)
{
    auto *item = m_tree->currentItem();
    if (!item) return;
    auto *parent = parentOf(item);
    const int pos = parent->indexOfChild(item);
    if (!step) {
        if (!item->parent()) return;
        auto *grandparent = parentOf(parent);
        grandparent->insertChild(grandparent->indexOfChild(parent)+1, parent->takeChild(pos));
    } else {
        int to = pos + step;
        while (to >= 0 && to < parent->childCount() && parent->child(to)->isHidden()) to += step;
        if (to < 0 || to >= parent->childCount()) return;
        parent->insertChild(to, parent->takeChild(pos));
    }
    m_tree->setCurrentItem(item);
    record();
}

bool MenuEditor::generatorEnabled(const QString &suffix) const
{
    const auto names=QDir(m_dir).entryList(QDir::Files|QDir::Executable);
    for (const auto &name:names) {
        if (!name.endsWith(suffix) && !name.endsWith(suffix+u"_proxy"_s)) continue;
        bool disabled=false;
        for (const auto &rule:m_scripts) {
            if (rule.toObject().value(u"name"_s)==name) disabled=rule.toObject().value(u"disabled"_s).toBool();
        }
        if (!disabled) return true;
    }
    return false;
}

void MenuEditor::manageScripts()
{
    QDialog dialog(this);
    dialog.setWindowTitle(i18n("Menu generators"));
    dialog.resize(540,480);
    auto *layout = new QVBoxLayout(&dialog);
    auto *info = new QLabel(i18n("Drag to set execution order. Uncheck to skip a generator. The original files and permissions are preserved."));
    info->setWordWrap(true);
    layout->addWidget(info);
    auto *list = new QListWidget;
    list->setDragDropMode(QAbstractItemView::InternalMove);
    layout->addWidget(list);
    auto names = QDir(m_dir).entryList(QDir::Files | QDir::Executable, QDir::Name);
    names.removeAll(u"00_header"_s);
    QMap<QString,QCheckBox *> sources;
    bool allOriginals=false;
    auto add = [&](const QString &name, bool enabled) {
        const auto source=originalGenerator(QDir(m_dir).absoluteFilePath(name));
        if (!source.isEmpty() && !sources.contains(source)) {
            auto *check=new QCheckBox(i18n("Use %1 without Grub Customizer filters",QFileInfo(source).fileName()));
            check->setToolTip(source);
            sources.insert(source,check);
            layout->addWidget(check);
        }
        auto *item = new QListWidgetItem(name,list);
        item->setData(Qt::UserRole,source);
        item->setToolTip(source);
        item->setCheckState(enabled ? Qt::Checked : Qt::Unchecked);
    };
    for (const auto &v : std::as_const(m_scripts)) {
        const auto script = v.toObject();
        const auto name = script.value(u"name"_s).toString();
        allOriginals |= script.value(u"original"_s).toBool();
        if (names.removeOne(name)) add(name,!script.value(u"disabled"_s).toBool());
    }
    for (const auto &name : std::as_const(names)) add(name,true);
    for (int i=0;i<list->count();++i) {
        auto *item=list->item(i);
        auto *check=sources.value(item->data(Qt::UserRole).toString());
        if (!check) continue;
        if (allOriginals) check->setChecked(true);
        for (const auto &v:std::as_const(m_scripts)) {
            const auto script=v.toObject();
            if (script.value(u"name"_s)==item->text() && script.value(u"unfiltered"_s).toBool()) check->setChecked(true);
        }
    }
    auto *inspect=new QPushButton(i18n("View generator source…"));
    layout->addWidget(inspect);
    connect(inspect,&QPushButton::clicked,&dialog,[&]{
        auto *item=list->currentItem();
        if (!item) return;
        QFile file(QDir(m_dir).filePath(item->text()));
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(&dialog,i18n("Cannot open file"),file.errorString());
            return;
        }
        QDialog viewer(&dialog);
        viewer.setWindowTitle(file.fileName());
        auto *column=new QVBoxLayout(&viewer);
        auto *text=new QPlainTextEdit(QString::fromUtf8(file.read(1024*1024)));
        text->setReadOnly(true);
        text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        column->addWidget(text);
        viewer.resize(760,500);
        viewer.exec();
    });
    auto *group = new QCheckBox(i18n("Group entries by generator in this order"));
    group->setChecked(true);
    layout->addWidget(group);
    auto *box = buttons(dialog,layout);
    connect(box,&QDialogButtonBox::accepted,&dialog,&QDialog::accept);
    if (!dialog.exec()) return;
    m_scripts = {};
    for (int i = 0; i < list->count(); ++i) {
        auto *item = list->item(i);
        auto *check=sources.value(item->data(Qt::UserRole).toString());
        m_scripts.append(QJsonObject{{u"name"_s,item->text()},{u"unfiltered"_s,check && check->isChecked()},{u"disabled"_s,item->checkState() != Qt::Checked}});
    }
    if (group->isChecked()) {
        auto items = m_tree->invisibleRootItem()->takeChildren();
        const auto rank = [&](QTreeWidgetItem *item) {
            const auto script = dataOf(item).value(u"script"_s);
            for (int i = 0; i < m_scripts.size(); ++i) if (m_scripts.at(i).toObject().value(u"name"_s) == script) return i;
            return int(m_scripts.size());
        };
        std::stable_sort(items.begin(),items.end(),[&](auto *a, auto *b){return rank(a)<rank(b);});
        m_tree->addTopLevelItems(items);
        m_tree->expandAll();
    }
    record();
}

void MenuEditor::displayPreview()
{
    QString error;
    const auto text = preview(error);
    if (error.isEmpty()) error = validate(text,m_checker);
    QDialog dialog(this);
    dialog.resize(760,520);
    dialog.setWindowTitle(i18n("Menu preview"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *status = new QLabel(error.isEmpty() ? i18n("Syntax check passed") : error);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto *view = new QPlainTextEdit(text);
    view->setReadOnly(true);
    view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(view);
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(close,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    layout->addWidget(close);
    dialog.exec();
}
