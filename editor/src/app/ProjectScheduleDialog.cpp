#include "ProjectScheduleDialog.h"
#include "../core/models/ProjectModel.h"
#include "../core/models/IecType.h"
#include <QComboBox>
#include <QInputDialog>
#include <numeric>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {
QDomElement append(QDomElement parent, const QString& tag, const QString& name = {})
{
    auto e = parent.ownerDocument().createElement(tag);
    if (!name.isEmpty()) e.setAttribute("name", name);
    // Keep the PLCopen child order even when a global is added after a task.
    static const QStringList order{"globalVars", "resource", "task", "pouInstance", "addData", "documentation"};
    const int rank = order.indexOf(tag);
    auto before = parent.firstChildElement();
    while (!before.isNull() && (rank < 0 || order.indexOf(before.tagName()) <= rank))
        before = before.nextSiblingElement();
    if (before.isNull()) parent.appendChild(e);
    else parent.insertBefore(e, before);
    return e;
}

QString label(const QString& tag)
{
    if (tag == "configuration") return ProjectScheduleDialog::tr("Configuration");
    if (tag == "resource") return ProjectScheduleDialog::tr("Resource");
    if (tag == "task") return ProjectScheduleDialog::tr("Task");
    if (tag == "pouInstance") return ProjectScheduleDialog::tr("Program instance");
    if (tag == "variable") return ProjectScheduleDialog::tr("Global variable");
    return {};
}
}

ProjectScheduleDialog::ProjectScheduleDialog(ProjectModel* model, QWidget* parent)
    : QDialog(parent), project(model), draft(model->configurations.cloneNode(true).toDocument())
{
    setWindowTitle(tr("Resources, tasks and global variables"));
    resize(1010, 520);
    auto* layout = new QVBoxLayout(this);
    auto* help = new QLabel(tr("Select a parent to add an item. Use a TIME literal such as T#10ms for the period. "
                               "An explicit schedule replaces automatic program bindings. Remove all configurations to restore automatic bindings."));
    help->setWordWrap(true);
    layout->addWidget(help);
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    for (const QString tag : {"configuration", "resource", "task", "pouInstance", "variable"}) {
        auto* button = new QPushButton("+ " + label(tag));
        button->setAutoDefault(false);
        button->setObjectName("add_" + tag);
        connect(button, &QPushButton::clicked, this, [this, tag] { add(tag); });
        actions->addWidget(button);
    }
    for (int direction : {-1, 1, 0}) {
        auto* button = new QPushButton(direction < 0 ? tr("Up") : direction ? tr("Down") : tr("Move to…"));
        button->setAutoDefault(false);
        button->setObjectName(direction < 0 ? "scheduleUp" : direction ? "scheduleDown" : "scheduleMove");
        connect(button, &QPushButton::clicked, this, [this, direction] { moveSelected(direction); });
        actions->addWidget(button);
    }
    actions->addStretch();
    auto* remove = new QPushButton(tr("Remove"));
    remove->setAutoDefault(false);
    remove->setObjectName("removeScheduleItem");
    connect(remove, &QPushButton::clicked, this, &ProjectScheduleDialog::removeSelected);
    actions->addWidget(remove);

    tree = new QTreeWidget;
    tree->setObjectName("scheduleTree");
    tree->setHeaderLabels({tr("Item"), tr("Name"), tr("Period / type"), tr("Priority / initial value"),
                           tr("Address / event"), tr("Qualifier / startup"), tr("Watchdog")});
    tree->setColumnWidth(0, 235);
    tree->setColumnWidth(1, 175);
    tree->setColumnWidth(2, 155);
    tree->setColumnWidth(3, 172);
    tree->setColumnWidth(4, 120);
    tree->setAlternatingRowColors(true);
    layout->addWidget(tree, 1);
    error = new QLabel;
    error->setObjectName("scheduleError");
    error->setTextFormat(Qt::PlainText);
    error->setWordWrap(true);
    layout->addWidget(error);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &ProjectScheduleDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    for (auto* pou : project->pous)
        if (pou->pouType == PouType::Program) programs << pou->name;
    if (draft.documentElement().isNull()) {
        draft = QDomDocument();
        draft.appendChild(draft.createElement("configurations"));
    }
    auto root = draft.documentElement();
    if (!project->hasSchedule()) {
        auto resource = append(append(root, "configuration", "config"), "resource", "resource1");
        int index = 0;
        for (auto* pou : project->pous) {
            if (pou->pouType != PouType::Program) continue;
            auto suffix = ++index == 1 ? QString() : QString::number(index);
            auto task = append(resource, "task", "main_task" + suffix);
            task.setAttribute("interval", QString("T#%1ms").arg(pou->taskPeriodMs));
            task.setAttribute("priority", pou->taskPriority);
            append(task, "pouInstance", "main_instance" + suffix).setAttribute("typeName", pou->name);
            if (project->mode != "UCODE") break;
        }
    }
    auto* top = tree->invisibleRootItem();
    elements[top] = root;
    for (auto e = root.firstChildElement("configuration"); !e.isNull(); e = e.nextSiblingElement("configuration"))
        addRow(top, e);
    tree->expandAll();
    if (top->childCount()) tree->setCurrentItem(top->child(0));
}

