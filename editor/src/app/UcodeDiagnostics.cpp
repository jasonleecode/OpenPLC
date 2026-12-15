#include "UcodeDiagnostics.h"
#include <QCoreApplication>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QTextBlock>

namespace {
// The external tools also serve CLI users. Match their English templates
// exactly and keep any unrecognized diagnostic intact.
const char* const messages[] = {
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Initial value has incompatible data type."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid specification in variable declaration."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Invalid data type for '%1' condition (should be BOOL)."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid expression after ':=' in ST assignment statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid expression after '%1' in ST expression."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported ST statement %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing input connection. Connect the contact or mark it as a rung start."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing input connection"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "empty variable expression"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported port modifier on %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing or duplicate input port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing or duplicate output port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid or unsupported VAR_IN_OUT port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "source localId %1 not found or unsupported"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "source %1 has no output"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown output port '%1' on block %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "undeclared instance %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "instance %1 declared as %2, expected %3"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown function/FB type %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown input port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown output port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "cannot infer %1 result type"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "cannot infer cyclic result type"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing source %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "explicit result type required for %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "conversion requires one input"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Unsupported or invalid AT address for %1: %2 (concrete location required)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "AT address is not supported in %1 (%2)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Unsupported or conflicting variable qualifiers: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Unsupported IEC type: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Unsupported IEC type declaration: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Invalid array dimension: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Invalid array range: %1..%2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Invalid string length: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "no expression defined after ':=' in ST assignment statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "';' missing at the end of statement in ST statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "')' missing at the end of expression in ST expression."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid statement in ST statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid variable before ':=' in ST assignment statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid IL instruction."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid located variable declaration."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid variable declaration."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "no body defined in program declaration."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Ambiguous enumerate value or Variable not declared in this scope."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Incompatible data types for ':=' operation."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Parsing failed because of too many consecutive syntax errors. Bailing out!"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "RETAIN requires an internal scalar variable"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MUX requires K and 1..255 inputs"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "SEL requires BOOL for G"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MUX requires INT or DINT for K"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "ABS requires an integer or REAL"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "NOT requires BOOL or a bit string"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "TRUNC requires an integer result"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MOD requires integer operands"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected identifier"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected integer literal"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected a literal whole-millisecond duration"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duration exceeds TIME range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid bit string literal"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unary sign requires a number"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "read a function block output such as .Q"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate block input"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "PV must be an integer literal in 0..32767"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "inputs are read-only"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "scan period must be 1..65535 ms"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "empty argument"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing closing parenthesis"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate POU %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate task %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid task period or priority"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate program instance %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown program %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown task %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected PROGRAM instance"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected PROGRAM for task %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "too many expanded variables"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "recursive or excessively deep POU call %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "too many POU instances"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "function result conflicts with local variable"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown or incompatible external variable %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "function block instance requires a local VAR"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "FUNCTION cannot own persistent state"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown or private port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown variable %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 is not a FUNCTION"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "constant is read-only"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "cannot mix named and positional inputs"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid or duplicate argument %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires a writable variable"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing argument %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expanded program too large"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unexpected conditional delimiter"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected ; after END_IF"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unexpected tokens after function block call"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "empty program"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate IL label"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "IL expansion limit exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown or backward IL jump %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "VAR_IN_OUT requires an uninitialized scalar"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "cannot infer IL accumulator type"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing IL accumulator"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported IL operation %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate SFC step"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid SFC priority"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate SFC action"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported SFC construct %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown SFC step"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing SFC action duration"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported SFC action qualifier %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown SFC action %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Only periodic tasks are supported."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid priority"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "only one configuration is supported"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported BOOL comparison"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "IF nesting exceeds 8"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing END_IF"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate ELSE"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "first instruction must be LD or LDN or LOOP"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "TIME supports addition, subtraction and comparisons"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "counter CV is read-only"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "instruction limit must be in 1..255"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "reserved bytes require a larger program partition"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "inconsistent UCODE slot accounting"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "maximum recursion depth exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "bit string literal out of range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MUX inputs must have the same type"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MUX requires INT or DINT index"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "no expression defined after '%1' in ST expression."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "no statement defined after '%1' in ST '%2' statement."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Data type mismatch for '%1' expression."),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Data type incompatibility for value passed in position %1 when invoking function '%2'"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 error(s) found. Bailing out!"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "instruction version: %1 required, target limit %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "DI: %1 required, target limit %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "DO: %1 required, target limit %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "image bytes: %1 required, target limit %2 (code %3, initial %4, header + CRC %5, reserved %6)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "image bytes: at least %1 required, format limit %2 (code %3, initial %4, header + CRC %5)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "state bytes: %1 required, target limit %2 (fixed %3, variables %4, instances %5, graph %6, scratch %7)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 slot capacity exceeded (%2), need %3 slot (%4)"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported AT address %1 for %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "AT address out of range: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate address %1 for %2 conflicts with %3 AT %4 on line %5"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "overlapping address %1 for %2 conflicts with %3 AT %4 on line %5"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported compound return type"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid calendar literal %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected STRING literal"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "STRING capacity exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid STRING escape"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "STRING length must be in 1..255"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown enum member %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "ambiguous enum member %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid enum member %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Invalid enum member %1 in %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "Empty enum %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected STRING operand"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported STRING expression"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "CONCAT requires two STRING operands"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported operation on %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "control nesting limit exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "FOR counter is read-only in loop body"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "FOR requires a writable integer counter"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "FOR step must not be zero"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "EXIT outside loop"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "missing FOR expression"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "control nesting exceeds 8"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "FOR counter out of range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "CASE requires an integer or enum selector"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid or overlapping CASE labels"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "CASE expansion limit exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "CASE requires at least one label"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid array bound"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "compound type nesting limit exceeded"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid or oversized array range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "empty STRUCT"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "compound initializer is not supported"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "compound AT mapping is not supported"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate type %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid field or array index %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid array index"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "array index requires INT or DINT"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "incompatible compound types"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "compound argument requires a variable"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "LREAL literal out of range: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid LREAL literal: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported type %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate variable %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected %1 initializer"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 initializer out of range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported initializer for %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unknown variable or unsupported port %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unsupported function %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "duplicate %1 input %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 cannot mix named and positional inputs"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires at least two inputs"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires BOOL or a bit string for IN"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires INT or DINT for N"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 shift count N=%2 must be non-negative"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "MUX index K=%1 outside 0..%2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires BOOL or bit strings"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires IN and literal PT"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 expected %2, got %3"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "expected %1, got %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid base %1 literal"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid REAL literal: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "REAL literal out of range: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "literal out of range: %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 literal out of range"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "invalid BOOL operation %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "unmatched %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 does not accept %2"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "timer ET slot %1 is read-only"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "conflicting instance %1"),
    QT_TRANSLATE_NOOP("UcodeDiagnostics", "%1 requires %2"),
};

