#include "UiLanguage.h"
#include "FirmwareBlocks.h"
#include "LibraryPanel.h"
#include "../plugins/LibraryPlugins.h"
#include "BlockPropertiesDialog.h"
#include "../utils/TreeBranchStyle.h"
#include <QDrag>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QStyleOptionFrame>
#include <QMimeData>
#include <QTextBrowser>
#include <QVBoxLayout>

using BlockLibrary::Definition;
Q_DECLARE_METATYPE(Definition)

namespace {
constexpr auto blockMime = "application/x-tizi-blocktype";
enum { DefinitionRole = Qt::UserRole + 1, ExpandedRole, SearchRole, CategoryRole };

class LibrarySearch final : public QLineEdit {
public:
    void refreshHint() {
        const auto full = LibraryPanel::tr("Search names, categories, descriptions, pins or types");
        const auto brief = LibraryPanel::tr("Search library…");
        QStyleOptionFrame frame;
        initStyleOption(&frame);
        const auto area = style()->subElementRect(QStyle::SE_LineEditContents, &frame, this);
        setPlaceholderText(fontMetrics().horizontalAdvance(full) + 6 <= area.width() ? full : brief);
        setToolTip(full);
        setAccessibleName(brief);
        setAccessibleDescription(full);
    }
protected:
    void resizeEvent(QResizeEvent* event) override {
        QLineEdit::resizeEvent(event);
        refreshHint();
    }
    void changeEvent(QEvent* event) override {
        QLineEdit::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            refreshHint();
    }
};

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
    item->setData(0, CategoryRole, name);
    item->setIcon(0, QIcon(":/images/FOLDER.png"));
    item->setFlags(item->flags() & ~Qt::ItemIsDragEnabled);
    return item;
}

QString description(const Definition& d) {
    return d.user ? d.comment : UiLanguage::libraryText(d.comment);
}

bool setEntry(QTreeWidgetItem* item, const Definition& d) {
    const auto kind = d.function ? "function" : "functionBlock";
    const QStringList fields{d.name, kind, d.comment, description(d),
                             d.function ? LibraryPanel::tr("Function") : LibraryPanel::tr("Function Block"), d.inputs.join(" "), d.outputs.join(" "),
                             d.types(true, d.inputs).join(" "), d.types(false, d.outputs).join(" ")};
    const auto search = fields.join('\n');
    if (item->data(0, SearchRole).toString() == search) return false;
    item->setText(0, d.name);
    item->setIcon(0, QIcon(d.function ? ":/images/FUNCTION.png" : ":/images/FUNCTIONBLOCK.png"));
    item->setToolTip(0, description(d).toHtmlEscaped());
    item->setData(0, Qt::UserRole, kind);
    item->setData(0, DefinitionRole, QVariant::fromValue(d));
    item->setData(0, SearchRole, search);
    return true;
}
}

LibraryPanel::LibraryPanel(QWidget* parent, const QString& plugins) : QWidget(parent),
    m_pluginDirectory(plugins.isEmpty() ? LibraryPlugins::defaultDirectory() : plugins) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);
    auto* search = new LibrarySearch;
    search->setObjectName("librarySearch");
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
    UiLanguage::bind(this, [this, search] {
        search->refreshHint();
        m_preview->setPlaceholderText(tr("Select to preview pins. Double-click or drag to insert. Right-click for properties."));
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
            auto* item = *it;
            if (item == m_users) item->setText(0, tr("User-defined POU"));
            else if (item->data(0, CategoryRole).isValid())
                item->setText(0, UiLanguage::libraryText(item->data(0, CategoryRole).toString()));
            else setEntry(item, item->data(0, DefinitionRole).value<Definition>());
        }
        filter(m_query);
    });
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
        auto* insert = menu.addAction(tr("Insert"));
        auto* props = menu.addAction(tr("View Properties…"));
        auto* action = menu.exec(m_tree->viewport()->mapToGlobal(pos));
        if (action == insert) emit insertRequested(d.name);
        if (action == props) {
            BlockPropertiesDialog dlg(d.name, d.function ? "function" : "functionBlock", description(d),
                d.inputs, d.types(true, d.inputs), d.outputs, d.types(false, d.outputs), this);
            dlg.exec();
        }
    });
}