QTreeWidgetItem* ProjectScheduleDialog::addRow(QTreeWidgetItem* parent, QDomElement e)
{
    const auto tag = e.tagName();
    auto* row = new QTreeWidgetItem(QStringList{label(tag)});
    int index = parent->childCount();
    if (tag == "variable" || tag == "task") {
        index = 0;
        while (index < parent->childCount()) {
            const auto other = elements.value(parent->child(index)).tagName();
            if (other != "variable" && other != tag) break;
            ++index;
        }
    }
    if (tag == "task" || tag == "pouInstance") {
        const auto next = e.nextSiblingElement(tag);
        if (!next.isNull()) for (int j = 0; j < parent->childCount(); ++j)
            if (elements.value(parent->child(j)) == next) { index = j; break; }
    }
    parent->insertChild(index, row);
    elements[row] = e;
    auto field = [&](int column, const QString& value) {
        auto* edit = new QLineEdit(value);
        edit->setFrame(false);
        tree->setItemWidget(row, column, edit);
        return edit;
    };
    auto attribute = [&](int column, const QString& key, const QString& fallback = QString()) {
        auto* edit = field(column, e.attribute(key, fallback));
        connect(edit, &QLineEdit::textChanged, this, [e, key](const QString& text) mutable {
            if (text.trimmed().isEmpty()) e.removeAttribute(key);
            else e.setAttribute(key, text.trimmed());
        });
    };
    attribute(1, "name");
    if (tag == "task") {
        attribute(2, "interval", "T#10ms");
        attribute(3, "priority", "0");
        if (project->mode == "UCODE") {
            attribute(4, "single");
            auto* type = new QComboBox;
            type->addItems({tr("Normal"), tr("Startup")});
            type->setCurrentIndex(e.attribute("startup") == "true");
            tree->setItemWidget(row, 5, type);
            connect(type, &QComboBox::currentIndexChanged, this, [e](int value) mutable {
                if (value) e.setAttribute("startup", "true");
                else e.removeAttribute("startup");
            });
            attribute(6, "watchdog");
        }
    } else if (tag == "pouInstance") {
        auto* combo = new QComboBox;
        combo->addItems(programs);
        const auto type = e.attribute("typeName");
        if (!programs.contains(type)) combo->addItem(type);
        combo->setCurrentText(type);
        tree->setItemWidget(row, 2, combo);
        connect(combo, &QComboBox::currentTextChanged, this, [e](const QString& value) mutable {
            e.setAttribute("typeName", value);
        });
    } else if (tag == "variable") {
        field(2, IecType::display(e.firstChildElement("type")));
        const auto init = e.firstChildElement("initialValue");
        auto* value = field(3, init.firstChildElement("simpleValue").attribute("value"));
        value->setEnabled(init.isNull() || !init.firstChildElement("simpleValue").isNull());
        attribute(4, "address");
        auto* qualifier = new QComboBox;
        qualifier->addItems({"", "RETAIN", "NON_RETAIN", "CONSTANT"});
        const auto existing = IecType::qualifier(e.parentNode().toElement());
        if (qualifier->findText(existing) < 0) qualifier->addItem(existing);
        qualifier->setCurrentText(existing);
        tree->setItemWidget(row, 5, qualifier);
    }
    for (auto child = e.firstChildElement(); !child.isNull(); child = child.nextSiblingElement()) {
        if (child.tagName() == "globalVars") {
            for (auto var = child.firstChildElement("variable"); !var.isNull(); var = var.nextSiblingElement("variable"))
                addRow(row, var);
        } else if (!label(child.tagName()).isEmpty()) addRow(row, child);
    }
    return row;
}

