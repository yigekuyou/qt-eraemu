// SPDX-License-Identifier: GPL-3.0-or-later
// fork_qt —— Qt 移植专有的扩展。
#include "Extension/fork_qt.h"

#include <QElapsedTimer>
#include <atomic>
#include <stdexcept>

#if defined(Q_OS_WIN)
#  include <windows.h>
#  include <psapi.h>
#elif defined(Q_OS_MACOS)
#  include <mach/mach.h>
#  include <sys/resource.h>
#else
#  include <sys/resource.h>
#  if defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
#    include <cstdio>
#    include <unistd.h>
#  endif
#endif

namespace {
// ---- 性能探针 ---------------------------------------------------------------
// 这四个零参数读取只服务于脚本侧基准：绝对值没有跨进程意义，同一进程内的
// 两次读数相减才是耗时/增长量。探针失败（平台缺接口或读取失败）返回 -1，
// 不与“真实值 0”混淆。
//
//   QTGETTIMEUS       单调墙钟微秒，起点是本进程首次调用（QElapsedTimer）。
//   QTGETCPUTIMEUS    进程用户态 + 内核态 CPU 微秒，起点是进程创建。
//   QTGETMEMORYKB     当前常驻内存（RSS）KiB，调用瞬间的快照。
//   QTGETPEAKMEMORYKB 进程生命周期内的常驻内存峰值 KiB，只增不减。
//
// 墙钟与 CPU 时间起点不同，不能让两个绝对值相减；CPU 时间包含进程内所有线程，
// 在多线程阶段可能大于墙钟时间。
qint64 wallClockMicroseconds() {
    static const QElapsedTimer clock = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return clock.nsecsElapsed() / 1000;
}

qint64 processCpuMicroseconds() {
#if defined(Q_OS_WIN)
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user))
        return -1;
    const auto ticks = [](const FILETIME& value) {
        ULARGE_INTEGER parts;
        parts.LowPart = value.dwLowDateTime;
        parts.HighPart = value.dwHighDateTime;
        return static_cast<qint64>(parts.QuadPart);
    };
    return (ticks(kernel) + ticks(user)) / 10; // 100 ns -> us
#elif defined(Q_OS_UNIX)
    rusage usage{};
    if (::getrusage(RUSAGE_SELF, &usage) != 0) return -1;
    return (static_cast<qint64>(usage.ru_utime.tv_sec) + usage.ru_stime.tv_sec) * 1000000LL
        + usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
#else
    return -1;
#endif
}

qint64 residentKilobytes() {
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) return -1;
    return static_cast<qint64>(counters.WorkingSetSize / 1024);
#elif defined(Q_OS_MACOS)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (::task_info(::mach_task_self(), MACH_TASK_BASIC_INFO,
                    reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return -1;
    return static_cast<qint64>(info.resident_size / 1024);
#elif defined(Q_OS_LINUX) || defined(Q_OS_ANDROID)
    FILE* file = std::fopen("/proc/self/statm", "r");
    if (!file) return -1;
    long total = 0;
    long resident = 0;
    const int fields = std::fscanf(file, "%ld %ld", &total, &resident);
    std::fclose(file);
    if (fields < 2 || resident < 0) return -1;
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    if (pageSize <= 0) return -1;
    return static_cast<qint64>(resident) * pageSize / 1024;
#else
    return -1;
#endif
}

qint64 osPeakResidentKilobytes() {
#if defined(Q_OS_WIN)
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) return -1;
    return static_cast<qint64>(counters.PeakWorkingSetSize / 1024);
#elif defined(Q_OS_LINUX) || defined(Q_OS_ANDROID) || defined(Q_OS_MACOS)
    rusage usage{};
    if (::getrusage(RUSAGE_SELF, &usage) != 0) return -1;
#  if defined(Q_OS_MACOS)
    return static_cast<qint64>(usage.ru_maxrss) / 1024; // macOS 以字节计
#  else
    return static_cast<qint64>(usage.ru_maxrss);        // Linux/Android 以 KiB 计
#  endif
#else
    return -1;
#endif
}

// 系统高水位（ru_maxrss / PeakWorkingSetSize）由内核按页统计推进，可能短暂落后于
// 刚读到的当前 RSS；这里并入本次当前值，并记忆进程内见过的最大值，保证峰值
// 不低于任何一次当前读数，且连续调用单调不减。
qint64 peakResidentKilobytes() {
    const qint64 current = residentKilobytes();
    const qint64 system = osPeakResidentKilobytes();
    qint64 observed = qMax(current, system);
    if (observed < 0) return observed;
    static std::atomic<qint64> highWater{0};
    qint64 previous = highWater.load(std::memory_order_relaxed);
    while (observed > previous
           && !highWater.compare_exchange_weak(previous, observed,
                                               std::memory_order_relaxed)) {
    }
    return highWater.load(std::memory_order_relaxed);
}

