#pragma once

#include <QtTest>

namespace MuxTest {
struct Scan {
    int inputs, result, pt, et, pv, cv;
};
constexpr Scan scans[] = {
    {0, 10, 30,  0, 3, 0}, {1, 20, 30, 10, 3, 1},
    {2, 30, 10, 10, 1, 1}, {3, 40, 10, 10, 1, 1},
    {4, 10, 10, 10, 1, 1}, {0, 10, 30, 10, 3, 1}
};

inline void check(const QMap<QString, QVariant>& values, const Scan& scan, bool graph)
{
    if (graph) {
        QCOMPARE(values.value("RESULT").toInt(), (scan.inputs & 1) ? 30 : 10);
        return;
    }
    QCOMPARE(values.value("RESULT").toInt(), scan.result);
    QCOMPARE(values.value("PICKED"), QVariant(scan.inputs == 1 || scan.inputs == 2));
    QCOMPARE(values.value("DELAY.PT").toLongLong(), scan.pt * 1000000);
    QCOMPARE(values.value("DELAY.ET").toLongLong(), scan.et * 1000000);
    QCOMPARE(values.value("COUNTUP.PV").toInt(), scan.pv);
    QCOMPARE(values.value("COUNTUP.CV").toInt(), scan.cv);
    QCOMPARE(values.value("COUNTUP.Q"), QVariant(scan.cv >= scan.pv));
}
}
