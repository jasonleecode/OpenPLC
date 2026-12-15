#include "MainWindow.h"
#include "ProjectManager.h"
#include "../core/models/ProjectEdits.h"
#include "../editor/scene/PlcOpenViewer.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>

void MainWindow::applyProjectEdits(ProjectEdits& edits)
{
    QMap<PouModel*,QString> graphs;
    for (auto* pou : m_sceneMap.keys()) graphs.insert(pou,pou->graphicalXml);
    edits.apply();
    invalidateBuild();
    for (auto it=graphs.cbegin(); it!=graphs.cend(); ++it) {
        if (it.value()!=it.key()->graphicalXml)
            m_sceneMap.value(it.key())->loadFromXmlString(it.key()->graphicalXml);
    }
    for (auto it=m_subWinPouMap.cbegin(); it!=m_subWinPouMap.cend(); ++it) {
        auto* window=it.key();
        auto* pou=it.value();
        window->setWindowTitle(QString("[%1]  %2").arg(PouModel::langToString(pou->language),pou->name));
        if (auto* editor=window->findChild<QPlainTextEdit*>("stEditor")) {
            if (editor->toPlainText()!=pou->code) {
                const QSignalBlocker block(editor);
                editor->setPlainText(pou->code);
            }
        }
        if (auto* desc=window->findChild<QLineEdit*>("pouDescription")) {
            const QSignalBlocker block(desc);
            desc->setText(pou->description);
        }
    }
    emit declarationsRefreshed();
    rebuildProjectTree();
}

void MainWindow::projectSearch()
{
    if (!m_project) return;
    ProjectManager::syncScenesBeforeSave(m_sceneMap);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Find and replace in project"));
    dialog.resize(650,440);
    auto* form=new QFormLayout(&dialog);
    auto* query=new QLineEdit;
    query->setObjectName("projectQuery");
    auto* replacement=new QLineEdit;
    replacement->setObjectName("projectReplacement");
    form->addRow(tr("Find"),query);
    form->addRow(tr("Replace with"),replacement);
    auto* exact=new QCheckBox(tr("Match case"));
    auto* whole=new QCheckBox(tr("Whole words"));
    form->addRow(exact,whole);
    auto* hint=new QLabel(tr("Literal search in code, expressions, initial values and comments. Use F2 to rename declarations and references."));
    hint->setWordWrap(true);
    form->addRow(hint);
    auto* list=new QListWidget;
    list->setObjectName("projectMatches");
    form->addRow(list);
    auto* summary=new QLabel;
    form->addRow(summary);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    auto* go=buttons->addButton(tr("Go to"),QDialogButtonBox::AcceptRole);
    auto* replace=buttons->addButton(tr("Replace all"),QDialogButtonBox::ActionRole);
    go->setDefault(true);
    form->addRow(buttons);
    QList<ProjectEdits::Hit> hits;
    int editable=0;
    QTimer delay;
    delay.setSingleShot(true);
    auto invalidate=[&] {
        hits.clear();
        list->clear();
        go->setEnabled(false);
        replace->setEnabled(false);
        summary->clear();
        delay.start(180);
    };
    connect(query,&QLineEdit::textChanged,&dialog,invalidate);
    connect(exact,&QCheckBox::toggled,&dialog,invalidate);
    connect(whole,&QCheckBox::toggled,&dialog,invalidate);
    connect(&delay,&QTimer::timeout,&dialog,[&] {
        if (query->text().isEmpty()) return;
        try {
            hits=ProjectEdits(*m_project).find(query->text(),exact->isChecked(),whole->isChecked());
            editable=0;
            for (const auto& hit : std::as_const(hits)) {
                if (!hit.declaration) ++editable;
                list->addItem(QString("%1 · %2    %3").arg(hit.pou->name,hit.field,hit.preview));
            }
            summary->setText(tr("%1 matches").arg(hits.size()));
            list->setCurrentRow(0);
            go->setEnabled(!hits.isEmpty());
            replace->setEnabled(editable>0);
        } catch (const QString& error) { summary->setText(error); }
    });
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(go,&QPushButton::clicked,&dialog,&QDialog::accept);
    connect(list,&QListWidget::itemActivated,&dialog,&QDialog::accept);
    connect(replace,&QPushButton::clicked,&dialog,[&] {
        if (QMessageBox::question(&dialog,dialog.windowTitle(),
            tr("Replace %1 matches? This clears undo history in changed editors.").arg(editable),
            QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) return;
        try {
            ProjectEdits edits(*m_project);
            const auto value=replacement->text();
            edits.find(query->text(),exact->isChecked(),whole->isChecked(),&value);
            applyProjectEdits(edits);
            dialog.reject();
        } catch (const QString& error) { summary->setText(error); }
    });
    invalidate();
    if (dialog.exec()!=QDialog::Accepted || list->currentRow()<0) return;
    const auto& hit=hits.at(list->currentRow());
    openPouTab(hit.pou);
    auto* window=m_subWinPouMap.key(hit.pou);
    if (!window) return;
    if (hit.row>=0) {
        if (auto* table=window->findChild<QTableWidget*>("varTable")) {
            table->setRowHidden(hit.row,false);
            table->setCurrentCell(hit.row,hit.column);
            table->setFocus();
        }
    } else if (hit.declaration) return;
    else if (hit.node>=0) {
        if (auto* scene=m_sceneMap.value(hit.pou)) scene->selectElement(hit.node);
    } else if (hit.column==0) {
        if (auto* desc=window->findChild<QLineEdit*>("pouDescription")) {
            desc->setFocus();
            desc->setSelection(hit.position,hit.length);
        }
    } else if (auto* editor=window->findChild<QPlainTextEdit*>("stEditor")) {
        auto cursor=editor->textCursor();
        cursor.setPosition(hit.position);
        cursor.setPosition(hit.position+hit.length,QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
        editor->centerCursor();
        editor->setFocus();
    }
}

void MainWindow::renameSymbol(PouModel* selected)
{
    if (!m_project || m_project->pous.isEmpty()) return;
    ProjectManager::syncScenesBeforeSave(m_sceneMap);
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Rename symbol"));
    auto* form=new QFormLayout(&dialog);
    auto* symbols=new QComboBox;
    auto* name=new QLineEdit;
    auto* active=m_mdiArea->activeSubWindow();
    auto* table=active ? active->findChild<QTableWidget*>("varTable") : nullptr;
    QList<QPair<PouModel*,QString>> choices;
    for (auto* pou : m_project->pous) {
        int index=choices.size();
        choices.append(qMakePair(pou,QString()));
        symbols->addItem(pou->name);
        for (const auto& v : pou->variables) {
            choices.append({pou,v.name});
            symbols->addItem(pou->name+"."+v.name);
        }
        if (selected==pou) symbols->setCurrentIndex(index);
        else if (!selected && m_subWinPouMap.value(active)==pou)
            symbols->setCurrentIndex(index+(table ? table->currentRow()+1 : 0));
    }
    auto select=[&](int index) {
        const auto& choice=choices.at(index);
        name->setText(choice.second.isEmpty() ? choice.first->name : choice.second);
        name->selectAll();
    };
    connect(symbols,&QComboBox::currentIndexChanged,&dialog,select);
    select(symbols->currentIndex());
    form->addRow(tr("Symbol"),symbols);
    form->addRow(tr("New name"),name);
    form->addRow(new QLabel(tr("Updates references and clears undo history in changed editors.")));
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&] {
        try {
            const auto& choice=choices.at(symbols->currentIndex());
            ProjectEdits edits(*m_project);
            edits.rename(choice.first,choice.second,name->text().trimmed());
            applyProjectEdits(edits);
            dialog.accept();
        } catch (const QString& error) { QMessageBox::warning(&dialog,dialog.windowTitle(),error); }
    });
    name->setFocus();
    dialog.exec();
}

