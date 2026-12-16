#pragma once
#include <QJsonObject>
class ProjectModel;

struct UcodeBuild {
    enum Result { Success, InvalidTarget, CompilationFailed, InvalidImage };
    QString image, diagnostic;
    QByteArray data;
    QJsonObject map;
    Result run(const ProjectModel& project, const QJsonObject& config,
               const QString& stFile, const QString& buildDir);
};
