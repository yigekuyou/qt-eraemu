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
constexpr auto kRegion = "region";
constexpr auto kParams = "params";
constexpr auto kLive = "live";
constexpr auto kZ = "z";

EffectController::RenderMode layerRenderMode(const QVariantMap& params)
{
    const auto render = params.constFind(QStringLiteral("render"));
    if (render == params.cend()) return EffectController::RenderInherit;
    const auto mode = EffectController::parseRenderMode(render->toString());
    return mode == EffectController::RenderInherit ? EffectController::RenderOff : mode;
}

bool layerIsGlobalStage(const QVariantMap& params)
{
    return params.value(QStringLiteral("scope")).toString() == QLatin1String("global");
}

QVariantMap layerDescriptor(const QString& id, EffectController::Target target,
                            const QString& targetName, const QRectF& rect, const QString& region,
                            const QVariantMap& params, bool live, int z,
                            EffectController::RenderMode renderMode, bool globalStage)
{
    return {
        {QString::fromLatin1(kId), id},
        {QString::fromLatin1(kTarget), int(target)},
        {QString::fromLatin1(kTargetName), targetName},
        {QString::fromLatin1(kRect), rect},
        {QString::fromLatin1(kRegion), region},
        {QString::fromLatin1(kParams), params},
        {QString::fromLatin1(kLive), live},
        {QString::fromLatin1(kZ), z},
        {QStringLiteral("renderMode"), int(renderMode)},
        {QStringLiteral("globalStage"), globalStage},
    };
}
} // namespace

EffectController::EffectController(QObject* parent)
    : QObject(parent)
{
    connect(this, &EffectController::enabledChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &EffectController::modeChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &EffectController::layersChanged, this, [this] { ++m_publicationVersion; });
    connect(this, &EffectController::regionsChanged, this, [this] { ++m_publicationVersion; });
    // 模式不在这里读环境变量：它是设置项（GuiManager.postEffectMode），
    // 由 EraEngine 在装载配置后同步进来。本类的默认值只是「还没读到配置」。
}

void EffectController::installStackDemo()
{
    if (m_commandSink) { m_commandSink([](EffectController& t) { (void)t.installStackDemo(); }); return; }
    if (!m_enabled) {
        m_enabled = true;
        emit enabledChanged();
    }

    // 两层整屏效果：crt 先做扫描线/暗角，tint 再在它的**输出**上混色。
    QVariantMap crt;
    crt.insert(QStringLiteral("render"), QStringLiteral("shader"));
    crt.insert(QStringLiteral("kind"), QStringLiteral("crt"));
    crt.insert(QStringLiteral("intensity"), 0.35);
    crt.insert(QStringLiteral("amount"), 0.45);
    putLayer(layerDescriptor(QStringLiteral("demo-crt"), Whole, {}, {}, {}, crt, true, 0, RenderShader, false));

    QVariantMap tint;
    tint.insert(QStringLiteral("render"), QStringLiteral("shader"));
    tint.insert(QStringLiteral("kind"), QStringLiteral("tint"));
    tint.insert(QStringLiteral("amount"), 0.55);
    tint.insert(QStringLiteral("aux0"), 1.0);
    tint.insert(QStringLiteral("aux1"), 0.0);
    tint.insert(QStringLiteral("vec0"), QVariantList{0.35, 0.65, 1.0, 1.0});
    putLayer(layerDescriptor(QStringLiteral("demo-tint"), Whole, {}, {}, {}, tint, true, 1, RenderShader, false));
}

