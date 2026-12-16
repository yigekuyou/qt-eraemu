/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_INSTRUCTION_IR_H
#define ERAENGINE_GAMEPROC_INSTRUCTION_IR_H

#include "expression_ir.h"
#include "command_id.h"
#include "node_id.h"
#include "primitive_op.h"
#include <functional>
#include <span>

namespace execution {

struct Argument {
	QString raw;
	bool isString = false;
	bool isVariable = false;
	bool omitted = false;
	ExprPtr value;
	std::optional<double> realValue;

	Argument() = default;
	explicit Argument(const QString& text) : raw(text) {}
};

QList<ExprPtr> statementArguments(const QList<Argument>&);
TokenType compoundAssignmentToken(const QString& op);

struct Arguments {
	QList<Argument> params;
	QList<ExprPtr> exprs;
	ArgKind kind = ArgKind::Raw;
	bool typeOk = true;
};

struct CaseTest {
	CaseClause::Kind kind;
	TokenType op;
	ExprPtr valueA, valueB;
	bool isSimpleStr;
	QString strLiteral;
};

struct PrintPlan {
	enum class Source : quint8 { Literal, Value, Values, Fragment, Template, Forms, CompiledForms };
	enum class Output : quint8 { None, Text, Plain, RightCell, LeftCell, Single, Continuing };
	Source source = Source::Literal;
	Output output = Output::None;
	bool newline : 1 = false;
	bool waitInput : 1 = false;
	bool defaultColor : 1 = false;
	bool kana : 1 = false;
	bool operandsValidated : 1 = false;
};

// 输入 / 等待：装载期把「基词 + 修饰」的拼写拆成结构化事实。
//
// WAIT / WAITANYKEY / FORCEWAIT / TWAIT / AWAIT、INPUT / INPUTS / BINPUT /
// ONEBINPUT / TINPUT / TONEINPUT / INPUTANY / INPUTMOUSEKEY 这些命令的区别，
// 在字面上全部落在「基词 + 修饰」（前缀 FORCE/T、后缀 S/NF/ANYKEY）上。
// token 已经把修饰拆开（见 ast_builder.cpp 的 add()），这里再把它定型成
// 运行期唯一的事实：kind 说明等待什么，标志位说明怎么等。
//
// 运行期（ScriptRunner / ExecutionEngine / ConsoleBackend）只读本结构，
// 不再拿 InstructionToken 或整串名字反推「这是哪种输入」。
struct InputPlan {
	// 与 C# InputType 一一对应，外加本引擎的「按值/按钮」组合。
	enum class Kind : quint8 {
		None,        // 不是输入/等待指令
		Value,       // INPUT 族：交一个值（string 区分 IntValue / StrValue）
		Button,      // BINPUT 族：交按钮值（string 区分 IntButton / StrButton）
		Any,         // INPUTANY：任意类型的值
		MouseKey,    // INPUTMOUSEKEY：原始鼠标键
		EnterKey,    // WAIT / FORCEWAIT：Enter 或点击
		AnyKey,      // WAITANYKEY：任意键
		TimedWait,   // TWAIT：可被按键打断的定时等待
		Async,       // AWAIT：纯延时，不可打断、不可跳过
	};
	Kind kind = Kind::None;
	bool string : 1 = false;     // 需要字符串值（INPUT* 的 S 后缀）
	bool oneInput : 1 = false;   // ONE / TONE 前缀
	bool noFocus : 1 = false;    // NF 后缀：输入框不抢焦点
	bool stopSkip : 1 = false;   // 跳过功能不可略过（FORCEWAIT / AWAIT）
	bool timed : 1 = false;      // T 前缀：带超时

