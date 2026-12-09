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
#ifndef EXECUTION_ENGINE_H
#define EXECUTION_ENGINE_H

#include <QObject>
#include <QSet>
#include <QColor>
#include <QString>
#include <QList>
#include <QQueue>
#include <QHash>
#include <functional>
#include <span>
#include <memory>
#include "variable_storage.h"
#include "ast/model/logical_line.h"
#include "ast/model/name_interner.h"
#include "erb_loader.h"
#include "Extension/extension_dispatcher.h"   // 含 Registry（函数表）+ Context（运行期能力）
#include "sql_provider.h"
#include "process_state.h"
#include "game_base_data.h"

// Forward declaration
namespace execution { class SsaIr; }
class EraParseTable;
class ExpressionEvaluator;
class FileSystem;

// Execution engine - main game loop and instruction execution
class ExecutionEngine : public QObject {
    Q_OBJECT

public:
    explicit ExecutionEngine(VariableStorage* storage, GameBaseData* gameBaseData = nullptr, QObject* parent = nullptr);
    ~ExecutionEngine();
    
    // Set ParseTable reference for CALL/RETURN integration
    void setParseTable(EraParseTable* parseTable);

    // 共享表达式求值器（携带用户自定义函数回调）
    void setExpressionEvaluator(ExpressionEvaluator* evaluator) { m_expressionEvaluator = evaluator; }
    
    // Start execution
    bool executeScript(const QString& scriptName);
    void executeLogicalLine(const LogicalLine& line);
    void executeLogicalLine(const execution::Instruction& line);

    // Get execution state
    bool isRunning() const;
    int getCurrentLine() const;
    QString getCurrentScript() const;

    // Load scripts
    bool loadScripts(const QString& scriptDir);
    
    // Get loaded scripts
    QHash<QString, QList<LogicalLine>> getLoadedScripts() const;
    
    // GameBase.csv 数据（GAMEBASE_TITLE 等）；求值器需要它
    [[nodiscard]] GameBaseData* gameBaseData() const { return m_gameBaseData; }

    enum class RealRounding { Round, Floor, Ceil };
    void setRealRoundingProvider(std::function<RealRounding()> provider) {
        m_realRoundingProvider = std::move(provider);
    }

    // PRINTC / PRINTLC 的定宽（C# Config.PrintCLength，默认 25）
    void setPrintCLength(int n) { if (n > 0) m_printCLength = n; }
    void setPrintCLengthProvider(std::function<int()> provider) { m_printCLengthProvider = std::move(provider); }
    [[nodiscard]] int printCLength() const {
        return m_printCLengthProvider ? qMax(1, m_printCLengthProvider()) : m_printCLength;
    }
    // Script-visible padded string. Visual alignment is handled by the console.
    [[nodiscard]] QString padPrintC(const QString& text, bool padLeft, qsizetype* padding = nullptr) const;

    // Borrowed shared filesystem; the owner must outlive this engine.
    void setFileSystem(FileSystem* fileSystem) {
        m_fileSystem = fileSystem;
        m_sqlProvider.setXmlFileSystem(fileSystem);
    }

    // SQL_CONNECT 相对路径的基准目录（游戏内容根目录；由 EraEngine 接线）。
    void setSqlBaseDirectory(const QString& dir) { m_sqlBaseDirectory = dir; }
    // SAVEGLOBAL / LOADGLOBAL 的落盘目录（游戏根目录；由 EraEngine 接线）
    void setGameDataDir(const QString& dir) { m_gameDataDir = dir; reloadSaveSnapshots(); }
    // Return {binary, gzip}; native text must never silently produce binary bytes.
    void setSaveFormatProvider(std::function<QPair<bool,bool>()> provider) { m_saveFormatProvider=std::move(provider); }
    void reloadSaveSnapshots();
    bool loadSaveSnapshot(qint64 index);
    bool writeSaveSnapshot(qint64 index, const QString& description);
    int checkSaveSnapshot(qint64 index) const;
    int chkData(qint64 index);

