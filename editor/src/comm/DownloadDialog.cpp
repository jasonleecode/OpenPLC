#include <QtEndian>
#include <QUrl>
#include <QCryptographicHash>
#include <QUrlQuery>
#include "DownloadDialog.h"
#include "IPlcTransport.h"
#include "SerialTransport.h"
#include "TcpTransport.h"
#include "PlcProtocol.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QTabWidget>
#include <QComboBox>
#include <QSpinBox>
#include <QLineEdit>
#include <QProgressBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QLabel>
#include <QFileDialog>
#include <QFile>
#include <QMessageBox>
#include <QDateTime>
#include <QFont>
#include <QFileInfo>

DownloadDialog::DownloadDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Download Program to PLC"));
    setMinimumSize(580, 520);
    setupUi();
}

void DownloadDialog::setBinaryPath(const QString& path, const QByteArray& expectedSha256)
{
    m_buildPath = path;
    m_expectedSha256 = expectedSha256;
    m_binPathEdit->setText(path);
}

// ─────────────────────────────────────────────────────────────────────────────
// UI 构建
// ─────────────────────────────────────────────────────────────────────────────
void DownloadDialog::setupUi()
{
    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);
    root->setContentsMargins(12, 12, 12, 12);

    // ── 传输方式 Tab ─────────────────────────────────────────
    m_transportTabs = new QTabWidget;

    // ---- Serial 标签页 ----
    auto* serialWidget = new QWidget;
    auto* serialForm   = new QFormLayout(serialWidget);
    serialForm->setSpacing(6);

    auto* portRow = new QHBoxLayout;
    m_portCombo = new QComboBox;
    m_portCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_btnRefresh = new QPushButton(tr("Refresh"));
    m_btnRefresh->setFixedWidth(70);
    portRow->addWidget(m_portCombo);
    portRow->addWidget(m_btnRefresh);
    serialForm->addRow(tr("Port:"), portRow);

    m_baudCombo = new QComboBox;
    for (int baud : {9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600})
        m_baudCombo->addItem(QString::number(baud), baud);
    m_baudCombo->setCurrentText("115200");
    serialForm->addRow(tr("Baud rate:"), m_baudCombo);

    m_transportTabs->addTab(serialWidget, tr("Serial"));

    // ---- Ethernet 标签页 ----
    auto* tcpWidget = new QWidget;
    auto* tcpLayout = new QVBoxLayout(tcpWidget);
    auto* tcpForm   = new QFormLayout;
    tcpForm->setSpacing(6);

    m_hostEdit = new QLineEdit("192.168.1.100");
    tcpForm->addRow(tr("Host:"), m_hostEdit);

    m_tcpPortSpin = new QSpinBox;
    m_tcpPortSpin->setRange(1, 65535);
    m_tcpPortSpin->setValue(6699);
    tcpForm->addRow(tr("Port:"), m_tcpPortSpin);

    auto* tcpNote = new QLabel(tr("<i>Uses the same TiZi download protocol over TCP.<br>"
                               "The PLC runtime must expose the matching TCP service.</i>"));
    tcpNote->setWordWrap(true);
    tcpNote->setStyleSheet("color: gray;");

    tcpLayout->addLayout(tcpForm);
    tcpLayout->addWidget(tcpNote);
    tcpLayout->addStretch();

    m_transportTabs->addTab(tcpWidget, tr("Ethernet"));

    root->addWidget(m_transportTabs);

    // ── Binary 文件 ───────────────────────────────────────────
    auto* fileGroup  = new QGroupBox(tr("Binary File"));
    auto* fileLayout = new QVBoxLayout(fileGroup);
    fileLayout->setSpacing(4);

    auto* fileRow = new QHBoxLayout;
    m_binPathEdit = new QLineEdit;
    m_binPathEdit->setPlaceholderText(tr("Path to user_logic.bin ..."));
    auto* btnBrowse = new QPushButton(tr("Browse..."));
    btnBrowse->setFixedWidth(80);
    fileRow->addWidget(m_binPathEdit);
    fileRow->addWidget(btnBrowse);

    m_flashAddrLbl = new QLabel(tr("Target partition and image mode are checked before erase."));
    m_flashAddrLbl->setStyleSheet("color: #555; font-size: 11px;");

    fileLayout->addLayout(fileRow);
    fileLayout->addWidget(m_flashAddrLbl);
    root->addWidget(fileGroup);

    // ── 进度条 ────────────────────────────────────────────────
    m_progress = new QProgressBar;
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_progress->setTextVisible(true);
    root->addWidget(m_progress);

    // ── 日志 ──────────────────────────────────────────────────
    m_log = new QPlainTextEdit;
    m_log->setReadOnly(true);
    m_log->setMaximumBlockCount(500);
    QFont logFont("Courier New", 9);
    logFont.setStyleHint(QFont::Monospace);
    m_log->setFont(logFont);
    m_log->setMinimumHeight(140);
    root->addWidget(m_log, 1);

    // ── 按钮行 ────────────────────────────────────────────────
    auto* btnRow = new QHBoxLayout;
    btnRow->addStretch();
    m_btnDownload = new QPushButton(tr("Download"));
    m_btnDownload->setDefault(true);
    m_btnDownload->setMinimumWidth(100);
    m_btnClose = new QPushButton(tr("Close"));
    m_btnClose->setMinimumWidth(80);
    btnRow->addWidget(m_btnDownload);
    btnRow->addWidget(m_btnClose);
    root->addLayout(btnRow);

    // ── 初始化端口列表 ────────────────────────────────────────
    onRefreshPorts();

    // ── 信号连接 ──────────────────────────────────────────────
    connect(btnBrowse,          &QPushButton::clicked,       this, &DownloadDialog::onBrowse);
    connect(m_btnRefresh,       &QPushButton::clicked,       this, &DownloadDialog::onRefreshPorts);
    connect(m_btnDownload,      &QPushButton::clicked,       this, &DownloadDialog::onDownload);
    connect(m_btnClose,         &QPushButton::clicked,       this, &QDialog::reject);
    connect(m_transportTabs,    &QTabWidget::currentChanged, this, &DownloadDialog::onTransportTabChanged);
}

