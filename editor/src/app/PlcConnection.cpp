#include "PlcConnection.h"
#include "DriverModes.h"
#include "../core/models/ProjectModel.h"
#include <QCryptographicHash>
#include <QHostAddress>
#include <QRegularExpression>
#include <QSettings>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>

namespace {
const QString profiles = "plc/connections/";
const QString defaults = "plc/projectTargets/";

QString projectKey(const ProjectModel* project)
{
    const auto file = QFileInfo(project->filePath).absoluteFilePath();
    return defaults + QCryptographicHash::hash(file.toUtf8(),QCryptographicHash::Sha256).toHex();
}

QString hostName(const QString& value)
{
    if (value.startsWith('[') && value.endsWith(']') && value.contains(':'))
        return value.mid(1,value.size()-2);
    return value;
}

bool validHost(const QString& value)
{
    const auto host = hostName(value);
    QHostAddress ip;
    if (ip.setAddress(host)) return true;
    static const QRegularExpression numeric("^[0-9.]+$");
    static const QRegularExpression label("^[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?$");
    if (host.size()>253 || numeric.match(host).hasMatch()) return false;
    for (const auto& part : host.split('.'))
        if (!label.match(part).hasMatch()) return false;
    return true;
}
}

QList<PlcConnection> PlcConnection::all()
{
    QSettings settings;
    settings.beginGroup(profiles);
    QList<PlcConnection> result;
    for (const auto& key : settings.childKeys()) {
        const auto data = settings.value(key).toMap();
        if (QUuid(key).isNull() || data.isEmpty()) continue;
        PlcConnection p;
        p.id=key;
        p.name=data.value("name").toString();
        p.driver=data.value("driver").toString();
        p.transport=data.value("transport").toString();
        p.address=data.value("address").toString();
        p.port=data.value("port").toInt();
        p.baud=data.value("baud").toInt();
        p.legacy=data.value("legacy").toBool();
        p.comment=data.value("comment").toString();
        result.append(p);
    }
    std::sort(result.begin(), result.end(), [](const auto& a,const auto& b){
        return a.name.localeAwareCompare(b.name)<0;
    });
    return result;
}

QString PlcConnection::save()
{
    name=name.trimmed();
    address=address.trimmed();
    if (const auto error=validationError(); !error.isEmpty()) return error;
    if (name.isEmpty() || !name.compare("SmartSim", Qt::CaseInsensitive))
        return tr("Enter a PLC name other than SmartSim.");
    for (const auto& p : all())
        if (p.id!=id && !p.name.compare(name,Qt::CaseInsensitive))
            return tr("A PLC named %1 already exists.").arg(name);
    if (id.isEmpty()) id=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSettings settings;
    settings.setValue(profiles+id,QVariantMap{
        {"name",name},{"driver",driver},{"transport",transport},{"address",address},
        {"port",port},{"baud",baud},{"legacy",legacy},{"comment",comment}});
    settings.sync();
    return settings.status()==QSettings::NoError ? QString() : tr("Cannot save PLC connections.");
}

bool PlcConnection::remove() const
{
    if (QUuid(id).isNull()) return false;
    QSettings settings;
    settings.remove(profiles+id);
    settings.beginGroup(defaults);
    for (const auto& key : settings.childKeys())
        if (settings.value(key).toString()==id) settings.remove(key);
    settings.endGroup();
    settings.sync();
    return settings.status()==QSettings::NoError;
}

QString PlcConnection::preferred(const ProjectModel* project)
{
    return project && !project->filePath.isEmpty() ? QSettings().value(projectKey(project)).toString() : QString();
}

void PlcConnection::prefer(const ProjectModel* project, const QString& id)
{
    if (!project || project->filePath.isEmpty()) return;
    if (id.isEmpty()) QSettings().remove(projectKey(project));
    else QSettings().setValue(projectKey(project),id);
}

QString PlcConnection::projectDriver(const ProjectModel* project)
{
    if (!project) return {};
    if (!project->driver.isEmpty()) return project->driver;
    return QFileInfo(DriverModes::directory({},project->targetType)).fileName();
}

QJsonObject PlcConnection::config() const
{
    if (driver.isEmpty() || driver=="." || driver==".." || driver.contains('/') || driver.contains('\\')) return {};
    return DriverModes::read(DriverModes::directory(driver,{}));
}

QStringList PlcConnection::transports(const QJsonObject& config)
{
    const auto comm=config["communication"].toObject();
    QStringList result;
    if (!comm.contains("transports")) return {"tcp","serial"};
    for (const auto& key : comm["transports"].toArray()) {
        auto value=key.toString();
        if ((value=="tcp" || value=="serial") && !result.contains(value)) result << value;
    }
    return result;
}

QList<int> PlcConnection::baudRates(const QJsonObject& config)
{
    const auto comm=config["communication"].toObject();
    QList<int> rates;
    if (!comm.contains("baud_rates")) return {9600,19200,38400,57600,115200,230400,460800,921600};
    for (const auto& value : comm["baud_rates"].toArray()) {
        int rate=value.toInt();
        if (rate>0 && !rates.contains(rate)) rates << rate;
    }
    return rates;
}

