#pragma once
#include "DriverModes.h"
#include "../core/models/BlockLibrary.h"

namespace FirmwareBlocks {
inline QList<BlockLibrary::Definition> available(const ProjectModel* project)
{
    QList<BlockLibrary::Definition> result;
    if (!project || project->mode != "UCODE") return result;
    const auto driver = DriverModes::read(DriverModes::directory(project->driver, project->targetType));
    if (!DriverModes::supported(driver).contains("UCODE")) return result;
    const auto compiler = DriverModes::compiler(driver, "UCODE");
    if (compiler["max_instruction_version"].toInt() < 17) return result;
    const auto blocks = compiler["firmware_blocks"].toObject();
    for (const auto& d : BlockLibrary::firmware()) {
        QJsonObject expected{{"id", d.firmwareId}, {"version", d.abi},
            {"inputs", QJsonArray::fromStringList(d.types(true, d.inputs))},
            {"output", d.outputTypes.value("Q")}, {"state_bytes", d.stateBytes}};
        if (d.signatureRevision) {
            if (compiler["max_instruction_version"].toInt() < 18) continue;
            QJsonObject inputs, outputs;
            for (const auto& pin : d.inputs) inputs[pin] = d.inputTypes[pin];
            for (const auto& pin : d.outputs) outputs[pin] = d.outputTypes[pin];
            expected.remove("output");
            expected["revision"] = d.signatureRevision;
            expected["inputs"] = inputs;
            expected["outputs"] = outputs;
        }
        if (blocks[d.name].toObject() == expected) result << d;
    }
    return result;
}

inline bool supports(const ProjectModel* project, const BlockLibrary::Definition& def)
{
    if (!def.firmwareId) return true;
    for (const auto& d : available(project)) if (d.name == def.name) return true;
    return false;
}
}