void EffectController::installRegionDemo(const QRectF& rect)
{
    if (m_commandSink) { m_commandSink([rect](EffectController& t) { (void)t.installRegionDemo(rect); }); return; }
    if (!m_enabled) {
        m_enabled = true;
        emit enabledChanged();
    }

    defineRegion(QStringLiteral("demo-region"), rect);

    // 同一区域两层：crt 压暗 + tint 混色。区域内的叠加链与整屏走同一条管线。
    QVariantMap crt;
    crt.insert(QStringLiteral("render"), QStringLiteral("shader"));
    crt.insert(QStringLiteral("kind"), QStringLiteral("crt"));
    crt.insert(QStringLiteral("intensity"), 0.3);
    crt.insert(QStringLiteral("amount"), 0.5);
    putRegionLayer(QStringLiteral("region-crt"), QStringLiteral("demo-region"), crt, true, 0, RenderShader, false);

    QVariantMap tint;
    tint.insert(QStringLiteral("render"), QStringLiteral("shader"));
    tint.insert(QStringLiteral("kind"), QStringLiteral("tint"));
    tint.insert(QStringLiteral("amount"), 0.5);
    tint.insert(QStringLiteral("aux0"), 1.0);
    tint.insert(QStringLiteral("vec0"), QVariantList{1.0, 0.55, 0.35, 1.0});
    putRegionLayer(QStringLiteral("region-tint"), QStringLiteral("demo-region"), tint, true, 1, RenderShader, false);
}

EffectController::RenderMode EffectController::parseRenderMode(QStringView text)
{
    if (text == u"off") return RenderOff;
    if (text == u"stub") return RenderStub;
    if (text == u"shader") return RenderShader;
    return RenderInherit;
}

QString EffectController::renderModeName(RenderMode mode)
{
    switch (mode) {
    case RenderOff: return QStringLiteral("off");
    case RenderStub: return QStringLiteral("stub");
    case RenderShader: return QStringLiteral("shader");
    case RenderInherit: return {};
    }
    return {};
}

void EffectController::setMode(const QString& mode)
{
    setRenderMode(parseRenderMode(mode));
}

void EffectController::setRenderMode(RenderMode mode)
{
    if (mode == RenderInherit) return;
    if (m_commandSink) { m_commandSink([mode](EffectController& t) { t.setRenderMode(mode); }); return; }
    if (m_mode == mode) return;
    m_mode = mode;
    emit modeChanged();
}

void EffectController::setEnabled(bool on)
{
    if (m_commandSink) { m_commandSink([on](EffectController& t) { (void)t.setEnabled(on); }); return; }
    if (m_enabled == on)
        return;
    m_enabled = on;
    emit enabledChanged();
}

void EffectController::setGlobalStage(const QString& mode)
{
    setGlobalStageMode(parseRenderMode(mode));
}

void EffectController::setGlobalStageMode(RenderMode mode)
{
    if (mode == RenderInherit) return;
    if (m_commandSink) { m_commandSink([mode](EffectController& t) { t.setGlobalStageMode(mode); }); return; }

    const QString id = QString::fromLatin1(globalStageId());

    if (mode == RenderOff) {
        // 只删全局舞台这一层；按钮/图片/背景的绑定层不受影响。
        removeLayer(id);
        return;
    }

    QVariantMap params;
    // render 是**每层**的渲染路径（EffectLayer 读取），不是全局开关 ——
    // 设置项改它，只改这一层，别的绑定层仍按自己的 params.render 渲染。
    params.insert(QStringLiteral("render"), renderModeName(mode));
    params.insert(QStringLiteral("scope"), QStringLiteral("global"));
    if (mode == RenderShader) {
        // shader 模式需要一个具体样式；内置 crt 是构建期一定会烘出来的那个。
        params.insert(QStringLiteral("kind"), QStringLiteral("crt"));
        params.insert(QStringLiteral("intensity"), 0.35);
        params.insert(QStringLiteral("amount"), 0.45);
    }

    // z = -1：整屏层在叠加链最前面（先处理整屏，再叠其它同目标层）。
    putLayer(layerDescriptor(id, Whole, {}, {}, {}, params, true, -1, mode, true));
}

