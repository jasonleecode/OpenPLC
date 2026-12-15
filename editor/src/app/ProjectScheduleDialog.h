#pragma once
#include <QDialog>
#include <QDomDocument>
#include <QMap>

class ProjectModel;
class QTreeWidget;
class QTreeWidgetItem;
class QLabel;

class ProjectScheduleDialog final : public QDialog {
    Q_OBJECT
public:
    explicit ProjectScheduleDialog(ProjectModel* project, QWidget* parent = nullptr);
    void accept() override;

private:
    ProjectModel* project;
    QDomDocument draft;
    QTreeWidget* tree;
    QLabel* error;
    QStringList programs;
    QMap<QTreeWidgetItem*, QDomElement> elements;
    QTreeWidgetItem* addRow(QTreeWidgetItem* parent, QDomElement element);
    void add(const QString& tag);
    qint64 baseMs = 0;
    void moveSelected(int direction);
    void removeSelected();
    QString validate(QTreeWidgetItem* parent);
};
