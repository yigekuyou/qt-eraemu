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
// 目标三态：
//   Whole —— 整个输出（整个渲染场景根）
//   Image —— 指定的图片（按资源名解析到具体 Image 项）
//   Rect  —— 指定的矩形（舞台逻辑坐标，不是窗口像素）
//
// 坐标约定：rect 与几何一律是**舞台逻辑像素**（与 ConsoleBackend 的网格同源），
// 不是窗口像素。缩放由 Stage 的一个 Item.scale 统一负责，本类不参与。
// ---------------------------------------------------------------------------

#pragma once

#include <QObject>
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
    // 渲染模式："off"（默认）/ "stub"（MultiEffect 验证管线，无需 qsb）/
    // "shader"（自写 .qsb）。默认取环境变量 EMUERA_EFFECT_MODE，便于不重编译就验证。
    Q_PROPERTY(QString mode READ mode WRITE setMode NOTIFY modeChanged)
    // 描述符列表（按 z 升序）。每项是 QVariantMap：
    //   id(QString) target(int) targetName(QString) rect(QRectF)
    //   params(QVariantMap) live(bool) z(int)
    Q_PROPERTY(QVariantList layers READ layers NOTIFY layersChanged)

public:
    // 与 QML 侧 EffectController.Whole / .Image / .Rect 对应。
    enum Target {
        Whole = 0,
        Image = 1,
        Rect = 2,
    };
    Q_ENUM(Target)

    explicit EffectController(QObject* parent = nullptr);

    bool isEnabled() const { return m_enabled; }
    void setEnabled(bool on);

    QString mode() const { return m_mode; }
    void setMode(const QString& mode);

    QVariantList layers() const { return m_layers; }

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

    // 取一层的描述符（不存在返回空 map）。测试与调试用。
    Q_INVOKABLE QVariantMap layer(const QString& id) const;
    Q_INVOKABLE QStringList layerIds() const;

signals:
    void enabledChanged();
    void modeChanged();
    void layersChanged();

private:
    int indexOf(const QString& id) const;
    void sortByZ();

    bool m_enabled = true;
    QString m_mode = QStringLiteral("off");
    QVariantList m_layers;
};