void registerProbe(emuera::extension::Registrar& registry, const QString& name,
                   qint64 (*probe)()) {
    registry.registerExpression(name, emuera::extension::ValueType::Int, 0, 0,
        [name, probe](const emuera::extension::Call& call,
                      emuera::extension::Runtime&, QVariant& out) {
            if (!call.arguments.isEmpty())
                throw std::runtime_error((name + QStringLiteral(" takes no arguments")).toStdString());
            out = QVariant::fromValue<qint64>(probe());
            return true;
        });
}

// ---- ARGB 文字颜色 ----------------------------------------------------------
qint64 integer(const QVariant& value) {
    if (!value.isValid() || value.typeId() == QMetaType::QString)
        throw std::runtime_error("ARGB color arguments must be integer expressions");
    bool ok = false;
    const qint64 result = value.toLongLong(&ok);
    if (!ok) throw std::runtime_error("Invalid ARGB integer");
    return result;
}

quint32 argb(const QList<QVariant>& values) {
    if (values.size() == 1) {
        const qint64 packed = integer(values.first());
        if (packed < 0 || packed > 0xffffffffLL)
            throw std::runtime_error("ARGB color must be in 0..0xFFFFFFFF");
        return static_cast<quint32>(packed);
    }
    if (values.size() != 4)
        throw std::runtime_error("ARGB color requires one packed value or four A,R,G,B components");
    quint32 result = 0;
    for (const QVariant& value : values) {
        const qint64 component = integer(value);
        if (component < 0 || component > 255)
            throw std::runtime_error("ARGB components must be in 0..255");
        result = (result << 8) | static_cast<quint32>(component);
    }
    return result;
}
} // namespace

void registerQtExtensions(emuera::extension::Registrar& registry,
                          emuera::extension::Runtime&) {
    registerProbe(registry, QStringLiteral("QTGETTIMEUS"), wallClockMicroseconds);
    registerProbe(registry, QStringLiteral("QTGETCPUTIMEUS"), processCpuMicroseconds);
    registerProbe(registry, QStringLiteral("QTGETMEMORYKB"), residentKilobytes);
    registerProbe(registry, QStringLiteral("QTGETPEAKMEMORYKB"), peakResidentKilobytes);

    for (const bool background : {false, true}) {
        const QString setter = background ? QStringLiteral("SETBGCOLORARGB") : QStringLiteral("SETCOLORARGB");
        registry.registerStatement(setter,
            [background](const emuera::extension::Call& call,
                         emuera::extension::Runtime& runtime) {
                try {
                    QList<QVariant> values;
                    bool fieldEmpty = true;
                    for (const auto& argument : call.arguments) {
                        if (!argument.stringLiteral && argument.raw == QLatin1String(",")) {
                            if (fieldEmpty) throw std::runtime_error("ARGB component cannot be omitted");
                            fieldEmpty = true;
                            continue;
                        }
                        if (argument.omitted || !argument.evaluate)
                            throw std::runtime_error("ARGB argument requires a load-time expression");
                        values.append(runtime.evaluate(argument));
                        fieldEmpty = false;
                    }
                    if (fieldEmpty && !call.arguments.isEmpty())
                        throw std::runtime_error("ARGB component cannot be omitted");
                    if (!runtime.setConsoleArgb)
                        throw std::runtime_error("ARGB console service unavailable");
                    runtime.setConsoleArgb(background, argb(values));
                    return true;
                } catch (const std::exception& error) {
                    const QString message = call.name + QStringLiteral(" (")
                        + call.location + QStringLiteral("): ")
                        + QString::fromUtf8(error.what());
                    throw std::runtime_error(message.toStdString());
                }
            });

        const QString getter = background ? QStringLiteral("GETBGCOLORARGB") : QStringLiteral("GETCOLORARGB");
        registry.registerExpression(getter, emuera::extension::ValueType::Int, 0, 0,
            [background](const emuera::extension::Call& call,
                         emuera::extension::Runtime& runtime, QVariant& out) {
                if (!call.arguments.isEmpty())
                    throw std::runtime_error("ARGB color getter takes no arguments");
                if (!runtime.consoleArgb)
                    throw std::runtime_error("ARGB console service unavailable");
                out = QVariant::fromValue<qint64>(runtime.consoleArgb(background));
                return true;
            });
    }
}
