#include "MainWindow.h"
#include "UiLanguage.h"
#include "../sim/DebugTraceView.h"
#include "../sim/smartsim.h"
#include "../comm/DeviceDebugSession.h"
#include "../editor/scene/PlcOpenViewer.h"
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QHeaderView>
#include <QListWidget>
#include <QMdiSubWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QTextBlock>

void MainWindow::setupWatch()
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    auto* row = new QHBoxLayout;
    layout->addLayout(row);
    m_watchPicker = new QComboBox;
    m_watchPicker->setObjectName("watchPicker");
    m_watchPicker->setEditable(true);
    m_watchPicker->setInsertPolicy(QComboBox::NoInsert);
    m_watchPicker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    row->addWidget(m_watchPicker, 1);
    auto* add = new QPushButton("+");
    add->setObjectName("watchAdd");
    auto* remove = new QPushButton("−");
    remove->setObjectName("watchRemove");
    row->addWidget(add);
    row->addWidget(remove);
    auto table = [&](const QString& name) {
        auto* t = new QTableWidget(0, 2);
        t->setObjectName(name);
        t->setEditTriggers(QAbstractItemView::NoEditTriggers);
        t->setSelectionBehavior(QAbstractItemView::SelectRows);
        t->setSelectionMode(QAbstractItemView::SingleSelection);
        t->horizontalHeader()->setStretchLastSection(true);
        t->verticalHeader()->hide();
        layout->addWidget(t);
        return t;
    };
    m_watchTable = table("watchTable");
    auto* refs = new QPushButton;
    auto* csv = new QPushButton;
    layout->addWidget(refs);
    layout->addWidget(csv);
    m_pointTable = table("breakpointTable");
    auto* actions = new QHBoxLayout;
    auto* toggle = new QPushButton;
    auto* erase = new QPushButton;
    actions->addWidget(toggle);
    actions->addWidget(erase);
    layout->addLayout(actions);
    const int index = m_libraryTabs->addTab(page, {});
    UiLanguage::bind(page, [this, index, add, remove, refs, csv, toggle, erase] {
        m_libraryTabs->setTabText(index, tr("Watch"));
        add->setToolTip(tr("Add variable"));
        remove->setToolTip(tr("Remove variable"));
        refs->setText(tr("References and definition…"));
        csv->setText(tr("Export trend CSV…"));
        toggle->setText(tr("Enable / disable"));
        erase->setText(tr("Delete breakpoint"));
        m_watchTable->setHorizontalHeaderLabels({tr("Name"), tr("Value")});
        m_pointTable->setHorizontalHeaderLabels({tr("Breakpoint"), tr("State")});
        refreshPoints();
    });
    connect(add, &QPushButton::clicked, this, [this] {
        const auto text = m_watchPicker->currentText().trimmed();
        if (text.isEmpty() || m_watched.contains(text, Qt::CaseInsensitive)) return;
        const auto index = m_watchPicker->findText(text, Qt::MatchFixedString);
        m_watched << (index < 0 ? text : m_watchPicker->itemText(index));
        updateWatch();
        m_watchTable->selectRow(m_watched.size()-1);
        refreshTraces();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        int i = m_watchTable->currentRow();
        if (i < 0) return;
        m_watched.removeAt(i);
        updateWatch();
        refreshTraces();
    });
    connect(refs, &QPushButton::clicked, this, [this] {
        const auto name = m_watched.value(m_watchTable->currentRow(), m_watchPicker->currentText());
        if (!name.isEmpty()) references(name);
    });
    connect(csv, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getSaveFileName(this, tr("Export trend CSV…"), "trend.csv", "CSV (*.csv)");
        if (path.isEmpty()) return;
        QSaveFile file(path);
        const auto data = m_traceView->csv();
        if (!file.open(QFile::WriteOnly) || file.write(data) != data.size() || !file.commit())
            QMessageBox::warning(this, tr("Export trend CSV…"), file.errorString());
    });
    auto edit = [this](bool discard) {
        auto* item = m_pointTable->item(m_pointTable->currentRow(), 0);
        if (!item) return;
        const int pc = item->data(Qt::UserRole).toInt();
        if (item->data(Qt::UserRole+1).toBool()) {
            bool enable = m_conditionalPoints.isEmpty() && !discard;
            if (enable && m_conditionName.isEmpty()) { configurePauseCondition(true); return; }
            auto target = enable ? m_disabledCondition : QList<int>();
            if (discard) m_disabledCondition.clear();
            else if (!enable) m_disabledCondition = m_conditionalPoints;
            auto apply = [&](auto* session) {
                session->setConditionalBreakpoints(target, enable ? m_conditionName : QString(),
                    enable ? m_conditionOp : QString(), enable ? m_conditionValue : QVariant());
            };
            if (m_smartSimWindow && m_plcUri == "SIM://SmartSim")
                m_smartSimWindow->submit([&] { apply(m_smartSimWindow); });
            else if (m_deviceDebug) apply(m_deviceDebug);
        } else {
            auto points = m_breakpoints;
            if (discard) { points.removeAll(pc); m_disabledPoints.removeAll(pc); }
            else if (points.removeAll(pc)) m_disabledPoints << pc;
            else points << pc;
            applyBreakpoints(points);
        }
        refreshPoints();
    };
    connect(toggle, &QPushButton::clicked, this, [edit] { edit(false); });
    connect(erase, &QPushButton::clicked, this, [edit] { edit(true); });
    connect(m_pointTable, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        const auto pc = m_pointTable->item(row, 0)->data(Qt::UserRole).toInt();
        for (const auto& value : m_lastUcodeMap["instructions"].toArray()) {
            const auto span = value.toObject();
            if (span["start"].toInt() != pc) continue;
            jumpToUcodeDiagnostic(QString("project.st:%1:%2").arg(span["line"].toInt()).arg(span["column"].toInt()));
            break;
        }
    });
}

