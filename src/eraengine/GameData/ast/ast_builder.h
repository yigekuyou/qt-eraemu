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
#ifndef AST_AST_BUILDER_H
#define AST_AST_BUILDER_H

#include <functional>
#include <optional>
#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include "logical_line.h"
#include "function_types.h"   // 运行期扩展式中函数表（registerExtensionFunction）
#include "parse_diagnostic.h" // 结构化诊断（装载期分级告警）

// 装载期把表达式文本直接归约为 AST 的回调。
using AstResolver = std::function<QSharedPointer<ExpressionNode>(const QString&)>;

// ---------------------------------------------------------------------------
// AstBuilder —— 行 -> 完整 AST（LogicalLine）
//
// 对齐 C# Emuera 的前端两步：
//   1) LexicalAnalyzer.Analyse         —— 行 -> WordCollection    (tokenize)
//   2) LogicalLineParser.ParseLine/... —— 归类 + 归约实参 -> LogicalLine (build)
//
// 归约后的实参即表达式 AST（IOperandTerm 等价），整个程序由此得到一棵
// 完整、扁平的 AST（逻辑行数组 + 行号控制流）。
// ---------------------------------------------------------------------------
class AstBuilder {
public:
    // 行 -> token 序列（对齐 C# LexicalAnalyzer）。
    static QStringList assignmentValues(const QString& text);
    static WordCollection tokenize(const QString& line);

    // `@`/`$` 之后**标签名**的结束下标（唯一判据：名字不能含 空格/全角空格/制表符
    // 以及 ( , [ : = —— 对齐 C# LexicalAnalyzer）。构建期的行分类与声明扫描
    // （declscan::scanScript）必须对「这行的标签叫什么」给出同一个答案。
    static int labelNameEnd(const QString& labelText);

    // 行 -> LogicalLine（归类、归约实参、预解析条件）。
    // resolveQuiet：赋值右值**临时**归约用的静默 resolver（可选；为空时回落
    // 到 resolve）。临时解析的失败是噪音 —— 右值最终形态由下面两条决定：
    //   字符串赋值（`=` 且左值是字符串）→ StrForm；否则就是 foldedResolve 的产物。
    // diagnostics：结构化诊断出口（可选）。未登记指令等以 DiagSeverity 分级 + code
    //              记录，供调用方统一汇总/按类统计（见 parse_diagnostic.h）。
    // declaredType：左值「已声明类型」查询（声明视图，含系统变量回落）。
    //   收的是**整个左值文本**（`A:1`），基础变量名由调用方用
    //   VariableTable::baseName 取 —— 与收尾同一份实现。
    //   字符串赋值（`X = 文本`）的 StrForm/表达式判定**只在构建期做这一次**：
    //   返回 Str 立即按 FORM 编译，返回 Int 就是普通表达式。
    //   声明视图由构建入口先行建立（ErbLoader 的预扫描；脚本级入口
    //   EraParseTable::buildScriptAst 自己扫），因此脚本路径上这里不会是
    //   Unknown。Unknown 只出现在「这行不属于任何脚本」的独立行构建上，
    //   按本移植对未声明变量的既有语义（整型全局变量）处理。
    // foldedResolve：**带常量折叠**的归约器（可选；为空时回落 resolveQuiet/
    //   resolve）。赋值左值、`++/--` 目标、赋值右值清单（诊断/校验用的
    //   assignmentAsts）都走它：这三类 AST 在构建期就要与「收尾按最终声明表
    //   解析」逐节点相同（否则收尾得再解一遍 = 二次构建）。折叠规则本身只在
    //   VariableTable::constantValue（+ ExpressionParser 的同一分支）实现一次，
    //   这里只是把「对左值也启用折叠」这个事实显式化。
    static LogicalLine build(const QString& rawLine,
                             const ScriptPosition& position,
                             const AstResolver& resolve,
                             const AstResolver& resolveQuiet = {},
                             ParseDiagnostics* diagnostics = nullptr,
                             const std::function<OperandType(const QString&)>& declaredType = {},
                             const AstResolver& foldedResolve = {},
                             bool ignoreTripleSymbols = false,
                             ExtensionSelection extensions = {});

