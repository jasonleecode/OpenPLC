#include "ProjectManager.h"

#include <QFileDialog>
#include "DriverModes.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QPushButton>
#include <QMessageBox>
#include <QLineEdit>

#include "../core/models/ProjectModel.h"
#include "../core/models/PouModel.h"
#include "../editor/scene/PlcOpenViewer.h"

ProjectManager::ProjectManager(QWidget* dialogParent, QObject* parent)
    : QObject(parent), m_parent(dialogParent)
{}

void ProjectManager::setSceneMap(QMap<PouModel*, PlcOpenViewer*>* map)
{
    m_sceneMap = map;
}

// ============================================================
// 保存前同步（static，供 buildProject() 也可调用）
// ============================================================
void ProjectManager::syncScenesBeforeSave(const QMap<PouModel*, PlcOpenViewer*>& map)
{
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        PouModel*      pou   = it.key();
        PlcOpenViewer* scene = it.value();
        if (!scene) continue;
        const QString xml = scene->toXmlString();
        if (!xml.isEmpty())
            pou->graphicalXml = xml;
    }
}

// ============================================================
// 新建项目
// ============================================================
void ProjectManager::newProject()
{
    if (!confirmSaveChanges()) return;

    QDialog dialog(m_parent);
    dialog.setWindowTitle(tr("New Project"));
    QFormLayout form(&dialog);
    QLineEdit name("Untitled");
    name.selectAll();
    QComboBox driver, mode;
    driver.setObjectName("newProjectDriver");
    mode.setObjectName("newProjectMode");
    DriverModes::addDrivers(driver);
    const int linuxIndex = driver.findData("linux");
    if (linuxIndex >= 0) driver.setCurrentIndex(linuxIndex);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(tr("Project name:"), &name);
    form.addRow(tr("Driver:"), &driver);
    form.addRow(tr("Mode:"), &mode);
    form.addRow(&buttons);
    connect(&name, &QLineEdit::textChanged, &dialog, [&](const QString& text) {
        buttons.button(QDialogButtonBox::Ok)->setEnabled(!text.trimmed().isEmpty());
    });
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QJsonObject selected;
    const auto refresh = [&] {
        selected = DriverModes::read(DriverModes::directory(driver.currentData().toString(), {}));
        mode.clear();
        mode.addItems(DriverModes::supported(selected));
        mode.setCurrentText(DriverModes::preferred(selected));
        mode.setEnabled(mode.count() > 1);
    };
    connect(&driver, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();
    if (dialog.exec() != QDialog::Accepted || name.text().trimmed().isEmpty()) return;

    auto* proj = new ProjectModel(nullptr);
    proj->projectName = name.text().trimmed();
    proj->driver = driver.currentData().toString();
    proj->targetType = selected["target_type"].toString("Linux");
    if (!mode.currentText().isEmpty()) proj->mode = mode.currentText();
    PouModel* pou = proj->addPou("main", PouType::Program, PouLanguage::LD);
    // A new untitled project also needs an opportunity to be saved.

    m_project = proj;
    emit projectCreated(proj);
    emit firstPouReady(pou);
    emit titleUpdateNeeded();
}

// ============================================================
// 打开项目
// ============================================================
void ProjectManager::openProject()
{
    const QString path = QFileDialog::getOpenFileName(
        m_parent, tr("Open Project"), QString(),
        tr("TiZi Project (*.tizi);;XML Files (*.xml);;All Files (*)"));
    if (path.isEmpty()) return;

    openProject(path);
}

bool ProjectManager::openProject(const QString& path)
{
    // Saving may update the very file being opened (e.g. Open Recent).
    // Read it only after the user's save decision has completed.
    if (!confirmSaveChanges()) return false;
    auto* proj = new ProjectModel(nullptr);
    if (!proj->loadFromFile(path)) {
        QMessageBox::critical(m_parent, tr("Open Error"),
            tr("Failed to open:\n%1").arg(path));
        delete proj;
        return false;
    }

    m_project = proj;
    emit projectCreated(proj);
    if (!proj->pous.isEmpty())
        emit firstPouReady(proj->pous.first());
    emit titleUpdateNeeded();
    emit statusMessage(tr("Opened: %1").arg(path), 3000);
    return true;
}

// ============================================================
// 保存（覆盖）
// ============================================================
bool ProjectManager::saveProject()
{
    if (!m_project) return false;
    if (m_project->filePath.isEmpty()) return saveProjectAs();
    return doSaveTo(m_project->filePath);
}

bool ProjectManager::saveProjectAs()
{
    if (!m_project) return false;
    const QString path = QFileDialog::getSaveFileName(
        m_parent, tr("Save Project As"), m_project->projectName + ".tizi",
        tr("TiZi Project (*.tizi);;XML Files (*.xml);;All Files (*)"));
    if (path.isEmpty()) return false;
    return doSaveTo(path);
}

bool ProjectManager::confirmSaveChanges()
{
    if (!m_project || !m_project->isDirty()) return true;
    const auto choice = QMessageBox::warning(m_parent, tr("Unsaved Changes"),
        tr("Save changes to %1?").arg(m_project->projectName),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (choice == QMessageBox::Save) return saveProject();
    return choice == QMessageBox::Discard;
}

bool ProjectManager::doSaveTo(const QString& path)
{
    if (m_sceneMap) syncScenesBeforeSave(*m_sceneMap);
    if (!m_project->saveToFile(path)) {
        QMessageBox::critical(m_parent, tr("Save Error"),
            tr("Failed to save:\n%1\n%2").arg(path, m_project->errorString()));
        return false;
    }
    if (m_sceneMap)
        for (auto* scene : *m_sceneMap) if (scene) scene->undoStack()->setClean();
    emit titleUpdateNeeded();
    emit statusMessage(tr("Saved."), 3000);
    return true;
}

// ============================================================
// 启动时的内置示例项目
// ============================================================
void ProjectManager::buildDefaultProject()
{
    auto* proj = new ProjectModel(nullptr);
    proj->projectName = "First Steps";

    // CounterLD
    PouModel* ld = proj->addPou("CounterLD", PouType::FunctionBlock, PouLanguage::LD);
    ld->description = "Counter using Ladder Diagram";
    ld->variables.append({"Reset", "Input",  "BOOL", "", ""});
    ld->variables.append({"Out",   "Output", "INT",  "", ""});

    // CounterST
    PouModel* st = proj->addPou("CounterST", PouType::FunctionBlock, PouLanguage::ST);
    st->description = "Counter using Structured Text";
    st->variables.append({"Reset",             "Input",  "BOOL", "", ""});
    st->variables.append({"Out",               "Output", "INT",  "", ""});
    st->variables.append({"Cnt",               "Local",  "INT",  "", ""});
    st->variables.append({"ResetCounterValue", "Input",  "INT",  "", ""});
    st->code =
        "IF Reset THEN\n"
        "    Cnt := ResetCounterValue;\n"
        "ELSE\n"
        "    Cnt := Cnt + 1;\n"
        "END_IF;\n"
        "\n"
        "Out := Cnt;";

    // CounterIL
    PouModel* il = proj->addPou("CounterIL", PouType::FunctionBlock, PouLanguage::IL);
    il->description = "Counter using Instruction List";
    il->variables.append({"Reset",             "Input",  "BOOL", "", ""});
    il->variables.append({"Out",               "Output", "INT",  "", ""});
    il->variables.append({"Cnt",               "Local",  "INT",  "", ""});
    il->variables.append({"ResetCounterValue", "Input",  "INT",  "", ""});
    il->code =
        "LD  Reset\n"
        "JMPC ResetCnt\n"
        "(* increment counter *)\n"
        "LD  Cnt\n"
        "ADD 1\n"
        "JMP QuitFb\n"
        "\n"
        "ResetCnt:\n"
        "(* reset counter *)\n"
        "LD  ResetCounterValue\n"
        "\n"
        "QuitFb:\n"
        "(* save results *)\n"
        "ST  Cnt\n"
        "ST  Out";

    proj->clearDirty();

    m_project = proj;
    emit projectCreated(proj);
    if (!proj->pous.isEmpty())
        emit firstPouReady(proj->pous.first());
}