    [[nodiscard]] QString gameDataDir() const { return m_gameDataDir; }

    // DRAWLINE 用字符（C# Config.DrawLineString，键「DRAWLINE文字」，默认 "-"）
    void setDrawLineString(const QString& s) { if (!s.isEmpty()) m_drawLineString = s; }
    [[nodiscard]] QString drawLineString() const { return m_drawLineString; }
    // 一行最多几个「半角单位」（C# Config.DrawableWidth / 列宽）
    void setMaxLineUnits(int n) { if (n > 0) m_maxLineUnits = n; }
    [[nodiscard]] int maxLineUnits() const { return m_maxLineUnits; }
    void setDrawLineFormatter(std::function<QString(const QString&, int)> formatter) {
        m_drawLineFormatter = std::move(formatter);
    }
    [[nodiscard]] QString makeLineString(const QString& pattern) const;
    // 当前文字颜色 / 字体样式（GETCOLOR / GETSTYLE）
    [[nodiscard]] qint64 currentColorValue() const { return (m_colorUsesDefault ? defaultColorValue() : m_colorValue) & 0xFFFFFF; }
    [[nodiscard]] qint64 currentStyleBits() const { return m_styleBits; }
    // 打印系 W 后缀（PRINTW/PRINTFORMW/PRINTDATAW…）的等待标记：
    // requestAnyKey 信号是纯通知，挂起由 runner 在指令执行后经本方法消费
    bool hasPrintWaitKey() const { return m_printWaitKey; }
    bool consumePrintWaitKey() { const bool v = m_printWaitKey; m_printWaitKey = false; return v; }
    // CURRENTALIGN / GETFONT 的状态源（ALIGNMENT / SETFONT 语句维护）
    [[nodiscard]] bool skipDisp() const { return m_skipDisp; }
    // ---- EE SKIPLOG / MESSKIP（MesSkip）------------------------------------
    // SKIPLOG <n> 直接把「消息跳过中」状态置为 (n != 0)（C# Process.ScriptProc.cs:783
    // 的 console.MesSkip = (iValue != 0)）。MESSKIP() 打印时反映本值；WAIT/
    // WAITANYKEY（可跳过的任意键等待）在跳过中自动放行，而 INPUT 族（需要输入值）
    // 与 FORCEWAIT（不可跳过）会把跳过状态清掉 —— 对齐 C# EmueraConsole 的
    // `while (MesSkip && state == WaitInput) { if (inputReq.NeedValue) break;
    //  if (inputReq.StopMesskip) break; RunEmueraProgram(""); }` 后 MesSkip = false。
    void setMesSkip(bool on) { m_mesSkip = on; }
    [[nodiscard]] bool mesSkip() const { return m_mesSkip; }
    // 默认文字色的惰性读取（配置在 setGameDirectory 之后才可用）
    void setDefaultColorProvider(std::function<qint64()> provider) {
        m_defaultColorProvider = std::move(provider);
    }
    [[nodiscard]] qint64 defaultColorValue() const {
        return m_defaultColorProvider ? m_defaultColorProvider() : 0xFFFFFF;
    }
    void setDefaultBgColorProvider(std::function<qint64()> provider) {
        m_defaultBgColorProvider = std::move(provider);
    }
    [[nodiscard]] qint64 currentBgColorValue() const {
        if (m_bgColorValue >= 0) return m_bgColorValue & 0xFFFFFF;
        return m_defaultBgColorProvider ? m_defaultBgColorProvider() : 0;
    }
    [[nodiscard]] qint64 currentAlign() const { return m_currentAlign; }
    void setDefaultFontProvider(std::function<QString()> provider) {
        m_defaultFontProvider = std::move(provider);
    }
    [[nodiscard]] QString currentFontName() const {
        return m_fontName.isEmpty() && m_defaultFontProvider ? m_defaultFontProvider() : m_fontName;
    }

