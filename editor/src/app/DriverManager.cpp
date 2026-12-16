#include "MainWindow.h"
#include "DriverModes.h"
#include "LibraryPanel.h"
#include "PlcConnection.h"
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVersionNumber>

namespace {
bool validDriver(const QJsonObject& config)
{
    const auto modes = DriverModes::supported(config);
    const auto declared = config["mode"];
    if (config["name"].toString().trimmed().isEmpty() || modes.isEmpty() ||
        modes.size() != (declared.isArray() ? declared.toArray().size() : 1)) return false;
    if (config.contains("version")) {
        static const QRegularExpression version(R"(^[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}$)");
        if (!version.match(config["version"].toString()).hasMatch()) return false;
    }
    if (modes.contains("UCODE")) {
        const auto compiler = DriverModes::compiler(config, "UCODE");
        if (compiler.contains("resource_format") && compiler["resource_format"].toInt() != 1 &&
            compiler["resource_format"].toInt() != 2) return false;
    }
    const auto comm = config["communication"].toObject();
    const auto transports = PlcConnection::transports(config);
    if ((config.contains("communication") && !config["communication"].isObject()) ||
        transports.isEmpty() || (comm.contains("transports") &&
        transports.size() != comm["transports"].toArray().size())) return false;
    if (transports.contains("tcp") && comm.contains("tcp_port") &&
        (comm["tcp_port"].toInt() < 1 || comm["tcp_port"].toInt() > 65535)) return false;
    const auto rates = PlcConnection::baudRates(config);
    if (transports.contains("serial") && (rates.isEmpty() ||
        (comm.contains("baud_rates") && rates.size() != comm["baud_rates"].toArray().size()) ||
        (comm.contains("baud_rate") && !rates.contains(comm["baud_rate"].toInt())))) return false;
    return true;
}

bool managed(const QString& path)
{
    QFile marker(path + "/.tizi-installed");
    return !QFileInfo(path).isSymLink() && marker.open(QIODevice::ReadOnly)
        && marker.read(4096) == QFileInfo(path).fileName().toUtf8();
}
}