void EffectController::stackOutputAfter(QQuickItem* output, QQuickItem* source) const
{
    if (output && source && output != source && source->parentItem()
        && output->parentItem() == source->parentItem())
        output->stackAfter(source);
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
    putLayer(layerDescriptor(id, target, targetName, rect, {}, params, live, z,
                             layerRenderMode(params), layerIsGlobalStage(params)));
}

void EffectController::putLayer(QVariantMap descriptor)
{
    const QString id = descriptor.value(QString::fromLatin1(kId)).toString();
    if (id.isEmpty()) return;
    if (m_commandSink) {
        m_commandSink([descriptor = std::move(descriptor)](EffectController& t) { t.putLayer(descriptor); });
        return;
    }

    const int at = indexOf(id);
    if (at >= 0) {
        if (m_layers.at(at) == descriptor)
            return;
        m_layers[at] = descriptor;
    } else {
        m_layers.append(descriptor);
    }

    sortByZ();
    emit layersChanged();
}

bool EffectController::setRegionLayer(const QString& id,
                                      const QString& region,
                                      const QVariantMap& params,
                                      bool live,
                                      int z)
{
    return putRegionLayer(id, region, params, live, z, layerRenderMode(params), layerIsGlobalStage(params));
}

bool EffectController::putRegionLayer(const QString& id, const QString& region,
                                      const QVariantMap& params, bool live, int z,
                                      RenderMode renderMode, bool globalStage)
{
    if (m_commandSink) {
        m_commandSink([id, region, params, live, z, renderMode, globalStage](EffectController& t) {
            t.putRegionLayer(id, region, params, live, z, renderMode, globalStage);
        });
        return true;
    }
    if (id.isEmpty()) return false;

    const QVariantMap regionDescriptor = this->region(region);
    if (regionDescriptor.isEmpty()) return false;

    // The region id identifies the chain even when two regions share a rectangle.
    putLayer(layerDescriptor(id, Rect, {}, regionDescriptor.value(QString::fromLatin1(kRect)).toRectF(),
                             region, params, live, z, renderMode, globalStage));
    return true;
}

int EffectController::indexOfRegion(const QString& id) const
{
    for (int i = 0; i < m_regions.size(); ++i) {
        if (m_regions.at(i).toMap().value(QString::fromLatin1(kId)).toString() == id)
            return i;
    }
    return -1;
}

QVariantMap EffectController::region(const QString& id) const
{
    const int at = indexOfRegion(id);
    return at >= 0 ? m_regions.at(at).toMap() : QVariantMap();
}

QStringList EffectController::regionIds() const
{
    QStringList ids;
    ids.reserve(m_regions.size());
    for (const QVariant& raw : m_regions)
        ids.append(raw.toMap().value(QString::fromLatin1(kId)).toString());
    return ids;
}

bool EffectController::defineRegion(const QString& id, const QRectF& rect)
{
    if (m_commandSink) { m_commandSink([id, rect](EffectController& t) { (void)t.defineRegion(id, rect); }); return true; }
    const QString key = id.trimmed();
    if (key.isEmpty() || rect.width() <= 0 || rect.height() <= 0)
        return false;

    QVariantMap descriptor;
    descriptor.insert(QString::fromLatin1(kId), key);
    descriptor.insert(QString::fromLatin1(kRect), rect);

    const int at = indexOfRegion(key);
    if (at >= 0)
        m_regions[at] = descriptor;
    else
        m_regions.append(descriptor);

    // 绑定该区域的层跟着移动：rect 只是区域几何的投影，层不自己存几何。
    bool layersMoved = false;
    for (int i = 0; i < m_layers.size(); ++i) {
        QVariantMap layer = m_layers.at(i).toMap();
        if (layer.value(QString::fromLatin1(kRegion)).toString() != key)
            continue;
        if (layer.value(QString::fromLatin1(kRect)).toRectF() == rect)
            continue;
        layer.insert(QString::fromLatin1(kRect), rect);
        m_layers[i] = layer;
        layersMoved = true;
    }

    emit regionsChanged();
    if (layersMoved)
        emit layersChanged();
    return true;
}

