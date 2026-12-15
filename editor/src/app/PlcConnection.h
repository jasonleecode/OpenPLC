#pragma once
#include <QCoreApplication>
#include <QJsonObject>
#include <QList>

class ProjectModel;

// Hardware normally comes from the resource. A non-empty driver pins a
// connection to a specific installed model, including older saved profiles.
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
