#include "LibraryPlugins.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

QString LibraryPlugins::defaultDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/plugins/library";
}

// Declarative plugins only. Resolve names against the active block registry in
// the panel so a catalog cannot override a pin type or bypass driver checks.
QMap<QString, QStringList> LibraryPlugins::load(const QString& directory, QFileSystemWatcher& watcher)
{
    QMap<QString, QStringList> result;
    if (directory.isEmpty() || !QDir().mkpath(directory)) return result;
    watcher.addPath(directory);
    const auto files = QDir(directory).entryInfoList({"*.json"}, QDir::Files | QDir::NoSymLinks, QDir::Name);
    for (const auto& info : files.mid(0, 128)) {
        QFile file(info.filePath());
        watcher.addPath(info.filePath());
        if (info.size() > 65536 || !file.open(QIODevice::ReadOnly)) continue;
        const auto object = QJsonDocument::fromJson(file.read(65537)).object();
        const auto name = object["name"].toString().trimmed();
        const auto blocks = object["blocks"].toArray();
        if (object["api"].toInt() != 1 || name.isEmpty() || name.size() > 80 ||
            result.contains(name) || blocks.size() > 256) continue;
        QStringList entries;
        for (const auto& block : blocks) {
            const auto symbol = block.toString().trimmed().toUpper();
            if (!symbol.isEmpty() && !entries.contains(symbol)) entries << symbol;
        }
        if (!entries.isEmpty()) result.insert(name, entries);
    }
    return result;
}
