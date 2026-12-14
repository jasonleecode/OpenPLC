#pragma once
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include "../core/models/PouModel.h"

class StHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT
public:
    explicit StHighlighter(QTextDocument* document, PouLanguage language = PouLanguage::ST,
                           bool dark = false);
    void setDarkTheme(bool dark);

protected:
    void highlightBlock(const QString& text) override;

private:
    const bool m_il;
    QTextCharFormat m_keyword, m_type, m_variable, m_function, m_label;
    QTextCharFormat m_number, m_string, m_comment, m_boolean;
};