void MainWindow::refreshTraces()
{
    auto names = m_watched;
    if (names.isEmpty() && !selectedDebuggerVariable().isEmpty()) names << selectedDebuggerVariable();
    m_traceView->setVariables(names);
    m_deviceHistory = {};
    if (m_smartSimWindow && m_plcUri == "SIM://SmartSim")
        m_smartSimWindow->submit([&] { m_smartSimWindow->setTraceVariables(names); });
    else if (m_deviceDebug) m_deviceDebug->watchVariables(names);
}

void MainWindow::updateWatch()
{
    if (!m_watchTable) return;
    QStringList names;
    QHash<QString,QString> values;
    for (const auto& v : m_lastDebugValues) {
        names << v.name;
        if (!m_watched.isEmpty()) values[v.name.toUpper()] = debugValueText(v.value);
    }
    if (names != m_watchPicker->property("names").toStringList()) {
        const auto old = m_watchPicker->currentText();
        m_watchPicker->clear();
        m_watchPicker->addItems(names);
        if (names.contains(old)) m_watchPicker->setCurrentText(old);
        m_watchPicker->setProperty("names", names);
    }
    m_watchTable->setRowCount(m_watched.size());
    for (int i = 0; i < m_watched.size(); ++i) {
        for (int c = 0; c < 2; ++c) {
            auto* cell = m_watchTable->item(i,c);
            if (!cell) m_watchTable->setItem(i,c, cell = new QTableWidgetItem);
            auto text = c ? values.value(m_watched[i].toUpper(), "—") : m_watched[i];
            if (text != cell->text()) cell->setText(text);
        }
    }
}

void MainWindow::refreshPoints()
{
    if (!m_pointTable) return;
    int row = m_pointTable->currentRow();
    m_pointTable->setRowCount(0);
    auto append = [this](int pc, bool active, bool condition) {
        auto* cell = new QTableWidgetItem(QString("PC %1").arg(pc) + (condition ? " · " + tr("Conditional breakpoint") : ""));
        cell->setData(Qt::UserRole, pc);
        cell->setData(Qt::UserRole+1, condition);
        int i = m_pointTable->rowCount();
        m_pointTable->insertRow(i);
        m_pointTable->setItem(i, 0, cell);
        m_pointTable->setItem(i, 1, new QTableWidgetItem(active ? tr("Enabled") : tr("Disabled")));
    };
    for (int pc : m_breakpoints) append(pc, true, false);
    for (int pc : m_disabledPoints) if (!m_breakpoints.contains(pc)) append(pc, false, false);
    if (!m_conditionalPoints.isEmpty()) append(m_conditionalPoints.first(), true, true);
    else if (!m_disabledCondition.isEmpty()) append(m_disabledCondition.first(), false, true);
    if (row >= 0 && row < m_pointTable->rowCount()) m_pointTable->selectRow(row);
}

