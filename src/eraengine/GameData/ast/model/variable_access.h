/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_VARIABLE_ACCESS_H
#define ERAENGINE_VARIABLE_ACCESS_H

#include "name_interner.h"
#include <QList>

// Row-major array layout shared by the generic resolver and finalized IR.
struct SlotGeometry {
    QList<int> lengths;
    QList<int> strides;
    qint64 elementCount = 1;
    bool allocated = false;
    bool authoritative = true; // Declared/CSV layout, fixed across ordinary resets.
};

struct VariableAccess {
    int dimension = -1;
    bool characterData = false;
    bool readOnly = false;
    QList<int> lengths;
    // ---- 装载期「分词」出的访问描述符 ----
    // 名字 -> 存储键/槽位 的解析（eraUpperKey 扫描、m_references/m_privateNames、
    // 系统变量名链、形参表）此前每次运行期读写都要重来一遍；而执行到本节点时的
    // 私有作用域由 stepOnce 按 line.ownerFunction 决定 —— 对节点而言是**静态的**。
    // 收尾定型（walkApply）时一次算成 kind + accessKey，运行期直接分派。
    // kind == Dynamic 是「装载期判不出类别」的兜底（未声明却带系统元数据的名字、
    // 装载期合成的 <PRINT_POSITION> 节点等），回退按名旧路，语义不变。
    // 形参 / REF / 角色变量 / 常数 / 系统变量 / 伪变量**早已各有自己的 kind**（见下），
    // 不再混在 Dynamic 里 —— 这句在早期的注释里是「Dynamic = 那六类」，已过期。
    // accessKey：**名字 intern 表的整数 id**（scope == 0 = 无私有作用域）。
    //   旧形态是字符串复合键「作用域名 + 0x1F + 变量名」（那一份作用域名当年就是函数名，
    //   后来换成段身份文本 = 脚本名 + 段起点行），由 computeVariableAccess 与
    //   setPrivateScope 各手搓一次、必须逐字节一致；现在身份是 id 相等，
    //   存储层字符串键只由 eravar::makePrivateStorageKey 一处产生。
    enum class AccessKind : quint8 {
        Dynamic = 0,                          // 真正未知（未声明但带系统元数据的名字等）
        GlobalInt1, GlobalInt2, GlobalInt3,   // 用户全局/私有数组（含未声明名）
        GlobalStr1, GlobalStr2, GlobalStr3,
        LocalSlot, ArgSlot,                   // Numeric frame slots: LOCAL/ARG and LOCALF/ARGF
        LocalStr, ArgStr,                     // LOCALS / ARGS 字符串槽位
        // ---- 以下 5 类「封闭集合」：装载期就能判定**类别**，只是「取哪个槽/
        //      哪个角色号/哪个绑定」是运行期的事。它们的**存取分派不使用 accessKey**
        //      （usesKey() = false：不按静态键直取存储槽），访问方式由名字类别决定，
        //      与私有作用域无关。注意「分派不用键」≠「键必为空」，见 Const。----
        Param,    // 形参（值绑定 / ARG 别名 / REF 引用绑定，含表项 isReference）
        Pseudo,   // 伪变量（RAND/RANDDATA/LINECOUNT/EMUERA_VERSION/GAMEBASE_*/RESULTS/…）
        System,   // 有存储槽的系统变量（sysvar::systemStorageNames）
        Chara,    // 角色数据变量（内建 CFLAG/… 与 #DIM CHARADATA）
        // 常数（#DIM CONST，含常数数组）。这一类**是上面那句的例外**：由声明分词
        // 出来的常量节点带 accessKey（VariableStorage::resolveVariableAccess 的
        // declaredAccess() 返回 {Const, key}，私有常量还自带段身份 scope），只有
        // 「未声明名的只读兜底」才是空键 {Const, {}}。键不进 usesKey 的直取分派
        // （常量读走 readConst 的 provider），但 bindCell()/bindingIsLive() 这类
        // 一律看 accessKey.name 的通用路径仍会读到它。
        Const,
    };
    AccessKind accessKind = AccessKind::Dynamic;
    eravar::VariableKey accessKey;