    // C# SkipWhiteSpace treats leading ;!; as executable code, not a comment.
    [[nodiscard]] static QStringView codeAfterMarkers(QStringView line);

    // CASE has its own IS / TO grammar, shared by loading and lazy cache restore.
    static void buildCaseClauses(const LogicalLine& line, const AstResolver& resolve);

    // ExtensionRegistry::reg() 登记的扩展语句名：解析期不再报「未识别的指令」
    // （扩展默认全启用，登记过的名字是已认识的扩展；只消警告，
    // 不影响命令文/赋值分类）。
    static void registerExtensionStatement(const QString& upperName,
                                           ExtensionGroup group = ExtensionGroup::Unspecified) {
        if (!s_extensionStatements.contains(upperName))
            s_extensionStatements.insert(upperName, {std::nullopt, group});
    }

    static bool registerExtensionCompound(emuera::extension::CompoundHead head, bool engineOwned,
                                          ExtensionGroup group = ExtensionGroup::Unspecified);
    static std::optional<emuera::extension::CompoundHead> extensionCompound(const QString& upperName);

    // ExtensionRegistry::regOpaque() 登记的「不解析实参」语句（VARI/VARS 这类
    // **声明型**语句）：整行剩余文本原样当一个**不透明操作数**（不切分、不归约）。
    // 对齐 C# LogicalLineParser.ParseLine 的 VARI/VARS 专用分支 ——
    // `line.PopArgumentPrimitive().SubstringROS()` 直接取原文，实参由
    // EraParseTable::applyScopedVariableLine 消费该操作数；此前这类行按
    // Raw（空白+逗号都切）逐 token 归约，`VARI X = 0` 里的 `=` 会刷
    // 「表达式无法归约: =」（FL3.8 曾 70 条噪音）。
    static void registerOpaqueStatement(const QString& upperName, ExtensionGroup group) {
        registerExtensionStatement(upperName, group);
        s_opaqueStatements.insert(upperName);
    }
    [[nodiscard]] static bool isOpaqueStatement(const QString& upperName) {
        return s_opaqueStatements.contains(upperName);
    }

    [[nodiscard]] static std::optional<ExtensionGroup> extensionStatementGroup(QStringView upperName);

    [[nodiscard]] static bool isExtensionStatement(const QString& upperName) {
        return s_extensionStatements.contains(upperName);
    }

    // ExtensionRegistry::regExpr() 登记的扩展式中函数：注入运行期「扩展函数表」
    // （function_types.h），解析期即可拿到返回类型/参数个数；求值 opcode 统一
    // BuiltinOp::Extension，实际求值住扩展侧（ExtensionDispatcher 持有的回调）。
    static void registerExtensionFunction(const QString& upperName, OperandType ret,
                                          int minArgs, int maxArgs, ExtensionArgPatterns patterns = {},
                                          bool numericPromotion = false,
                                          ExtensionGroup group = ExtensionGroup::Unspecified) {
        registerExtensionFunctionSpec(upperName.toStdString(), ret, minArgs, maxArgs, patterns,
                                      numericPromotion, group);
    }

    // 放宽**核心命令**的实参个数区间（EM 私家版拡張：GCLEAR 2/6 参等）——
    // 对齐 C# `argumentTypeArrayEx` 给同一个方法补第二个实参形态。
    // 原生表 constexpr 不变；放宽区间住扩展侧的 CoreArgWidenStore，
    // 校验（validateBuiltinCall）与原生声明合并。
    static void registerCoreArgWiden(const QString& upperName, int minArgs, int maxArgs) {
        registerCoreArgWidenSpec(upperName.toStdString(), minArgs, maxArgs);
    }