void ProjectScheduleDialog::add(const QString& tag)
{
    error->clear();
    auto* parent = tree->currentItem();
    if (tag == "configuration") parent = tree->invisibleRootItem();
    auto accepts = [&](const QString& owner) {
        if (tag == "configuration") return owner == "configurations";
        if (tag == "resource") return owner == "configuration";
        if (tag == "task") return owner == "resource";
        if (tag == "variable") return owner == "resource" || owner == "configuration";
        return owner == "task" || owner == "resource";
    };
    while (parent && !accepts(elements[parent].tagName())) parent = parent->parent();
    if (!parent) return error->setText(tr("Select a suitable parent first."));
    if (tag == "pouInstance" && programs.isEmpty()) return error->setText(tr("Create a PROGRAM first."));
    auto owner = elements[parent];
    if (tag == "variable") owner = append(owner, "globalVars");
    QString prefix = tag == "pouInstance" ? "inst" : tag == "variable" ? "global" : tag;
    int n = 1;
    QSet<QString> names;
    for (const auto& e : elements) names.insert(e.attribute("name").toUpper());
    while (names.contains(prefix.toUpper() + QString::number(n))) ++n;
    auto e = append(owner, tag, prefix + QString::number(n));
    if (tag == "task") {
        e.setAttribute("interval", "T#10ms");
        e.setAttribute("priority", 0);
    } else if (tag == "pouInstance") e.setAttribute("typeName", programs.first());
    else if (tag == "variable") append(append(e, "type"), "BOOL");
    tree->setCurrentItem(addRow(parent, e));
    parent->setExpanded(true);
}

void ProjectScheduleDialog::moveSelected(int direction)
{
    auto* row = tree->currentItem();
    if (!row) return;
    auto e = elements.value(row);
    const auto tag = e.tagName();
    if (tag != "task" && tag != "pouInstance") return;
    auto* parent = row->parent();
    auto owner = elements.value(parent);
    if (direction) {
        auto other = direction < 0 ? e.previousSiblingElement(tag) : e.nextSiblingElement(tag);
        if (other.isNull()) return;
        if (direction < 0) owner.insertBefore(e, other);
        else owner.insertAfter(e, other);
    } else {
        QStringList options;
        QList<QTreeWidgetItem*> targets;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) {
            const auto target = elements.value(*it);
            if (*it == parent || (target.tagName() != "resource" &&
                                  !(tag == "pouInstance" && target.tagName() == "task"))) continue;
            QStringList path;
            for (auto* node = *it; node; node = node->parent()) path.prepend(elements.value(node).attribute("name"));
            options << path.join(" / ");
            targets << *it;
        }
        if (options.isEmpty()) return error->setText(tr("Select a suitable parent first."));
        const auto selected = QInputDialog::getItem(this, tr("Move to…"), label(tag), options, 0, false);
        if (selected.isEmpty()) return;
        parent = targets.at(options.indexOf(selected));
        auto placeholder = append(elements.value(parent), tag);
        placeholder.parentNode().replaceChild(e, placeholder);
    }
    for (int i = 0; i < row->childCount(); ++i) elements.remove(row->child(i));
    elements.remove(row);
    delete row;
    auto* moved = addRow(parent, e);
    parent->setExpanded(true);
    moved->setExpanded(true);
    tree->setCurrentItem(moved);
    error->clear();
}

void ProjectScheduleDialog::removeSelected()
{
    auto* row = tree->currentItem();
    if (!row) return;
    auto e = elements.value(row);
    auto parent = e.parentNode();
    parent.removeChild(e);
    if (parent.nodeName() == "globalVars" && !parent.hasChildNodes())
        parent.parentNode().removeChild(parent);
    auto forget = [&](auto&& self, QTreeWidgetItem* item) -> void {
        for (int i = 0; i < item->childCount(); ++i) self(self, item->child(i));
        elements.remove(item);
    };
    forget(forget, row);
    delete row;
    error->clear();
}