    // Get ErbLoader for signal connections
    ErbLoader& getErbLoader() { return m_erbLoader; }
    const ErbLoader& getErbLoader() const { return m_erbLoader; }
    
signals:
    void gameStateLoaded();
    void executionStarted(const QString& scriptName);
    void executionFinished();
    void errorOccurred(const QString& message);  // compatibility text view
    void diagnosticReported(const ScriptDiagnostic& diagnostic);
    void unsupportedInstruction(const QString& message); // diagnostics must not mistake a skipped stub for success

    // ---- 显示输出（由 EraEngine 接到 ConsoleBackend）----
    void consolePrint(const QString& text, bool newline);
    void consolePrintContinuing(const QString& text);
    void consolePrintPlain(const QString& text);
    void consolePrintC(const QString& text, bool defaultColor, int columns, qsizetype padding);
    void consolePrintSingleLine(const QString& text, bool defaultColor);
    void consoleFontName(const QString& fontName);
    // PRINTD 系（C# PRINT_Instruction 的 ISPRINTDFUNC）：**忽略 SETCOLOR**，
    // 用 Config.ForeColor 打印（字体样式/字体名照旧）。C# 见 EmueraConsole.Style
    // 的 `//PRINTD系(SETCOLORを無視する)` 分支。
    void consolePrintDefaultColor(const QString& text, bool newline);
    // REUSELASTLINE（C# PrintTemporaryLine）：单行输出并标记「一時行」
    void consoleReuseLastLine(const QString& text);
    void consolePrintTemplate(const PrintTemplate& output);    // PRINT_IMG / HTML_PRINT：模板输出（C# Console.PrintImg / 非缓冲 PrintHtml）
    // HTML_PRINT 第 2 实参非 0（EM 私家版拡張）：C# `printBuffer.AppendButton` ——
    // 追加到 PRINT 共用的待提交行（见 ConsoleBackend::printTemplateBuffered）。
    void consolePrintTemplateBuffered(const PrintTemplate& output);
    void consolePrintTemplateCell(const PrintTemplate& output, bool alignRight, int columns, qint64 widthPx);
    // ---- 工具提示样式（C# TOOLTIP_* 族 -> WinForms ToolTip 的属性）----
    // 一条指令只发它自己那个字段的值：值的唯一存放处是 ConsoleBackend 的
    // toolTip* 属性（这里不再缓存 7 个字段的第二份副本）。
    void consoleToolTipFontFamily(const QString& family);
    void consoleToolTipPointSize(int pointSize);
    void consoleToolTipFormat(int formatFlags);
    void consoleToolTipCustom(bool on);
    void consoleToolTipImage(bool on);
    void consoleToolTipDelay(int delayMs);
    void consoleToolTipDuration(int durationMs);
    void consoleToolTipColors(const QColor& fore, const QColor& back);
    // BREAKBUTTON：作废屏上全部按钮（C# Console.forceUpdateGeneration）
    void consoleBreakButtons();
    // ---- SETBGIMAGE 族（C# ConsoleBackground：贴在文字后面的背景图）----
    // SETBGIMAGE name{, depth, alpha}：深度大在后（先画）；alpha 0..255。
    void consoleSetBackgroundImage(const QString& name, int depth, int alpha);
    void consoleClearBackgroundImages();
    void consoleRemoveBackgroundImage(const QString& name);
    // ---- HTML_PRINT_ISLAND（C# _htmlElementList：完全独立的 HTML 层）----
    void consolePrintHtmlIsland(const PrintTemplate& markup);
    void consoleClearHtmlIsland();
    void consolePrintImage(const QString& resourceName, int width, int height, int ypos);
    // PRINTW 的「换行后等任意键」（对齐 C# PRINT_WAITINPUT -> Console.ReadAnyKey）
    void requestAnyKey();
    // PRINTBUTTON：打印一段文本并把它变成按钮（值可为整数或字符串）
    void consolePrintButton(const QString& text, qint64 intValue, const QString& strValue, bool isString, int columns, qsizetype padding);
    void consoleClearLines(int count);
    void consoleAlign(const QString& align);
    void consoleColor(const QString& colorName);
    // CLEARTEXTBOX：清空 QML 侧输入栏（C# Console.ClearTextBox）
    void clearTextBox();
    void consoleFontStyle(bool bold, bool italic, bool underline, bool strike);
    void consoleResetColor();
    // SETBGCOLOR / SETBGCOLORBYNAME / RESETBGCOLOR：文字**背景色**（C# SETBGCOLOR_Instruction）
    void consoleBgColor(const QString& colorName);
    void consoleResetBgColor();
    void consoleRedraw(qint64 mode);
    // PRINT_RECT / PRINT_SPACE：行内图形（C# Console.PrintShape）
    void consolePrintShape(PrintGraphicKind kind, const QList<int>& params);
    // OUTPUTLOG：把显示行日志写进 emuera.log（C# Console.OutputLog(null)）
    void consoleOutputLog();

public:
    // Execute a single instruction (public for testing)
    // scope = 该行所属函数的作用域（ScriptRunner 传入；0 = 顶层）。
    // 该行内所有表达式求值都用它作为私有名解析的位置。
    bool executeInstruction(const LogicalLine& line, eravar::ScopeId scope = eravar::kGlobalScope);
    bool executeInstruction(const execution::Instruction& line, eravar::ScopeId scope = eravar::kGlobalScope,
                            const execution::SsaIr* ir = nullptr, int pc = -1);

