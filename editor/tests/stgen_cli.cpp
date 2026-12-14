#include "src/core/compiler/StGenerator.h"

#include <QCoreApplication>
#include <QFile>
#include <QTextStream>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const bool debug = argc == 3 && QByteArray(argv[1]) == "--debug";
    if (argc != 2 && !debug) {
        QTextStream(stderr) << "usage: stgen_cli [--debug] <project.tizi|project.xml>\n";
        return 2;
    }

    QFile file(QString::fromLocal8Bit(argv[argc - 1]));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream(stderr) << file.errorString() << "\n";
        return 1;
    }
    const QString st = StGenerator::fromXml(QString::fromUtf8(file.readAll()), debug);
    if (st.isEmpty()) {
        QTextStream(stderr) << StGenerator::lastError() << "\n";
        return 1;
    }

    QTextStream(stdout) << st;
    return 0;
}