    // ---- PRINT 族参数形态（对齐 C# PRINT_Instruction 的后缀扫描）----
    //   PRINT…(V)     -> PrintV        逗号分隔的整数值，直接拼接
    //   PRINT…(S)     -> StrExpression 字符串表达式
    //   PRINT…(FORMS) -> StrExpression 字符串表达式（结果再按格式串展开）
    //   PRINT…(FORM)  -> FormStr       格式化串（文本 + {…}/%…%）
    //   PRINT…(其它)  -> Literal       整行**字面文本**（不是表达式！）
    enum class PrintArgMode { NotPrint, Literal, StrExpression, FormStr, PrintV };
    struct PrintArgInfo {
        PrintArgMode mode = PrintArgMode::NotPrint;
        bool plain     = false;   // PRINTPLAIN*：不参与自动按钮解析
        bool newline   = false;   // L（或 W）
        bool waitInput = false;   // N / W：等待输入
        bool continueLine = false; // N：提交行供显示，下一次提交接续
        bool clearPad  = false;   // C / LC：按 PRINTC 的定宽列布局打印
        bool padLeft   = false;   // C（右对齐补左）；LC 时 false（左对齐补右）
        bool forms     = false;   // FORMS：运行时二次展开字符串
        bool kana      = false;   // K
        bool debugPrefix = false; // DEBUG
        // D 后缀（C# FunctionIdentifier.IsPrintDFunction）：**忽略 SETCOLOR** ——
        // 颜色取 Config.ForeColor，字体样式/字体名照旧。C# 见
        // EmueraConsole.Style 的 `//PRINTD系(SETCOLORを無視する)` 分支。
        bool debug     = false;
        // PRINTSINGLE 系（C# FunctionIdentifier.PRINT_SINGLE）：C# 走
        // EmueraConsole.PrintSingleLine —— 把缓冲区内容作为**一行**输出
        //（含隐式换行；L/W 后缀的「换行 + 等键」不再单独生效，对齐
        //  ExpressionMediator.OutputToConsole 的 if (func.IsPrintSingle()) 分支）。
        bool single    = false;
    };
    static InstructionToken tokenizeInstruction(QStringView upperName);
    static void bindInstructionToken(LogicalLine& line);
    static QStringList compoundInstructionNames();
    static PrintArgInfo printInfo(const QString& upperName);
    static PrintArgInfo printInfo(const LogicalLine& line);
    static PrintArgInfo printInfo(InstructionToken token);

    // ---- HTML_PRINT 族后缀 ----------------------------------------------
    // HTML_PRINT* 的变体只改变行的对齐方式，模板解析与 HTML_PRINT 共用。
    enum class HtmlPrintMode { NotHtml, Default, Right, Left, Island, IslandClear };
    struct HtmlPrintInfo {
        HtmlPrintMode mode = HtmlPrintMode::NotHtml;
        bool isCellVariant() const {
            return mode == HtmlPrintMode::Right || mode == HtmlPrintMode::Left;
        }
    };
    static HtmlPrintInfo htmlPrintInfo(InstructionToken token);

    // 指令名是否属于 PRINT 族（含 PRINTPLAIN*）——**不含 DEBUGPRINT 族**。
    //
    // DEBUGPRINT* 的实参形态与 PRINT 族同规则（printInfo 里一并识别，C# 的
    // DEBUGPRINT 用的也是 STR_NULLABLE / FORM_STR_NULLABLE），但它属于**另一条
    // 执行路径**：C# DEBUGPRINT_Instruction -> Exm.Console.DebugPrint ->
    // dConsoleLog（调试窗口日志），且 `if (!Program.DebugMode) return;` ——
    // 也就是说**永远不进游戏画面**。若把它也算 PRINT 族，执行链会先命中
    // handlePrintInstruction，把调试文本刷进控制台：eraTW 实测一屏 1458 行
    //（ERB/MOVEMENTS/SLEEP.ERB:172 的 `DEBUGPRINTFORML %CALLNAME:CHARA%は
    //  {TIME}に{CFLAG:CHARA:初期位置}で寝たよ` 会对每个角色打一行）。
    static bool isPrintFamily(const QString& upperName) {
        const auto token = tokenizeInstruction(upperName);
        return token.keyword == InstructionKeyword::Print && token.prefix == InstructionPrefix::None;
    }

