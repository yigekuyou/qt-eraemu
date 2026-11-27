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
// ---------------------------------------------------------------------------
// EffectController —— 后处理层的**状态接口**（不负责渲染）
//
// 职责边界：
//   * 本类只说「有哪些层、每层作用在什么目标上、参数是什么」；
//   * 怎么捕获、怎么合成、走 MultiEffect 还是 ShaderEffect，全在 QML
//     （EffectHost.qml / EffectLayer.qml）。
//   这样换渲染机制（stub → 自写 shader → 换后端）不需要动 C++。
//
// 目标四态：
//   Whole —— 整个输出（整个渲染场景根）
//   Image —— 指定的图片（按资源名解析到具体 Image 项；兼容旧调用）
//   Item  —— 任意已绑定的 QML 项（按钮 / 图片 / 背景 / 标题……）：
//            内容树里 `effectName === <名字>` 的项就是绑定对象。
//   Rect  —— 指定的矩形（舞台逻辑坐标，不是窗口像素）
//
// 区域（Region）是 Rect 的命名版本：先 defineRegion(id, rect) 定义一块区域，
// 再用 setRegionLayer(id, region, …) 把层绑上去。区域是几何的唯一出处 ——
// 改区域，所有绑定它的层一起动；同一区域的多层串成一条叠加链。
//
// 坐标约定：rect 与几何一律是**舞台逻辑像素**（与 ConsoleBackend 的网格同源），
// 不是窗口像素。缩放由 Stage 的一个 Item.scale 统一负责，本类不参与。
// ---------------------------------------------------------------------------

#pragma once

#include <QObject>
#include <functional>
#include <QQuickItem>
#include <QRectF>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class EffectController : public QObject
{
    Q_OBJECT
    // 可实例化：QML 侧（含 QML 测试）可以直接 EffectController {} 独立验证，
    // 引擎侧另有一个实例由 EraEngine::effects 暴露给应用。
    QML_ELEMENT

    // 总开关。软件后端由 QML 侧用 GraphicsInfo 判掉，这里只管「用户/引擎是否启用」。
    Q_PROPERTY(bool enabled READ isEnabled WRITE setEnabled NOTIFY enabledChanged)
    // 全局舞台设置的兼容镜像。渲染路径取每层 params.render。
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY modeChanged)
    // 描述符列表（按 z 升序）。每项是 QVariantMap：
    //   id(QString) target(int) targetName(QString) rect(QRectF)
    //   region(QString，可为空) params(QVariantMap) live(bool) z(int)
    Q_PROPERTY(QVariantList layers READ layers NOTIFY layersChanged)
    // 已定义的区域（每项 {id, rect}，舞台逻辑坐标）。**先定义区域，再让层绑定**
    // ——区域是几何的唯一出处，绑定它的层只存 region id，rect 由本类同步投影。
    Q_PROPERTY(QVariantList regions READ regions NOTIFY regionsChanged)

