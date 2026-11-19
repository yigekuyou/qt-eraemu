/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "effect_controller.h"

#include <QStringList>
#include <algorithm>

namespace {
// 描述符字段名集中在这里：C++ 与 QML 两侧都按这些键读，改名字只改一处。
constexpr auto kId = "id";
constexpr auto kTarget = "target";
constexpr auto kTargetName = "targetName";
constexpr auto kRect = "rect";
constexpr auto kParams = "params";
constexpr auto kLive = "live";
constexpr auto kZ = "z";
} // namespace

EffectController::EffectController(QObject* parent)
    : QObject(parent)
{
    // 不重编译就能验证：EMUERA_EFFECT_MODE=stub 时启动即用 MultiEffect 走一遍管线。
    const QByteArray mode = qgetenv("EMUERA_EFFECT_MODE").trimmed().toLower();
    if (mode == "stub" || mode == "shader" || mode == "off") {
        m_mode = QString::fromLatin1(mode);
    }
}

void EffectController::setMode(const QString& mode)
{
    // 只接受三个已知值：拼错时保持原值，避免 QML 侧落到「未知模式」。
    if (mode != QLatin1String("off")
        && mode != QLatin1String("stub")
        && mode != QLatin1String("shader"))
        return;
    if (m_mode == mode)
        return;
    m_mode = mode;
    emit modeChanged();
}

void EffectController::setEnabled(bool on)
{
    if (m_enabled == on)
        return;
    m_enabled = on;
    emit enabledChanged();
}

int EffectController::indexOf(const QString& id) const
{
    for (int i = 0; i < m_layers.size(); ++i) {
        if (m_layers.at(i).toMap().value(QString::fromLatin1(kId)).toString() == id)
            return i;
    }
    return -1;
}

void EffectController::setLayer(const QString& id,
                                Target target,
                                const QString& targetName,
                                const QRectF& rect,
                                const QVariantMap& params,
                                bool live,
                                int z)
{
    if (id.isEmpty())
        return;

    QVariantMap descriptor;
    descriptor.insert(QString::fromLatin1(kId), id);
    descriptor.insert(QString::fromLatin1(kTarget), int(target));
    descriptor.insert(QString::fromLatin1(kTargetName), targetName);
    descriptor.insert(QString::fromLatin1(kRect), rect);
    descriptor.insert(QString::fromLatin1(kParams), params);
    descriptor.insert(QString::fromLatin1(kLive), live);
    descriptor.insert(QString::fromLatin1(kZ), z);

    const int at = indexOf(id);
    if (at >= 0)
        m_layers[at] = descriptor;
    else
        m_layers.append(descriptor);

    sortByZ();
    emit layersChanged();
}

void EffectController::removeLayer(const QString& id)
{
    const int at = indexOf(id);
    if (at < 0)
        return;
    m_layers.removeAt(at);
    emit layersChanged();
}

void EffectController::clearLayers()
{
    if (m_layers.isEmpty())
        return;
    m_layers.clear();
    emit layersChanged();
}

QVariantMap EffectController::layer(const QString& id) const
{
    const int at = indexOf(id);
    return at >= 0 ? m_layers.at(at).toMap() : QVariantMap();
}

QStringList EffectController::layerIds() const
{
    QStringList ids;
    ids.reserve(m_layers.size());
    for (const QVariant& entry : m_layers)
        ids.append(entry.toMap().value(QString::fromLatin1(kId)).toString());
    return ids;
}

void EffectController::sortByZ()
{
    // 稳定排序：同 z 的层保持加入顺序，行为可复现（测试依赖这一点）。
    std::stable_sort(m_layers.begin(), m_layers.end(),
                     [](const QVariant& a, const QVariant& b) {
                         const int za = a.toMap().value(QString::fromLatin1(kZ)).toInt();
                         const int zb = b.toMap().value(QString::fromLatin1(kZ)).toInt();
                         return za < zb;
                     });
}