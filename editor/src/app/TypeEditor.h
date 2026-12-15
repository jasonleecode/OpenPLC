#pragma once
#include "../core/models/ProjectModel.h"
#include "../core/models/IecType.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

class TypeEditor final : public QDialog {
    Q_OBJECT
public:
    TypeEditor(ProjectModel* model, QWidget* owner) : QDialog(owner), project(model) {
        setWindowTitle(tr("User-defined types"));
        resize(740, 400);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(new QLabel(tr("Examples: INT, ARRAY [1..8] OF INT, (Idle, Run), STRUCT x:INT; y:BOOL; END_STRUCT")));
        table = new QTableWidget(0, 2);
        table->setObjectName("typeTable");
        table->setHorizontalHeaderLabels({tr("Name"), tr("Declaration")});
        table->horizontalHeader()->setStretchLastSection(true);
        layout->addWidget(table);
        for (auto e = model->dataTypes.documentElement().firstChildElement("dataType"); !e.isNull();
             e = e.nextSiblingElement("dataType")) {
            originals << e;
            add(e.attribute("name"), display(e.firstChildElement("baseType")), originals.size()-1);
        }
        error = new QLabel;
        error->setTextFormat(Qt::PlainText);
        layout->addWidget(error);
        auto* actions = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        connect(actions->addButton("+", QDialogButtonBox::ActionRole), &QPushButton::clicked, this,
                [this] { add({}, "INT", -1); table->setCurrentCell(table->rowCount()-1, 0); });
        connect(actions->addButton("−", QDialogButtonBox::ActionRole), &QPushButton::clicked, this,
                [this] { table->removeRow(table->currentRow()); });
        connect(actions, &QDialogButtonBox::accepted, this, &TypeEditor::accept);
        connect(actions, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(actions);
    }
    void accept() override {
        QDomDocument doc = project->dataTypes.cloneNode(true).toDocument();
        if (doc.documentElement().isNull()) {
            doc = QDomDocument();
            doc.appendChild(doc.createElement("dataTypes"));
        }
        auto root = doc.documentElement();
        while (!root.firstChildElement("dataType").isNull()) root.removeChild(root.firstChildElement("dataType"));
        QMap<QString,QDomElement> types;
        try {
            for (int row = 0; row < table->rowCount(); ++row) {
                auto* item = table->item(row,0);
                auto name = item->text().trimmed();
                auto key = name.toUpper();
                if (!identifier(name) || types.contains(key) || IecType::builtins().contains(key))
                    throw tr("Invalid or duplicate name %1").arg(name);
                auto original = originals.value(item->data(Qt::UserRole).toInt());
                auto e = original.isNull() ? doc.createElement("dataType") : doc.importNode(original, true).toElement();
                e.setAttribute("name",name);
                auto old = e.firstChildElement("baseType");
                auto declaration = table->item(row,1)->text().trimmed();
                if (old.isNull() || display(old) != declaration) {
                    auto base = parse(doc, declaration);
                    if (old.isNull()) e.appendChild(base);
                    else e.replaceChild(base, old);
                }
                types[key] = e;
                root.appendChild(e);
            }
            QSet<QString> done, active;
            auto visit = [&](auto&& self, const QString& key) -> void {
                if (done.contains(key)) return;
                if (!types.contains(key) || active.contains(key)) throw tr("Unknown or recursive type %1").arg(key);
                active.insert(key);
                auto deps = types[key].elementsByTagName("derived");
                for (int i = 0; i < deps.size(); ++i) self(self, deps.at(i).toElement().attribute("name").toUpper());
                active.remove(key);
                done.insert(key);
            };
            for (auto key : types.keys()) visit(visit, key);
        } catch (const QString& message) { error->setText(message); return; }
        project->dataTypes = doc;
        project->markDirty();
        QDialog::accept();
    }
private:
    ProjectModel* project;
    QTableWidget* table;
    QLabel* error;
    QList<QDomElement> originals;
    void add(QString name, QString body, int source) {
        int row = table->rowCount();
        table->insertRow(row);
        table->setItem(row,0,new QTableWidgetItem(name));
        table->item(row,0)->setData(Qt::UserRole, source);
        table->setItem(row,1,new QTableWidgetItem(body));
    }
    static bool identifier(const QString& name) {
        static const QRegularExpression id("^[a-zA-Z_][a-zA-Z_0-9]*$");
        return id.match(name).hasMatch();
    }
    static QString display(const QDomElement& base) {
        auto node = base.firstChildElement();
        QStringList fields;
        if (node.tagName() == "enum") {
            for (auto v = node.firstChildElement("values").firstChildElement("value"); !v.isNull(); v = v.nextSiblingElement("value"))
                fields << v.attribute("name");
            return "(" + fields.join(", ") + ")";
        }
        if (node.tagName() != "struct") return IecType::display(base);
        for (auto v = node.firstChildElement("variable"); !v.isNull(); v = v.nextSiblingElement("variable")) {
            auto init = v.firstChildElement("initialValue").firstChildElement("simpleValue").attribute("value");
            fields << v.attribute("name") + ":" + IecType::display(v.firstChildElement("type")) +
                      (init.isEmpty() ? QString() : " := " + init);
        }
        return "STRUCT " + fields.join("; ") + "; END_STRUCT";
    }
    static QDomElement parse(QDomDocument& doc, const QString& body) {
        auto child = [&](QDomElement parent, const QString& tag) {
            auto e = doc.createElement(tag);
            parent.appendChild(e);
            return e;
        };
        auto base = doc.createElement("baseType");
        bool enumeration = body.startsWith('(') && body.endsWith(')');
        if (!enumeration && !(body.startsWith("STRUCT ", Qt::CaseInsensitive) &&
                              body.endsWith("END_STRUCT", Qt::CaseInsensitive))) {
            base.appendChild(IecType::toXml(doc, body));
            return base;
        }
        auto group = enumeration ? child(child(base,"enum"),"values") : child(base,"struct");
        auto fields = enumeration ? body.mid(1,body.size()-2).split(',') :
                                    body.mid(7,body.size()-17).trimmed().split(';', Qt::SkipEmptyParts);
        if (fields.isEmpty()) throw tr("Empty declaration");
        QSet<QString> seen;
        for (auto field : fields) {
            QString name = (enumeration ? field : field.section(':',0,0)).trimmed();
            if (!identifier(name) || seen.contains(name.toUpper())) throw tr("Invalid or duplicate name %1").arg(name);
            seen.insert(name.toUpper());
            auto v = child(group, enumeration ? "value" : "variable");
            v.setAttribute("name",name);
            if (enumeration) continue;
            const auto rest = field.section(':',1);
            auto type = rest.section(":=",0,0).trimmed();
            child(v,"type").appendChild(IecType::toXml(doc,type));
            if (rest.contains(":=")) child(child(v,"initialValue"),"simpleValue").setAttribute("value",rest.section(":=",1).trimmed());
        }
        return base;
    }
};