// ─────────────────────────────────────────────────────────────────────────────
// 槽实现
// ─────────────────────────────────────────────────────────────────────────────
void DownloadDialog::onBrowse()
{
    QString path = QFileDialog::getOpenFileName(
        this, tr("Select Binary File"), QString(),
        tr("PLC Download Images (*.tzr *.bin *.xcode.bin *.so);;All Files (*)"));
    if (!path.isEmpty())
        m_binPathEdit->setText(path);
}

void DownloadDialog::onRefreshPorts()
{
    m_portCombo->clear();
    for (const QString& p : SerialTransport::availablePorts())
        m_portCombo->addItem(p);
    if (m_portCombo->count() == 0)
        m_portCombo->addItem(tr("(no ports found)"), true);
}

void DownloadDialog::onTransportTabChanged(int /*index*/)
{
    // 为将来启用/禁用 Ethernet 做预留
}

void DownloadDialog::onDownload()
{
    // 读取 binary 文件
    QString binPath = m_binPathEdit->text().trimmed();
    if (binPath.isEmpty()) {
        QMessageBox::warning(this, tr("Download"), tr("Please select a binary file."));
        return;
    }
    QFile f(binPath);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::critical(this, tr("Download"),
            tr("Cannot open file:\n%1").arg(f.errorString()));
        return;
    }
    QByteArray binData = f.readAll();
    f.close();

    if (binData.isEmpty()) {
        QMessageBox::warning(this, tr("Download"), tr("Binary file is empty."));
        return;
    }
    if (!validateBinary(binPath, binData))
        return;

    // 创建传输层
    delete m_protocol;  m_protocol  = nullptr;
    delete m_transport; m_transport = nullptr;

    if (m_transportTabs->currentIndex() == 0) {
        // Serial
        if (m_portCombo->currentData().toBool()) {
            QMessageBox::warning(this, tr("Download"), tr("No serial port available."));
            return;
        }
        auto* serial = new SerialTransport(this);
        serial->setPort(m_portCombo->currentText());
        serial->setBaudRate(m_baudCombo->currentData().toInt());
        m_transport = serial;
    } else {
        // TCP
        auto* tcp = new TcpTransport(this);
        tcp->setHost(m_hostEdit->text().trimmed());
        tcp->setPort(m_tcpPortSpin->value());
        m_transport = tcp;
    }

    // 打开传输
    appendLog(tr("[%1] Opening %2 ...")
              .arg(QDateTime::currentDateTime().toString("hh:mm:ss"))
              .arg(m_transport->displayName()));

    if (!m_transport->open()) {
        appendLog(tr("[ERROR] Failed to open transport."));
        QMessageBox::critical(this, tr("Download"),
            tr("Cannot open transport:\n%1").arg(m_transport->displayName()));
        delete m_transport; m_transport = nullptr;
        return;
    }

    // 创建协议
    m_protocol = new PlcProtocol(m_transport, this);
    if(!m_legacy)m_protocol->enableV2(m_token);
    connect(m_protocol, &PlcProtocol::logMessage,
            this, &DownloadDialog::appendLog);
    connect(m_protocol, &PlcProtocol::downloadProgress,
            this, &DownloadDialog::onProgress);
    connect(m_protocol, &PlcProtocol::downloadComplete,
            this, &DownloadDialog::onDownloadComplete);
    connect(m_protocol, &PlcProtocol::downloadFailed,
            this, &DownloadDialog::onDownloadFailed);

    // 连接 Abort 按钮（下载期间变成 Abort）
    disconnect(m_btnDownload, nullptr, nullptr, nullptr);
    connect(m_btnDownload, &QPushButton::clicked, this, &DownloadDialog::onAbort);
    m_btnDownload->setText(tr("Abort"));

    m_progress->setValue(0);
    setUiBusy(true);

    // 启动下载
    m_protocol->downloadBinary(binData);
}

