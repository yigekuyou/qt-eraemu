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
#include "variable_config.h"
#include "GameData/file_system_io.h"   // FileSystem::resolvePathCase（加载前还原真实大小写）
#include "system_variables.h"   // sysvar::extensionDefault1DSizeOf（扩展变量默认长度）
#include "text_encoding.h"
#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <QSet>
#include <QDebug>

namespace {
// ConstantData.decideActualArraySize's simple main/name pairs. PALAM/JUEL,
// ITEM and CDFLAG have separate rules and deliberately do not appear here.
const QStringList& sizeLinkedVariables()
{
    static const QStringList names{
        "ABL", "TALENT", "EXP", "MARK", "BASE", "SOURCE", "EX", "EQUIP",
        "TEQUIP", "FLAG", "TFLAG", "CFLAG", "TCVAR", "CSTR", "STAIN",
        "STR", "TSTR", "SAVESTR", "GLOBAL", "GLOBALS"};
    return names;
}
} // namespace

VariableConfig::VariableConfig()
{
    loadDefaults();
}

bool VariableConfig::loadFromText(const QString& text)
{
    // CDFLAG reconciliation can reject the whole configuration. Keep the
    // previously usable sizes intact when reporting that failure to storage.
    const auto previousSizes = variableSizes;
    QSet<QString> changedNames;
    const QStringList rawLines = text.split(QLatin1Char('\n'));
    for (QString line : rawLines) {
        if (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(';') || line.startsWith('#'))
            continue;

        // Inline comments and trailing padding do not declare dimensions.
        const qsizetype comment = line.indexOf(QLatin1Char(';'));
        if (comment >= 0) line.truncate(comment);
        QStringList parts = line.split(QLatin1Char(','));
        while (!parts.isEmpty() && parts.constLast().trimmed().isEmpty())
            parts.removeLast();
        if (parts.size() < 2) continue;

        QString name = parts[0].trimmed();
        const bool frameFloat = sysvar::containsName(sysvar::kFrameFloatNames, name.toStdString());
        if (frameFloat) name = name.toUpper();
        const auto metadata = sysvar::systemVariableMetadata(name.toStdString());
        // Native rank is a declaration fact, not a count of CSV columns.
        // Unknown/fork names retain the existing field-count compatibility.
        const int dimensions = metadata.dimension >= 0
            ? metadata.dimension : int(qMin(parts.size() - 1, qsizetype(3)));
        if (dimensions < 1 || parts.size() <= dimensions) continue;

        QVector<int> sizes;
        bool valid = true;
        for (int i = 1; i <= dimensions; ++i) {
            bool ok = false;
            const int size = parts[i].trimmed().toInt(&ok);
            if (!ok) {
                valid = false;
                break;
            }
            sizes.append(size);
        }
        // A malformed required integer must not erase an earlier valid size
        // or count as an explicit declaration for main/name reconciliation.
        if (!valid) continue;
        if (frameFloat && sizes.first() != -1 && (sizes.first() < 1 || sizes.first() > 1000000))
            continue;

        VariableSizeInfo info;
        if (dimensions == 3) {
            info.is3D = true;
            info.size3D = sizes;
        } else if (dimensions == 2) {
            info.is2D = true;
            info.size2D = {sizes[0], sizes[1]};
        } else {
            info.size1D = sizes[0];
        }
        variableSizes[name] = info;
        // Both C# implementations share these lengths at parse time, so
        // the last valid ITEMNAME/ITEMPRICE row wins, even across aliases.
        // ITEM itself is independent and must not resize either table.
        if (name == QLatin1String("ITEMNAME") || name == QLatin1String("ITEMPRICE")) {
            variableSizes[QStringLiteral("ITEMNAME")] = info;
            variableSizes[QStringLiteral("ITEMPRICE")] = info;
        }
        changedNames.insert(name);
    }

    // C# _decideActualArraySize_sub: only explicit, valid declarations
    // participate. Defaults must not prevent a single declaration shrinking.
    for (const QString& mainName : sizeLinkedVariables()) {
        const QString nameName = mainName + QStringLiteral("NAME");
        const bool mainChanged = changedNames.contains(mainName);
        const bool nameChanged = changedNames.contains(nameName);
        if (!mainChanged && !nameChanged) continue;
        const int size = mainChanged && nameChanged
            ? qMax(getSize1D(mainName), getSize1D(nameName))
            : getSize1D(mainChanged ? mainName : nameName);
        variableSizes[mainName] = VariableSizeInfo{size, {}, {}, false, false};
        variableSizes[nameName] = VariableSizeInfo{size, {}, {}, false, false};
    }
    // ConstantData.decideActualArraySize: PALAM and JUEL remain distinct.
    // A larger explicit name length extends only the previously largest
    // numeric array (both on a tie), not every member of the group.
    const bool palamChanged = changedNames.contains(QStringLiteral("PALAM"));
    const bool juelChanged = changedNames.contains(QStringLiteral("JUEL"));
    const bool palamNameChanged = changedNames.contains(QStringLiteral("PALAMNAME"));
    const auto setSize1D = [this](const QString& name, int size) {
        variableSizes[name] = VariableSizeInfo{size, {}, {}, false, false};
    };
    if (palamChanged || juelChanged) {
        const int palam = getSize1D(QStringLiteral("PALAM"));
        const int juel = getSize1D(QStringLiteral("JUEL"));
        const int numericMax = qMax(palam, juel);
        const int nameSize = palamNameChanged
            ? qMax(numericMax, getSize1D(QStringLiteral("PALAMNAME"))) : numericMax;
        if (palamNameChanged && getSize1D(QStringLiteral("PALAMNAME")) != numericMax) {
            qWarning() << "[var] PALAM/JUEL/PALAMNAME sizes differ; extending the largest arrays";
            if (palam == numericMax) setSize1D(QStringLiteral("PALAM"), nameSize);
            if (juel == numericMax) setSize1D(QStringLiteral("JUEL"), nameSize);
        }
        setSize1D(QStringLiteral("PALAMNAME"), nameSize);
    } else if (palamNameChanged) {
        // Name-only declarations set PALAM first. JUEL can then raise the
        // name capacity without raising PALAM again.
        const int nameSize = getSize1D(QStringLiteral("PALAMNAME"));
        setSize1D(QStringLiteral("PALAM"), nameSize);
        if (nameSize < getSize1D(QStringLiteral("JUEL"))) {
            qWarning() << "[var] PALAMNAME is shorter than JUEL; using JUEL name capacity";
            setSize1D(QStringLiteral("PALAMNAME"), getSize1D(QStringLiteral("JUEL")));
        }
    }

    // Either name dimension counts as a declaration of the pair, including
    // the other dimension's current/default length. Mixed declarations must
    // agree exactly; there is no per-axis max rule for CDFLAG.
    const bool cdflagChanged = changedNames.contains(QStringLiteral("CDFLAG"));
    const bool cdflagNamesChanged = changedNames.contains(QStringLiteral("CDFLAGNAME1"))
        || changedNames.contains(QStringLiteral("CDFLAGNAME2"));
    const auto cdflag = getSize2D(QStringLiteral("CDFLAG"));
    const QPair<int, int> nameShape{getSize1D(QStringLiteral("CDFLAGNAME1")),
                                  getSize1D(QStringLiteral("CDFLAGNAME2"))};
    if (cdflagChanged && cdflagNamesChanged) {
        if (cdflag != nameShape) {
            qWarning() << "[var] CDFLAG dimensions must match CDFLAGNAME1/CDFLAGNAME2";
            variableSizes = previousSizes;
            return false;
        }
    } else if (cdflagNamesChanged) {
        // Widen before multiplication: large valid int lengths must not
        // wrap around and bypass the C# one-million-element limit.
        if (qint64(nameShape.first) * qint64(nameShape.second) > 1000000) {
            qWarning() << "[var] CDFLAG name dimensions exceed 1000000 elements";
            variableSizes = previousSizes;
            return false;
        }
        variableSizes[QStringLiteral("CDFLAG")] = VariableSizeInfo{0, nameShape, {}, true, false};
    } else if (cdflagChanged) {
        setSize1D(QStringLiteral("CDFLAGNAME1"), cdflag.first);
        setSize1D(QStringLiteral("CDFLAGNAME2"), cdflag.second);
    }
    return true;
}

