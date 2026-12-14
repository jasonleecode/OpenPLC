#include "LibraryPanel.h"
#include "BlockPropertiesDialog.h"
#include "../utils/TreeBranchStyle.h"
#include <QDrag>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QTextBrowser>
#include <QVBoxLayout>

using BlockLibrary::Definition;
Q_DECLARE_METATYPE(Definition)

namespace {
constexpr auto blockMime = "application/x-tizi-blocktype";
enum { DefinitionRole = Qt::UserRole + 1, ExpandedRole, SearchRole };

class LibraryTree final : public QTreeWidget {
    void startDrag(Qt::DropActions) override {
        auto* item = currentItem();
        if (!item || !item->data(0, DefinitionRole).isValid()) return;
        auto* mime = new QMimeData;
        mime->setData(blockMime, item->text(0).toUtf8());
        QDrag drag(this);
        drag.setMimeData(mime);
        drag.exec(Qt::CopyAction);
    }
};

QTreeWidgetItem* folder(QTreeWidgetItem* parent, const QString& name) {
    for (int i = 0; i < parent->childCount(); ++i)
        if (parent->child(i)->text(0) == name) return parent->child(i);
    auto* item = new QTreeWidgetItem(parent, {name});
    item->setIcon(0, QIcon(":/images/FOLDER.png"));
    item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
    return item;
}

bool setEntry(QTreeWidgetItem* item, const Definition& d) {
    const auto kind = d.function ? "function" : "functionBlock";
    const QStringList fields{d.name, kind, d.comment, d.inputs.join(" "), d.outputs.join(" "),
                             d.types(true, d.inputs).join(" "), d.types(false, d.outputs).join(" ")};
    const auto search = fields.join('\n');
    if (item->data(0, SearchRole).toString() == search) return false;
    item->setText(0, d.name);
    item->setIcon(0, QIcon(d.function ? ":/images/FUNCTION.png" : ":/images/FUNCTIONBLOCK.png"));
    item->setToolTip(0, d.comment.toHtmlEscaped());
    item->setData(0, Qt::UserRole, kind);
    item->setData(0, DefinitionRole, QVariant::fromValue(d));
    item->setData(0, SearchRole, search);
    return true;
}
}

LibraryPanel::LibraryPanel(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto* search = new QLineEdit;
    search->setObjectName("librarySearch");
    search->setPlaceholderText(tr("搜索名称、分类、说明、端口或类型"));
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    m_tree = new LibraryTree;
    m_tree->setObjectName("libraryTree");
    m_tree->setHeaderHidden(true);
    auto* style = new TreeBranchStyle;
    style->setParent(m_tree);
    m_tree->setStyle(style);
    m_tree->setDragDropMode(QAbstractItemView::DragOnly);
    m_tree->setDragEnabled(true);
    layout->addWidget(m_tree, 1);
    for (const auto& d : BlockLibrary::standard()) {
        auto* parent = m_tree->invisibleRootItem();
        for (const auto& name : d.category) parent = folder(parent, name);
        setEntry(new QTreeWidgetItem(parent), d);
    }
    m_users = folder(m_tree->invisibleRootItem(), "User-defined POU");
    m_preview = new QTextBrowser;
    m_preview->setObjectName("libraryPreview");
    m_preview->setMaximumHeight(168);
    m_preview->setMinimumHeight(80);
    m_preview->setPlaceholderText(tr("选中条目查看端口，双击或拖动插入，右键查看属性。"));
    layout->addWidget(m_preview);
    connect(search, &QLineEdit::textChanged, this, &LibraryPanel::filter);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, &LibraryPanel::preview);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](auto* item) {
        if (item->data(0, DefinitionRole).isValid()) emit insertRequested(item->text(0));
    });
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        auto* item = m_tree->itemAt(pos);
        if (!item || !item->data(0, DefinitionRole).isValid()) return;
        const auto d = item->data(0, DefinitionRole).value<Definition>();
        QMenu menu;
        auto* insert = menu.addAction(tr("插入"));
        auto* props = menu.addAction(tr("查看属性…"));
        auto* action = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (action == insert) emit insertRequested(d.name);
        if (action == props) {
            BlockPropertiesDialog dlg(d.name, d.function ? "function" : "functionBlock", d.comment,
                d.inputs, d.types(true, d.inputs), d.outputs, d.types(false, d.outputs), this);
            dlg.exec();
        }
    });
}

void LibraryPanel::setProject(ProjectModel* project) {
    if (m_project) disconnect(m_project, nullptr, this, nullptr);
    m_project = project;
    if (project) connect(project, &ProjectModel::changed, this, &LibraryPanel::updateUserBlocks);
    updateUserBlocks();
}

void LibraryPanel::updateUserBlocks() {
    int index = 0;
    bool changed = false;
    if (m_project) for (const auto* pou : m_project->pous) {
        if (pou->pouType == PouType::Program) continue;
        auto* item = m_users->child(index++);
        if (!item) item = new QTreeWidgetItem(m_users);
        changed |= setEntry(item, BlockLibrary::fromPou(*pou));
    }
    while (m_users->childCount() > index) {
        delete m_users->takeChild(index);
        changed = true;
    }
    if (changed) filter(m_query);
}