void DownloadDialog::onAbort()
{
    if (m_protocol) m_protocol->abort();
    if (m_transport) { m_transport->close(); }
    // 恢复按钮
    disconnect(m_btnDownload, nullptr, nullptr, nullptr);
    connect(m_btnDownload, &QPushButton::clicked, this, &DownloadDialog::onDownload);
    m_btnDownload->setText(tr("Download"));
    setUiBusy(false);
}

// ─────────────────────────────────────────────────────────────────────────────
// 辅助
// ─────────────────────────────────────────────────────────────────────────────
quint32 DownloadDialog::readLe32(const QByteArray& data, int offset)
{
    if (offset < 0 || data.size() < offset + 4)
        return 0;
    return static_cast<quint32>(static_cast<unsigned char>(data[offset]))
         | (static_cast<quint32>(static_cast<unsigned char>(data[offset + 1])) << 8)
         | (static_cast<quint32>(static_cast<unsigned char>(data[offset + 2])) << 16)
         | (static_cast<quint32>(static_cast<unsigned char>(data[offset + 3])) << 24);
}

DownloadDialog::BinaryKind
DownloadDialog::inferBinaryKind(const QString& path, const QByteArray& data) const
{
    const QString suffix = QFileInfo(path).fileName().toLower();
    const quint32 magic = readLe32(data, 0);

    if (suffix.endsWith(".tzr") || data.startsWith("TZRS"))
        return BinaryKind::UcodeImage;
    if (suffix.endsWith(".xcode.bin") || magic == PlcProtocol::XCODE_WASM_MAGIC)
        return BinaryKind::XcodeImage;
    if (suffix.endsWith(".bin") || data.startsWith("\177ELF") || magic == PlcProtocol::USER_LOGIC_MAGIC)
        return BinaryKind::NccImage;
    return BinaryKind::Unknown;
}