QString PlcConnection::validationError(const ProjectModel* project) const
{
    // Connections created before the hardware/transport split stay pinned.
    const auto hardware=project ? projectDriver(project) : driver;
    if (project && !driver.isEmpty() && driver!=hardware)
        return tr("Select %1 and a supported build mode in Resource Properties before connecting.")
            .arg(config()["name"].toString(driver));
    const auto info=driver.isEmpty() && project
        ? DriverModes::read(DriverModes::directory(hardware,project->targetType)) : config();
    const auto modes=DriverModes::supported(info);
    if ((project || !driver.isEmpty()) && modes.isEmpty())
        return tr("Install the target driver for %1 first.").arg(hardware);
    if (project && !modes.contains(project->mode))
        return tr("Select %1 and a supported build mode in Resource Properties before connecting.")
            .arg(info["name"].toString(hardware));
    if (!transports(info).contains(transport)) return tr("Select a communication method supported by the driver.");
    if (transport=="tcp") {
        if (!validHost(address)) return tr("Enter an IP address or host name without a port or URI scheme.");
        if (port<1 || port>65535) return tr("Enter a TCP port from 1 to 65535.");
    } else {
        if (address.isEmpty() || address.contains("://") || address.contains('?') || address.contains('#'))
            return tr("Select or enter a serial port, e.g. COM3 or /dev/ttyUSB0.");
        if (baud<=0 || (!info.isEmpty() && !baudRates(info).contains(baud))) return tr("Select a baud rate supported by the driver.");
    }
    return {};
}

QString PlcConnection::uri(const QString& token) const
{
    QUrl url;
    QUrlQuery query;
    url.setScheme(transport);
    if (transport=="tcp") {
        url.setHost(hostName(address));
        url.setPort(port);
    } else {
        // Opaque serial:COM3 keeps the port's case. Absolute POSIX paths
        // use an empty authority, e.g. serial:///dev/ttyUSB0.
        if (address.startsWith('/')) url.setAuthority("");
        url.setPath(address,QUrl::DecodedMode);
        query.addQueryItem("baud",QString::number(baud));
    }
    if (legacy) query.addQueryItem("protocol","legacy");
    else if (!token.isEmpty()) query.addQueryItem("token",QString::fromLatin1(QUrl::toPercentEncoding(token)));
    url.setQuery(query);
    return url.toString(QUrl::FullyEncoded);
}

QString PlcConnection::displayUri(const QString& uri)
{
    if (uri=="SIM://SmartSim") return uri;
    QUrl url(uri);
    QUrlQuery query(url);
    query.removeAllQueryItems("token");
    url.setQuery(query);
    return url.toDisplayString(QUrl::RemoveUserInfo | QUrl::RemoveFragment);
}

QString PlcConnection::hardware(const QJsonObject& config)
{
    if (config.isEmpty()) return tr("Driver unavailable");
    const auto unknown=tr("Not specified");
    auto capacity=[&](qint64 bytes) {
        if (bytes<=0) return unknown;
        return bytes%1024 ? QString::number(bytes)+" B" : QString::number(bytes/1024)+" KiB";
    };
    auto kb=[&](const QJsonObject& object,const char* key) { return capacity(object[key].toInteger()*1024); };
    const auto map=config["memory_map"].toObject();
    const auto mhz=config["clock_mhz"].toDouble();
    QStringList lines;
    lines << tr("Chip: %1    Architecture: %2    Clock: %3")
        .arg(config["mcu"].toString(unknown),config["arch"].toString(unknown),
             mhz>0 ? QString::number(mhz)+" MHz" : unknown);
    lines << tr("RAM: %1    Flash: %2").arg(kb(config,"ram_total_kb"),kb(config,"flash_total_kb"));
    if (!map.isEmpty()) {
        lines << tr("Runtime flash: %1    Runtime RAM: %2").arg(kb(map,"runtime_flash_size_kb"),kb(map,"runtime_ram_size_kb"));
        lines << tr("PLC program flash: %1    PLC RAM: %2").arg(kb(map,"user_flash_size_kb"),kb(map,"user_ram_size_kb"));
    }
    for (const auto& mode : DriverModes::supported(config)) {
        const auto compiler=DriverModes::compiler(config,mode);
        if (mode=="UCODE") {
            const auto limits=UcodeTarget::fromDriver(compiler);
            lines << tr("UCODE · TiZi    Image limit: %1    State limit: %2")
                .arg(capacity(limits.imageLimit()),capacity(limits.stateLimit()));
            if (limits.partitionBytes)
                lines << tr("Program partition: %1    Reserved: %2")
                    .arg(capacity(limits.partitionBytes),QString::number(limits.reservedBytes)+" B");
        } else {
            const auto post=compiler["post_build"].toObject();
            const auto limit=post["max_size_bytes"].toInteger(compiler["max_image_bytes"].toInteger());
            const auto cc=compiler["cc"].toString(mode=="XCODE" ? "WASI SDK / clang" : unknown);
            lines << tr("%1 · %2    Image limit: %3").arg(mode,cc,capacity(limit));
        }
    }
    return lines.join('\n');
}