    // IF conversion has already selected the integer; reuse the regular assignment write path.
    void executePredicatedAssignment(const execution::Instruction& line, qint64 value, eravar::ScopeId scope);

    // Preserve execution bookkeeping while a diagnostic runs; normal variable
    // writes, rendering and subsystem effects intentionally remain observable.
    QVariant runDiagnostic(const std::function<QVariant()>& probe);

    // RESETDATA（对齐 C# VariableEvaluator.ResetData）：变量回默认 + 角色清空。
    // 供 RESETDATA 指令与系统层 resetData（新开游戏）、QUIT 卸载共用。
    // **不动 SQL 连接** —— C# 的 ResetData 只走变量与角色（VariableEvaluator.cs:1721），
    // SqlManager.CloseAll 只由 GlobalStatic.Reset()（Program.cs:359，重启/换游戏）调用。
    bool handleResetData();
    void clearForReload();
    // 关掉全部 SQL 连接（C# GlobalStatic.Reset → SqlManager.CloseAll）。
    // 只在「卸载游戏 / 换目录 / 重启」这类进程级收尾里调用，不要挂在 RESETDATA 上：
    // eraTW 的 TR_DB 在标题期 SQL_CONNECT，开局 RESETDATA 之后 CSV.ERB:9 还要用它。
    void closeSqlConnections();

    // ---- 扩展体系（五个单一职责组件；见各自的头文件）----
    //   ExtensionRegistry   —— 函数表（名字 / 签名 / 实现）+ 拒绝策略；
    //   ExtensionContext    —— 运行期能力（只读；EraEngine 装配期逐字段填）；
    //   ExtensionAstAdapter —— 解析期声明（本类持有，供 Registry 注入）；
    //   ExtensionDispatcher —— 执行 / 桩留痕 / 异常桥接 / RESULT 回写；
    //   ExtensionSaveAdapter—— 读档恢复（静态入口，见 execution_engine.cpp）。
    // 分发优先级（固定，由结构决定）：① 核心专用分支（本类内联）->
    // ② 扩展分派器查表 -> ③ 通用路径（表达式求值 -> kBuiltinFunctions 表）。

    // 函数表（只读查询；测试与 EraEngine 装配用）
    [[nodiscard]] ExtensionRegistry& extensions() { return m_extensions; }
    // 运行期能力（EraEngine 装配期填；扩展侧只拿 const&）
    [[nodiscard]] ExtensionContext& extensionContext() { return m_extensionContext; }
    [[nodiscard]] const ExtensionContext& extensionContext() const { return m_extensionContext; }
    // 执行侧（表达式回调 / 语句分派）
    [[nodiscard]] ExtensionDispatcher& extensionDispatcher() { return m_extensionDispatcher; }