void LibraryPanel::filter(const QString& query) {
    const QString text = query.trimmed();
    const bool wasSearching = !m_query.isEmpty();
    m_query = text;
    auto visit = [&](auto&& self, QTreeWidgetItem* item, bool parentMatch) -> bool {
        const bool group = !item->data(0, DefinitionRole).isValid();
        const auto fields = group ? item->text(0) : item->data(0, SearchRole).toString();
        const bool match = parentMatch || fields.contains(text, Qt::CaseInsensitive);
        bool visible = match;
        if (group) {
            if (!wasSearching && !text.isEmpty()) item->setData(0, ExpandedRole, item->isExpanded());
            for (int i = 0; i < item->childCount(); ++i)
                visible |= self(self, item->child(i), match);
            if (!text.isEmpty()) item->setExpanded(visible);
            else if (wasSearching) item->setExpanded(item->data(0, ExpandedRole).toBool());
        }
        item->setHidden(!visible);
        return visible;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        visit(visit, m_tree->topLevelItem(i), false);
    preview();
}

void LibraryPanel::preview() {
    auto* item = m_tree->currentItem();
    if (!item || item->isHidden() || !item->data(0, DefinitionRole).isValid()) {
        m_preview->clear();
        return;
    }
    const auto d = item->data(0, DefinitionRole).value<Definition>();
    QStringList lines{QString("<b>%1</b> · %2").arg(d.name.toHtmlEscaped(),
                      d.function ? "Function" : "Function Block")};
    if (!d.comment.isEmpty()) lines << d.comment.toHtmlEscaped();
    for (bool input : {true, false}) {
        QStringList pins;
        for (const auto& pin : input ? d.inputs : d.outputs)
            pins << pin.toHtmlEscaped() + " : " + d.type(input, pin).toHtmlEscaped();
        if (!pins.isEmpty()) lines << (input ? "<b>IN</b> " : "<b>OUT</b> ") + pins.join(", ");
    }
    if (d.extensible) lines << tr("画布上右键可增减输入端口");
    m_preview->setHtml(lines.join("<br>"));
}

LibraryTextEdit::LibraryTextEdit(ProjectModel* project, PouModel* pou)
    : m_project(project), m_pou(pou) {}

bool LibraryTextEdit::canInsertFromMimeData(const QMimeData* source) const {
    return source->hasFormat(blockMime) || QPlainTextEdit::canInsertFromMimeData(source);
}

void LibraryTextEdit::insertFromMimeData(const QMimeData* source) {
    if (source->hasFormat(blockMime)) insertBlock(QString::fromUtf8(source->data(blockMime)));
    else QPlainTextEdit::insertFromMimeData(source);
}

void LibraryTextEdit::insertBlock(const QString& name) {
    if (!m_project || !m_project->pous.contains(m_pou) || isReadOnly()) return;
    const auto d = BlockLibrary::lookup(name, m_project);
    if (d.name.isEmpty() || (d.user && !d.name.compare(m_pou->name, Qt::CaseInsensitive))) {
        emit message(tr("无法插入未知的库条目或调用当前 POU 自身"));
        return;
    }
    auto cursor = textCursor();
    QString selected = cursor.selectedText().trimmed();
    QString callee = d.name;
    if (callee.startsWith("*_TO_")) {
        const auto sources = BlockLibrary::conversionSources(callee.mid(5));
        QString type;
        for (const auto& v : m_pou->variables)
            if (!v.name.compare(selected, Qt::CaseInsensitive) && sources.contains(v.type.toUpper()))
                type = v.type.toUpper();
        if (type.isEmpty()) type = QInputDialog::getItem(this, callee, tr("输入类型"), sources, sources.indexOf("INT"), false);
        if (type.isEmpty()) return;
        callee.replace(0, 1, type);
    }
    if (!d.function) {
        QSet<QString> used{m_pou->name.toUpper()};
        QString instance;
        for (const auto& v : m_pou->variables) {
            used.insert(v.name.toUpper());
            if (!v.name.compare(selected, Qt::CaseInsensitive) && !v.type.compare(d.name, Qt::CaseInsensitive))
                instance = v.name;
        }
        if (instance.isEmpty()) {
            int n = 0;
            do { instance = d.name + "_" + QString::number(n++); } while (used.contains(instance.toUpper()));
            VariableDecl decl;
            decl.name = instance;
            decl.type = d.name;
            decl.varClass = "Local";
            m_pou->variables.append(decl);
            emit declarationsChanged();
        } else selected.clear();
        callee = instance;
    }
    const bool il = m_pou->language == PouLanguage::IL;
    QStringList args;
    for (const auto& pin : d.inputs) {
        if (!d.function && pin == "EN") continue;
        const auto value = args.isEmpty() && !selected.isEmpty() ? selected : QString("arg%1").arg(args.size()+1);
        // IL reserves S, R, LD and other standard FB pin names as operators.
        // The library orders standard FB inputs exactly as declared in matiec.
        const bool positional = (!il && d.function && !d.user) || (il && !d.function && !d.user);
        args << (positional ? value : pin + " := " + value);
    }
    static const QSet<QString> operators{"AND","OR","XOR","ADD","SUB","MUL","DIV","MOD","GT","GE","EQ","NE","LE","LT"};
    QString call;
    if (!il) call = callee + "(" + args.join(", ") + (d.function ? ")" : ");");
    else if (!d.function && !d.user) call = "CAL " + callee + "(" + args.join(", ") + ")";
    else if (callee == "NOT") call = "LDN " + (selected.isEmpty() ? "arg1" : selected);
    else if (operators.contains(callee)) call = callee + " " + (selected.isEmpty() ? "arg1" : selected);
    else call = (d.function ? "" : "CAL ") + callee + "(\n    " + args.join(",\n    ") + "\n)";
    const int start = cursor.selectionStart();
    cursor.insertText(call);
    const QString placeholder = selected.isEmpty() ? "arg1" : "arg2";
    const int pos = call.indexOf(placeholder, call.indexOf(callee) + callee.size());
    if (pos >= 0) {
        cursor.setPosition(start + pos);
        cursor.setPosition(start + pos + placeholder.size(), QTextCursor::KeepAnchor);
    }
    setTextCursor(cursor);
    setFocus();
}