bool DownloadDialog::validateBinary(const QString& path, const QByteArray& data)
{
    if (path == m_buildPath && !m_expectedSha256.isEmpty() &&
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() != m_expectedSha256) {
        QMessageBox::critical(this, tr("Download"), tr("Build output changed. Rebuild before downloading."));
        return false;
    }
    const BinaryKind kind = inferBinaryKind(path, data);
    if (kind == BinaryKind::Unknown) {
        QMessageBox::critical(this, tr("Download"),
            tr("Unsupported download file. Select a UCODE .tzr, NCC .so or .bin, or XCODE .xcode.bin file."));
        return false;
    }

    const int mode = kind == BinaryKind::UcodeImage ? TZ_MODE_UCODE : kind == BinaryKind::XcodeImage ? 2 : 1;
    if (!(m_allowedModes & mode)) {
        QMessageBox::critical(this,tr("Download"),tr("Selected target does not support this image mode.")); return false;
    }
    if (kind == BinaryKind::UcodeImage && !m_ucodeTarget.valid()) {
        QMessageBox::critical(this, tr("Download"), tr("Invalid UCODE driver limits."));
        return false;
    }
    const auto imageLimit = kind == BinaryKind::UcodeImage
        ? qMin(m_imageLimit, quint64(m_ucodeTarget.imageLimit())) : m_imageLimit;
    if (quint64(data.size()) > imageLimit) {
        QMessageBox::critical(this, tr("Download"),
            tr("Binary exceeds the selected target image limit.\n\n"
                    "File: %1 bytes\nLimit: %2 bytes")
                .arg(data.size())
                .arg(imageLimit));
        return false;
    }

    if (kind == BinaryKind::UcodeImage) {
        if (!m_legacy && PlcProtocol::validUcode(data)) {
            if (quint8(data[5]) > m_ucodeTarget.instructionVersion ||
                quint8(data[12]) > m_ucodeTarget.di || quint8(data[13]) > m_ucodeTarget.dout ||
                qFromLittleEndian<quint16>(data.constData() + 16) > m_ucodeTarget.stateLimit()) {
                QMessageBox::critical(this, tr("Download"),
                    tr("The UCODE image is incompatible with the selected driver's instruction, I/O or state limits."));
                return false;
            }
            return true;
        }
        QMessageBox::critical(this, tr("Download"), tr("UCODE requires Runtime v2 and a valid .tzr file."));
        return false;
    }
    if (kind == BinaryKind::NccImage) {
        const quint32 magic = readLe32(data, 0);
        if(!m_legacy && data.startsWith("\177ELF") && data.size()>=64)return true;
        if (magic != PlcProtocol::USER_LOGIC_MAGIC) {
            QMessageBox::critical(this, tr("Download"),
                tr("Invalid NCC image.\n\n"
                        "Expected UserLogic magic 0x%1 at offset 0.\n"
                        "Actual: 0x%2")
                    .arg(PlcProtocol::USER_LOGIC_MAGIC, 8, 16, QChar('0'))
                    .arg(magic, 8, 16, QChar('0')));
            return false;
        }
        return true;
    }

    if (kind == BinaryKind::XcodeImage) {
        const quint32 magic = readLe32(data, 0);
        const quint32 wasmSize = readLe32(data, 4);
        if (magic != PlcProtocol::XCODE_WASM_MAGIC) {
            QMessageBox::critical(this, tr("Download"),
                tr("Invalid XCODE image.\n\n"
                        "Expected XCODE magic 0x%1 at offset 0.\n"
                        "Actual: 0x%2")
                    .arg(PlcProtocol::XCODE_WASM_MAGIC, 8, 16, QChar('0'))
                    .arg(magic, 8, 16, QChar('0')));
            return false;
        }
        if (wasmSize < 8 || quint64(data.size()) != quint64(wasmSize) + 8 || data.mid(8,8) != QByteArray::fromHex("0061736d01000000")) {
            QMessageBox::critical(this, tr("Download"),
                tr("Invalid XCODE image size.\n\n"
                        "Header wasm size: %1 bytes\n"
                        "File size: %2 bytes")
                    .arg(wasmSize)
                    .arg(data.size()));
            return false;
        }
        return true;
    }

    return false;
}