void LibraryPanel::setProject(ProjectModel* project) {
    if (m_project) disconnect(m_project, nullptr, this, nullptr);
    m_project = project;
    m_driverKey.clear();
    disconnect(&m_watcher, nullptr, this, nullptr);
    auto reload = [this] { m_driverKey.clear(); updateUserBlocks(); };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, reload);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, reload);
    if (project) connect(project, &ProjectModel::changed, this, &LibraryPanel::updateUserBlocks);
    updateUserBlocks();
}

void LibraryPanel::updateUserBlocks() {
    int index = 0;
    bool changed = false;
    const QStringList key = m_project ? QStringList{m_project->driver, m_project->targetType, m_project->mode}
                                      : QStringList{QString()};
    if (key != m_driverKey) {
        m_driverKey = key;
        const auto watched = m_watcher.files() + m_watcher.directories();
        if (!watched.isEmpty()) m_watcher.removePaths(watched);
        if (m_project) {
            auto dir = DriverModes::directory(m_project->driver, m_project->targetType);
            if (!dir.isEmpty()) m_watcher.addPaths({dir, dir + "/driver.json", QFileInfo(dir).absolutePath()});
        }
        delete m_firmware;
        m_firmware = nullptr;
        const auto firmware = FirmwareBlocks::available(m_project);
        for (const auto& d : firmware) {
            if (!m_firmware) {
                m_firmware = folder(m_tree->invisibleRootItem(), d.category.first());
                m_firmware->setText(0, UiLanguage::libraryText(d.category.first()));
            }
            setEntry(new QTreeWidgetItem(m_firmware), d);
        }
        delete m_plugins;
        m_plugins = nullptr;
        const auto catalogs = LibraryPlugins::load(m_pluginDirectory, m_watcher);
        if (!catalogs.isEmpty()) {
            QHash<QString, Definition> registry;
            for (const auto& d : BlockLibrary::standard()) registry.insert(d.name.toUpper(), d);
            for (const auto& d : firmware) registry.insert(d.name, d);
            for (auto it = catalogs.cbegin(); it != catalogs.cend(); ++it) {
                QTreeWidgetItem* category = nullptr;
                for (const auto& symbol : it.value()) {
                    if (!registry.contains(symbol)) continue;
                    if (!m_plugins) {
                        m_plugins = folder(m_tree->invisibleRootItem(), "Library plugins");
                        m_plugins->setText(0, UiLanguage::libraryText("Library plugins"));
                    }
                    if (!category) category = folder(m_plugins, it.key());
                    setEntry(new QTreeWidgetItem(category), registry.value(symbol));
                }
            }
        }
        changed = true;
    }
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
        const auto fields = group ? item->text(0) + "\n" + item->data(0, CategoryRole).toString() : item->data(0, SearchRole).toString();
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
                      d.function ? tr("Function") : tr("Function Block"))};
    if (d.firmwareId) lines << QString("0x%1 · ABI v%2 · %3 B").arg(d.firmwareId, 4, 16, QChar('0')).arg(d.abi).arg(d.stateBytes);
    if (!d.comment.isEmpty()) lines << description(d).toHtmlEscaped();
    for (bool input : {true, false}) {
        QStringList pins;
        for (const auto& pin : input ? d.inputs : d.outputs)
            pins << pin.toHtmlEscaped() + " : " + d.type(input, pin).toHtmlEscaped();
        if (!pins.isEmpty()) lines << (input ? tr("<b>Inputs</b> ") : tr("<b>Outputs</b> ")) + pins.join(", ");
    }
    if (d.extensible) lines << tr("Right-click the block on the canvas to add or remove inputs.");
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
    if (d.name.isEmpty() || !FirmwareBlocks::supports(m_project, d) || (d.user && !d.name.compare(m_pou->name, Qt::CaseInsensitive))) {
        emit message(tr("Unknown library entry or recursive POU call"));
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
        if (type.isEmpty()) type = QInputDialog::getItem(this, callee, tr("Input type"), sources, sources.indexOf("INT"), false);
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
        const auto value = d.firmwareId && pin == "PT" ? QStringLiteral("T#20ms") : args.isEmpty() && !selected.isEmpty() ? selected : QString("arg%1").arg(args.size()+1);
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
