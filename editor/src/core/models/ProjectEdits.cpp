#include "ProjectEdits.h"
#include "IecType.h"
#include "BlockLibrary.h"
#include <QStringDecoder>
#include <functional>

namespace {
bool same(const QString& a, const QString& b)
{
    return !a.compare(b, Qt::CaseInsensitive);
}
bool identifier(const QString& name)
{
    static const QRegularExpression id("^[A-Za-z_][A-Za-z0-9_]*$");
    static const auto keywords = QStringLiteral("PROGRAM END_PROGRAM FUNCTION END_FUNCTION FUNCTION_BLOCK "
        "END_FUNCTION_BLOCK VAR VAR_INPUT VAR_OUTPUT VAR_IN_OUT VAR_EXTERNAL VAR_GLOBAL VAR_TEMP END_VAR "
        "IF ELSE ELSIF THEN END_IF FOR TO BY DO END_FOR WHILE END_WHILE REPEAT UNTIL END_REPEAT EXIT "
        "CASE OF END_CASE RETURN CONSTANT RETAIN NON_RETAIN AT OR XOR AND NOT MOD TRUE FALSE TYPE "
        "END_TYPE ARRAY STRUCT END_STRUCT CONFIGURATION RESOURCE TASK WITH").split(' ');
    return id.match(name).hasMatch() && !keywords.contains(name.toUpper()) && !IecType::builtins().contains(name.toUpper());
}
template<class Visit> void walk(QDomElement e, const Visit& visit)
{
    if (e.isNull()) return;
    visit(e);
    for (auto c=e.firstChildElement(); !c.isNull(); c=c.nextSiblingElement()) walk(c,visit);
}
QString body(const PouModel& unit)
{
    return unit.graphicalXml.mid(unit.graphicalXml.indexOf('\n')+1);
}
void updateGraph(PouModel& unit, const std::function<void(QDomElement)>& edit)
{
    if (unit.graphicalXml.isEmpty()) return;
    QDomDocument doc;
    if (!doc.setContent(body(unit))) throw ProjectEdits::tr("Invalid diagram in %1.").arg(unit.name);
    const auto before = doc.toString(2);
    edit(doc.documentElement());
    const auto after = doc.toString(2);
    if (after != before) unit.graphicalXml = PouModel::langToString(unit.language)+"\n"+after;
}
bool expressionTag(const QString& tag)
{
    return tag=="expression" || tag=="variable" || tag=="ST" || tag=="IL";
}
template<class Edit> void textNodes(QDomElement e, Edit edit)
{
    for (auto n=e.firstChild(); !n.isNull(); n=n.nextSibling()) {
        if (n.isElement()) textNodes(n.toElement(),edit);
        else if (n.isText() || n.isCDATASection()) {
            auto text = n.nodeValue();
            edit(text);
            if (text != n.nodeValue()) n.setNodeValue(text);
        }
    }
}
QStringList header()
{
    return {"POU","Name","Class","Type","InitialValue","Comment","Address","Qualifier"};
}
}

ProjectEdits::ProjectEdits(ProjectModel& p)
    : project(p), schedule(p.configurations.cloneNode(true).toDocument()), types(p.dataTypes.cloneNode(true).toDocument())
{
    for (auto* unit : p.pous) units.append(*unit);
}

void ProjectEdits::apply()
{
    for (int i=0; i<units.size(); ++i) *project.pous[i] = units[i];
    project.configurations = schedule;
    project.dataTypes = types;
    project.markDirty();
}