struct Rule {
    const char* source;
    QRegularExpression pattern;
};

QList<Rule> makeRules()
{
    QList<Rule> result;
    const QRegularExpression field(R"(%[1-9])");
    for (const auto* source : messages) {
        const auto parts = QString::fromUtf8(source).split(field);
        QString pattern = QRegularExpression::escape(parts.first());
        for (int i = 1; i < parts.size(); ++i)
            pattern += "(.+?)" + QRegularExpression::escape(parts[i]);
        result.append({source, QRegularExpression(QRegularExpression::anchoredPattern(pattern))});
    }
    return result;
}

QString translateDetail(const QString& message)
{
    static const auto rules = makeRules();
    for (const auto& rule : rules) {
        const auto match = rule.pattern.match(message);
        if (!match.hasMatch()) continue;
        auto result = QCoreApplication::translate("UcodeDiagnostics", rule.source);
        for (int n = 1; n <= match.lastCapturedIndex(); ++n) {
            auto value = match.captured(n);
            if (message.contains(" slot capacity exceeded ")) {
                static const char* const roles[] = {
                    QT_TRANSLATE_NOOP("UcodeDiagnostics", "variables"),
                    QT_TRANSLATE_NOOP("UcodeDiagnostics", "instances"),
                    QT_TRANSLATE_NOOP("UcodeDiagnostics", "graph"),
                    QT_TRANSLATE_NOOP("UcodeDiagnostics", "scratch")
                };
                for (const auto* role : roles)
                    value.replace(role, QCoreApplication::translate("UcodeDiagnostics", role));
            }
            result = result.arg(value);
        }
        return result;
    }
    return message;
}

struct DiagnosticBlock : QTextBlockUserData {
    QString raw;
    const char* heading = nullptr;

    QString text() const
    {
        const auto detail = UcodeDiagnostics::format(raw);
        return heading ? QCoreApplication::translate("MainWindow", heading).arg(detail) : detail;
    }
};
} // namespace

QString UcodeDiagnostics::format(const QString& line)
{
    // Both project.st:line:column LD #id and matiec's byte ranges are
    // machine-readable links. Hide the ephemeral build directory only.
    static const QRegularExpression location(
        R"(^(?:.*[/\\])?(project\.st:\d+(?:-\d+\.\.\d+-\d+|:\d+)?(?: LD #\d+)?):\s*)");
    const auto match = location.match(line);
    QString prefix;
    QString detail = line;
    if (match.hasMatch()) {
        prefix = match.captured(1) + ": ";
        detail = line.mid(match.capturedEnd());
    }
    // Generation can fail before project.st exists. Preserve an explicit
    // variable or localId as a stable link in both languages.
    static const QRegularExpression origin(
        R"(^(POU \w+: )(?:(?:Block|Element|Contact|Coil|Rail|Connector|Continuation|Feedback) (\d+)(?: \(\w+\))?|Variable (\w+)):\s*)");
    const auto source = origin.match(detail);
    if (source.hasMatch()) {
        prefix += source.captured(1);
        prefix += source.captured(2).isEmpty() ? "VAR " + source.captured(3) : "LD #" + source.captured(2);
        prefix += ": ";
        detail.remove(0, source.capturedEnd());
    }
    if (detail.startsWith("error: ")) {
        prefix += QCoreApplication::translate("UcodeDiagnostics", "error: ");
        detail.remove(0, 7);
    } else if (detail.startsWith("warning: ")) {
        prefix += QCoreApplication::translate("UcodeDiagnostics", "warning: ");
        detail.remove(0, 9);
    }
    return prefix + translateDetail(detail);
}

void UcodeDiagnostics::append(QPlainTextEdit* console, const QString& output, const char* heading)
{
    for (const auto& line : output.split('\n', Qt::SkipEmptyParts)) {
        auto* data = new DiagnosticBlock;
        data->raw = line;
        data->heading = heading;
        console->appendPlainText(data->text());
        console->document()->lastBlock().setUserData(data);
        heading = nullptr;
    }
}

void UcodeDiagnostics::retranslate(QPlainTextEdit* console)
{
    for (auto block = console->document()->begin(); block.isValid(); block = block.next()) {
        const auto* data = dynamic_cast<DiagnosticBlock*>(block.userData());
        if (!data) continue;
        const auto text = data->text();
        if (text == block.text()) continue;
        QTextCursor cursor(block);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.insertText(text);
    }
}
