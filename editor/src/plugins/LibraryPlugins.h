#pragma once
#include <QFileSystemWatcher>
#include <QMap>
#include <QStringList>

namespace LibraryPlugins {
QString defaultDirectory();
QMap<QString, QStringList> load(const QString& directory, QFileSystemWatcher& watcher);
}