	[[nodiscard]] constexpr bool present() const { return kind != Kind::None; }
	[[nodiscard]] constexpr bool isButton() const { return kind == Kind::Button; }
	[[nodiscard]] constexpr bool isMouseKey() const { return kind == Kind::MouseKey; }
	[[nodiscard]] constexpr bool isAnyValue() const { return kind == Kind::Any; }
	// 只要一个键就能继续（WAIT / WAITANYKEY / TWAIT），不产生值。
	[[nodiscard]] constexpr bool waitsForKey() const {
		return kind == Kind::EnterKey || kind == Kind::AnyKey || kind == Kind::TimedWait;
	}
	[[nodiscard]] constexpr bool expectsString() const { return string; }
	bool operator==(const InputPlan&) const = default;
};

// 装载期一次定型（Instruction::lower 调用）；运行期只读 Instruction::input。
InputPlan inputPlanOf(const InstructionToken& token);
// 输入/等待族的展开（唯一权威）：token -> 有序原语序列。
QList<Primitive> expandInputPrimitives(const InstructionToken& token);
// 打印族的展开（唯一权威）：token -> 有序原语序列。空序列 = 不是打印族。
QList<Primitive> expandPrintPrimitives(const InstructionToken& token);
// 折叠：有序原语序列 -> 运行期读的结构。与展开互为逆运算（见 test_instruction_primitives）。
InputPlan foldInputPrimitives(std::span<const Primitive> primitives);
// 打印族的输出类别 + 修饰位；序列不是打印族时返回 false 且不改动 plan。
bool foldPrintPrimitives(std::span<const Primitive> primitives, struct PrintPlan& plan);
// 赋值族（A op= E，右值为字面量）的读-算-写序列。
QList<Primitive> assignmentPrimitives(TokenType operation);

// A row can read interpreter-owned GUI state, mutate it, and/or suspend at a
// presentation barrier. The runner commits these effects in source order.
enum class GuiEffect : quint8 { None = 0, Read = 1, Mutation = 2, Barrier = 4 };
constexpr GuiEffect operator|(GuiEffect a, GuiEffect b) {
	return static_cast<GuiEffect>(quint8(a) | quint8(b));
}
constexpr bool hasGuiEffect(GuiEffect effects, GuiEffect flag) {
	return (quint8(effects) & quint8(flag)) != 0;
}
GuiEffect instructionGuiEffect(const LogicalLine&);
enum class EffectKind { World, Gui, Memory, Random, Audio, Input, FileSystem, Count };

struct EffectAccess {
	bool reads = false;
	bool mutates = false;
};
GuiEffect builtinGuiEffect(BuiltinOp);

struct Instruction {
	// 源位置不在这里：IR 只认 NodeId，文件:行:列 在 IR 之外的 SourceTable。
	// 段身份 = 本段 @标签 的节点地址（不是源行）。同名 @ 的多份声明、$ 标签
	// 的段内作用域都靠它区分；文件头段 = 无效 NodeId。
	NodeId segmentLabel;
	eravar::ScopeId scopeId = eravar::kGlobalScope;
	LineKind kind = LineKind::Null;
	ImageEffect imageEffect = ImageEffect::None;
	GuiEffect guiEffect = GuiEffect::None;
	EffectAccess worldEffect;
	EffectAccess domains[int(EffectKind::Count)]{};
	RunnerInstruction runnerInstruction = RunnerInstruction::Other;
	// 语句命令/运算符的分派 id（装载期由 functionName 查表一次，见 command_id.h）。
	BareCommand command = BareCommand::Other;
	PrintPlan print;
	InputPlan input;
	InstructionToken instructionToken;
	bool isFunctionCall = false;
	bool elidedLocalStore = false;
	bool conditionNeedsScope = false;
	bool conditionValidated = false;
	bool isError = false;
	bool skipDebugExecution = false;
	// 这条指令是否**对 this 操作**：读或写当前帧的私有存储（LOCAL / ARGS /
	// 形参 / 私有变量 / 私有常量）。装载期由操作数的定型结果算出（不看名字），
	// 于是「这次操作用的是 this」是 IR 的事实 —— 运行期与优化 Pass 都不必
	// 再按名字猜。SsaIr::operatesOnThis() 直接读这一位。
	bool thisRelative = false;
	bool caseCacheReady = false;
	bool staticCallBound = false;

	QString raw;
	QString functionName;
	QString labelName;
	QString ownerFunction;
	QString assignOperator;
	QString scopeKey;
	// 复合 token 的**降级产物**：按执行顺序排列的原语序列（见 primitive_op.h）。
	// 空 = 单 token 指令，没有可拆的修饰 —— 绝大多数节点是空的，IR 不为它们
	// 分配任何东西。非空时长度 >= 2，第一个原语决定族别，运行期只按序列执行，
	// 不再从拼写或修饰位反推语义。
	QList<Primitive> primitives;
	QList<Argument> arguments;
	Arguments argument;
	QList<ExprPtr> assignmentValues;
	ExprPtr condition;
	QSharedPointer<Markup> printTemplate;
	std::shared_ptr<const QList<CaseTest>> cases;

	struct IntegerCompound {
		TokenType operation;
		qint64 value;
		QList<int> indices;
	};

	struct StringAssignment {
		enum class Kind { Elide, SetWindowTitle };
		Kind kind;
		QString title;
	};

	struct HtmlVariant {
		QString text;
		QSharedPointer<const PrintTemplate> operations;
	};

	struct CompiledPrintForms {
		ExprPtr value;
		PrintFormsContext context;
	};

	struct Details {
		QString error;
		QList<ExprPtr> columnDefaults;
		QList<QList<int>> printDataGroups;
		const UserFunctionDecl* callee = nullptr;
		std::optional<IntegerCompound> integerCompound;
		std::optional<StringAssignment> stringAssignment;
		QSharedPointer<const PrintTemplate> htmlOperations;
		QList<HtmlVariant> htmlVariants;
		std::optional<CompiledPrintForms> compiledPrintForms;
		std::optional<BoundMethodCall> staticMethodCall;
		QString typeError;
	};
	std::shared_ptr<const Details> details;

	static Instruction lower(const LogicalLine&);
	static Instruction lower(const LogicalLine&, ExpressionLowering&, const StringAssignment* = nullptr,
							 const QList<HtmlVariant>& = {});
	// 空行/注释行的最小 IR：只带位置、行类别与段身份，不复制原文/名字/作用域文本。
	static Instruction lowerShell(const LogicalLine&);
	bool isInstruction() const { return kind == LineKind::Instruction; }
	// 稳定视图：空序列（单 token 指令）对一条 Atomic，不分配。
	[[nodiscard]] static std::span<const Primitive> atomicPrimitive();
	[[nodiscard]] std::span<const Primitive> primitiveSequence() const {
		return primitives.isEmpty() ? atomicPrimitive() : std::span<const Primitive>(primitives);
	}
	// 这条指令是不是「复合 token」（拼写在降级期被拆成了多条原语）。
	[[nodiscard]] bool isCompound() const { return !primitives.isEmpty(); }
	bool is(const char* upperName) const {
		return isInstruction() && functionName == QLatin1String(upperName);
	}
	const QString& errMes() const;
	const QString& typeError() const;
	const QList<ExprPtr>& columnDefaults() const;
	const QList<QList<int>>& printDataGroups() const;
	// 降级期把 DATA 组成员从源行改写成本段的节点下标：运行期只按 NodeId 取。
	void rebindPrintDataGroups(const std::function<int(int)>& map);
	const UserFunctionDecl* staticCallee() const { return details ? details->callee : nullptr; }
};

} // namespace execution
#endif