QList<ProjectEdits::Hit> ProjectEdits::find(const QString& text, bool matchCase, bool wholeWord,
                                            const QString* replacement)
{
    QList<Hit> hits;
    if (text.isEmpty()) return hits;
    QString pattern = QRegularExpression::escape(text);
    if (wholeWord) pattern = "(?<![\\p{L}\\p{N}_])"+pattern+"(?![\\p{L}\\p{N}_])";
    QRegularExpression re(pattern, matchCase ? QRegularExpression::NoPatternOption :
                                            QRegularExpression::CaseInsensitiveOption);
    for (int i=0; i<units.size(); ++i) {
        auto& unit = units[i];
        auto scan = [&](QString& field, const QString& label, int row=-1, int col=-1, int node=-1, bool declaration=false) {
            if (declaration && replacement) return;
            auto it = re.globalMatch(field);
            QString result;
            int last=0;
            while (it.hasNext()) {
                const auto match = it.next();
                int pos = match.capturedStart(), len = match.capturedLength();
                auto snippet = field.mid(qMax(0,pos-36), len+76).simplified();
                hits.append({project.pous[i],label,snippet,row,col,node,pos,len,declaration});
                if (replacement) {
                    result += field.mid(last,pos-last) + *replacement;
                    last = pos+len;
                }
            }
            if (last) field = result + field.mid(last);
        };
        scan(unit.code, PouModel::langToString(unit.language));
        scan(unit.description, tr("Description"), -1, 0);
        for (int j=0; j<unit.variables.size(); ++j) {
            auto& v=unit.variables[j];
            scan(v.name, tr("Declaration"), j, 1, -1, true);
            scan(v.type, v.name, j, 3, -1, true);
            scan(v.initValue, v.name, j, 4);
            scan(v.comment, v.name, j, 5);
        }
        scan(unit.name, tr("Declaration"), -1, 1, -1, true);
        updateGraph(unit, [&](QDomElement root) {
            walk(root, [&](QDomElement e) {
                const auto tag = e.tagName();
                if (!expressionTag(tag) && tag!="content" && tag!="networkNote") return;
                if (tag=="variable" && e.hasAttribute("formalParameter")) return;
                auto parent=e;
                while (!parent.isNull() && !parent.hasAttribute("localId")) parent=parent.parentNode().toElement();
                if (parent.isNull()) return;
                const int id=parent.attribute("localId").toInt();
                textNodes(e, [&](QString& value) { scan(value, "#"+QString::number(id), -1,-1,id); });
            });
        });
    }
    return hits;
}

QByteArray ProjectEdits::csv() const
{
    QByteArray out = QByteArray::fromHex("efbbbf");
    auto record = [&](QStringList fields) {
        for (auto& v : fields) v = '"'+v.replace("\"","\"\"")+'"';
        out += fields.join(',').toUtf8()+"\r\n";
    };
    record(header());
    for (const auto& unit : units)
        for (const auto& v : unit.variables)
            record({unit.name,v.name,v.varClass,v.type,v.initValue,v.comment,v.address,v.qualifier});
    return out;
}

int ProjectEdits::importCsv(const QByteArray& bytes)
{
    QStringDecoder utf8(QStringDecoder::Utf8, QStringConverter::Flag::Stateless);
    const QString text = utf8(bytes);
    if (utf8.hasError() || text.contains(QChar::Null)) throw tr("Expected a UTF-8 CSV file.");
    QList<QStringList> rows;
    QStringList row;
    QString field;
    bool quoted=false, closed=false;
    for (int i=0; i<=text.size(); ++i) {
        const QChar c=i==text.size() ? QChar('\n') : text[i];
        if (quoted) {
            if (c!='"') field+=c;
            else if (i+1<text.size() && text[i+1]=='"') { field+='"'; ++i; }
            else { quoted=false; closed=true; }
        } else if (c==',' || c=='\n' || c=='\r') {
            row << field;
            field.clear();
            closed=false;
            if (c!=',') {
                if (row.size()!=1 || !row.first().isEmpty()) rows.append(row);
                row.clear();
                if (c=='\r' && i+1<text.size() && text[i+1]=='\n') ++i;
            }
        } else if (closed || (c=='"' && !field.isEmpty())) throw tr("Invalid CSV quoting.");
        else if (c=='"') quoted=true;
        else field+=c;
    }
    if (quoted) throw tr("Invalid CSV quoting.");
    if (rows.isEmpty() || rows.takeFirst()!=header()) throw tr("Expected CSV header %1.").arg(header().join(','));
    QSet<QString> seen;
    QHash<QString,int> owners;
    QHash<QString,int> indices;
    for (int i=0; i<units.size(); ++i) {
        const auto key = units[i].name.toUpper();
        owners.insert(key,i);
        int j=0;
        for (const auto& v : units[i].variables) indices.insert(key+"."+v.name.toUpper(),j++);
    }
    const QStringList classes{"Local","Input","Output","InOut","External","Temp","Global"};
    QDomDocument qualifierDoc;
    auto group=qualifierDoc.createElement("localVars");
    static const QRegularExpression location("^%[IQM][XBWDL]?[0-9]+(?:[.][0-9]+)*$", QRegularExpression::CaseInsensitiveOption);
    int n=1;
    for (auto fields : rows) {
        ++n;
        if (fields.size()!=8) throw tr("Invalid CSV record %1.").arg(n);
        for (int k : {0,1,2,3,6,7}) fields[k]=fields[k].trimmed();
        const auto owner=fields[0].toUpper(), key=owner+"."+fields[1].toUpper();
        IecType::setQualifier(group,fields[7]);
        fields[7]=IecType::qualifier(group);
        if (!owners.contains(owner) || seen.contains(key) || !identifier(fields[1]) ||
            !classes.contains(fields[2]) || (group.hasAttribute("retain") && group.hasAttribute("nonretain")) ||
            (!fields[6].isEmpty() && !location.match(fields[6]).hasMatch()))
            throw tr("Invalid or duplicate variable in record %1 (%2).").arg(n).arg(key);
        seen.insert(key);
        auto& variables=units[owners.value(owner)].variables;
        if (!indices.contains(key)) {
            indices.insert(key,variables.size());
            variables.append(VariableDecl{});
        }
        auto& v=variables[indices.value(key)];
        v.name=fields[1]; v.varClass=fields[2]; v.type=IecType::normalized(fields[3]);
        v.initValue=fields[4]; v.comment=fields[5]; v.address=fields[6]; v.qualifier=fields[7];
    }
    return rows.size();
}

