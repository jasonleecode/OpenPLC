#pragma once
#include <QJsonObject>

// Offline driver budgets. The connected PLC is checked independently on download.
struct UcodeTarget {
    int di = 8, dout = 8;
    int imageBytes = 4096, stateBytes = 134, instructionVersion = 255;

    int partitionBytes = 0, reservedBytes = 0;

    int imageLimit() const
    {
        const int limit = qMin(imageBytes, 4096);
        return partitionBytes > 0 ? qMin(limit, partitionBytes - reservedBytes) : limit;
    }

    int stateLimit() const { return qMin(stateBytes, 134); }

    static UcodeTarget fromDriver(const QJsonObject& config)
    {
        const int partition = config["partition_bytes"].toInt();
        return {config["di_count"].toInt(-1), config["do_count"].toInt(-1),
                config["max_image_bytes"].toInt(), config["max_state_bytes"].toInt(),
                config.contains("max_instruction_version") ? config["max_instruction_version"].toInt() : 255,
                config.contains("partition_bytes") && partition <= 0 ? -1 : partition,
                config.contains("reserved_bytes") ? config["reserved_bytes"].toInt(-1) : 0};
    }

    bool valid() const
    {
        return di >= 0 && di <= 8 && dout >= 0 && dout <= 8 && imageBytes > 0 && stateBytes > 0 &&
               instructionVersion >= 1 && instructionVersion <= 255 && reservedBytes >= 0 &&
               ((partitionBytes == 0 && reservedBytes == 0) || partitionBytes > reservedBytes);
    }
};
