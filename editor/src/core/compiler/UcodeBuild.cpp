#include "UcodeBuild.h"
#include "../models/ProjectModel.h"
#include "../../comm/PlcProtocol.h"
#include "../../comm/UcodeTarget.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryFile>
#include <QtEndian>

UcodeBuild::Result UcodeBuild::run(const ProjectModel& project, const QJsonObject& config,
                                   const QString& stFile, const QString& buildDir)
{
    *this = {};
    const auto limits = UcodeTarget::fromDriver(config);
    if (!limits.valid()) return InvalidTarget;
    const int di = limits.di, dout = limits.dout;
    image = buildDir + "/plc_program.tzr";
    QString script = QCoreApplication::applicationDirPath() + "/ucode/tizi_ucode.py";
    if (!QFileInfo::exists(script)) script = QString(UCODE_TOOLS_DIR) + "/tizi_ucode.py";
    QProcess compiler;
    QStringList arguments{"-B", script, stFile, "-o", image,
                          "--project=" + project.projectName,
                          "--firmware", QString::fromUtf8(QJsonDocument(config["firmware_blocks"].toObject())
                                                             .toJson(QJsonDocument::Compact)),
                          "--instruction-limit", QString::number(limits.instructionVersion),
                          "--di", QString::number(di), "--do", QString::number(dout),
                          "--image-limit", QString::number(limits.imageBytes),
                          "--state-limit", QString::number(limits.stateBytes)};
    if (config["optimize"].toBool()) arguments << "--optimize";
    QTemporaryFile graphFile;
    if (project.pous.size() == 1) {
        const auto* pou = project.pous.first();
        if ((pou->language == PouLanguage::LD || pou->language == PouLanguage::FBD) && graphFile.open()) {
            const auto xml = pou->graphicalXml.section('\n', 1).toUtf8();
            if (graphFile.write(xml) == xml.size() && graphFile.flush()) {
                graphFile.close();
                arguments << "--graph" << graphFile.fileName();
            }
        }
    }
    if (config["resource_format"].toInt(1) == 2) arguments << "--resource-format" << "2";
    if (limits.partitionBytes)
        arguments << "--partition-bytes" << QString::number(limits.partitionBytes)
                  << "--reserved-bytes" << QString::number(limits.reservedBytes);
    compiler.start("python3", arguments);
    if (!compiler.waitForStarted() || !compiler.waitForFinished(30000) ||
        compiler.exitStatus() != QProcess::NormalExit || compiler.exitCode() != 0) {
        auto detail = QString::fromUtf8(compiler.readAllStandardError()).trimmed();
        diagnostic = detail.isEmpty() ? compiler.errorString() : detail;
        return CompilationFailed;
    }
    QFile file(image);
    data = file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    QFile mapping(buildDir + "/plc_program.map.json");
    map = mapping.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(mapping.readAll()).object() : QJsonObject();
    const auto memory = map["memory"].toObject();
    const int maxImage = limits.imageLimit(), maxState = limits.stateLimit();
    if (map["sha256"].toString().toLatin1() != QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() ||
        data.size() > maxImage || !PlcProtocol::validUcode(data, di, dout) ||
        quint8(data[5]) > limits.instructionVersion || qFromLittleEndian<quint16>(data.constData() + 16) > maxState ||
        memory["image"]["used_bytes"].toInt() != data.size() || memory["image"]["limit_bytes"].toInt() != maxImage ||
        memory["state"]["used_bytes"].toInt() != qFromLittleEndian<quint16>(data.constData() + 16) ||
        memory["state"]["limit_bytes"].toInt() != maxState) {
        return InvalidImage;
    }
    return Success;
}
