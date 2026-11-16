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
    for (const auto& access : cases) {
        const auto read = [&] {
            return storage.readInt(storage.resolveSlot(access.name, access.indices, scope, OperandType::Int));
        };
        for (int i = 0; i < 1000; ++i) {
            if (read() != access.expected) {
                qCritical() << "invalid benchmark fixture:" << access.label;
                return 1;
            }
        }
        qint64 checksum = 0;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < iterations; ++i) checksum += read();
        const auto elapsed = std::chrono::steady_clock::now() - start;
        if (checksum != access.expected * qint64(iterations)) return 1;
        const double ns = std::chrono::duration<double, std::nano>(elapsed).count() / iterations;
        std::printf("%s iterations=%d ns/read=%.2f checksum=%lld\n", access.label, iterations,
                    ns, static_cast<long long>(checksum));
    }
    return 0;
}
