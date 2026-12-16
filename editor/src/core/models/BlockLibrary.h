#pragma once
#include "ProjectModel.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QMap>
#include <QSet>

// Ordered pins drive the tree, property preview and canvas. Look up types by
// pin name because imported blocks can omit EN/ENO or reorder their pins.
namespace BlockLibrary {
struct Definition {
    QString name, comment;
    QStringList category, inputs, outputs;
    QMap<QString,QString> inputTypes, outputTypes;
    QSet<QString> inOut;
    int firmwareId = 0, abi = 0, stateBytes = 0, signatureRevision = 0;
    bool function = false, extensible = false, user = false;

    void pin(bool input, const QString& key, const QString& type) {
        auto& types = input ? inputTypes : outputTypes;
        if (key.isEmpty() || types.contains(key.toUpper())) return;
        (input ? inputs : outputs).append(key);
        types.insert(key.toUpper(),type);
    }
    void enablePins() {
        pin(true,"EN","BOOL");
        pin(false,"ENO","BOOL");
    }
    QString type(bool input, const QString& key) const {
        const auto k = key.toUpper();
        const auto& types = input ? inputTypes : outputTypes;
        if (types.contains(k)) return types.value(k);
        if (input && extensible && k.startsWith("IN")) {
            bool ok;
            k.mid(2).toInt(&ok);
            if (ok) return types.value("IN1");
        }
        if ((input && k=="EN") || (!input && k=="ENO")) return "BOOL";
        return {};
    }
    QStringList types(bool input, const QStringList& names) const {
        QStringList result;
        for (const auto& n : names) result << type(input,n);
        return result;
    }
};

inline const QList<Definition>& standard() {
    static const auto entries = [] {
        QList<Definition> result;
        QStringList paths{":/conf/library.xml", QCoreApplication::applicationDirPath()+"/conf/library.xml",
                          QCoreApplication::applicationDirPath()+"/../Resources/conf/library.xml"};
#ifdef LIBRARY_XML_PATH
        paths << QString(LIBRARY_XML_PATH);
#endif
        paths << QFileInfo(QString::fromUtf8(__FILE__)).dir().filePath("../../conf/library.xml");
        for (const auto& path : paths) {
            QFile file(path);
            QDomDocument doc;
            if (!file.open(QIODevice::ReadOnly) || !doc.setContent(&file)) continue;
            const auto root = doc.documentElement();
            if (root.tagName() != "library") continue;
            auto collect = [&](auto&& self, QDomElement parent, QStringList groups) -> void {
                for (auto e=parent.firstChildElement(); !e.isNull(); e=e.nextSiblingElement()) {
                    if (e.tagName()=="category") {
                        self(self,e,groups+QStringList{e.attribute("name")});
                        continue;
                    }
                    if (e.tagName()!="function" && e.tagName()!="functionBlock") continue;
                    Definition def;
                    def.name=e.attribute("name");
                    def.category=groups;
                    def.comment=e.attribute("comment");
                    def.function=e.tagName()=="function";
                    def.extensible=e.attribute("extensible")=="yes";
                    if (!def.function) def.enablePins();
                    for (auto p=e.firstChildElement(); !p.isNull(); p=p.nextSiblingElement())
                        if (p.tagName()=="input" || p.tagName()=="output")
                            def.pin(p.tagName()=="input",p.attribute("name"),p.attribute("type").toUpper());
                    result << def;
                }
            };
            collect(collect,root,{});
            if (!result.isEmpty()) break;
        }
        return result;
    }();
    return entries;
}

// The compiler and VM consume the same manifest. Keep the signatures
// available when reopening a drawing even if its driver is not installed.
inline const QList<Definition>& firmware() {
    static const auto entries = [] {
        QList<Definition> result;
#define TZ_FIRMWARE_BLOCK(number, symbol, version, signal, preset, output, bytes, implementation) \
        { Definition d; d.name = #symbol; d.firmwareId = number; d.abi = version; d.stateBytes = bytes; \
          d.pin(true, "IN", #signal); d.pin(true, "PT", #preset); d.pin(false, "Q", #output); \
          d.category << "Firmware Blocks"; result << d; }
#define TZ_FIRMWARE_TYPED(number, symbol, version, ni, no, revision, packed, ins, outs, bytes, impl) \
        { Definition d; d.name = #symbol; d.firmwareId = number; d.abi = version; d.stateBytes = bytes; \
          d.signatureRevision = revision; \
          for (bool input : {true, false}) for (const auto& pin : QString(input ? ins : outs).split(' ')) \
              d.pin(input, pin.section(':',0,0), pin.section(':',1)); \
          d.category << "Firmware Blocks"; result << d; }
#define TZ_FIRMWARE_DEVICE TZ_FIRMWARE_TYPED
#include "../../../../runtime/include/tizi_firmware.def"
#undef TZ_FIRMWARE_DEVICE
#undef TZ_FIRMWARE_TYPED
#undef TZ_FIRMWARE_BLOCK
        for (auto& d : result)
            if (d.name == "TZ_IO_WORD")
                d.comment = "Exchange a 16-bit word with the device process image (channels 0 to 15).";
            else if (d.name == "TZ_DI_FILTER")
                d.comment = "Digital input filter. PT is a constant delay, e.g. T#20ms.";
        return result;
    }();
    return entries;
}

inline Definition fromPou(const PouModel& pou) {
    Definition d;
    if (pou.pouType == PouType::Program) return d;
    d.name=pou.name;
    d.user=true;
    d.comment=pou.description;
    d.function=pou.pouType==PouType::Function;
    if (d.function) d.pin(false,"OUT",pou.returnType);
    else d.enablePins();
    for (const auto& v : pou.variables) {
        const auto scope=v.varClass.toUpper();
        if (scope=="INPUT" || scope=="INOUT") d.pin(true,v.name,v.type);
        if (scope=="OUTPUT" || scope=="INOUT") d.pin(false,v.name,v.type);
        if (scope=="INOUT") d.inOut.insert(v.name.toUpper());
    }
    return d;
}

inline QStringList conversionSources(const QString& target) {
    QStringList names{"BOOL","BYTE","WORD","DWORD","LWORD","SINT","INT","DINT","LINT",
                      "USINT","UINT","UDINT","ULINT","REAL","LREAL"};
    const QStringList temporal{"TIME","DATE","TOD","DT"};
    if (temporal.contains(target)) {
        names << target;
        if (target=="DATE" || target=="TOD") names << "DT";
    } else names << temporal;
    if (target!="STRING") names << "STRING";
    return names;
}

inline Definition lookup(const QString& name, const ProjectModel* project=nullptr) {
    if (project) for (auto* pou : project->pous)
        if (pou->pouType!=PouType::Program && !pou->name.compare(name,Qt::CaseInsensitive))
            return fromPou(*pou);
    static const auto byName = [] {
        QMap<QString,Definition> map;
        for (const auto& d : standard()) map.insert(d.name.toUpper(),d);
        for (const auto& d : firmware()) map.insert(d.name,d);
        return map;
    }();
    auto key=name.toUpper();
    if (byName.contains(key)) return byName.value(key);
    const int pos=key.indexOf("_TO_");
    if (pos>0 && conversionSources(key.mid(pos+4)).contains(key.left(pos))) {
        auto d=byName.value("*"+key.mid(pos));
        if (!d.name.isEmpty()) {
            d.name=key;
            d.inputTypes["IN"]=key.left(pos);
            return d;
        }
    }
    return {};
}
}