void EffectController::removeRegion(const QString& id)
{
    if (m_commandSink) { m_commandSink([id](EffectController& t) { (void)t.removeRegion(id); }); return; }
    const int at = indexOfRegion(id);
    if (at < 0)
        return;

    m_regions.removeAt(at);

    // 绑定它的层一并删除：没有区域就没有几何，留着只会画到错的位置。
    bool layersRemoved = false;
    for (int i = m_layers.size() - 1; i >= 0; --i) {
        if (m_layers.at(i).toMap().value(QString::fromLatin1(kRegion)).toString() != id)
            continue;
        m_layers.removeAt(i);
        layersRemoved = true;
    }

    emit regionsChanged();
    if (layersRemoved)
        emit layersChanged();
}

void EffectController::clearRegions()
{
    if (m_commandSink) { m_commandSink([](EffectController& t) { (void)t.clearRegions(); }); return; }
    if (m_regions.isEmpty())
        return;

    m_regions.clear();

    bool layersRemoved = false;
    for (int i = m_layers.size() - 1; i >= 0; --i) {
        if (m_layers.at(i).toMap().value(QString::fromLatin1(kRegion)).toString().isEmpty())
            continue;
        m_layers.removeAt(i);
        layersRemoved = true;
    }

    emit regionsChanged();
    if (layersRemoved)
        emit layersChanged();
}

void EffectController::removeLayer(const QString& id)
{
    if (m_commandSink) { m_commandSink([id](EffectController& t) { (void)t.removeLayer(id); }); return; }
    const int at = indexOf(id);
    if (at < 0)
        return;
    m_layers.removeAt(at);
    emit layersChanged();
}

bool EffectController::moveLayer(const QString& id, int delta)
{
    if (m_commandSink) { m_commandSink([id, delta](EffectController& t) { (void)t.moveLayer(id, delta); }); return true; }
    const int at = indexOf(id);
    if (at < 0 || delta == 0)
        return false;

    const int to = qBound(0, at + delta, m_layers.size() - 1);
    if (to == at)
        return false; // 已经在顶端/底端：不改动，调用方据此禁用按钮

    // 先按「当前顺序」重编号，再搬动 —— 同 z 的层也能可靠换位。
    for (int i = 0; i < m_layers.size(); ++i) {
        QVariantMap descriptor = m_layers.at(i).toMap();
        descriptor.insert(QString::fromLatin1(kZ), i);
        m_layers[i] = descriptor;
    }

    const QVariant moved = m_layers.takeAt(at);
    m_layers.insert(to, moved);

    // z = 下标，保证下一次 sortByZ() 不会把顺序改回去。
    for (int i = 0; i < m_layers.size(); ++i) {
        QVariantMap descriptor = m_layers.at(i).toMap();
        descriptor.insert(QString::fromLatin1(kZ), i);
        m_layers[i] = descriptor;
    }

    emit layersChanged();
    return true;
}

void EffectController::clearLayers()
{
    if (m_commandSink) { m_commandSink([](EffectController& t) { (void)t.clearLayers(); }); return; }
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
EffectController::Command EffectController::publication() const {
    return [version = m_publicationVersion, enabled = m_enabled, mode = m_mode, layers = m_layers, regions = m_regions](EffectController& t) {
        if (version <= t.m_appliedPublicationVersion) return;
        t.m_appliedPublicationVersion = version;
        const bool enabledChanged = t.m_enabled != enabled;
        const bool modeChanged = t.m_mode != mode;
        const bool layersChanged = t.m_layers != layers;
        const bool regionsChanged = t.m_regions != regions;
        t.m_enabled = enabled; t.m_mode = mode; t.m_layers = layers; t.m_regions = regions;
        if (enabledChanged) emit t.enabledChanged();
        if (modeChanged) emit t.modeChanged();
        if (layersChanged) emit t.layersChanged();
        if (regionsChanged) emit t.regionsChanged();
    };
}