    // 该 kind 是否**消费** accessKey（静态存储键）：true = 运行期直接按键直取槽位。
    // Global*/槽位 的 kind 直接按 accessKey 存取（键在装载期按声明所在**段**算好、
    // 自身即带作用域，运行期不再与「当前作用域」对账）；
    // Param/Pseudo/System/Chara/Dynamic 与未声明名的 Const 没有可直取的静态键，
    // 运行期按名字/类别解析。**返回 false 不代表键为空** —— 由声明分词出的 Const
    // 带键，装载期合成的 <PRINT_POSITION> 是 Dynamic 也带键（ast_analysis.cpp）。
    [[nodiscard]] static constexpr bool usesKey(AccessKind k) noexcept {
        switch (k) {
        case AccessKind::GlobalInt1:
        case AccessKind::GlobalInt2:
        case AccessKind::GlobalInt3:
        case AccessKind::GlobalStr1:
        case AccessKind::GlobalStr2:
        case AccessKind::GlobalStr3:
        case AccessKind::LocalSlot:
        case AccessKind::ArgSlot:
        case AccessKind::LocalStr:
        case AccessKind::ArgStr:
            return true;
        case AccessKind::Dynamic:
        case AccessKind::Param:
        case AccessKind::Pseudo:
        case AccessKind::System:
        case AccessKind::Chara:
        case AccessKind::Const:
            return false;
        }
        return false;
    }
    // 该 kind 的**读**是否还要过常数表探测（VariableTable::constantValue）。
    // 定型点唯一：VariableTable::applyTypes -> walkApply，跑在全部声明定稿之后，
    // 且定型（Finalized）之后不再编译源码；未定型的节点（运行期解析出的临时 AST、
    // 装载期合成的节点）保持 Dynamic 默认值。因此「不是 Const 也不是 Dynamic」
    // 与「这个名字在本段不是常数」是同一份事实，不必每次读再按名查一遍常数表。
    // 反过来，Const 与 Dynamic 必须查：前者是常量节点（值只存在于常数表），
    // 后者是「装载期判不出类别」，只有常数表能给出答案。
    [[nodiscard]] static constexpr bool mayBeConstant(AccessKind k) noexcept {
        return k == AccessKind::Const || k == AccessKind::Dynamic;
    }
    // 该 kind 的读写是否**消费执行位置（作用域）**。
    // 唯一的判据：该 kind 的读写路径里是否有代码拿 scope 去把**名字**解析成
    // 存储键 / 槽位（storageName / resolvedStorageName / getStringSlot(…, scope) /
    // 常数表的 scope 参数），或把 scope 直接交给按名原语。逐 kind 对照运行期
    // 的分派点 —— 读：readIntNode + evaluateVariable 的 resolver 表；
    // 写：writeIntNode + assignVariable —— 一条不漏：
    //
    //   GlobalInt1/2/3、GlobalStr1/2/3
    //       读 readIntNode/readKeyedInt（getGlobalInt*DRaw）、readKeyedStr
    //       （getStringSlotRaw）；写 writeIntNode、assignVariable（setGlobal*DRaw）。
    //       静态键直取，scope 不进任何接口。
    //       （下标表达式的 scope 由 walkApply 递归计入，属于下标节点自己的 kind。）
    //   LocalSlot / ArgSlot
    //       读 readKeyedLocalArgInt、写 writeIntNode/assignVariable：
    //       getLocalInt / setLocalInt / getArgInt / setArgInt，只用槽号。
    //   LocalStr / ArgStr
    //       读 readKeyedLocalArgStr（getStringSlotRaw("LOCALS"/"ARGS")）；
    //       写 writeIntNode/assignVariable 落进 writeIntByName 的 ARGS/LOCALS
    //       分支直接返回（字符串槽不自增），不产生写入。
    //   System
    //       读 readIntNode 回退 readIntByName、写 writeIntByName：名单里的名字
    //       全是整型（无字符串系统名），且 hasSystemVariable 优先于按名取槽 ——
    //       脚本私有同名声明遮蔽不了系统槽，scope 不改变结果。
    //   Pseudo
    //       readGameBase / readLineCount / readRandom / readIntLimits /
    //       readRandData / readLastLoad 都按**名字**命中，不解析 ctx.varName。
    //       只有「脚本把保留名当私有变量声明」（`#DIMS RESULTS` 之类，Emuera
    //       下同样不生效的错误写法）才会让 readStringParameterAlias 的 aliased
    //       分支抢在前头；该写法五语料 0 命中，维持 false 以免每个 RAND 条件
    //       都去取位置。
    //   Param
    //       readStringParameterAlias：aliased && Str 且**带下标**时走
    //           storage->resolvedStorageName(ctx.varName, ctx.scope)
    //           storage->getStringSlot(target, {idx}, ctx.scope)
    //       读的是该形参在**本函数私有作用域**里的槽位（`#DIMS S, N` 的数组
    //       元素，声明默认值），不是裸名槽。判成 false 时 aliased 恒假、这一
    //       分支被跳过：值绑定过的形参先命中 readParameter（实测读到
    //       m_parameters，见 test_condition_scope 的 1b 段），未绑定的落到
    //       裸名槽 —— 两种都是静默读到另一份存储。
    //       另外 readCharaData 对 CHARADATA 形参同样收 scope
    //       （resolvedStorageName + getStringSlot(name, ids, ctx.scope)）。
    //       写侧不取 scope：writeIntByName / writeStructuredValue 对
    //       hasParameter 的名字一律短路到值绑定（setParameter）；条件求值只读，
    //       判据按读侧定。
    //   Chara
    //       读 readCharaData：resolvedStorageName(ctx.varName, ctx.scope) +
    //       getStringSlot(name, ids, ctx.scope) / getCharaInt(3D)；
    //       写 writeIntByName 的 isCharaDataVariable 分支用同一个 resolvedStorageName。
    //   Const
    //       readConst：m_constArrayChecker / m_constArrayProvider / m_constProvider
    //       都收 scope（私有 #DIM CONST 按**段身份**作用域查表；常量不进私有名表，
    //       所以只能在这里消费）。常量不可写。
    //   Dynamic
    //       回退 readIntByName(name, indices, scope)，以及 resolver 表里的
    //       readStringParameterAlias / applyReferenceAlias / readCharaData /
    //       readConst / readStringVariable —— 全部按名解析。
    //
    // 这是「条件求值要不要取 executionScopeId()」的装载期判据：
    // 由 walkApply 一趟 OR 出来写进 LogicalLine::conditionNeedsScope，运行期只读。
    [[nodiscard]] static constexpr bool needsExecutionScope(AccessKind k) noexcept {
        switch (k) {
        case AccessKind::Param:
        case AccessKind::Chara:
        case AccessKind::Const:
        case AccessKind::Dynamic:
            return true;
        case AccessKind::GlobalInt1:
        case AccessKind::GlobalInt2:
        case AccessKind::GlobalInt3:
        case AccessKind::GlobalStr1:
        case AccessKind::GlobalStr2:
        case AccessKind::GlobalStr3:
        case AccessKind::LocalSlot:
        case AccessKind::ArgSlot:
        case AccessKind::LocalStr:
        case AccessKind::ArgStr:
        case AccessKind::Pseudo:
        case AccessKind::System:
            return false;
        }
        return true;   // 未知 kind：保守取位置（不会发生）
    }
    // kind -> 位掩码的一位（运行期 resolver 表的 kinds 列用）。
    [[nodiscard]] static constexpr quint16 bit(AccessKind k) noexcept {
        return static_cast<quint16>(1u << static_cast<unsigned>(k));
    }
    // 运行期 readIntNode/writeIntNode/evaluateVariable/assignVariable：
    // usesKey(kind) 的节点直接用 accessKey（键自足，无作用域守卫）；
    // 其余节点走按名解析，位置由**显式传入的** eravar::ScopeId 决定。
};

#endif
