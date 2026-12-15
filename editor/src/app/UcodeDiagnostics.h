#pragma once

#include <QString>

class QPlainTextEdit;

namespace UcodeDiagnostics {
QString format(const QString& line);
void append(QPlainTextEdit* console, const QString& output, const char* heading = nullptr);
void retranslate(QPlainTextEdit* console);
}