    // 运行期语义错误（扩展实现抛出的 CodeEE 等价物）：置错误状态 + 报错。
    // 与 ASSERT 同一口径（C# 里这类错误中断脚本）。扩展经 ctx.runtimeError
    // 间接调用（EraEngine 装配期接到这里）。
    void reportRuntimeError(const QString& message);

private:
    // 声明顺序即构造顺序：Context -> Ast -> Registry(依赖 Ast) -> Dispatcher(依赖前两者)
    ExtensionContext m_extensionContext;
    ExtensionAstAdapter m_extensionAst;
    ExtensionRegistry m_extensions{m_extensionAst};
    ExtensionDispatcher m_extensionDispatcher{m_extensions, m_extensionContext};
    SqlProvider m_sqlProvider;
    // SPLIT：核心函数专用分支（对齐 C# FunctionCode.SPLIT / SpSplitArgument）
    bool handleSplit(const execution::Instruction& line);
    // 存档系（C# 原版全量）：SAVEDATA/LOADDATA/DELDATA/CHKDATA 的实现
    void handleSaveData(const execution::Instruction& line);
    void handleLoadData(const execution::Instruction& line);
    // 存档系四种指令的实参（语句形态原样 / 调用形态拆 FunctionNode，见 .cpp 说明）
    [[nodiscard]] QList<execution::Argument> saveCommandOperands(const execution::Instruction& line) const;
    void handleDelData(const execution::Instruction& line);
    void handleChkData(const execution::Instruction& line);
    // 状态打印 / 角色整理 / 变量存档族（此前未实现、运行期被忽略的指令集合）：
    //   UPCHECK / PRINT_ABL / PRINT_TALENT / PRINT_MARK / PRINT_EXP / PRINT_PALAM /
    //   PRINT_ITEM / PRINT_SHOPITEM / HTML_TAGSPLIT / SORTCHARA / SAVEVAR / LOADVAR
    // 语义对齐 C# Process.ScriptProc.cs、Instraction.Child.cs 与 VariableEvaluator。
    bool handleStatusCommand(const execution::Instruction& line);
    // SAVEVAR / LOADVAR（EE 扩展；C# 原版注册了但抛 NotImpl）：
    // 把指定全局变量的整组元素写进/读回 C#1808 Var 二进制（命令仍为扩展）（sav/ 目录）。
    bool handleSaveVarCommand(const execution::Instruction& line);

private:
    
    // Render lowered PRINT instructions and publish their output to the host.
    void handlePrintInstruction(const execution::Instruction& line);
    bool handleHtmlPrintInstruction(const execution::Instruction& line);
    QString expandPrintForms(const execution::Instruction& line);
    // 打印期 HTML 结构告警（`UnexpectedCloseTag` / `UnclosedTag`）。装载期只能报
    // verified 的静态模板；动态值到打印期才拿得到最终字符串。同一位置只报一次，
    // 避免每帧刷屏。
    void reportMarkupProblems(const PrintTemplate& markup, const execution::Instruction& line);
    [[nodiscard]] QString convertPrintKana(const QString& text, bool kana) const;
    // LOADGLOBAL / SAVEGLOBAL（对齐 C# VEvaluator.LoadGlobal / SaveGlobal）：
    // GLOBAL / GLOBALS 系统数组 + `#DIM SAVEDATA GLOBAL` 用户变量 -> sav/global.sav。
    // LOADGLOBAL 成功置 RESULT=1，文件缺失 / 校验失败置 RESULT=0。
    bool handleLoadGlobal();
    bool handleSaveGlobal();
    // 游戏唯一码（对齐 C# gamebase.ScriptUniqueCode，读取 GameBase.csv コード）
    [[nodiscard]] qint64 globalUniqueCode() const;
    [[nodiscard]] QString resolveSavePath(const QString& path) const;
    [[nodiscard]] QString savePathForWrite(const QString& path) const;