void MainWindow::references(const QString& name)
{
    if (!m_project) return;
    QString owner, path;
    for (const auto& frame : m_lastUcodeMap["frames"].toArray()) {
        const auto obj = frame.toObject();
        const auto prefix = obj["path"].toString();
        if (prefix.size() > path.size() && name.startsWith(prefix + ".", Qt::CaseInsensitive)) {
            path = prefix;
            owner = obj["pou"].toString();
        }
    }
    const auto local = path.isEmpty() ? name.section('.', -1) : name.mid(path.size()+1);
    const auto root = local.section('.', 0, 0).section('[', 0, 0);
    if (root.isEmpty()) return;
    QStringList parts;
    for (const auto& part : local.split('.'))
        parts << QRegularExpression::escape(part.section('[', 0, 0));
    const auto pattern = parts.join(R"((?:\s*\[[^\]\n]*\])?\s*\.\s*)");
    const QRegularExpression ignored(R"re(\(\*[\s\S]*?\*\)|//[^\n]*|'(?:\$[\s\S]|[^'])*'|"(?:\$[\s\S]|[^"])*")re");
    QDialog dialog(this);
    dialog.setWindowTitle(tr("References and definition…") + " " + name);
    dialog.resize(620, 380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* list = new QListWidget;
    layout->addWidget(list);
    struct Hit { PouModel* pou; int declaration, line, node; int column = 0, length = 0; };
    QList<Hit> hits;
    for (auto* pou : m_project->pous) {
        const bool own = owner.isEmpty() || !owner.compare(pou->name, Qt::CaseInsensitive);
        const auto prefix = own ? QString() : QRegularExpression::escape(path.section('.',-1)) + R"(\s*\.\s*)";
        const QRegularExpression re("\\b" + prefix + pattern + "\\b", QRegularExpression::CaseInsensitiveOption);
        for (int i = 0; own && i < pou->variables.size(); ++i) {
            const auto& v = pou->variables[i];
            if (v.name.compare(root, Qt::CaseInsensitive)) continue;
            list->addItem(pou->name+" · "+tr("Definition")+" · "+v.name+" : "+v.type);
            hits << Hit{pou, i, -1, -1};
        }
        const auto lines = pou->code.split('\n');
        auto code = pou->code;
        auto matches = ignored.globalMatch(pou->code);
        while (matches.hasNext()) {
            const auto match = matches.next();
            for (int j = match.capturedStart(); j < match.capturedEnd(); ++j)
                if (code.at(j) != '\n') code[j] = ' ';
        }
        const auto searchable = code.split('\n');
        for (int i = 0; i < lines.size(); ++i) {
            const auto match = re.match(searchable[i]);
            if (!match.hasMatch()) continue;
            list->addItem(QString("%1 · %2   %3").arg(pou->name).arg(i+1).arg(lines[i].trimmed()));
            hits << Hit{pou, -1, i, -1, int(match.capturedStart()), int(match.capturedLength())};
        }
        QDomDocument doc;
        if (!doc.setContent(pou->graphicalXml.section('\n',1))) continue;
        auto walk = [&](auto&& self, QDomElement node) -> void {
            if (node.hasAttribute("localId") && (re.match(node.attribute("instanceName")).hasMatch() ||
                re.match(node.firstChildElement("variable").text()).hasMatch() ||
                re.match(node.firstChildElement("expression").text()).hasMatch())) {
                int id = node.attribute("localId").toInt();
                list->addItem(pou->name+" · #"+QString::number(id)+"   "+node.tagName());
                hits << Hit{pou,-1,-1,id};
            }
            for (auto e = node.firstChildElement(); !e.isNull(); e = e.nextSiblingElement()) self(self, e);
        };
        walk(walk, doc.documentElement());
    }
    if (hits.isEmpty()) list->addItem(tr("No references found."));
    connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    if (!dialog.exec() || list->currentRow() < 0 || hits.isEmpty()) return;
    const auto hit = hits.at(list->currentRow());
    openPouTab(hit.pou);
    auto* window = m_subWinPouMap.key(hit.pou);
    if (!window) return;
    if (hit.declaration >= 0) {
        if (auto* table = window->findChild<QTableWidget*>("varTable")) {
            table->setCurrentCell(hit.declaration, 1);
            table->setFocus();
        }
    } else if (hit.line >= 0) {
        if (auto* edit = window->findChild<QPlainTextEdit*>("stEditor")) {
            QTextCursor cursor(edit->document()->findBlockByNumber(hit.line));
            cursor.setPosition(cursor.position() + hit.column);
            cursor.setPosition(cursor.position() + hit.length, QTextCursor::KeepAnchor);
            edit->setTextCursor(cursor);
            edit->centerCursor();
        }
    } else if (auto* scene = m_sceneMap.value(hit.pou)) scene->selectElement(hit.node);
}
