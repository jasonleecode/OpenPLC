#include "UiLanguage.h"
#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>

UiLanguage& UiLanguage::instance()
{
    static auto* languages = new UiLanguage(qApp);
    return *languages;
}

UiLanguage::UiLanguage(QObject* parent) : QObject(parent)
{
    const auto fallback = QLocale::system().language() == QLocale::Chinese ? "zh_CN" : "en";
    apply(QSettings().value("ui/language", fallback).toString());
}

// These strings come from conf/library.xml. Never translate a project
// description, block name or formal parameter.
QString UiLanguage::libraryText(const QString& source)
{
    return QCoreApplication::translate("BlockLibrary", source.toUtf8().constData());
}

bool UiLanguage::select(const QString& code)
{
    if (!apply(code)) return false;
    QSettings().setValue("ui/language", code);
    return true;
}

bool UiLanguage::apply(const QString& code)
{
    if (code == m_current) return true;
    if (code == "zh_CN") {
        if (m_editor.isEmpty() && !m_editor.load(":/i18n/tizi_zh_CN.qm")) return false;
        if (!m_qt.isEmpty() || m_qt.load(":/i18n/qtbase_zh_CN.qm") ||
            m_qt.load("qtbase_zh_CN", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
            QCoreApplication::installTranslator(&m_qt);
        QCoreApplication::installTranslator(&m_editor);
    } else if (code == "en") {
        QCoreApplication::removeTranslator(&m_editor);
        QCoreApplication::removeTranslator(&m_qt);
    } else {
        return false;
    }
    m_current = code;
    emit changed();
    return true;
}
