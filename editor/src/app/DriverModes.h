#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QComboBox>
#include <QSet>
#include <QStandardPaths>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include "../comm/UcodeTarget.h"

namespace DriverModes {
inline QString installRoot()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/drivers";
}

inline QStringList roots()
{
    return {installRoot(), QCoreApplication::applicationDirPath() + "/drivers", QString(DRIVERS_DIR)};
}

inline QString directory(const QString& driver, const QString& target)
{
    const QString name = !driver.isEmpty() ? driver : target == "Embedded" ? "lpc824"
                         : target == "Mac" ? "macos" : target.toLower();
    if (name.isEmpty() || name.startsWith('.') || name.contains('/') || name.contains('\\')) return {};
    for (const auto& root : roots()) {
        const auto path = QDir(root).filePath(name);
        if (QFileInfo::exists(path + "/driver.json")) return path;
    }
    return {};
}

inline QJsonObject read(const QString& dir)
{
    if (dir.isEmpty()) return {};
    QFile file(dir + "/driver.json");
    return file.open(QFile::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}

inline QJsonObject compiler(const QJsonObject& driver, const QString& mode)
{
    const auto all = driver["compiler"].toObject();
    const auto section = all[mode.toLower()].toObject();
    return section.isEmpty() ? all : section; // Legacy flat driver.
}

inline QStringList supported(const QJsonObject& driver)
{
    const auto modes = driver["mode"];
    const auto declared = modes.isArray() ? modes.toArray() : QJsonArray{modes};
    QStringList result;
    for (const auto& mode : declared) {
        const auto name = mode.toString();
        if ((name == "NCC" || name == "XCODE") && !result.contains(name)) result << name;
    }
    if (declared.contains("UCODE") && UcodeTarget::fromDriver(compiler(driver, "UCODE")).valid())
        result.prepend("UCODE");
    return result;
}

inline void addDrivers(QComboBox& combo)
{
    QSet<QString> seen;
    for (const auto& root : roots()) {
        for (const auto& entry : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const auto id = entry.fileName();
            if (seen.contains(id) || !QFileInfo::exists(entry.filePath() + "/driver.json")) continue;
            seen.insert(id);
            const auto driver = read(entry.filePath());
            const auto modes = supported(driver);
            if (modes.isEmpty()) continue;
            combo.addItem(QString("%1  [%2]").arg(driver["name"].toString(id), modes.join(", ")), id);
        }
    }
}

inline QString preferred(const QJsonObject& driver)
{
    const auto modes = supported(driver);
    const auto config = compiler(driver, "UCODE");
    const auto limits = UcodeTarget::fromDriver(config);
    if (modes.contains("UCODE") && config["max_instruction_version"].toInt() >= int(TZ_PORTABLE_INSTRUCTION_VERSION)
        && limits.imageLimit() >= int(TZ_RESOURCE_MAX_IMAGE) && limits.stateLimit() >= int(TZ_RESOURCE_MAX_STATE))
        return "UCODE";
    if (modes.contains("NCC")) return "NCC";
    if (modes.contains("XCODE")) return "XCODE";
    return modes.value(0);
}
} // namespace DriverModes