bool MainWindow::uninstallDriver(const QString& id, const QString& installBase)
{
    if (id.isEmpty() || id.startsWith('.') || id.contains('/') || id.contains('\\')) return false;
    const auto dir = installBase + "/" + id;
    if (!managed(dir)) return false;
    bool busy = id == PlcConnection::projectDriver(m_project) ||
                (m_connState != PlcConnState::Disconnected && id == m_connectedDriver);
    for (const auto& profile : PlcConnection::all()) busy |= profile.driver == id;
    if (busy) {
        QMessageBox::warning(this, tr("Driver Manager"), tr("This driver is used by the current project or a PLC connection."));
        return false;
    }
    if (QMessageBox::question(this, tr("Driver Manager"), tr("Uninstall %1? A bundled version, if present, will become active.").arg(id),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return false;
    QTemporaryDir archive(installBase+"/.removed-XXXXXX");
    if (!archive.isValid() || !QDir().rename(dir, archive.filePath(id))) {
        QMessageBox::warning(this, tr("Driver Manager"), tr("Cannot move the driver to the backup directory."));
        return false;
    }
    archive.setAutoRemove(false);
    statusBar()->showMessage(tr("Driver backup saved in %1").arg(archive.path()), 8000);
    m_libraryPanel->setProject(m_project);
    emit plcDriverInstalled(id);
    emit plcConnectionsChanged();
    return true;
}

void MainWindow::manageDrivers()
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Driver Manager"));
    auto* layout = new QVBoxLayout(&dialog);
    auto* tree = new QTreeWidget;
    tree->setHeaderLabels({tr("Driver"), tr("Version"), tr("Mode"), tr("Compatibility"), tr("Location")});
    tree->setRootIsDecorated(false);
    tree->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    layout->addWidget(tree);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* install = buttons->addButton(tr("Install or upgrade..."), QDialogButtonBox::ActionRole);
    auto* remove = buttons->addButton(tr("Uninstall"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    auto refresh = [&] {
        tree->clear();
        remove->setEnabled(false);
        QSet<QString> seen;
        for (const auto& root : DriverModes::roots()) {
            for (const auto& dir : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const auto id = dir.fileName();
                const auto path = dir.absoluteFilePath();
                if (seen.contains(id) || !QFileInfo::exists(path+"/driver.json")) continue;
                seen.insert(id);
                const auto config = DriverModes::read(path);
                const auto modes = DriverModes::supported(config);
                const bool valid = validDriver(config);
                QString status = valid ? tr("Valid") : tr("Invalid driver");
                if (valid && m_project && !modes.contains(m_project->mode))
                    status = tr("Unsupported project mode");
                auto* item = new QTreeWidgetItem(tree, {config["name"].toString(id),
                    config["version"].toString(tr("Unversioned")), modes.join(", "), status, path});
                item->setData(0, Qt::UserRole, id);
                item->setData(0, Qt::UserRole+1, root == DriverModes::installRoot() && managed(path));
            }
        }
    };
    connect(tree, &QTreeWidget::currentItemChanged, &dialog, [=](QTreeWidgetItem* item) {
        remove->setEnabled(item && item->data(0, Qt::UserRole+1).toBool());
    });
    connect(install, &QPushButton::clicked, &dialog, [&] { installPlcDriver(); refresh(); });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (tree->currentItem() && uninstallDriver(tree->currentItem()->data(0, Qt::UserRole).toString(), DriverModes::installRoot())) refresh();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    refresh();
    dialog.resize(850, 380);
    dialog.exec();
}

void MainWindow::installPlcDriver()
{
    const auto path=QFileDialog::getOpenFileName(this,tr("Select Driver Package"),{},
        tr("TiZi Driver Packages (*.cab);;All Files (*)"));
    if (!path.isEmpty()) installDriverCab(path,DriverModes::installRoot());
}

// ============================================================
// Driver 安装：解析 TiZi .cab 包并解压到 <appData>/drivers/
// ============================================================
//
// .cab 二进制格式（由 tools/pack_driver.py 生成）：
//   [4B]  Magic  b'TZDR'
//   [1B]  Version (== 1)
//   [4B]  Manifest JSON 长度 (uint32 LE)
//   [N]   Manifest JSON (UTF-8)
//   [4B]  文件数量 (uint32 LE)
//   对每个文件：
//     [2B]  相对路径长度 (uint16 LE)
//     [N]   相对路径 (UTF-8, '/' 分隔)
//     [4B]  数据长度 (uint32 LE)
//     [N]   文件内容
//
void MainWindow::installDriverCab(const QString& cabPath, const QString& installBase)
{
    // ── 打开文件 ──────────────────────────────────────────────
    QFile f(cabPath);
    if (!f.open(QFile::ReadOnly)) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Cannot open file:\n") + cabPath);
        return;
    }

    QDataStream ds(&f);
    ds.setByteOrder(QDataStream::LittleEndian);

    // ── 校验 Magic ────────────────────────────────────────────
    char magic[4] = {};
    if (ds.readRawData(magic, 4) != 4 || QByteArray(magic, 4) != "TZDR") {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Not a valid TiZi driver package.\n(Bad magic bytes)"));
        return;
    }

    // ── 校验版本 ──────────────────────────────────────────────
    quint8 version = 0;
    ds >> version;
    if (version != 1) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Unsupported package version: %1\n"
                    "Please update TiZi to install this driver.").arg(version));
        return;
    }

    // ── 读取 Manifest JSON ────────────────────────────────────
    quint32 manifestLen = 0;
    ds >> manifestLen;
    auto invalid = [this] { QMessageBox::critical(this, tr("Driver Install"), tr("Invalid or incomplete driver package.")); };
    if (!manifestLen || manifestLen > 4 * 1024 * 1024 || f.size() > 512 * 1024 * 1024) return invalid();
    QByteArray manifestBytes(static_cast<int>(manifestLen), '\0');
    if (ds.readRawData(manifestBytes.data(), static_cast<int>(manifestLen))
            != static_cast<int>(manifestLen)) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (manifest read error)."));
        return;
    }
    QJsonParseError jerr;
    QJsonDocument manifestDoc = QJsonDocument::fromJson(manifestBytes, &jerr);
    if (manifestDoc.isNull()) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (bad manifest JSON):\n") + jerr.errorString());
        return;
    }
    const QJsonObject manifest  = manifestDoc.object();
    const QString dirName       = manifest["dir_name"].toString();
    const QString driverName    = manifest["name"].toString();
    const QString description   = manifest["description"].toString();

    // mode 可能是字符串或数组，统一转为可读字符串
    QString modeStr;
    if (manifest["mode"].isArray())
        modeStr = QString::fromUtf8(
            QJsonDocument(manifest["mode"].toArray())
            .toJson(QJsonDocument::Compact));
    else
        modeStr = manifest["mode"].toString();

    if (!QRegularExpression("^[A-Za-z0-9_-][A-Za-z0-9_.-]*$").match(dirName).hasMatch() || dirName.endsWith('.')) {
        QMessageBox::critical(this, tr("Driver Install"),
            tr("Corrupted package (missing dir_name in manifest)."));
        return;
    }

    // ── 读取文件数量 ──────────────────────────────────────────
    quint32 fileCount = 0;
    ds >> fileCount;
    const auto hashes = manifest["sha256"].toObject();
    if (!fileCount || fileCount > 32768 || (manifest.contains("sha256") && hashes.size() != fileCount))
        return invalid();

    // ── 确认安装路径 ──────────────────────────────────────────
    const QString installDir  = installBase + "/" + dirName;

    QString confirmMsg =
        tr("Install driver:\n\n"
                "  Name:  %1\n"
                "  Mode:  %2\n"
                "  Files: %3\n\n"
                "Install to:\n  %4\n\n"
                "Continue?")
        .arg(driverName, modeStr)
        .arg(fileCount)
        .arg(installDir);

    if (!description.isEmpty())
        confirmMsg.prepend(description + "\n\n");

    const auto previous = DriverModes::read(QFileInfo::exists(installDir+"/driver.json")
                                            ? installDir : DriverModes::directory(dirName, {}));
    const auto oldVersion = previous["version"].toString();
    const auto newVersion = manifest["driver_version"].toString();
    if (!newVersion.isEmpty())
        confirmMsg.prepend(tr("Version %1 → %2").arg(oldVersion.isEmpty() ? tr("Unversioned") : oldVersion, newVersion)+"\n");
    const auto btn = QMessageBox::question(this, tr("Install Driver"), confirmMsg);
    if (btn != QMessageBox::Yes)
        return;

    // ── 解压文件 ──────────────────────────────────────────────
    if (!QDir().mkpath(installBase) || QFileInfo(installDir).isSymLink()) return invalid();
    QTemporaryDir staging(installBase + "/.install-XXXXXX");
    if (!staging.isValid()) return invalid();
    const auto incoming = staging.filePath("incoming");
    const auto backup = staging.filePath("backup");
    QSet<QString> names;
    int extracted = 0;
    for (quint32 i = 0; i < fileCount; ++i) {
        quint16 pathLen = 0;
        ds >> pathLen;
        if (!pathLen || pathLen > 4096) return invalid();
        auto raw = f.read(pathLen);
        const auto path = QString::fromUtf8(raw);
        if (raw.size() != pathLen || path.toUtf8() != raw || path.contains(QChar::Null) ||
            path.contains('\\') || path.contains(':') || path.startsWith('/') ||
            names.contains(path.toCaseFolded())) return invalid();
        for (const auto& part : path.split('/'))
            if (part.isEmpty() || part.startsWith('.') || part.endsWith('.') || part.endsWith(' ')) return invalid();
        names.insert(path.toCaseFolded());
        quint32 size = 0;
        ds >> size;
        if (ds.status() != QDataStream::Ok || size > f.bytesAvailable() || size > 128 * 1024 * 1024) return invalid();
        auto data = f.read(size);
        if (data.size() != size || (!hashes.isEmpty() &&
            QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != hashes[path].toString().toLatin1()))
            return invalid();
        if (path == "driver.json" && QJsonDocument::fromJson(data).object().isEmpty()) return invalid();
        QFile out(incoming + "/" + path);
        if (!QDir().mkpath(QFileInfo(out).absolutePath()) || !out.open(QFile::NewOnly | QFile::WriteOnly) ||
            out.write(data) != size || !out.flush()) return invalid();
        ++extracted;
    }
    if (!f.atEnd() || !QFileInfo(incoming + "/driver.json").isFile()) return invalid();
    QDir dir;
    const bool existed = dir.exists(installDir);
    const auto config = DriverModes::read(incoming);
    const auto versionText = config["version"].toString();
    if (!validDriver(config) || (manifest.contains("driver_version") && newVersion != versionText) ||
        (manifest.contains("mode") && manifest["mode"] != config["mode"]) ||
        (config.contains("id") && config["id"].toString() != dirName) ||
        (existed && !managed(installDir))) return invalid();
    if (!oldVersion.isEmpty() && (versionText.isEmpty() ||
        QVersionNumber::fromString(versionText) < QVersionNumber::fromString(oldVersion))) {
        QMessageBox::warning(this, tr("Driver Install"), tr("Cannot downgrade driver %1.").arg(dirName));
        return;
    }
    const bool current = dirName == PlcConnection::projectDriver(m_project);
    bool conflict = (m_connState != PlcConnState::Disconnected && (current || dirName == m_connectedDriver)) ||
        (current && m_project && !DriverModes::supported(config).contains(m_project->mode));
    for (const auto& profile : PlcConnection::all()) {
        if (profile.driver != dirName) continue;
        conflict |= !PlcConnection::transports(config).contains(profile.transport) ||
                    (profile.transport == "serial" && !PlcConnection::baudRates(config).contains(profile.baud));
    }
    if (conflict) {
        QMessageBox::warning(this, tr("Driver Install"), tr("Disconnect the PLC and check project mode and saved connection settings."));
        return;
    }
    QFile marker(incoming+"/.tizi-installed");
    if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        marker.write(dirName.toUtf8()) != dirName.toUtf8().size() || !marker.flush()) return invalid();
    marker.close();
    if (existed && !dir.rename(installDir, backup)) return invalid();
    if (!dir.rename(incoming, installDir)) {
        if (existed && !dir.rename(backup, installDir)) {
            staging.setAutoRemove(false);
            QMessageBox::critical(this, tr("Driver Install"), tr("Restore the previous driver from %1.").arg(backup));
            return;
        }
        return invalid();
    }
    if (current) invalidateBuild();
    m_libraryPanel->setProject(m_project);

    emit plcDriverInstalled(dirName);
    emit plcConnectionsChanged();
    // ── 安装成功 ──────────────────────────────────────────────
    m_consoleEdit->appendPlainText(
        tr("[ Driver ] Installed \"%1\"  →  %2  (%3 files)")
        .arg(driverName, installDir).arg(extracted));
    m_consoleTabs->setCurrentWidget(m_consoleEdit);
    statusBar()->showMessage(
        tr("Driver \"%1\" installed.").arg(driverName), 4000);

    QMessageBox::information(this, tr("Driver Install"),
        tr("Driver \"%1\" installed successfully.\n\n"
                "Location: %2\n"
                "Files: %3")
        .arg(driverName, installDir).arg(extracted));
}
