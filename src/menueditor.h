// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "menu.h"
#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;
class QLabel;
class QCheckBox;
class QLineEdit;

class MenuEditor : public QWidget
{
    Q_OBJECT
public:
    explicit MenuEditor(QWidget *parent = nullptr);
    void setChecker(const QString &checker) { m_checker=checker; }
    void load(const QString &original, const QByteArray &policy, const QString &scriptDir);
    QByteArray policy() const;
    QString preview(QString &error) const;
    bool changed() const { return m_dirty; }
    bool generatorEnabled(const QString &suffix) const;
    void resetOrder();
    bool rebase(const QString &source);
Q_SIGNALS:
    void edited();
    void reloadRequested();
    void regenerateRequested();
    void chooseDefault(const QString &id);
private:
    void populate(const QJsonArray &nodes, QTreeWidgetItem *parent);
    QJsonArray nodes(QTreeWidgetItem *parent) const;
    void filter();
    void edit(bool create);
    void move(int step);
    void createFolder();
    void restore(const QJsonObject &snapshot);
    QJsonObject snapshot() const;
    void record();
    void manageScripts();
    void displayPreview();
    void updateButtons();
    QTreeWidget *m_tree;
    QLineEdit *m_search;
    QCheckBox *m_showHidden;
    QCheckBox *m_placeholders;
    QLabel *m_message;
    BootMenu::Document m_base;
    QJsonArray m_scripts;
    QList<QJsonObject> m_history;
    QByteArray m_initial;
    QString m_dir;
    QString m_checker=QStringLiteral("grub-script-check");
    int m_position = 0;
    bool m_loading = false;
    bool m_dirty = false;
    bool m_reset = false;
};