void MainWindow::editNetwork()
{
    auto* scene=m_sceneMap.value(m_subWinPouMap.value(m_mdiArea->activeSubWindow()));
    if (!scene || scene->networks().isEmpty()) {
        statusBar()->showMessage(tr("Open an LD or FBD diagram with networks first."),4000);
        return;
    }
    QStringList labels;
    for (const auto& net : scene->networks())
        labels << tr("Network %1 — %2").arg(labels.size()+1).arg(net.comment.simplified().left(70));
    auto choice=QInputDialog::getItem(this,tr("Networks"),tr("Select a network to edit"),labels,0,false);
    const int index=labels.indexOf(choice);
    if (index<0) return;
    scene->selectElement(scene->networks().at(index).members.first());
    scene->editNetworkComment(index);
}

void MainWindow::exchangeFile(bool csv, bool importing)
{
    if (!m_project) return;
    const auto filter=csv ? QString("CSV (*.csv)") : QString("PLCopen XML (*.xml)");
    const auto title=importing ? tr("Import variables from CSV...") :
        csv ? tr("Export variables to CSV...") : tr("Export PLCopen XML...");
    auto path=importing ? QFileDialog::getOpenFileName(this,title,{},filter) :
        QFileDialog::getSaveFileName(this,title,m_project->projectName+(csv ? ".csv" : ".xml"),filter);
    if (path.isEmpty()) return;
    ProjectManager::syncScenesBeforeSave(m_sceneMap);
    try {
        if (importing) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) throw file.errorString();
            auto bytes=file.readAll();
            if (file.error()!=QFileDevice::NoError) throw file.errorString();
            ProjectEdits edits(*m_project);
            int count=edits.importCsv(bytes);
            if (!count || QMessageBox::question(this,title,
                    tr("Add or update %1 variables by POU and name?").arg(count))!=QMessageBox::Yes) return;
            applyProjectEdits(edits);
        } else if (!csv) {
            if (!m_project->exportPlcOpen(path))
                throw tr("Could not export PLCopen XML to %1.").arg(path)+"\n"+m_project->errorString();
        } else {
            if (!m_project->filePath.isEmpty() && QFileInfo(path)==QFileInfo(m_project->filePath))
                throw tr("Choose a different file from the open project.");
            QSaveFile file(path);
            auto bytes=ProjectEdits(*m_project).csv();
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())
                throw file.errorString();
        }
        statusBar()->showMessage(tr("Completed %1").arg(path),5000);
    } catch (const QString& error) { QMessageBox::warning(this,title,error); }
}
