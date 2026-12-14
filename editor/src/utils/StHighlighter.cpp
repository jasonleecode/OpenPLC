#include "StHighlighter.h"
#include <QRegularExpression>
#include <QSet>

StHighlighter::StHighlighter(QTextDocument* document, PouLanguage language, bool dark)
    : QSyntaxHighlighter(document), m_il(language == PouLanguage::IL)
{
    setDarkTheme(dark);
}

void StHighlighter::setDarkTheme(bool dark)
{
    auto style = [dark](const char* lightColor, const char* darkColor, bool bold = false) {
        QTextCharFormat format;
        format.setForeground(QColor(dark ? darkColor : lightColor));
        if (bold) format.setFontWeight(QFont::Bold);
        return format;
    };
    m_keyword  = style("#153EC0", "#C586C0", true);
    m_type     = style("#006853", "#4EC9B0", true);
    m_variable = style("#04598A", "#9CDCFE");
    m_function = style("#854607", "#DCDCAA", true);
    m_label    = style("#763398", "#D2A8FF", true);
    m_number   = style("#276419", "#B5CEA8");
    m_boolean  = style("#990066", "#72B7FF", true);
    m_string   = style("#AA3300", "#CE9178");
    m_comment  = style("#617060", "#86B879");
    m_comment.setFontItalic(true);
    rehighlight();
}

void StHighlighter::highlightBlock(const QString& text)
{
    static const QSet<QString> keywords{
        "IF","THEN","ELSE","ELSIF","END_IF","WHILE","DO","END_WHILE","FOR","TO","BY","END_FOR",
        "REPEAT","UNTIL","END_REPEAT","CASE","OF","END_CASE","FUNCTION","END_FUNCTION",
        "FUNCTION_BLOCK","END_FUNCTION_BLOCK","PROGRAM","END_PROGRAM","VAR","END_VAR","VAR_INPUT",
        "VAR_OUTPUT","VAR_IN_OUT","VAR_GLOBAL","VAR_EXTERNAL","VAR_TEMP","VAR_CONFIG","VAR_ACCESS",
        "CONSTANT","RETAIN","NON_RETAIN","AT","RETURN","EXIT","CONTINUE","NOT","AND","OR","XOR",
        "MOD","TYPE","END_TYPE","STRUCT","END_STRUCT","ARRAY","REF_TO","REF","NULL"
    };
    static const QSet<QString> types{
        "BOOL","BYTE","WORD","DWORD","LWORD","SINT","USINT","INT","UINT","DINT","UDINT","LINT",
        "ULINT","REAL","LREAL","TIME","LTIME","DATE","TIME_OF_DAY","TOD","DATE_AND_TIME","DT",
        "STRING","WSTRING","CHAR","WCHAR"
    };
    static const QSet<QString> instructions{
        "LD","LDN","ST","STN","S","R","S1","R1","CLK","CU","CD","PV","IN","PT","NOT",
        "AND","ANDN","OR","ORN","XOR","XORN","ADD","SUB","MUL","DIV","MOD","GT","GE","EQ",
        "NE","LE","LT","JMP","JMPC","JMPCN","CAL","CALC","CALCN","RET","RETC","RETCN"
    };
    // Consume strings and comments in source order. A delimiter inside a
    // string or a line comment cannot start a comment on the following line.
    static const QRegularExpression token(
        R"iec(//.*|\(\*|'(?:\$.|''|[^'$])*'?|"(?:\$.|""|[^"$])*"?|)iec"
        R"iec(%[IQM][XBWDL]?(?:\d+(?:\.\d+)*|\*)|)iec"
        R"iec((?:T|TIME|LT|LTIME)#[+-]?(?:[\d_.]+(?:MS|US|NS|D|H|M|S))+|)iec"
        R"iec((?:DT|DATE_AND_TIME|DATE|D|TOD|TIME_OF_DAY)#[\d:.\-]+|)iec"
        R"iec(16#[0-9A-F_]+|8#[0-7_]+|2#[01_]+|\d[\d_]*(?:\.\d[\d_]*)?(?:E[+-]?[\d_]+)?|)iec"
        R"iec([\p{L}_][\p{L}\p{N}_]*|&N?|\S)iec",
        QRegularExpression::CaseInsensitiveOption);

    bool inComment = previousBlockState() == 1;
    bool instructionStart = m_il;
    QString previous;
    int offset = 0;
    while (offset < text.size()) {
        if (inComment) {
            const int end = text.indexOf("*)",offset);
            setFormat(offset, (end < 0 ? text.size() : end+2) - offset, m_comment);
            if (end < 0) break;
            offset = end+2;
            inComment = false;
            continue;
        }
        const auto match = token.match(text,offset);
        if (!match.hasMatch()) break;
        const int at = match.capturedStart(), length = match.capturedLength();
        offset = match.capturedEnd();
        const auto word = match.captured();
        const auto first = word.front();
        if (word == "(*" || word.startsWith("//")) {
            setFormat(at,length,m_comment);
            inComment = word == "(*";
            continue;
        }
        const auto upper = word.toUpper();
        if (first == '\'' || first == '"') setFormat(at,length,m_string);
        else if (first.isDigit() || word.contains('#')) setFormat(at,length,m_number);
        else if (first == '%') setFormat(at,length,m_variable);
        else if (first.isLetter() || first == '_' || first == '&') {
            int next = offset;
            while (next < text.size() && text[next].isSpace()) ++next;
            const bool call = next < text.size() && text[next] == '(' && (next+1 >= text.size() || text[next+1] != '*');
            const bool label = instructionStart && next < text.size() && text[next] == ':' && (next+1 >= text.size() || text[next+1] != '=');
            const QTextCharFormat* format = &m_variable;
            if (label || (m_il && (previous=="JMP" || previous=="JMPC" || previous=="JMPCN"))) format = &m_label;
            else if ((instructionStart && instructions.contains(upper)) || keywords.contains(upper) || first=='&') format = &m_keyword;
            else if (upper=="TRUE" || upper=="FALSE") format = &m_boolean;
            else if (types.contains(upper)) format = &m_type;
            else if (call || previous=="FUNCTION" || previous=="FUNCTION_BLOCK" ||
                     (m_il && (instructionStart || previous=="CAL" || previous=="CALC" || previous=="CALCN")))
                format = &m_function;
            setFormat(at,length,*format);
        }
        instructionStart = m_il && word == ":";
        previous = upper;
    }
    setCurrentBlockState(inComment ? 1 : 0);
}