    // 语句形式的内部函数（对齐 C# LogicalLineType.Function / METHOD_Instruction）：
    // 整行是一次内建函数调用，返回值写 RESULT（整型）/ RESULTS:0（字符串）。
    bool executeFunctionCall(const execution::Instruction& line);
    // 未实现接口的运行期留痕（输出含「未完成」，同一名字只报一次）
    void reportUnfinished(const QString& what, const QString& name, const execution::Instruction& line);
    QSet<QString> m_reportedUnfinished;
    
    // Assignment handling
    // scopeKey = 赋值所在行的所属函数：查声明**必须带作用域**，否则广域
    // CONST 会盖住同名的函数私有变量，写入被误判为「给常量赋值」而丢弃
    //（eraTW `#DIM CONST 色_RED7` 之下的 `#DIM 色_RED7 = …` 写入失效）。
    bool handleAssignment(const execution::Expr* lhs, const QString& rhs,
                          const QSharedPointer<execution::Expr>& ast = {},
                          const QList<QSharedPointer<execution::Expr>>& values = {},
                          const QString& scopeKey = QString(),
                          const execution::SsaIr* ir = nullptr, int expression = -1,
                          eravar::ScopeId scopeId = eravar::kGlobalScope);
    // scopeId = 该行装载期定下的段身份（Instruction::scopeId）。运行期需要
    // 「作用域 -> id」时直接用它，不再按 scopeKey 文本重新 intern（toUpper + 互斥量）。
    bool writeAssignmentValues(const execution::Expr* lhs, const QString& scopeKey,
                               std::span<const QVariant> values,
                               eravar::ScopeId scopeId = eravar::kGlobalScope);
    // 字符串赋值（目的变量是字符串变量时）：右侧按字符串求值后写入字符串容器
    bool handleStringAssignment(const execution::Expr* lhs, const QString& rhs,
                                const QSharedPointer<execution::Expr>& ast = {},
                                const QString& scopeKey = QString());
    // 已求值字符串写入左值（SPLIT 等复用；不做表达式求值）
    // scopeKey：左值所属函数（解析**本函数私有**的 #DIMS 声明维数要用；
    //   广域/全局声明可省）。
    bool writeStringValue(const execution::Expr* lhs, const QString& value,
                          const QString& scopeKey = QString());
    bool handleCompoundAssignment(const execution::Expr* lhs, const QString& op, const QString& rhs, const QSharedPointer<execution::Expr>& ast = {});

    // VARSET 族（对齐 C# VARSET_Instruction / CVARSET_Instruction）
    //   eachChara == false: SET / VARSET / SETS / VAR_SET  —— 一个变量的元素区间赋值
    //   eachChara == true : CVARSET                        —— 逐个角色设置同一元素
    bool handleVarSet(const execution::Instruction& line, bool eachChara);
    // 目的变量是否字符串型（决定右值按 Str 还是 Int 求值）
    [[nodiscard]] bool isStringVariable(const QString& name, const QString& function) const;
    // #DIM/#DIMS 声明的维数长度（未声明返回空）
    [[nodiscard]] QList<int> declaredLengths(const QString& name, const QString& function) const;
    // VARSET 里 1 次元变量的元素个数（对齐 C# VariableTerm.GetLength）
    [[nodiscard]] int variableLength1D(const QString& name, const QString& function) const;
    
public:
    // LHS 引用（支持 2D/3D 下标：`A:i:j` / `A:i:j:k` / `BAG:COUNT` / `BAG:(COUNT+1)`）
    struct LhsRef {
        QString    name;
        QList<int> indices;
        bool       valid = false;
        [[nodiscard]] bool hasIndex() const { return !indices.isEmpty(); }
        [[nodiscard]] int  first() const { return indices.isEmpty() ? 0 : indices.first(); }
    };

private:
    const execution::Instruction* m_activeInstruction = nullptr; // scoped execution diagnostic context
    eravar::ScopeId m_activeScope = eravar::kGlobalScope; // 同上：当前行的显式作用域
    [[nodiscard]] LhsRef resolveLhsRef(const execution::Expr* ast);
    bool writeStructuredValue(const LhsRef& ref, const QVariant& value, const QString& scopeKey = {});
    bool writeStringValue(const LhsRef& ref, const QString& value, const QString& scopeKey = {});
    // 依据声明维度写入（1D/2D/3D）
    void writeLhs(const LhsRef& ref, qint64 value);
    [[nodiscard]] qint64 readLhs(const LhsRef& ref);
    
