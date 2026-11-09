#pragma once

#include <QDateTime>

// C# DateTime.Now uses local calendar fields, including for Ticks (no UTC conversion).
namespace ScriptTime {
inline qint64 milliseconds(const QDateTime& now) {
    return QDate(1, 1, 1).daysTo(now.date()) * Q_INT64_C(86400000)
        + now.time().msecsSinceStartOfDay();
}

inline qint64 number(const QDateTime& now) {
    qint64 date = now.date().year();
    date = (date * 100 + now.date().month()) * 100 + now.date().day();
    date = (date * 100 + now.time().hour()) * 100 + now.time().minute();
    return (date * 100 + now.time().second()) * 1000 + now.time().msec();
}

inline QString text(const QDateTime& now) {
    return now.toString(QStringLiteral("yyyy/MM/dd HH:mm:ss"));
}
} // namespace ScriptTime
