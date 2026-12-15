#pragma once
#include <QCoreApplication>
#include <QJsonObject>
#include <QList>

class ProjectModel;

// A local connection references a driver by its installed directory ID. Read
// hardware and compilation limits from that driver, never from the connection.
struct PlcConnection {
    Q_DECLARE_TR_FUNCTIONS(PlcConnection)
public:
    QString id, name, driver, transport, address;
    int port = 6699;
    int baud = 115200;
    bool legacy = false;
    QString comment;

    static QList<PlcConnection> all();
    static QString preferred(const ProjectModel* project);
    static void prefer(const ProjectModel* project, const QString& id);
    static QString projectDriver(const ProjectModel* project);
    static QString hardware(const QJsonObject& config);
    static QStringList transports(const QJsonObject& config);
    static QList<int> baudRates(const QJsonObject& config);
    static QString displayUri(const QString& uri);
    QJsonObject config() const;
    QString validationError(const ProjectModel* project = nullptr) const;
    QString uri(const QString& token = {}) const;
    QString save();
    bool remove() const;
};