    // Helper methods
    void setError(const QString& message);
    void reportError(const QString& message);
    void reportDiagnostic(const ScriptDiagnostic& diagnostic);
    
    // Function system for execution
    
    VariableStorage* m_storage;
    GameBaseData* m_gameBaseData;
    FileSystem* m_fileSystem = nullptr; // borrowed
    ErbLoader m_erbLoader;
    ProcessState m_state;
    // SQL_CONNECT 的相对数据库路径基准（由 EraEngine 注入的游戏内容根目录）。
    QString m_sqlBaseDirectory;
    // 游戏目录（SAVEDATA/LOADDATA/DELDATA 的存档目录由它决定；EraEngine::setGameDirectory 注入）
    QString m_gameDirectory;
public:
    // ---- PRINTDATA 段（C# PRINT_DATA_Instruction / ErbLoader 的 dataList）----
    // 打印一条 DATAFORM/DATA 行（求值 StrForm，**不换行**）；段内换行 / 段后换行 /
    // 等键由 ScriptRunner 按指令后缀（…L / …W）驱动。
    void printDataFormLine(const execution::Instruction& line, bool defaultColor = false, bool kana = false);
    // 同上的「只求值不显示」版本：STRDATA 需要段文本本身（C# STRDATA 取所选段的字符串）
    [[nodiscard]] QString printDataFormText(const execution::Instruction& line);
    void printDataNewline();
    void requestPrintDataWaitKey();
    // PRINTDATA 的可选整型变量实参（如 `PRINTDATAW LOCAL:0`）：写入被选中的段下标。
    // scope：调用方（ScriptRunner）当前帧的显式作用域 —— PRINTDATA 的实参可以是
    // 函数私有变量（`#DIM IDX` -> 键 "段身份\x1fIDX"，段身份 = 脚本名 + 段起点行），
    // 拿全局作用域写会落到
    // 同名的广域槽里（读回来仍是旧值）。
    void assignPrintDataIndex(const execution::Argument& lhs, qint64 value,
                              eravar::ScopeId scope = eravar::kGlobalScope);

    // STRDATA <字符串变量>：与 PRINTDATA 同段结构，但**不显示**，把被选中段的
    // 文本写进这个变量（C# STRDATA = PRINTDATA 的不显示版）。
    void assignPrintDataString(const execution::Argument& lhs, const QString& value,
                               eravar::ScopeId scope = eravar::kGlobalScope);

    void setGameDirectory(const QString& dir) { m_gameDirectory = dir; }
    QHash<qint64, EraBinaryData::Document> m_saveSnapshots;
    // Header-accepted entries whose payload decoder failed. Keep their metadata
    // for CHKDATA/menus; LoadFrom clears SAVE before rejecting these payloads.
    QSet<qint64> m_invalidSavePayloads;
    EraBinaryData::Document m_globalSnapshot;
    bool m_globalSnapshotValid = false;
    // File existence is independent of successful decoding. Private
    // VariableEvaluator.cs:2287-2296 clears GLOBAL objects for an existing bad
    // file, but preserves them for a missing file. Refreshed with the cache.
    bool m_globalSnapshotExists = false;
    using VariableSnapshot = EraBinaryData::Document;
    QHash<QString, VariableSnapshot> m_variableSnapshots;
    static bool decodeVariableSnapshot(const QByteArray& data, VariableSnapshot& snapshot);
    void decodeGlobalSnapshot(const QByteArray& data);
    QString m_gameDataDir;   // SAVEGLOBAL / LOADGLOBAL 的落盘目录
    
    // ParseTable reference for CALL/RETURN integration
    EraParseTable* m_parseTable;
    ExpressionEvaluator* m_expressionEvaluator = nullptr;