void VariableConfig::loadDefaults()
{
    // Skia ConstantData initializes Float array lengths to 10.
    variableSizes[QStringLiteral("LOCALF")].size1D = 10;
    variableSizes[QStringLiteral("ARGF")].size1D = 10;
    // Load default sizes from VariableSize.csv structure
    // These match what's in eraTW/CSV/VariableSize.csv
    
    // 1D system variables
    variableSizes["DAY"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["MONEY"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TIME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ITEM"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ITEMSALES"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    // ITEMPRICE 在 C# 侧默认 1000（VariableSize.csv 里常被注释掉），缺注册会让
    // getSize1D 返回 0 -> Item.csv 第 3 列的价格无法装载
    variableSizes["ITEMPRICE"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["NOITEM"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["BOUGHT"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PBAND"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["FLAG"] = VariableSizeInfo{10000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TFLAG"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TARGET"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["MASTER"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PLAYER"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ASSI"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ASSIPLAY"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["UP"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["DOWN"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["LOSEBASE"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PALAMLV"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EXPLV"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EJAC"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PREVCOM"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["SELECTCOM"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["NEXTCOM"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["RESULT"] = VariableSizeInfo{1500, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["COUNT"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["A"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["B"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["C"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["D"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["E"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["F"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["G"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["H"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["I"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["J"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["K"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["L"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["M"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["N"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["O"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["P"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["Q"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["R"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["S"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["T"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["U"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["V"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["W"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["X"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["Y"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["Z"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    
    // 1D string variables
    variableSizes["SAVESTR"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["RESULTS"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TSTR"] = VariableSizeInfo{400, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ITEMNAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ABLNAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TALENTNAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EXPNAME"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["MARKNAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PALAMNAME"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TRAINNAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["BASENAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["SOURCENAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EXNAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EQUIPNAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TEQUIPNAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["FLAGNAME"] = VariableSizeInfo{10000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TFLAGNAME"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["CSTRNAME"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["STR"] = VariableSizeInfo{20000, QPair<int, int>(), QVector<int>(), false, false};
    // 注：DAYNAME/TIMENAME/MONEYNAME 等 fork（EE）专有 CSV 变量不在此原生默认表；
    // 由扩展登记（ExtensionAstAdapter::declareVariable -> getSize1D 兜底查扩展表）。

    // 1D character variables
    variableSizes["BASE"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["MAXBASE"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["ABL"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TALENT"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EXP"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["MARK"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["PALAM"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["SOURCE"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EX"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["CFLAG"] = VariableSizeInfo{10000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["JUEL"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["RELATION"] = VariableSizeInfo{500, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["EQUIP"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TEQUIP"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["STAIN"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["GOTJUEL"] = VariableSizeInfo{200, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["NOWEX"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["TCVAR"] = VariableSizeInfo{1000, QPair<int, int>(), QVector<int>(), false, false};
    // EE（EmueraEM+EE）内置的角色数值变量：C# 侧 `CharacterIntArrayLength[i] = 100`
    // 是**所有角色数值变量**的初值（emuera.em ConstantData.cs:204），只有
    // TALENT/CFLAG(1000)、JUEL/GOTJUEL(200) 与 PALAM/JUEL（= CSV 名表条数）另有覆盖；
    // DOWNBASE/CUP/CDOWN 没有任何覆盖，就停在 100。漏登记这三条会让「每角色块长」
    // 回落成 1（declaredShapeOfKey 空形状 -> charaGeometry 的 elementCount 兜底 1），
    // 于是 eraTW 的 `CUP:x:11`、`DOWNBASE:x:1` 一律「越界（忽略）」被静默丢弃。
    variableSizes["DOWNBASE"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["CUP"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["CDOWN"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    
    // 1D character string variables
    variableSizes["CSTR"] = VariableSizeInfo{100, QPair<int, int>(), QVector<int>(), false, false};
    variableSizes["CFLAGNAME"] = VariableSizeInfo{10000, QPair<int, int>(), QVector<int>(), false, false};
    
    // C# ConstantData defaults used by binary persistence as well as evaluation.
    variableSizes["GLOBAL"] = VariableSizeInfo{1000, {}, {}, false, false};
    variableSizes["GLOBALS"] = VariableSizeInfo{100, {}, {}, false, false};
    variableSizes["RANDDATA"] = VariableSizeInfo{625, {}, {}, false, false};
    variableSizes["CDFLAG"] = VariableSizeInfo{0, {1, 1}, {}, true, false};
    variableSizes["TA"] = VariableSizeInfo{0, {}, {100, 100, 100}, false, true};
    variableSizes["TB"] = VariableSizeInfo{0, {}, {100, 100, 100}, false, true};

    // 2D variables
    variableSizes["DITEMTYPE"] = VariableSizeInfo{0, QPair<int, int>(1000, 1000), QVector<int>(), true, false};
    variableSizes["DA"] = VariableSizeInfo{0, QPair<int, int>(100, 100), QVector<int>(), true, false};
    variableSizes["DB"] = VariableSizeInfo{0, QPair<int, int>(100, 100), QVector<int>(), true, false};
    variableSizes["DC"] = VariableSizeInfo{0, QPair<int, int>(100, 100), QVector<int>(), true, false};
    variableSizes["DD"] = VariableSizeInfo{0, QPair<int, int>(100, 100), QVector<int>(), true, false};
    variableSizes["DE"] = VariableSizeInfo{0, QPair<int, int>(100, 100), QVector<int>(), true, false};

    variableSizes["CDFLAGNAME1"] = VariableSizeInfo{1, {}, {}, false, false};
    variableSizes["CDFLAGNAME2"] = VariableSizeInfo{1, {}, {}, false, false};
    // Name tables, including those previously missing from the default map,
    // share their main variable's default length (also when resetting defaults).
    for (const QString& mainName : sizeLinkedVariables())
        variableSizes[mainName + QStringLiteral("NAME")] = variableSizes.value(mainName);
}

int VariableConfig::getSize1D(const QString& name) const
{
    auto it = variableSizes.find(name);
    if (it != variableSizes.end() && !it.value().is2D && !it.value().is3D) {
        return it.value().size1D;
    }
    // 实例表（含 VariableSize.csv 覆盖）未命中 -> 查扩展变量默认长度
    // （fork 专有变量：DAYNAME/TIMENAME/MONEYNAME…，由 ee_extension 登记）。
    return sysvar::extensionDefault1DSizeOf(name.toStdString());
}

QPair<int, int> VariableConfig::getSize2D(const QString& name) const
{
    auto it = variableSizes.find(name);
    if (it != variableSizes.end() && it.value().is2D) {
        return it.value().size2D;
    }
    return QPair<int, int>(0, 0);
}

QVector<int> VariableConfig::getSize3D(const QString& name) const
{
    auto it = variableSizes.find(name);
    if (it != variableSizes.end() && it.value().is3D) {
        return it.value().size3D;
    }
    return QVector<int>();
}

QStringList VariableConfig::extensionKeys(bool global, const QString& family) const
{
    return extensionSaveKeys.value((global ? QStringLiteral("GLOBAL_") : QStringLiteral("SAVE_")) + family);
}

QStringList VariableConfig::staticExtensionKeys(const QString& family) const
{
    return extensionSaveKeys.value(QStringLiteral("STATIC_") + family);
}

void VariableConfig::loadExtensionSettings(const QStringList& texts, bool ignoreCase)
{
    // C# ConstantData.loadGlobalVarExSetting: directive comparison follows
    // IgnoreCase; HashSet<string> values use exact identity and insertion order.
    extensionSaveKeys.clear();
    const QStringList directives{"SAVE_MAPS", "SAVE_XMLS", "SAVE_DTS",
                                 "GLOBAL_MAPS", "GLOBAL_XMLS", "GLOBAL_DTS",
                                 "STATIC_MAPS", "STATIC_XMLS", "STATIC_DTS"};
    for (const QString& text : texts) {
        for (QString line : text.split(QLatin1Char('\n'))) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(';')) continue;
            const QStringList parts = line.split(',');
            if (parts.size() < 2) continue;
            const QString directive = ignoreCase ? parts[0].toUpper() : parts[0];
            if (!directives.contains(directive)) continue;
            auto& keys = extensionSaveKeys[directive];
            for (qsizetype i = 1; i < parts.size(); ++i) {
                const QString key = parts[i].trimmed();
                if (!keys.contains(key)) keys.append(key);
            }
        }
    }
}
