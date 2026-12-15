#pragma once

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QRegularExpression>
#include "../models/ProjectModel.h"

// Keep the output address stable across reopen/rename of the display name.
// Only files produced by a successful build belong to the editor.
namespace BuildOutput {
inline QString directory(const ProjectModel& project)
{
    if (project.filePath.isEmpty() ||
        (project.mode != "UCODE" && project.mode != "NCC" && project.mode != "XCODE"))
        return {};
    const QFileInfo source(project.filePath);
    const QString path = source.canonicalFilePath().isEmpty() ? source.absoluteFilePath() : source.canonicalFilePath();
    QString name = QFileInfo(path).completeBaseName().left(48);
    for (auto& c : name)
        if (!c.isLetterOrNumber()) c = '_';
    name += "-" + QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);

    QString dir = QCoreApplication::applicationDirPath();
    for (const auto& component : QStringList{"output", name, project.mode, "out_c"}) {
        const QFileInfo info(dir + "/" + component);
        if (info.isSymLink() || (info.exists() && !info.isDir())) return {};
        if (component != "out_c") dir = info.filePath();
    }
    return dir;
}

inline bool localName(const QString& name)
{
    return !name.isEmpty() && name != "." && name != ".." && !name.contains('/')
           && !name.contains('\\') && !name.contains(':') && !name.contains(QChar::Null);
}

inline QString inventory(const QString& dir) { return dir + "/.tizi-outputs.json"; }

// Reject malformed entries before deleting anything. Never follow a directory
// link or recursively delete a directory which may contain user files.
inline bool clean(const QString& dir)
{
    if (dir.isEmpty()) return false;
    QFile index(inventory(dir));
    if (QFileInfo(index).isSymLink()) return false;
    if (!index.exists())
        return !QFileInfo::exists(dir + "/project.st") && !QFileInfo::exists(dir + "/plc_program.tzr")
               && !QFileInfo::exists(dir + "/plc_program.map.json");
    if (!index.open(QIODevice::ReadOnly)) return false;
    const auto doc = QJsonDocument::fromJson(index.readAll());
    index.close();
    if (!doc.isArray() || !doc.array().contains("project.st")) return false;
    if (dir.endsWith("/UCODE") && (!doc.array().contains("plc_program.tzr") ||
        !doc.array().contains("plc_program.map.json") || doc.array().size() < 3 || doc.array().size() > 4)) return false;
    if (dir.endsWith("/UCODE") && doc.array().size() == 4) {
        static const QRegularExpression symbols("^[a-f0-9]{64}[.]tzsym$");
        bool found = false;
        for (const auto& item : doc.array()) found |= symbols.match(item.toString()).hasMatch();
        if (!found) return false;
    }
    QStringList paths;
    for (const auto& entry : doc.array()) {
        const auto relative = entry.toString();
        if (!localName(relative.startsWith("out_c/") ? relative.mid(6) : relative)) return false;
        const QFileInfo file(dir + "/" + relative);
        if (file.isSymLink() || (file.exists() && !file.isFile())) return false;
        if (file.exists()) paths << file.filePath();
    }
    for (const auto& path : paths)
        if (!QFile::remove(path)) return false;
    QDir(dir).rmdir("out_c"); // Only if empty.
    return index.remove();
}

// The compiler writes to a private temporary directory. Record its exact file
// list (including driver-defined output names) and publish the image last.
inline bool publish(const QString& dir, const QString& staging, const QString& image)
{
    QStringList files;
    for (const auto& prefix : QStringList{"", "out_c/"}) {
        QDir source(staging + "/" + prefix);
        if (!source.exists()) continue;
        if (!QDir().mkpath(dir + "/" + prefix)) return false;
        for (const auto& file : source.entryInfoList(QDir::Files | QDir::Hidden)) {
            const auto relative = prefix + file.fileName();
            const QFileInfo dest(dir + "/" + relative);
            if (!localName(file.fileName()) || file.isSymLink() || dest.exists() || dest.isSymLink()
                || dest.filePath() == inventory(dir)) return false;
            files << relative;
        }
    }
    if (!files.contains("project.st") || !files.removeOne(image)) return false;
    files << image;
    QSaveFile index(inventory(dir));
    const auto bytes = QJsonDocument(QJsonArray::fromStringList(files)).toJson();
    if (!index.open(QIODevice::WriteOnly) || index.write(bytes) != bytes.size() || !index.commit()) return false;
    for (const auto& file : files)
        if (!QFile::rename(staging + "/" + file, dir + "/" + file)) return false;
    return true;
}
} // namespace BuildOutput