    // 「这是不是一条指令名」——用于区分
    //   `ステージ:(ステージ幅 - 1):(LOCAL:0) = 1`（赋值，允许 LHS 含空白）
    //   `PRINTFORML a = b`            （指令，LHS 里那个 = 只是文本）
    // 对齐 C# LogicalLineParser：先查函数名表，命中即为命令文，否则按赋值解。
    static bool isKnownInstructionName(const QString& upperName);
    [[nodiscard]] static bool isCoreInstructionName(QStringView upperName);

    // ---- 扩展声明插入点（扩展适配器可以插入 AST）----
    // ExtensionAstAdapter::declareFormArg() 声明「该函数的实参是 StrForm（文本 +
    // {…}/%…%）」。AstBuilder 自身零函数名 —— 实参形态声明由扩展适配器
    // 经本插入点注入，装载期查表按格式串解析（不做表达式归约）。
    static void registerFormArgFunction(const QString& upperName) {
        s_formArgFunctions.insert(upperName);
    }
    // 该函数的实参是否为 StrForm（扩展声明 ∪ 核心表自己的声明）
    [[nodiscard]] static bool isFormArgFunction(const QString& upperName) {
        return s_formArgFunctions.contains(upperName)
            || isCoreFormArg(tokenizeInstruction(upperName));
    }

private:
    // 实参形态 = StrForm 的**扩展**函数名（ExtensionAstAdapter::declareFormArg 注入）；
    // 核心的 PUTFORM/STRLENFORM* 不走这里，由复合 token 描述。
    inline static QSet<QString> s_formArgFunctions;
    struct ExtensionStatement {
        std::optional<emuera::extension::CompoundHead> head;
        ExtensionGroup group;
    };
    inline static QHash<QString, ExtensionStatement> s_extensionStatements;
    // 「不解析实参」的声明型语句（ExtensionRegistry::regOpaque 注入：VARI/VARS）
    inline static QSet<QString> s_opaqueStatements;
    static InstructionToken tokenizeInstruction(QStringView upperName, bool& knownCommand);
public:
    // 首操作数是否为「标签名」（CALL/CALLFORM/CALLF/TRYCALL*/JUMP*/BEGIN）：
    // 目标不做表达式归约（否则 NAME_%X%_K30(...) 会被误判为函数调用）。
    // 公开：finalizeValidation 用它把 CALL 族的「整数组实参」也列入变量槽豁免。
    [[nodiscard]] static bool isCallFamilyInstruction(InstructionToken token);
private:
    // 赋值左值的形状检查：单个变量引用（无顶层空白）。
    static bool isBareVariableLhs(const QString& lhs);

    // 顶层赋值切分（"="/"+="/...，含 "'="）。命中返回 true 并输出 lhs/op/rhs。
    static bool splitAssignment(const QString& line, QString& lhs, QString& op, QString& rhs);

    // 在顶层按空白/逗号切分操作数（尊重引号与括号嵌套）。
    // splitWhitespace=true 时按空白+逗号切分；false 时仅按顶层逗号切分
    static QStringList splitOperands(const QString& text, bool splitWhitespace = true);

    // 指令是否使用整行操作数作为条件表达式。
    static bool isConditionInstruction(const QString& upperName);

    static PrintArgMode classifyPrintArg(const QString& upperName);

    // 指令的操作数是否为格式化串（StrForm）：整行按文本 + {expr}/%expr% 解析。
    static bool isCoreFormArg(InstructionToken token) {
        return token.has(InstructionSuffix::Form)
            && (token.keyword == InstructionKeyword::Put || token.keyword == InstructionKeyword::StrLen);
    }
};

#endif // AST_AST_BUILDER_H
