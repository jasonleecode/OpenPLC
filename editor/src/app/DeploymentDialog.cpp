#include "../comm/DownloadDialog.h"
#include "MainWindow.h"
#include "ProjectManager.h"
#include "DriverModes.h"
#include "PlcConnection.h"
#include "../comm/DeviceDebugSession.h"
#include "../comm/PlcProtocol.h"
#include "../core/compiler/DebugSymbols.h"
#include "../sim/smartsim.h"
#include <QAction>
#include <QCryptographicHash>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStatusBar>
#include <QTabWidget>
#include <QUrlQuery>

#include "../../../runtime/include/tizi_wire.h"
#include <QCheckBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

namespace {
const uint8_t* bytes(const QByteArray& data)
{
    return reinterpret_cast<const uint8_t*>(data.constData());
}
QByteArray word(quint32 value)
{
    uint8_t data[4];
    tz_p32(data, value);
    return QByteArray(reinterpret_cast<const char*>(data), 4);
}
QByteArray sha(const QByteArray& data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}
QByteArray bundle(const QByteArray& image, const QJsonObject& map, const QByteArray& source)
{
    auto migration = map["migration"].toObject();
    auto project = QByteArray::fromHex(migration["project"].toString().toLatin1());
    auto rows = QByteArray::fromHex(migration["rows"].toString().toLatin1());
    if (image.isEmpty() || project.size()!=16 || rows.size()%18 || sha(image).toHex()!=map["sha256"].toString().toLatin1())
        return {};
    auto data = "TZDP" + word(image.size()) + word(rows.size()/18) + word(source.size()) + project + image + rows + source;
    return data + word(tz_crc(bytes(data), data.size()));
}
bool split(const QByteArray& data, QByteArray& image, QByteArray& project)
{
    if (data.size() > TZ_DEPLOY_LIMIT) return false;
    if (data.startsWith("TZRS")) {
        image = data;
        project.clear();
    } else {
        if (data.size()<36 || !data.startsWith("TZDP")) return false;
        const auto p = bytes(data);
        const auto size = tz_u32(p+4), rows = tz_u32(p+8), length = tz_u32(p+12);
        if (rows>4096 || 36LL+size+18LL*rows+length!=data.size() ||
            tz_crc(p, data.size()-4)!=tz_u32(p+data.size()-4)) return false;
        image = data.mid(32, size);
        project = data.mid(data.size()-4-length, length);
    }
    TzResource vm{};
    uint8_t state[TZ_RESOURCE_MAX_STATE];
    return tz_resource_load(&vm, bytes(image), image.size(), 4, 4, state, sizeof state) == TZ_RES_OK;
}

class DeploymentDialog final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(DeploymentDialog)
    enum Job { Refresh, Backup, Upload, Source, Restore, Install, Change, Rollback };
    DeviceDebugSession* device;
    QByteArray build, project, data, digest;
    QJsonObject map;
    QLabel *scan, *storage, *message;
    QCheckBox *include;
    QProgressBar *progress;
    QPlainTextEdit *history;
    QWidget* actions;
    Job job = Refresh;
    int expected = 0, offset = 0, total = 0, page = 0;
    bool active = false;
public:
    bool switched = false;
    DeploymentDialog(QWidget* parent, DeviceDebugSession* session, const QByteArray& image,
                     const QJsonObject& metadata, const QByteArray& source)
        : QDialog(parent), device(session), build(image), project(source), map(metadata)
    {
        setWindowTitle(tr("UCODE deployment and diagnostics"));
        resize(660, 490);
        auto* layout = new QVBoxLayout(this);
        scan = new QLabel;
        storage = new QLabel;
        storage->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(scan);
        layout->addWidget(storage);
        actions = new QWidget;
        auto* grid = new QGridLayout(actions);
        grid->setContentsMargins(0, 0, 0, 0);
        include = new QCheckBox(tr("Include saved project source (readable by connected clients)"));
        include->setEnabled(!project.isEmpty());
        grid->addWidget(include, 0, 0, 1, 3);
        auto button = [&](Job j, const QString& label, int row, int column) {
            auto* b = new QPushButton(label);
            b->setObjectName("deploy" + QString::number(j));
            grid->addWidget(b, row, column);
            connect(b, &QPushButton::clicked, this, [this, j] { start(j); });
            return b;
        };
        button(Install, tr("Deploy and stop"), 1, 0)->setEnabled(!build.isEmpty());
        button(Change, tr("Online change"), 1, 1)->setEnabled(!build.isEmpty());
        button(Rollback, tr("Roll back"), 1, 2);
        button(Upload, tr("Upload image…"), 2, 0);
        button(Source, tr("Recover source…"), 2, 1);
        button(Backup, tr("Save backup…"), 2, 2);
        button(Restore, tr("Restore backup…"), 3, 0);
        button(Refresh, tr("Refresh"), 3, 1);
        auto* stop = new QPushButton(tr("Stop PLC"));
        connect(stop, &QPushButton::clicked, this, [this] { device->control("stop"); });
        grid->addWidget(stop, 3, 2);
        layout->addWidget(actions);
        progress = new QProgressBar;
        layout->addWidget(progress);
        message = new QLabel;
        message->setWordWrap(true);
        message->setTextFormat(Qt::PlainText);
        layout->addWidget(message);
        layout->addWidget(new QLabel(tr("Fault history (newest first)")));
        history = new QPlainTextEdit;
        history->setReadOnly(true);
        layout->addWidget(history);
        connect(device, &DeviceDebugSession::scanStatus, this,
            [this](quint8 state, quint64 tick, quint32 period, quint32 us, quint32 late) {
                const QStringList states{tr("Stopped"),tr("Running"),tr("Paused"),tr("Fault"),tr("Empty"),tr("Downloading")};
                scan->setText(tr("%1 · scan %2 · period %3 ms · last %4 µs · overruns %5")
                              .arg(states.value(state)).arg(tick).arg(period).arg(us).arg(late));
            });
        connect(device, &DeviceDebugSession::connectionChanged, this, [this](bool online) {
            if (!online) { finish(tr("Disconnected. Repeat the same transfer to resume.")); actions->setEnabled(false); }
        });
        connect(device, &DeviceDebugSession::deploymentReply, this, &DeploymentDialog::reply);
        start(Refresh);
    }
    void reject() override
    {
        if (expected != TZ_DEPLOY_COMMIT && expected != TZ_DEPLOY_ROLLBACK) QDialog::reject();
    }
private:
    void request(int cmd, const QByteArray& payload)
    {
        expected = cmd;
        device->deploymentRequest(cmd, payload);
    }
    void finish(const QString& text)
    {
        message->setText(text);
        expected = 0;
        actions->setEnabled(true);
    }
    void start(Job j)
    {
        job = j;
        active = false;
        actions->setEnabled(false);
        progress->setRange(0, 1);
        progress->setValue(0);
        message->clear();
        if (j == Refresh || j == Backup || j == Upload || j == Source || j == Rollback) {
            request(TZ_DEPLOY_INFO, QByteArray(1, j == Rollback));
            return;
        }
        if (j == Restore) {
            QFile f(QFileDialog::getOpenFileName(this, tr("Restore backup…"), {}, "UCODE (*.tzdp *.tzr)"));
            QByteArray image, source;
            if (f.fileName().isEmpty()) return finish({});
            if (!f.open(QIODevice::ReadOnly) || !split(data=f.read(TZ_DEPLOY_LIMIT+1), image, source))
                return finish(tr("Invalid backup or incompatible image."));
            if (data.startsWith("TZRS")) {
                // No symbol identities are available for a bare resource.
                data = "TZDP" + word(image.size()) + word(0) + word(0) + sha(image).left(16) + image;
                data += word(tz_crc(bytes(data), data.size()));
            }
        } else {
            data = bundle(build, map, include->isChecked() ? project : QByteArray());
        }
        if (data.isEmpty() || data.size()>TZ_DEPLOY_LIMIT)
            return finish(tr("Rebuild the project and check the 2 MiB package limit."));
        const auto warning = j == Change
            ? tr("Replace the running program? Matching variables are migrated. New variables, internal block state, forces and breakpoints are reset.")
            : tr("Replace the active program and stop the PLC?");
        if (QMessageBox::question(this, windowTitle(), warning, QMessageBox::Yes|QMessageBox::No, QMessageBox::No)
            != QMessageBox::Yes) return finish({});
        digest = sha(data);
        progress->setRange(0, data.size());
        request(TZ_DEPLOY_BEGIN, word(data.size())+digest);
    }
    void save()
    {
        QByteArray image, source;
        if (sha(data)!=digest || !split(data, image, source)) return finish(tr("Invalid backup or incompatible image."));
        if (job == Source && source.isEmpty()) return finish(tr("This version has no project source."));
        auto path = QFileDialog::getSaveFileName(this, windowTitle(), job == Upload ? "plc_program.tzr" :
            job == Source ? (source.contains("<TiZiProject") ? "recovered.tizi" : "recovered.xml") :
            data.startsWith("TZDP") ? "backup.tzdp" : "backup.tzr");
        if (path.isEmpty()) return finish({});
        QSaveFile f(path);
        const auto& payload = job == Upload ? image : job == Source ? source : data;
        if (!f.open(QIODevice::WriteOnly) || f.write(payload)!=payload.size() || !f.commit()) return finish(f.errorString());
        finish(tr("Saved %1").arg(path));
    }
    void reply(quint8 cmd, const QByteArray& result, const QString& error)
    {
        if (cmd != expected) return;
        expected = 0;
        if (!error.isEmpty()) return finish(error);
        const auto p = bytes(result);
        const auto invalid = tr("Invalid deployment response.");
        if (cmd == TZ_DEPLOY_INFO) {
            if (result.size()!=77) return finish(invalid);
            total = tz_u32(p);
            digest = result.mid(16, 32);
            if (total < 0 || total > int(TZ_DEPLOY_LIMIT)) return finish(invalid);
            if (job == Refresh) {
                if (!active) {
                    storage->setText(tr("Image %1/%2 B · state %3/%4 B · source %5 B\nActive %6")
                        .arg(tz_u32(p+4)).arg(tz_u32(p+69)).arg(tz_u32(p+12)).arg(tz_u32(p+73))
                        .arg(tz_u32(p+8)).arg(total ? QString(digest.toHex().left(16)) : "—"));
                    active = true;
                    return request(TZ_DEPLOY_INFO, QByteArray(1, 1));
                }
                active = false;
                storage->setText(storage->text()+tr(" · previous %1").arg(total ? QString(digest.toHex().left(16)) : "—"));
                page = 0;
                history->clear();
                return request(TZ_DEPLOY_HISTORY, QByteArray(1, 0));
            }
            if (!total) return finish(tr("No UCODE image in this slot."));
            if (job == Rollback) {
                if (p[48]==TZ_RUNNING) return finish(tr("Stop the PLC before rolling back."));
                if (QMessageBox::question(this, windowTitle(), tr("Activate previous version %1?")
                    .arg(QString(digest.toHex().left(16))), QMessageBox::Yes|QMessageBox::No, QMessageBox::No)
                    != QMessageBox::Yes) return finish({});
                return request(TZ_DEPLOY_ROLLBACK, digest);
            }
            progress->setRange(0,total);
            data.clear();
            return request(TZ_DEPLOY_READ, QByteArray(1,0)+word(0));
        }
        if (cmd == TZ_DEPLOY_HISTORY) {
            if (result.size()%56 || result.size()>224) return finish(invalid);
            for (int i=0; i<result.size(); i+=56) {
                const auto *entry = p+i;
                history->appendPlainText(tr("%1 · scan %2 · fault %3 · PC %4 · %5")
                    .arg(QDateTime::fromSecsSinceEpoch(tz_u64(entry)).toString(Qt::ISODate))
                    .arg(tz_u64(entry+8)).arg(entry[24]).arg(tz_u16(entry+25))
                    .arg(QString(result.mid(i+32,8).toHex())));
            }
            if (result.size()==224 && ++page<4) return request(TZ_DEPLOY_HISTORY, QByteArray(1,page));
            return finish(build.isEmpty() ? tr("Build a saved UCODE project to deploy changes.") : QString());
        }
        if (cmd == TZ_DEPLOY_READ) {
            if (result.isEmpty() || data.size()+result.size()>total) return finish(invalid);
            data += result;
            progress->setValue(data.size());
            if (data.size()==total) return save();
            return request(TZ_DEPLOY_READ, QByteArray(1,0)+word(data.size()));
        }
        if (cmd == TZ_DEPLOY_BEGIN || cmd == TZ_DEPLOY_WRITE) {
            if (cmd == TZ_DEPLOY_BEGIN) {
                if (result.size()!=4 || tz_u32(p)>quint32(data.size())) return finish(invalid);
                offset = tz_u32(p);
            }
            progress->setValue(offset);
            if (offset == data.size()) return request(TZ_DEPLOY_COMMIT, QByteArray(1, job==Change)+digest);
            auto chunk = word(offset)+data.mid(offset,256);
            offset += chunk.size()-4;
            return request(TZ_DEPLOY_WRITE, chunk);
        }
        if (cmd == TZ_DEPLOY_COMMIT || cmd == TZ_DEPLOY_ROLLBACK) {
            switched = true;
            accept();
        }
    }
};
}

