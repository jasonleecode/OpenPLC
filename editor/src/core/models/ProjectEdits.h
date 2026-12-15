#pragma once
#include "ProjectModel.h"
#include <QCoreApplication>

// Stage edits independently of the live tabs. A parse error or a cancelled
// preview never partially updates the project.
class ProjectEdits {
    Q_DECLARE_TR_FUNCTIONS(ProjectEdits)
public:
    struct Hit {
        PouModel* pou;
        QString field, preview;
        int row, column, node, position, length;
        bool declaration;
    };
    explicit ProjectEdits(ProjectModel& project);
    QList<Hit> find(const QString& text, bool matchCase, bool wholeWord,
                    const QString* replacement = nullptr);
    // Empty variable denotes the POU itself.
    void rename(PouModel* owner, const QString& variable, const QString& name);
    QByteArray csv() const;
    int importCsv(const QByteArray& bytes);
    void apply();
private:
    ProjectModel& project;
    QList<PouModel> units;
    QDomDocument schedule, types;
};