QString ProjectScheduleDialog::validate(QTreeWidgetItem* parent)
{
    static const QRegularExpression id("^[A-Za-z_][A-Za-z_0-9]*$");
    static const QRegularExpression period("^(T|TIME)#([0-9]{1,10})(MS|S|M|H)$", QRegularExpression::CaseInsensitiveOption);
    QSet<QString> names;
    for (int i = 0; i < parent->childCount(); ++i) {
        auto* row = parent->child(i);
        auto e = elements[row];
        const auto tag = e.tagName();
        const auto name = e.attribute("name");
        auto fail = [&](const QString& reason) {
            tree->setCurrentItem(row);
            return label(tag) + " " + name + " — " + reason;
        };
        if (!id.match(name).hasMatch() || names.contains(name.toUpper()))
            return fail(tr("Use a unique IEC identifier."));
        names.insert(name.toUpper());
        if (tag == "configuration") {
            const auto count = e.elementsByTagName("resource").size();
            if (!count || (project->mode == "UCODE" && (parent->childCount() != 1)))
                return fail(tr("UCODE requires one configuration with at least one resource."));
        } else if (tag == "task") {
            bool ok = false;
            const int priority = e.attribute("priority", "0").toInt(&ok);
            auto match = period.match(e.attribute("interval", "T#10ms"));
            const auto unit = match.captured(3).toUpper();
            const qint64 scale = unit == "H" ? 3600000 : unit == "M" ? 60000 : unit == "S" ? 1000 : 1;
            const auto amount = match.captured(2).toInt();
            const bool startup = e.attribute("startup") == "true";
            const auto event = e.attribute("single");
            if (!event.isEmpty() && (startup || !id.match(event).hasMatch()))
                return fail(tr("Use a BOOL global for the event or select startup."));
            const auto watchdog = period.match(e.attribute("watchdog"));
            const auto wUnit = watchdog.captured(3).toUpper();
            const qint64 wScale = wUnit == "H" ? 3600000 : wUnit == "M" ? 60000 : wUnit == "S" ? 1000 : 1;
            if (e.hasAttribute("watchdog") && (!watchdog.captured(2).toInt() || watchdog.captured(2).toInt()*wScale > 2147483647))
                return fail(tr("Invalid watchdog duration."));
            const auto ms = startup || !event.isEmpty() ? 10 : amount * scale;
            baseMs = std::gcd(baseMs, ms);
            if (!ok || priority < 0 || priority > 65535 || ms <= 0 || ms > 2147483647)
                return fail(tr("Provide a positive periodic interval and priority 0–65535."));
            if (!row->childCount()) return fail(tr("Bind a program instance to this task."));
        } else if (tag == "resource") {
            if (project->mode == "UCODE") {
                QSet<QString> globalNames;
                for (const auto& owner : {e.parentNode().toElement(), e}) {
                    for (auto group = owner.firstChildElement("globalVars"); !group.isNull(); group = group.nextSiblingElement("globalVars")) {
                        for (auto var = group.firstChildElement("variable"); !var.isNull(); var = var.nextSiblingElement("variable")) {
                            const auto key = var.attribute("name").toUpper();
                            if (globalNames.contains(key)) return fail(tr("Duplicate global variable %1.").arg(key));
                            globalNames.insert(key);
                        }
                    }
                }
            }
            if (!e.firstChildElement("pouInstance").isNull()) baseMs = std::gcd(baseMs, 10);
            QSet<QString> instances;
            const auto bindings = e.elementsByTagName("pouInstance");
            if (bindings.isEmpty()) return fail(tr("Bind at least one program."));
            for (int j = 0; j < bindings.size(); ++j) {
                const auto key = bindings.at(j).toElement().attribute("name").toUpper();
                if (instances.contains(key)) return fail(tr("Duplicate program instance."));
                instances.insert(key);
            }
        } else if (tag == "pouInstance" && !programs.contains(e.attribute("typeName"))) {
            return fail(tr("Select an existing PROGRAM."));
        } else if (tag == "variable") {
            auto text = [&](int column) { return static_cast<QLineEdit*>(tree->itemWidget(row, column))->text().trimmed(); };
            auto type = e.firstChildElement("type");
            if (text(2) != IecType::display(type)) {
                auto replacement = draft.createElement("type");
                try { replacement.appendChild(IecType::toXml(draft, text(2))); }
                catch (const QString& message) { return fail(message); }
                if (type.isNull()) e.insertBefore(replacement, e.firstChild());
                else e.replaceChild(replacement, type);
            }
            auto init = e.firstChildElement("initialValue");
            auto value = init.firstChildElement("simpleValue");
            if (!text(3).isEmpty()) {
                if (init.isNull()) init = append(e, "initialValue");
                if (value.isNull()) value = append(init, "simpleValue");
                value.setAttribute("value", text(3));
            } else if (!value.isNull()) e.removeChild(init);
            auto group = e.parentNode().toElement();
            const auto qualifier = static_cast<QComboBox*>(tree->itemWidget(row, 5))->currentText();
            if (qualifier != IecType::qualifier(group)) {
                if (group.elementsByTagName("variable").size() > 1) {
                    group = append(group.parentNode().toElement(), "globalVars");
                    group.appendChild(e);
                }
                IecType::setQualifier(group, qualifier);
            }
        }
        const auto childError = validate(row);
        if (!childError.isEmpty()) return childError;
    }
    return {};
}

void ProjectScheduleDialog::accept()
{
    baseMs = 0;
    const auto message = validate(tree->invisibleRootItem());
    if (!message.isEmpty()) return error->setText(message);
    if (project->mode == "UCODE" && baseMs > 65535)
        return error->setText(tr("Base scan period must be 1–65535 ms."));
    project->configurations = draft;
    project->markDirty();
    QDialog::accept();
}