public:
    // 与 QML 侧 EffectController.Whole / .Image / .Item / .Rect 对应。
    // Item 是 Image 的泛化：目标不限于 Image，任何在内容树里声明了
    // `effectName`（或沿用 `resourceName`）的 QML 项都可以被绑定 ——
    // 按钮（ConsoleBlock）、背景（Rectangle/Image）、标题画面都走这一种。
    enum Target {
        Whole = 0,
        Image = 1,
        Rect = 2,
        Item = 3,
    };
    Q_ENUM(Target)

    enum RenderMode { RenderInherit, RenderOff, RenderStub, RenderShader };
    Q_ENUM(RenderMode)

    explicit EffectController(QObject* parent = nullptr);
    using Command = std::function<void(EffectController&)>;
    Command publication() const;
    void setCommandSink(std::function<void(Command)> sink) { m_commandSink = std::move(sink); }

    bool isEnabled() const { return m_enabled; }
    void setEnabled(bool on);

    static RenderMode parseRenderMode(QStringView text);
    static QString renderModeName(RenderMode mode);
    QString mode() const { return renderModeName(m_mode); }
    void setMode(const QString& mode);
    void setRenderMode(RenderMode mode);

    QVariantList layers() const { return m_layers; }
    QVariantList regions() const { return m_regions; }

    // 声明/更新一层（同 id 覆盖）。params 是给渲染侧的自由字段（效果类型、强度等），
    // 本类不解释。live=false 表示「内容不变时不重捕获」，由 QML 侧映射到
    // ShaderEffectSource.live。
    Q_INVOKABLE void setLayer(const QString& id,
                              Target target,
                              const QString& targetName,
                              const QRectF& rect,
                              const QVariantMap& params,
                              bool live = true,
                              int z = 0);

    Q_INVOKABLE void removeLayer(const QString& id);
    Q_INVOKABLE void clearLayers();

    // ---- 全局舞台 ----
    // 设置窗口的「后处理（全局舞台）」只管理**这一层**：id 固定为
    // "global-stage"、目标 Whole。mode 取值与 EffectController::mode 相同
    // （off / stub / shader）：
    //   off    —— 删除这一层（其它绑定层原样保留）；
    //   stub   —— 整屏 MultiEffect 去色（无需 .qsb，验证管线）；
    //   shader —— 整屏自写着色器（默认 kind=crt）。
    // 注意：本方法**只增删这一个 id**，不碰按钮/图片/背景的绑定层，也不改
    // 它们的参数 —— 设置项的作用域就是全局舞台本身。
    // 层的 params 带 render(=mode)/scope(=global)，EffectLayer 据此选渲染路径。
    Q_INVOKABLE void setGlobalStage(const QString& mode);
    void setGlobalStageMode(RenderMode mode);
    static constexpr const char* globalStageId() { return "global-stage"; }

    // QML Item 没有暴露 stackAfter()，局部输出用它保留绘制位置。
    Q_INVOKABLE void stackOutputAfter(QQuickItem* output, QQuickItem* source) const;

    // 上下移动一层（delta < 0 上移 / > 0 下移），给调试窗口的「上下层列表」用。
    // 移动后按新顺序把 z 重新编号成 0..n-1：顺序才是真相，z 只是排序键 ——
    // 否则同 z 的相邻层交换后 stable_sort 仍然保持原序，看起来「点了没反应」。
    // 到顶/到底或 id 不存在时返回 false，且不改动任何东西。
    Q_INVOKABLE bool moveLayer(const QString& id, int delta);

    // 一键装好「多层叠加」示例（crt → tint，两层整屏，z 0/1）。
    // 调试窗口的「叠加测试」按钮直接调用，示例层显式使用 shader 路径。
    Q_INVOKABLE void installStackDemo();

    // 取一层的描述符（不存在返回空 map）。测试与调试用。
    Q_INVOKABLE QVariantMap layer(const QString& id) const;
    Q_INVOKABLE QStringList layerIds() const;

    // ---- 区域：先定义，再绑定 ----
    // 「区域内用着色器」的做法不是给层再塞一个 rect，而是先把舞台上的某块
    // 定义成有名字的区域，层只引用名字。好处：区域移动/缩放时所有绑定它的层
    // 一起动，几何只有一处事实；同一区域的多层也能正常串成叠加链。
    //
    // 定义/更新区域（同 id 覆盖）。rect 是舞台逻辑像素，宽高必须 > 0，
    // id 不能为空 —— 否则返回 false 且不改动任何东西。
    // 绑定到它的层会立刻同步 rect（emit layersChanged）。
    Q_INVOKABLE bool defineRegion(const QString& id, const QRectF& rect);
    // 删除区域，连同**绑定它的层**一起删除（层离开区域没有意义）。
    Q_INVOKABLE void removeRegion(const QString& id);
    // 清空全部区域及其绑定层（调试窗口「清空」与测试复位用）。
    Q_INVOKABLE void clearRegions();
    Q_INVOKABLE QVariantMap region(const QString& id) const;
    Q_INVOKABLE QStringList regionIds() const;

    // 声明/更新「绑定区域」的一层（同 id 覆盖）。target 固定为 Rect，
    // rect 取区域当前的几何；区域不存在时返回 false 且不建层
    // （与「图片解析不到就跳过」同一原则：宁可不画，也不画到错的几何上）。
    Q_INVOKABLE bool setRegionLayer(const QString& id,
                                    const QString& region,
                                    const QVariantMap& params,
                                    bool live = true,
                                    int z = 0);

    // 一键装好「区域着色器」示例：在舞台中央定义 demo-region，
    // 并把 crt → tint 两层绑到它上面（用来验证区域内着色器 + 区域内叠加）。
    Q_INVOKABLE void installRegionDemo(const QRectF& rect = QRectF(180, 120, 400, 240));

signals:
    void enabledChanged();
    void modeChanged();
    void layersChanged();
    void regionsChanged();

private:
    quint64 m_publicationVersion = 1;
    quint64 m_appliedPublicationVersion = 0;
    std::function<void(Command)> m_commandSink;
    int indexOf(const QString& id) const;
    int indexOfRegion(const QString& id) const;
    // 写入/覆盖一层并排序、发信号（setLayer 与 setRegionLayer 共用）。
    void putLayer(QVariantMap descriptor);
    bool putRegionLayer(const QString& id, const QString& region, const QVariantMap& params,
                        bool live, int z, RenderMode renderMode, bool globalStage);
    void sortByZ();

    bool m_enabled = true;
    RenderMode m_mode = RenderOff;
    QVariantList m_layers;
    QVariantList m_regions;
};