void DownloadDialog::setUiBusy(bool busy)
{
    m_transportTabs->setEnabled(!busy && !m_targetLocked);
    m_binPathEdit->setEnabled(!busy);
    m_btnClose->setEnabled(!busy);
}

void DownloadDialog::appendLog(const QString& msg)
{
    m_log->appendPlainText(msg);
    m_log->ensureCursorVisible();
}

void DownloadDialog::onProgress(int page, int total)
{
    int pct = (total > 0) ? (page * 100 / total) : 0;
    m_progress->setValue(pct);
    m_progress->setFormat(QString("Writing %1/%2 pages  (%3%)")
                          .arg(page).arg(total).arg(pct));
}

void DownloadDialog::onDownloadComplete()
{
    m_progress->setValue(100);
    m_progress->setFormat("Done");

    if(m_protocol)m_protocol->closeSession();
    if (m_transport) m_transport->close();

    disconnect(m_btnDownload, nullptr, nullptr, nullptr);
    connect(m_btnDownload, &QPushButton::clicked, this, &DownloadDialog::onDownload);
    m_btnDownload->setText(tr("Download"));
    setUiBusy(false);

    appendLog(tr("[%1] Transfer successful.")
              .arg(QDateTime::currentDateTime().toString("hh:mm:ss")));
    QMessageBox::information(this, tr("Download"), m_legacy?tr("Program downloaded successfully!\nPLC has been restarted."):tr("Program installed successfully.\nRuntime is stopped; use Run to start."));
}

void DownloadDialog::onDownloadFailed(const QString& reason)
{
    if(m_protocol)m_protocol->closeSession();
    if (m_transport) m_transport->close();

    disconnect(m_btnDownload, nullptr, nullptr, nullptr);
    connect(m_btnDownload, &QPushButton::clicked, this, &DownloadDialog::onDownload);
    m_btnDownload->setText(tr("Download"));
    setUiBusy(false);

    appendLog(tr("[%1] FAILED: %2")
              .arg(QDateTime::currentDateTime().toString("hh:mm:ss"))
              .arg(reason));
    QMessageBox::critical(this, tr("Download Failed"), reason);
}

void DownloadDialog::lockTarget()
{
    m_targetLocked=true;
    m_transportTabs->setEnabled(false);
}

void DownloadDialog::setTargetUri(const QString& uri)
{
    const QUrl url(uri);
    const QUrlQuery query(url);
    m_legacy=query.queryItemValue("protocol")=="legacy";
    m_token=query.queryItemValue("token",QUrl::FullyDecoded).toUtf8();
    if (url.scheme()=="tcp") {
        m_transportTabs->setCurrentIndex(1);
        m_hostEdit->setText(url.host());
        m_tcpPortSpin->setValue(url.port(6699));
    } else if (url.scheme()=="serial") {
        m_transportTabs->setCurrentIndex(0);
        const auto port=url.path().isEmpty() ? url.host() : url.path(QUrl::FullyDecoded);
        if (m_portCombo->findText(port)<0) m_portCombo->addItem(port);
        m_portCombo->setCurrentText(port);
        const int baud=query.hasQueryItem("baud") ? query.queryItemValue("baud").toInt() : 115200;
        if (m_baudCombo->findData(baud)<0) m_baudCombo->addItem(QString::number(baud),baud);
        m_baudCombo->setCurrentIndex(m_baudCombo->findData(baud));
    }
}

DownloadDialog::~DownloadDialog(){delete m_protocol;m_protocol=nullptr;if(m_transport)m_transport->close();}