void ProjectEdits::rename(PouModel* owner, const QString& variable, const QString& name)
{
    const int index=project.pous.indexOf(owner);
    if (index<0 || !identifier(name)) throw tr("Invalid or reserved IEC identifier %1.").arg(name);
    const bool pou=variable.isEmpty();
    const QString old=pou ? owner->name : variable;
    bool external=false, port=false, found=pou;
    for (const auto& v : owner->variables) {
        if (!pou && same(v.name,old)) {
            found=true;
            external=v.varClass=="External" || v.varClass=="Global";
            port=v.varClass=="Input" || v.varClass=="Output" || v.varClass=="InOut";
        } else if (same(v.name,name)) throw tr("Name already in use: %1").arg(name);
    }
    if (!found) throw tr("Unknown variable %1.").arg(old);
    if (pou && !same(old,name) && !BlockLibrary::lookup(name,&project).name.isEmpty())
        throw tr("Name already in use: %1").arg(name);
    for (const auto& p : units)
        if (&p!=&units[index] && same(p.name,name)) throw tr("Name already in use: %1").arg(name);
    if (!pou && same(owner->name,name)) throw tr("Name already in use: %1").arg(name);
    if (pou) walk(types.documentElement(), [&](QDomElement e) {
        if (e.tagName()=="dataType" && same(e.attribute("name"),name)) throw tr("Name already in use: %1").arg(name);
        if (e.tagName()=="derived" && same(e.attribute("name"),old)) e.setAttribute("name",name);
    });
    auto attr = [&](QDomElement e, const QString& key) {
        if (same(e.attribute(key),old)) e.setAttribute(key,name);
    };
    walk(schedule.documentElement(), [&](QDomElement e) {
        if (pou && e.tagName()=="pouInstance") attr(e,"typeName");
        if (pou && e.tagName()=="derived") attr(e,"name");
        if (external && e.tagName()=="task") attr(e,"single");
        if (external && e.tagName()=="variable" && e.parentNode().nodeName()=="globalVars") {
            if (same(e.attribute("name"),name) && !same(name,old)) throw tr("Name already in use: %1").arg(name);
            attr(e,"name");
        }
    });

    // Tokenise only the constructs relevant to bindings. Leave quoted text,
    // IEC comments, similarly named identifiers and unrelated fields intact.
    static const QRegularExpression tokens(R"re(\(\*[\s\S]*?\*\)|//[^\n]*|'(?:\$[\s\S]|''|[^'])*'|"(?:\$[\s\S]|""|[^"])*"|[A-Za-z_][A-Za-z0-9_]*|:=|=>|\S)re");
    for (int u=0; u<units.size(); ++u) {
        auto& unit=units[u];
        bool local=!pou && index==u;
        QSet<QString> calls;
        if (owner->pouType==PouType::Function) calls.insert(owner->name.toUpper());
        for (const auto& v : unit.variables) {
            if (same(v.type, owner->name)) calls.insert(v.name.toUpper());
            if (external && (v.varClass=="External" || v.varClass=="Global") && same(v.name,old)) local=true;
        }
        if (local) {
            for (auto& v : unit.variables) {
                if (same(v.name,old)) v.name=name;
                else if (same(v.name,name)) throw tr("Name already in use: %1").arg(name);
            }
        }
        auto rewrite = [&](QString& code) {
            if (!code.contains(old,Qt::CaseInsensitive)) return;
            QList<QRegularExpressionMatch> words;
            auto it=tokens.globalMatch(code);
            while (it.hasNext()) {
                auto token=it.next();
                if (!token.captured().startsWith("(*") && !token.captured().startsWith("//")) words << token;
            }
            auto word = [&](int pos) { return pos>=0 && pos<words.size() ? words[pos].captured() : QString(); };
            QList<QString> scopes;
            QList<int> positions;
            for (int i=0; i<words.size(); ++i) {
                auto current=word(i);
                if (current=="(") scopes << word(i-1).toUpper();
                if (current==")" && !scopes.isEmpty()) scopes.removeLast();
                if (!same(current,old)) continue;
                const bool member=word(i-1)==".";
                const bool formal=!scopes.isEmpty() && (word(i+1)==":=" || word(i+1)=="=>");
                if (pou) {
                    if (!member && !formal && owner->pouType==PouType::Function &&
                        (index==u || word(i+1)=="(" || unit.language==PouLanguage::IL)) positions << i;
                } else if (member) {
                    if (port && calls.contains(word(i-2).toUpper())) positions << i;
                } else if (formal) {
                    if (port && calls.contains(scopes.last())) positions << i;
                } else if (local && word(i-1)!="#" && word(i+1)!="#" && word(i-1)!="%") positions << i;
            }
            for (auto it=positions.crbegin(); it!=positions.crend(); ++it) {
                const auto& token=words[*it];
                code.replace(token.capturedStart(),token.capturedLength(),name);
            }
        };
        auto renameType = [&](QString& type) {
            if (!pou) return;
            if (same(type, old)) type=name;
            else if (type.startsWith("ARRAY",Qt::CaseInsensitive)) {
                const QRegularExpression tail("\\bOF\\s+("+QRegularExpression::escape(old)+")\\s*$", QRegularExpression::CaseInsensitiveOption);
                const auto match=tail.match(type);
                if (match.hasMatch()) type.replace(match.capturedStart(1),match.capturedLength(1),name);
            }
        };
        renameType(unit.returnType);
        for (auto& v : unit.variables) {
            renameType(v.type);
            rewrite(v.initValue);
        }
        rewrite(unit.code);
        auto rewriteXml = [&](QDomElement root) {
            QSet<QString> blocks;
            walk(root,[&](QDomElement e) {
                if (e.tagName()=="block" && same(e.attribute("typeName"),owner->name))
                    blocks.insert(e.attribute("localId"));
            });
            walk(root,[&](QDomElement e) {
                const auto tag=e.tagName();
                if (tag=="block") {
                    if (pou) attr(e,"typeName");
                    else if (local) attr(e,"instanceName");
                }
                if (port && tag=="connection" && blocks.contains(e.attribute("refLocalId"))) attr(e,"formalParameter");
                if (tag=="variable" && e.hasAttribute("formalParameter")) {
                    if (port && blocks.contains(e.parentNode().parentNode().toElement().attribute("localId")))
                        attr(e,"formalParameter");
                } else if (expressionTag(tag)) {
                    textNodes(e,rewrite);
                }
            });
        };
        updateGraph(unit,rewriteXml);
        if (!unit.sourceElement.isNull()) {
            auto origin=unit.sourceElement.cloneNode(true).toElement();
            for (const auto& tag : {"actions","transitions"}) rewriteXml(origin.firstChildElement(tag));
            unit.sourceElement=origin;
        }
    }
    if (pou) units[index].name=name;
}