void MainWindow::openDeployment()
{
    const auto image = currentUcodeImage();
    if (m_plcUri == "SIM://SmartSim" && m_smartSimWindow) {
        if (QMessageBox::question(this, tr("Online change"), tr("Migrate matching variables to the new SmartSim program?"),
            QMessageBox::Yes|QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (image.isEmpty() || !m_smartSimWindow->onlineChange(image, m_lastUcodeMap))
            QMessageBox::warning(this, tr("Online change"), tr("Build the same project and finish the current scan first."));
        return;
    }
    if (!m_deviceDebug->isConnected()) {
        QMessageBox::information(this, tr("Not Connected"), tr("Please connect to a PLC first."));
        return;
    }
    if (!checkConnectedTarget()) return;
    QByteArray source;
    if (!image.isEmpty() && m_project) {
        QFile file(m_project->filePath);
        if (file.open(QIODevice::ReadOnly) && file.size() <= TZ_DEPLOY_LIMIT) source = file.readAll();
    }
    DeploymentDialog dialog(this, m_deviceDebug, image, m_lastUcodeMap, source);
    dialog.exec();
    if (!dialog.switched) return;
    m_deviceFingerprint = DebugSymbols::fingerprint(m_project);
    UcodeDebug debug;
    if (!image.isEmpty() && image == currentUcodeImage()) debug.load(image, m_lastUcodeMap);
    m_deviceDebug->bindProgram(debug);
    appendPlcLog(tr("PLC program switched. Refreshing debug symbols."));
}

void MainWindow::downloadProject()
{
    if (m_connState != PlcConnState::Connected || m_plcUri.isEmpty()) {
        QMessageBox::information(this, tr("Download"), tr("Please connect to a PLC before downloading."));
        statusBar()->showMessage(tr("Not connected to PLC."), 3000);
        return;
    }

    if (m_plcUri == "SIM://SmartSim") {
        if (!m_project) {
            QMessageBox::warning(this, "SmartSim", tr("Please create or open a project first."));
            return;
        }
        if (m_project->filePath.isEmpty()) {
            QMessageBox::warning(this, "SmartSim", tr("Please save the project before downloading to simulation."));
            return;
        }

        if (!m_projectManager->saveProject()) {
            statusBar()->showMessage(tr("Save failed or cancelled; download stopped."), 5000);
            return;
        }

        const auto image = currentUcodeImage();
        if (m_project->mode == "UCODE" && image.isEmpty()) {
            const auto message = tr("Build the current UCODE project before downloading to SmartSim.");
            appendPlcLog(message);
            statusBar()->showMessage(message, 5000);
            return;
        }
        if (!m_smartSimWindow)
            openSmartSim();
        if (!m_smartSimWindow)
            return;

        statusBar()->showMessage(tr("Downloading program to SmartSim..."), 3000);
        if (m_smartSimWindow->downloadProgram(image, m_lastUcodeMap)) {
            setPlcConnState(PlcConnState::Connected);
            setPlcRunState(PlcRunState::Stopped);
            statusBar()->showMessage(tr("Program downloaded to SmartSim."), 3000);
        } else {
            setPlcRunState(PlcRunState::Error);
            statusBar()->showMessage(tr("SmartSim download failed."), 5000);
        }
        return;
    }

    const QString targetUri=m_plcUri;
    const QString active=m_activePlc;
    if (!checkConnectedTarget()) return;
    if(m_deviceDebug)m_deviceDebug->disconnectDevice();
    { DownloadDialog dlg(this);dlg.setTargetUri(targetUri);
    if (!active.isEmpty() || QUrlQuery(QUrl(targetUri)).hasQueryItem("token")) dlg.lockTarget();
    if(m_project) {
        const auto driver = DriverModes::read(DriverModes::directory(m_project->driver, m_project->targetType));
        const auto modes = DriverModes::supported(driver);
        dlg.setAllowedModes((modes.contains("UCODE") ? TZ_MODE_UCODE : 0)
                            | (modes.contains("NCC") ? 1 : 0) | (modes.contains("XCODE") ? 2 : 0));
        if (modes.contains("UCODE"))
            dlg.setUcodeTarget(UcodeTarget::fromDriver(DriverModes::compiler(driver, "UCODE")));
        const auto compiler = DriverModes::compiler(driver, m_project->mode);
        const auto limit = compiler["max_image_bytes"].toInteger(driver["memory_map"].toObject()["user_flash_size_kb"].toInteger()*1024);
        if (limit > 0) dlg.setImageLimit(limit);
    }
    if (m_project && !m_project->isDirty() && m_lastBuildIdentity==DebugSymbols::fingerprint(m_project) && !m_lastBuildOutput.isEmpty() && QFileInfo::exists(m_lastBuildOutput)
        && (m_project->mode != "UCODE" || !currentUcodeImage().isEmpty())) {
        dlg.setBinaryPath(m_lastBuildOutput, m_lastUcodeMap["sha256"].toString().toLatin1());
    } else {
        statusBar()->showMessage(tr("No matching build output. Build the current project or select a matching binary."), 5000);
    }
    dlg.exec(); }
    m_plcUri=targetUri;
    m_activePlc=active;
    connectDevice(targetUri);
}