    // perf：求值器统一入口。热路径（每条指令）上不再无条件构造 fallback
    // ExpressionEvaluator（QObject + Mt19937 构造不便宜，eraTW 地图逐字符
    // SELECTCASE 时一帧上万次）—— m_expressionEvaluator 为空才惰性创建。
    ExpressionEvaluator& getEvaluator();
    std::unique_ptr<ExpressionEvaluator> m_fallbackEvaluator;

    // perf：EMUERA_QDBUG_TRACE 只在构造时查一次（此前每次「其它指令」都
    // qEnvironmentVariableIsSet -> getenv）。
    bool m_qdbugTrace = qEnvironmentVariableIsSet("EMUERA_QDBUG_TRACE");
    
    bool m_running;
    std::function<QPair<bool,bool>()> m_saveFormatProvider;
    std::function<int()> m_printCLengthProvider;
    int m_printCLength = 25;      // PRINTC 一列的文字宽度（C# Config.PrintCLength）
    // SKIPDISP <n>：置位后所有 PRINT 输出被跳过（C# Process.SkipPrint）
    bool m_skipDisp = false;
    // NOSKIP 保存的跳过状态（C# Process.saveSkip）：ENDNOSKIP 时还原
    bool m_savedSkip = false;
    // FORCEKANA 的状态（C# ExpressionMediator 的 forceHiragana/forceKatakana/halftoFull）
    int m_forceKana = 0;
    // SKIPLOG <n>：消息跳过状态（C# Console.MesSkip；见 mesSkip()）
    bool m_mesSkip = false;
    // 默认文字色（C# Config.ForeColor，RESETCOLOR 还原到此；由 EraEngine 依配置注入）
    std::function<qint64()> m_defaultColorProvider;
    std::function<RealRounding()> m_realRoundingProvider;
    qint64 m_currentAlign = 0;    // 0=LEFT 1=CENTER 2=RIGHT（CURRENTALIGN）
    std::function<QString()> m_defaultFontProvider;
    QString m_fontName;           // 当前字体（SETFONT；空 = 配置默认字体）
    QString m_drawLineString = QStringLiteral("-");   // C# Config.DrawLineString
    std::function<QString(const QString&, int)> m_drawLineFormatter;
    void printFormattedCell(const QString& text, bool padLeft, bool defaultColor);
    int m_maxLineUnits = 84;      // 一行最多单位数（760px / 9px）
    // 当前文字颜色 / 字体样式（GETCOLOR / GETSTYLE 的返回值来源）
    static constexpr qint64 kDefaultColor = 0xFFFFFF;
    qint64 m_colorValue = 0xFF000000LL | kDefaultColor; // 内部保存完整 ARGB，GETCOLOR 只读 RGB
    bool m_colorUsesDefault = true; // 尚未设置或 RESETCOLOR：惰性读取配置色
    // 文字背景色（SETBGCOLOR）。-1 = 未设置/已 RESETBGCOLOR（跟随主题默认）
    qint64 m_bgColorValue = -1;
    std::function<qint64()> m_defaultBgColorProvider;
    qint64 m_styleBits = 0;       // 1=粗体 2=斜体 4=删除线 8=下划线
    static qint64 colorValueOf(const QString& name);   // 颜色名/常量 -> 0xRRGGBB
    // 打印系 W 后缀的等待标记（打印 + 等任意键；runner 消费后挂起）
    bool m_printWaitKey = false;
    int m_currentLine;
    QString m_currentScript;
    // 打印期 HTML 结构告警的去重集（按 "文件:行"）：每帧重打印同一行不该刷屏。
    QSet<QString> m_markupProblemsReported;
    
    // Current execution position (0-indexed line number)
    int m_executionPosition;
    
    // Total instructions executed counter
    int m_totalInstructionsExecuted;
    
public:
    // Setters
    void setCurrentScript(const QString& script) { m_currentScript = script; }
    void setExecutionPosition(int pos) { m_executionPosition = pos; }
    
};

#endif // EXECUTION_ENGINE_H
