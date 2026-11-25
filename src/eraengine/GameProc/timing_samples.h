// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <vector>

// Owner-thread-only bounded observations. Microseconds are emitted as values,
// never used as a scheduling unit or a pass/fail performance threshold.
class TimingSamples {
public:
    void observe(qint64 nanoseconds) {
        m_samples[m_count % m_samples.size()] = nanoseconds;
        ++m_count;
    }
    void clear() { m_count = 0; }
    [[nodiscard]] QJsonObject report() const {
        const auto count = qMin(m_count, m_samples.size());
        if (!count) return {};
        std::vector<qint64> sorted(m_samples.cbegin(), m_samples.cbegin() + count);
        std::sort(sorted.begin(), sorted.end());
        QJsonObject result{{"count", static_cast<qint64>(m_count)}, {"retained", static_cast<int>(count)}};
        for (const auto percentile : {50, 95, 99, 100}) {
            const auto index = (count * percentile + 99) / 100 - 1;
            result.insert(QStringLiteral("p%1_us").arg(percentile), sorted[index] / 1000.0);
        }
        return result;
    }
private:
    std::array<qint64, 2048> m_samples{};
    std::size_t m_count = 0;
};
