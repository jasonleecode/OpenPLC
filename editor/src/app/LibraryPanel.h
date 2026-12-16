#pragma once

#include <QPlainTextEdit>
#include <QPointer>
#include <QFileSystemWatcher>
#include <QTreeWidget>
#include "../core/models/BlockLibrary.h"

class QTextBrowser;

class LibraryPanel final : public QWidget {
    Q_OBJECT
public:
    explicit LibraryPanel(QWidget* parent = nullptr, const QString& plugins = {});
    void setProject(ProjectModel* project);

signals:
    void insertRequested(const QString& name);

private:
    void updateUserBlocks();
    void filter(const QString& query);
    void preview();
    QPointer<ProjectModel> m_project;
    QTreeWidget* m_tree;
    QTreeWidgetItem* m_users;
    QTreeWidgetItem* m_firmware = nullptr;
    QTreeWidgetItem* m_plugins = nullptr;
    QString m_pluginDirectory;
    QFileSystemWatcher m_watcher;
    QStringList m_driverKey;
    QTextBrowser* m_preview;
    QString m_query;
};

class LibraryTextEdit final : public QPlainTextEdit {
    Q_OBJECT
public:
    LibraryTextEdit(ProjectModel* project, PouModel* pou);
    void insertBlock(const QString& name);

signals:
    void declarationsChanged();
    void message(const QString& text);

protected:
    bool canInsertFromMimeData(const QMimeData* source) const override;
    void insertFromMimeData(const QMimeData* source) override;

private:
    QPointer<ProjectModel> m_project;
    PouModel* m_pou;
};
