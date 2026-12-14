#pragma once

#include <QObject>
#include <QTranslator>

class UiLanguage final : public QObject {
    Q_OBJECT
public:
    static UiLanguage& instance();
    QString current() const { return m_current; }
    bool select(const QString& code);
    static QString libraryText(const QString& source);

    // Apply immediately, then refresh only while the receiving widget exists.
    template<class F> static void bind(QObject* receiver, F refresh) {
        connect(&instance(), &UiLanguage::changed, receiver, refresh);
        refresh();
    }

signals:
    void changed();

private:
    explicit UiLanguage(QObject* parent);
    bool apply(const QString& code);
    QString m_current = "en";
    QTranslator m_editor, m_qt;
};
