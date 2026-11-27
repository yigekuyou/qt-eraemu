/*
 * emuera — Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
// Storage-only microbenchmark: parsing/setup are outside the timed region.
#include <QCoreApplication>
#include <QDebug>
#include <QString>
#include <chrono>
#include <cstdio>

#include "variable_storage.h"

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    const int iterations = argc == 2 ? QString::fromLocal8Bit(argv[1]).toInt(&ok) : 500000;
    if (!ok || iterations <= 0 || argc > 2) {
        std::fprintf(stderr, "usage: bench_variable_storage [positive iterations]\n");
        return 2;
    }
    VariableStorage storage;
    const auto scope = eravar::kGlobalScope;
    storage.setIntDimProvider([](const QString& name) {
        if (name == QLatin1String("MATRIX")) return 2;
        if (name == QLatin1String("CUBE")) return 3;
        return 1;
    });
    storage.installMultiDimArray(QStringLiteral("MATRIX"), {4, 8}, {8, 1}, false);
    storage.installMultiDimArray(QStringLiteral("CUBE"), {4, 4, 8}, {32, 8, 1}, false);
    storage.registerCharaDataVariable(QStringLiteral("CH_MATRIX"), false, 2);
    storage.installMultiDimArray(QStringLiteral("CH_MATRIX"), {4, 8}, {8, 1}, false, false);
    storage.addChara(0);
    storage.setGlobalInt1D(QStringLiteral("VECTOR"), 3, 17, scope);
    storage.setGlobalInt2D(QStringLiteral("MATRIX"), 2, 3, 19, scope);
    storage.setGlobalInt3D(QStringLiteral("CUBE"), 1, 2, 3, 23, scope);
    storage.setCharaInt(QStringLiteral("CFLAG"), 0, 3, 29);
    storage.setCharaInt3D(QStringLiteral("CH_MATRIX"), 0, 2, 3, 31);
    struct Access {
        const char* label;
        QString name;
        QList<int> indices;
        qint64 expected;
    };
    const Access cases[] = {
        {"global-1d", QStringLiteral("VECTOR"), {3}, 17},
        {"global-2d", QStringLiteral("MATRIX"), {2, 3}, 19},
        {"global-3d", QStringLiteral("CUBE"), {1, 2, 3}, 23},
        {"chara-1d", QStringLiteral("CFLAG"), {0, 3}, 29},
        {"chara-2d", QStringLiteral("CH_MATRIX"), {0, 2, 3}, 31},
    };
    const auto measure = [iterations](const char* label, auto read, auto write, const auto& initial,
                                      const auto& alternate, auto sample) {
        write(initial);
        if (read() != initial) return false;
        for (int i = 0; i < 1000; ++i) {
            const auto& expected = (i & 1) ? initial : alternate;
            write(expected);
            if (read() != expected) return false;
        }
        const auto startRead = std::chrono::steady_clock::now();
        qint64 checksum = 0;
        for (int i = 0; i < iterations; ++i) checksum += sample(read());
        const auto endRead = std::chrono::steady_clock::now();
        if (checksum != qint64(iterations) * sample(initial)) return false;

        const auto startWrite = std::chrono::steady_clock::now();
        for (int i = 0; i < iterations; ++i) write((i & 1) ? initial : alternate);
        const auto endWrite = std::chrono::steady_clock::now();
        if (read() != ((iterations & 1) ? alternate : initial)) return false;

        using Nanoseconds = std::chrono::duration<double, std::nano>;
        std::printf("%s iterations=%d ns/read=%.2f ns/write=%.2f checksum=%lld\n", label, iterations,
                    Nanoseconds(endRead - startRead).count() / iterations,
                    Nanoseconds(endWrite - startWrite).count() / iterations,
                    static_cast<long long>(checksum));
        return true;
    };
    for (const auto& access : cases) {
        if (!measure(access.label,
                     [&] { return storage.readIntByName(access.name, access.indices, scope); },
                     [&](qint64 value) { storage.writeIntByName(access.name, access.indices, value, scope); },
                     access.expected, access.expected + 1, [](qint64 value) { return value; })) {
            qCritical() << "invalid benchmark fixture:" << access.label;
            return 1;
        }
    }
    const QList<int> index{3};
    const QString floatName = QStringLiteral("USER_FLOAT");
    const QString textName = QStringLiteral("USER_STRING");
    if (!measure("float-1d",
                 [&] { return storage.readFloatByName(floatName, index, scope); },
                 [&](double value) { storage.writeFloatByName(floatName, index, value, scope); },
                 1.25, 2.5, [](double value) { return qint64(value * 4); })
        || !measure("string-1d",
                    [&] { return storage.getStringSlot(textName, index, scope).text; },
                    [&](const QString& value) { storage.setStringSlot(textName, index, FlatStringValue(value), scope); },
                    QStringLiteral("value"), QStringLiteral("another"),
                    [](const QString& value) { return value.size(); })) {
        qCritical() << "invalid float or string benchmark fixture";
        return 1;
    }
    return 0;
}
