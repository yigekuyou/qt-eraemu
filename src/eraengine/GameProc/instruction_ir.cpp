/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "instruction_ir.h"
#include "effect_summary.h"
#include "ast/build/ast_builder.h"
#include "ast/model/print_template.h"
#include "command_id.h"
#include <QCoreApplication>
#include <QVarLengthArray>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace execution {
GuiEffect instructionGuiEffect(const LogicalLine& line) {
	const auto token = line.instructionToken;
	using Key = InstructionKeyword;
	using Suffix = InstructionSuffix;
	switch (token.keyword) {
	case Key::Print:
		if (token.prefix == InstructionPrefix::Debug) return GuiEffect::None;
		if (token.has(Suffix::WaitInput) && !token.has(Suffix::PrintSingle)) return GuiEffect::Mutation | GuiEffect::Barrier;
		return GuiEffect::Mutation;
	case Key::PrintData:
		return token.has(Suffix::WaitInput) ? GuiEffect::Mutation | GuiEffect::Barrier : GuiEffect::Mutation;
	case Key::Html:
		return token.mode<HtmlKind>() == HtmlKind::TagSplit ? GuiEffect::None : GuiEffect::Mutation;
	case Key::PrintGraphic: case Key::PrintButton: case Key::PrintStatus: case Key::DrawLine:
	case Key::Line: case Key::Font: case Key::Color: case Key::BgImage: case Key::Tooltip:
	case Key::Button: case Key::TextBox: case Key::Extension: case Key::Kana:
	case Key::Call: case Key::Func: case Key::Jump:
		return GuiEffect::Mutation;
	case Key::Wait: case Key::Input: case Key::Begin: case Key::Quit:
		return GuiEffect::Barrier;
	case Key::Column:
		return token.mode<ColumnKind>() == ColumnKind::Wait || token.has(Suffix::WaitInput)
			? GuiEffect::Mutation | GuiEffect::Barrier : GuiEffect::Mutation;
	case Key::Data:
		if (token.prefix == InstructionPrefix::Reset) return GuiEffect::Mutation;
		break;
	default:
		break;
	}
	using Op = RunnerInstruction;
	switch (line.runnerInstruction) {
	case Op::CALLEVENT: case Op::TRYCALLEVENT: case Op::StringCall:
		return GuiEffect::Mutation;
	case Op::SAVEGAME: case Op::LOADGAME: case Op::LOADDATA: case Op::THROW: case Op::DOTRAIN:
		return GuiEffect::Barrier;
	default:
		break;
	}
	if (line.is("CLEAR") || line.is("CLEARLINE") || line.is("REDRAW") || line.is("REUSELASTLINE")
		|| line.is("DOUBLEPRINT") || line.is("BAR") || line.is("BARL") || line.is("ALIGNMENT")
		|| line.is("UPCHECK") || line.is("CUPCHECK") || line.is("FORCEKANA")
		|| line.is("SKIPDISP") || line.is("NOSKIP") || line.is("ENDNOSKIP") || line.is("PRINTCPERLINE") || line.is("PRINTCLENGTH"))
		return GuiEffect::Mutation;
	return GuiEffect::None;
}

static GuiEffect classifyEffects(const LogicalLine& line, Instruction& instruction) {
	auto& world = instruction.worldEffect;
	using E = EffectKind;
	using Key = InstructionKeyword;
	auto& memory = instruction.domains[int(E::Memory)];
	const auto write = [&](E kind) { instruction.domains[int(kind)] = {true, true}; };
	const auto barrier = [&] {
		for (int i = int(E::Memory); i < int(E::Count); ++i) write(E(i));
	};
	// One conservative chain across storage and host state. Without callee
	// summaries even a statically resolved CALL is a barrier.
	const auto summary = astanalysis::instructionEffects(line, true);
	world.reads = !summary.implicitReads.isEmpty();
	world.mutates = summary.hostEffects || summary.unknownStorage || !summary.implicitWrites.isEmpty()
		|| !line.assignOperator.isEmpty();
	GuiEffect effects = instructionGuiEffect(line);
	memory.reads = world.reads;
	if (!line.assignOperator.isEmpty() || !summary.implicitWrites.isEmpty()) write(E::Memory);
	const auto key = line.instructionToken.keyword;
	if (key == Key::Audio || line.is("STOPBGM") || line.is("STOPSOUND")) {
		write(E::Audio);
		if (!line.is("STOPBGM") && !line.is("STOPSOUND")) write(E::FileSystem);
	} else if (line.is("RANDOMIZE")) {
		write(E::Random);
	} else if (key == Key::Wait || key == Key::Input) {
		write(E::Input);
		write(E::Memory);
	} else if (line.is("SAVEDATA") || line.is("SAVEGLOBAL")) {
		write(E::FileSystem);
		write(E::Memory);
		instruction.domains[int(E::Random)].reads = true;
	} else if (key == Key::Print && !AstBuilder::printInfo(line).forms) {
		if (hasGuiEffect(effects, GuiEffect::Barrier)) {
			write(E::Input);
			write(E::Memory);
		}
	} else if (summary.unknownStorage || summary.hostEffects) {
		barrier();
	}
	QVarLengthArray<const ExpressionNode*, 16> roots;
	const auto add = [&roots](const QSharedPointer<ExpressionNode>& expression) {
		if (expression) roots.append(expression.data());
	};
	for (const auto& argument : line.arguments) add(argument.ast);
	for (const auto& argument : line.argument.params) add(argument.ast);
	for (const auto& expression : line.argument.exprs) add(expression);
	for (const auto& expression : line.assignmentAsts) add(expression);
	add(line.condition);

	const ExpressionNode* target = !line.assignOperator.isEmpty() && !line.arguments.isEmpty()
		? line.arguments.first().ast.data() : nullptr;
	for (const auto* root : roots) {
		walkExpression(*root, [&](const ExpressionNode& node) {
			if (node.kind() == NodeKind::Variable) {
				memory.reads = true;
				const auto& variable = static_cast<const VariableNode&>(node);
				if (variable.name().compare(u"RAND", Qt::CaseInsensitive) == 0) write(E::Random);
				if (variable.name().compare(u"LINECOUNT", Qt::CaseInsensitive) == 0
					|| variable.name().compare(u"WINDOW_TITLE", Qt::CaseInsensitive) == 0)
					effects = effects | GuiEffect::Read;
				return;
			}
			if (node.kind() != NodeKind::Function) return;
			const auto& call = static_cast<const FunctionNode&>(node);
			if (!astanalysis::expressionEffects(call).pure()) barrier();
			const auto* spec = call.builtinSpec();
			effects = effects | (call.isUserFunction() || !spec
				? GuiEffect::Read | GuiEffect::Mutation : builtinGuiEffect(spec->op));
		});
	}
	if (target && target->kind() == NodeKind::Variable
		&& static_cast<const VariableNode&>(*target).name().compare(u"WINDOW_TITLE", Qt::CaseInsensitive) == 0)
		effects = effects | GuiEffect::Mutation;
	for (const auto access : instruction.domains) {
		world.reads |= access.reads;
		world.mutates |= access.mutates;
	}
	world.mutates |= hasGuiEffect(effects, GuiEffect::Mutation);
	world.reads |= world.mutates || hasGuiEffect(effects, GuiEffect::Read);
	return effects;
}

GuiEffect builtinGuiEffect(BuiltinOp op) {
	switch (op) {
	case BuiltinOp::LineIsEmpty: case BuiltinOp::GetLineStr: case BuiltinOp::HtmlGetPrintedStr:
	case BuiltinOp::GetColor: case BuiltinOp::GetBgColor: case BuiltinOp::GetStyle:
	case BuiltinOp::GetDefColor: case BuiltinOp::GetDefBgColor: case BuiltinOp::GetFocusColor:
	case BuiltinOp::CurrentRedraw: case BuiltinOp::CurrentAlign: case BuiltinOp::GetFont:
	case BuiltinOp::Isskip: case BuiltinOp::Messkip: case BuiltinOp::MouseSkip:
	case BuiltinOp::ClientWidth: case BuiltinOp::ClientHeight: case BuiltinOp::IsActive:
	case BuiltinOp::MouseButton: case BuiltinOp::MouseX: case BuiltinOp::MouseY:
	case BuiltinOp::GetKey: case BuiltinOp::HotkeyState:
	case BuiltinOp::PrintCPerLine: case BuiltinOp::PrintCLength:
		return GuiEffect::Read;
	case BuiltinOp::HtmlPopPrintingStr: case BuiltinOp::GetKeyTriggered:
	case BuiltinOp::Extension:
		return GuiEffect::Read | GuiEffect::Mutation;
	case BuiltinOp::ResetBgColor: case BuiltinOp::SetAnimeTimer: case BuiltinOp::HotkeyStateInit:
	case BuiltinOp::MoveTextbox: case BuiltinOp::ResumeTextbox:
	case BuiltinOp::CbgSetG: case BuiltinOp::CbgSetSprite: case BuiltinOp::CbgClear:
	case BuiltinOp::CbgClearButton: case BuiltinOp::CbgRemoveRange: case BuiltinOp::CbgRemoveBmap:
	case BuiltinOp::CbgSetBmapG: case BuiltinOp::CbgSetButtonSprite:
		return GuiEffect::Mutation;
	default:
		return GuiEffect::None;
	}
}

const char* primitiveName(PrimitiveOp op)
{
	switch (op) {
	case PrimitiveOp::Atomic: return "Atomic";
	case PrimitiveOp::WaitKey: return "WaitKey";
	case PrimitiveOp::WaitAnyKey: return "WaitAnyKey";
	case PrimitiveOp::WaitTimed: return "WaitTimed";
	case PrimitiveOp::WaitAsync: return "WaitAsync";
	case PrimitiveOp::InputValue: return "InputValue";
	case PrimitiveOp::InputButton: return "InputButton";
	case PrimitiveOp::InputAny: return "InputAny";
	case PrimitiveOp::InputMouseKey: return "InputMouseKey";
	case PrimitiveOp::ModifierForce: return "ModifierForce";
	case PrimitiveOp::ModifierStopSkip: return "ModifierStopSkip";
	case PrimitiveOp::ModifierTimed: return "ModifierTimed";
	case PrimitiveOp::ModifierOne: return "ModifierOne";
	case PrimitiveOp::ModifierString: return "ModifierString";
	case PrimitiveOp::ModifierNoFocus: return "ModifierNoFocus";
	case PrimitiveOp::Print: return "Print";
	case PrimitiveOp::PrintForm: return "PrintForm";
	case PrimitiveOp::PrintPlain: return "PrintPlain";
	case PrimitiveOp::PrintSingle: return "PrintSingle";
	case PrimitiveOp::PrintRightCell: return "PrintRightCell";
	case PrimitiveOp::PrintLeftCell: return "PrintLeftCell";
	case PrimitiveOp::PrintContinue: return "PrintContinue";
	case PrimitiveOp::ModifierNewline: return "ModifierNewline";
	case PrimitiveOp::ModifierWaitInput: return "ModifierWaitInput";
	case PrimitiveOp::ModifierKana: return "ModifierKana";
	case PrimitiveOp::ModifierDefaultColor: return "ModifierDefaultColor";
	case PrimitiveOp::ReadCell: return "ReadCell";
	case PrimitiveOp::BinaryOp: return "BinaryOp";
	case PrimitiveOp::StoreCell: return "StoreCell";
	case PrimitiveOp::Count: break;
	}
	return nullptr;
}

std::span<const Primitive> Instruction::atomicPrimitive()
{
	static const Primitive atomic{PrimitiveOp::Atomic};
	return {&atomic, 1};
}

// 复合赋值运算符 -> 二元运算符。`A += E` 与 `A = A + E` 是同一件事。
TokenType compoundAssignmentToken(const QString& op)
{
	static const QHash<QString, TokenType> operators = {
		{"+=", TokenType::PLUS}, {"-=", TokenType::MINUS},
		{"*=", TokenType::MULTIPLY}, {"/=", TokenType::DIVIDE},
		{"%=", TokenType::MODULO}, {"&=", TokenType::BIT_AND},
		{"|=", TokenType::BIT_OR}, {"^=", TokenType::BIT_XOR},
		{"<<=", TokenType::SHIFT_LEFT}, {">>=", TokenType::SHIFT_RIGHT}
	};
	return operators.value(op, TokenType::UNKNOWN);
}

namespace {
const Literal* integerLiteral(const ExprPtr& expr) {
	return expr && !expr->markupTemplate && expr->kind() == NodeKind::Literal && expr->isInteger()
		? static_cast<const Literal*>(expr.data()) : nullptr;
}

QString validateLoweredStringAssignment(const Instruction& line) {
	if (line.assignOperator.isEmpty() || line.arguments.isEmpty()) return {};
	const auto& lhs = line.arguments.first().value;
	if (!lhs || !lhs->isString() || lhs->kind() != NodeKind::Variable) return {};
	const auto& variable = static_cast<const Variable&>(*lhs);
	for (const auto& index : variable.indices()) {
		if (const auto* literal = integerLiteral(index); literal && !std::in_range<int>(literal->intValue()))
			return QStringLiteral("字符串变量下标超出范围");
	}
	// Bare '=' has its own FORM operand. Legacy REF lines can also carry a
	// numeric assignment AST, which must not be validated as a string list.
	if (line.assignOperator == QLatin1String("=")) return {};
	const auto matches = [&](const ExprPtr& rhs) {
		if (!rhs || !rhs->isStaticallyTyped()) return true;
		return line.assignOperator == QLatin1String("*=") ? isNumeric(rhs->valueType()) : rhs->isString();
	};
	if (!line.assignmentValues.isEmpty()) {
		if (std::all_of(line.assignmentValues.cbegin(), line.assignmentValues.cend(), matches)) return {};
	} else if (line.arguments.size() < 2 || matches(line.arguments.at(1).value)) {
		return {};
	}
	return line.assignOperator != QLatin1String("*=")
		? QCoreApplication::translate("ExecutionWarnings", "不能把数值赋给字符串变量")
		: QCoreApplication::translate("ExecutionWarnings", "字符串重复的右值必须是数值");
}

std::optional<Instruction::IntegerCompound> lowerIntegerCompound(const Instruction& line) {
	if (line.assignOperator.size() < 2 || line.assignOperator != line.functionName
		|| line.arguments.size() != 2 || line.isError || !line.argument.typeOk) return {};
	const auto& lhs = line.arguments.at(0).value;
	const auto* rhs = integerLiteral(line.arguments.at(1).value);
	if (!rhs || !lhs || lhs->kind() != NodeKind::Variable || !lhs->isInteger()) return {};
	const auto& variable = static_cast<const Variable&>(*lhs);
	if (variable.readOnly) return {};
	const auto operation = compoundAssignmentToken(line.assignOperator);
	// Division and remainder keep their expression diagnostics.
	if (operation == TokenType::UNKNOWN || operation == TokenType::DIVIDE
		|| operation == TokenType::MODULO) return {};
	QList<int> indices;
	indices.reserve(std::max(qsizetype(1), variable.indices().size()));
	for (const auto& expr : variable.indices()) {
		const auto* index = integerLiteral(expr);
		if (!index) return {};
		indices.append(static_cast<int>(index->intValue()));
	}
	if (indices.isEmpty()) indices.append(0);
	return Instruction::IntegerCompound{operation, rhs->intValue(), std::move(indices)};
}
// ---- this 操作判定 --------------------------------------------------------
// 「对 this 操作」= 触碰当前帧的私有存储。判据只有定型后的访问类别/存储键，
// 与变量名无关（同名变量在别的段里是另一个 this 的存储）。
bool thisRelativeAccess(const VariableAccess& access)
{
	using Kind = VariableAccess::AccessKind;
	switch (access.accessKind) {
	case Kind::LocalSlot: case Kind::ArgSlot: case Kind::LocalStr: case Kind::ArgStr:
	case Kind::Param:
		return true;
	case Kind::GlobalInt1: case Kind::GlobalInt2: case Kind::GlobalInt3:
	case Kind::GlobalStr1: case Kind::GlobalStr2: case Kind::GlobalStr3:
	case Kind::Const:
		// 私有广域数组 / 私有常量的键自带段作用域；未声明名的 Const 键为空。
		return access.accessKey.isPrivate();
	case Kind::Dynamic: case Kind::Pseudo: case Kind::System: case Kind::Chara:
		return false;
	}
	return false;
}

bool touchesThis(const ExprPtr& expression, int depth)
{
	if (!expression || depth > 32 || expression->markupTemplate) return false;
	switch (expression->kind()) {
	case NodeKind::Variable: {
		const auto& variable = static_cast<const Variable&>(*expression);
		if (thisRelativeAccess(variable)) return true;
		for (const auto& index : variable.indices())
			if (touchesThis(index, depth + 1)) return true;
		return false;
	}
	case NodeKind::BinaryOp: {
		const auto& binary = static_cast<const Binary&>(*expression);
		return touchesThis(binary.left(), depth + 1) || touchesThis(binary.right(), depth + 1);
	}
	case NodeKind::UnaryOp:
		return touchesThis(static_cast<const Unary&>(*expression).operand(), depth + 1);
	case NodeKind::Function: {
		for (const auto& argument : static_cast<const Call&>(*expression).arguments())
			if (touchesThis(argument, depth + 1)) return true;
		return false;
	}
	case NodeKind::If: {
		const auto& branch = static_cast<const Select&>(*expression);
		return touchesThis(branch.condition(), depth + 1)
			|| touchesThis(branch.thenExpr(), depth + 1)
			|| touchesThis(branch.elseExpr(), depth + 1);
	}
	case NodeKind::StrForm: {
		for (const auto& part : static_cast<const Form&>(*expression).parts()) {
			if (touchesThis(part.expression, depth + 1)) return true;
			if (touchesThis(part.width, depth + 1)) return true;
		}
		return false;
	}
	case NodeKind::Literal:
		return false;
	}
	return false;
}

// Plain PRINT usually has the same operand in both AST views. Reuse the
// executable argument when it gives exactly the same text or evaluation.
std::optional<PrintPlan::Source> singlePrintOperand(const LogicalLine& line) {
	if (!line.printTemplate || line.printTemplate->parts.size() != 1 || line.arguments.size() != 1)
		return {};
	const auto& part = line.printTemplate->parts.first();
	const auto& arg = line.arguments.first();
	if (part.kind == PrintTemplatePart::Kind::Text
		&& part.text == arg.raw && part.text.isNull() == arg.raw.isNull())
		return PrintPlan::Source::Literal;
	if (part.kind == PrintTemplatePart::Kind::Expression && part.expression && part.expression == arg.ast)
		return PrintPlan::Source::Value;
	return {};
}
// Prepare plain output without evaluating script state. The print plan still
// applies live display settings and commits its effects in the runner's order.
std::optional<QString> fixedPrintText(const Instruction& line) {
	using Source = PrintPlan::Source;
	const auto literalText = [](const ExprPtr& expr) -> std::optional<QString> {
		if (!expr || expr->markupTemplate || expr->constantIndex.isInvalid() || expr->kind() != NodeKind::Literal)
			return std::nullopt;
		const auto& value = static_cast<const Literal&>(*expr);
		if (value.isString()) return value.strValue();
		if (value.isInteger()) return QString::number(value.intValue());
		return std::nullopt;
	};
	const auto fragmentText = [&](const MarkupFragment& part) -> std::optional<QString> {
		if (part.kind == PrintTemplatePart::Kind::Text) return part.text;
		if (part.kind == PrintTemplatePart::Kind::Expression) return literalText(part.expression);
		return QString{};
	};
	QString text;
	switch (line.print.source) {
	case Source::Value:
		return line.arguments.isEmpty() ? std::nullopt : literalText(line.arguments.first().value);
	case Source::Values:
		for (const auto& arg : line.arguments) {
			const auto part = arg.value ? literalText(arg.value) : std::optional<QString>(arg.raw);
			if (!part) return std::nullopt;
			text += *part;
		}
		break;
	case Source::Fragment:
		return fragmentText(line.printTemplate->parts.first());
	case Source::Template:
		for (const auto& fragment : line.printTemplate->parts) {
			const auto part = fragmentText(fragment);
			if (!part) return std::nullopt;
			text += *part;
		}
		break;
	default:
		return std::nullopt;
	}
	return text;
}
} // namespace

QList<ExprPtr> statementArguments(const QList<Argument>& operands) {
	QList<ExprPtr> args;
	args.reserve(operands.size());
	bool fieldEmpty = true;
	for (const auto& operand : operands) {
		if (!operand.isString && operand.raw == QLatin1String(",")) {
			if (fieldEmpty) args.append(ExprPtr{});
			fieldEmpty = true;
		} else if (operand.isString || operand.raw != QLatin1String(":")) {
			if (!operand.omitted && !operand.value)
				throw std::runtime_error("Extension operand has no load-time AST");
			args.append(operand.omitted ? ExprPtr{} : operand.value);
			fieldEmpty = false;
		}
	}
	return args;
}

// 反向表（id -> 原文）是**唯一**一份名单。-Wall -Wextra -Werror 的 -Wswitch 要求
// 每个枚举值都在这里出现，所以「加了 id 忘了名字」编译不过；前向哈希由这张表构建，
// 两张表不可能彼此漂移（见 test_command_id 的双向对照）。
const char* bareCommandName(BareCommand cmd)
{
	switch (cmd) {
	case BareCommand::Other: case BareCommand::Count: return nullptr;
	case BareCommand::Assign: return "=";
	case BareCommand::FormAssign: return "'=";
	case BareCommand::PlusAssign: return "+=";
	case BareCommand::MinusAssign: return "-=";
	case BareCommand::MulAssign: return "*=";
	case BareCommand::DivAssign: return "/=";
	case BareCommand::ModAssign: return "%=";
	case BareCommand::BitAndAssign: return "&=";
	case BareCommand::BitOrAssign: return "|=";
	case BareCommand::BitXorAssign: return "^=";
	case BareCommand::ShlAssign: return "<<=";
	case BareCommand::ShrAssign: return ">>=";
	case BareCommand::Inc: return "++";
	case BareCommand::Dec: return "--";
	case BareCommand::Plus: return "+";
	case BareCommand::Minus: return "-";
	case BareCommand::Mul: return "*";
	case BareCommand::Div: return "/";
	case BareCommand::Mod: return "%";
	case BareCommand::ADDCHARA: return "ADDCHARA";
	case BareCommand::ADDSPCHARA: return "ADDSPCHARA";
	case BareCommand::ADDVOIDCHARA: return "ADDVOIDCHARA";
	case BareCommand::ADDDEFCHARA: return "ADDDEFCHARA";
	case BareCommand::DELCHARA: return "DELCHARA";
	case BareCommand::DELALLCHARA: return "DELALLCHARA";
	case BareCommand::ALIGNMENT: return "ALIGNMENT";
	case BareCommand::ARGS: return "ARGS";
	case BareCommand::ASSERT: return "ASSERT";
	case BareCommand::BAR: return "BAR";
	case BareCommand::BARL: return "BARL";
	case BareCommand::CHKDATA: return "CHKDATA";
	case BareCommand::CLEARLINE: return "CLEARLINE";
	case BareCommand::CLEARTEXTBOX: return "CLEARTEXTBOX";
	case BareCommand::CUPCHECK: return "CUPCHECK";
	case BareCommand::CVARSET: return "CVARSET";
	case BareCommand::DATA: return "DATA";
	case BareCommand::DATAFORM: return "DATAFORM";
	case BareCommand::DATALIST: return "DATALIST";
	case BareCommand::DELDATA: return "DELDATA";
	case BareCommand::ENCODETOUNI: return "ENCODETOUNI";
	case BareCommand::ENDDATA: return "ENDDATA";
	case BareCommand::ENDLIST: return "ENDLIST";
	case BareCommand::ENDNOSKIP: return "ENDNOSKIP";
	case BareCommand::FORCEKANA: return "FORCEKANA";
	case BareCommand::GETTIME: return "GETTIME";
	case BareCommand::HTML_TAGSPLIT: return "HTML_TAGSPLIT";
	case BareCommand::LOCALS: return "LOCALS";
	case BareCommand::NOSKIP: return "NOSKIP";
	case BareCommand::OUTPUTLOG: return "OUTPUTLOG";
	case BareCommand::POWER: return "POWER";
	case BareCommand::PRINT_ABL: return "PRINT_ABL";
	case BareCommand::PRINT_EXP: return "PRINT_EXP";
	case BareCommand::PRINT_ITEM: return "PRINT_ITEM";
	case BareCommand::PRINT_MARK: return "PRINT_MARK";
	case BareCommand::PRINT_PALAM: return "PRINT_PALAM";
	case BareCommand::PRINT_SHOPITEM: return "PRINT_SHOPITEM";
	case BareCommand::PRINT_TALENT: return "PRINT_TALENT";
	case BareCommand::PRINTCPERLINE: return "PRINTCPERLINE";
	case BareCommand::RANDOMIZE: return "RANDOMIZE";
	case BareCommand::REDRAW: return "REDRAW";
	case BareCommand::REF: return "REF";
	case BareCommand::REFBYNAME: return "REFBYNAME";
	case BareCommand::REUSELASTLINE: return "REUSELASTLINE";
	case BareCommand::SAVENOS: return "SAVENOS";
	case BareCommand::SET: return "SET";
	case BareCommand::SETS: return "SETS";
	case BareCommand::SKIPDISP: return "SKIPDISP";
	case BareCommand::SORTCHARA: return "SORTCHARA";
	case BareCommand::SPLIT: return "SPLIT";
	case BareCommand::TIMES: return "TIMES";
	case BareCommand::UPCHECK: return "UPCHECK";
	case BareCommand::VARI: return "VARI";
	case BareCommand::VARS: return "VARS";
	case BareCommand::VARSET: return "VARSET";
	case BareCommand::VAR_SET: return "VAR_SET";
	}
	return nullptr;
}

namespace {
const QHash<QString, BareCommand>& bareCommandTable()
{
	static const QHash<QString, BareCommand> table = [] {
		QHash<QString, BareCommand> map;
		for (int i = 1; i < static_cast<int>(BareCommand::Count); ++i) {
			const auto cmd = static_cast<BareCommand>(i);
			const char* name = bareCommandName(cmd);
			// Count 是哨兵，不参与建表；其余 id 必有名字（switch 已穷尽）。
			if (name) map.insert(QString::fromUtf8(name), cmd);
		}
		return map;
	}();
	return table;
}
} // namespace

// ---------------------------------------------------------------------------
// 复合 token -> 有序原语序列
//
// 这里是**唯一**拆解点。WAITANYKEY 不是「一个叫 WAITANYKEY 的命令」，而是
// 「等任意键」这条原语；ONEBINPUT 是「交按钮值 + 只收一次」两条；A += 5 是
// 「读 -> 加 -> 写」三步。运行期不再看拼写，只看序列。
// ---------------------------------------------------------------------------
QList<Primitive> expandInputPrimitives(const InstructionToken& token)
{
	QList<Primitive> primitives;
	using Op = PrimitiveOp;
	switch (token.keyword) {
	case InstructionKeyword::Wait:
		switch (token.mode<WaitKind>()) {
		case WaitKind::Key:
			primitives.append(Primitive{token.has(InstructionSuffix::AnyKey) ? Op::WaitAnyKey : Op::WaitKey});
			// WAIT / WAITANYKEY 可被跳过功能略过；FORCEWAIT 不可。
			if (token.prefix == InstructionPrefix::Force) primitives.append(Primitive{Op::ModifierForce});
			break;
		case WaitKind::Timed:
			primitives.append(Primitive{Op::WaitTimed});
			primitives.append(Primitive{Op::ModifierTimed});
			break;
		case WaitKind::Async:
			// AWAIT 是纯延时：不可打断、不可跳过。
			primitives.append(Primitive{Op::WaitAsync});
			primitives.append(Primitive{Op::ModifierTimed});
			primitives.append(Primitive{Op::ModifierStopSkip});
			break;
		}
		break;
	case InstructionKeyword::Input:
		switch (token.mode<InputKind>()) {
		case InputKind::Normal: primitives.append(Primitive{Op::InputValue}); break;
		case InputKind::Button: primitives.append(Primitive{Op::InputButton}); break;
		case InputKind::Any: primitives.append(Primitive{Op::InputAny}); break;
		case InputKind::MouseKey: primitives.append(Primitive{Op::InputMouseKey}); break;
		case InputKind::Timed: primitives.append(Primitive{Op::InputValue}); break;
		}
		if (token.mode<InputKind>() == InputKind::Timed) primitives.append(Primitive{Op::ModifierTimed});
		if (token.has(InstructionSuffix::OneInput)) primitives.append(Primitive{Op::ModifierOne});
		if (token.has(InstructionSuffix::String)) primitives.append(Primitive{Op::ModifierString});
		if (token.has(InstructionSuffix::NoFocus)) primitives.append(Primitive{Op::ModifierNoFocus});
		break;
	default:
		break;
	}
	return primitives;
}

QList<Primitive> expandPrintPrimitives(const InstructionToken& token)
{
	QList<Primitive> primitives;
	if (token.keyword != InstructionKeyword::Print) return primitives;
	// token 的修饰位由 AstBuilder::printInfo 一处折出；这里只把它变成**有序**序列。
	const auto info = AstBuilder::printInfo(token);
	using Op = PrimitiveOp;
	primitives.append(Primitive{Op::Print});
	// FORM 是**拼写**上的修饰（PRINTFORM / PRINTFORMS / PRINTFORMW）：数据从哪来
	// 由 print.source 决定，这里只记拼写被拆出了哪一条修饰。
	if (token.has(InstructionSuffix::Form)) primitives.append(Primitive{Op::PrintForm});
	if (info.plain) primitives.append(Primitive{Op::PrintPlain});
	else if (info.clearPad) primitives.append(Primitive{info.padLeft ? Op::PrintRightCell : Op::PrintLeftCell});
	else if (info.single) primitives.append(Primitive{Op::PrintSingle});
	else if (info.continueLine) primitives.append(Primitive{Op::PrintContinue});
	if (info.newline) primitives.append(Primitive{Op::ModifierNewline});
	// 单行输出（PRINTS / PRINTFORMSS …）不进入等待：与旧字段生成规则同一判别。
	if (info.waitInput && !info.single) primitives.append(Primitive{Op::ModifierWaitInput});
	if (info.kana) primitives.append(Primitive{Op::ModifierKana});
	if (info.debug) primitives.append(Primitive{Op::ModifierDefaultColor});
	return primitives;
}

QList<Primitive> assignmentPrimitives(TokenType operation)
{
	return {{PrimitiveOp::ReadCell, TokenType::UNKNOWN, 0},
			{PrimitiveOp::BinaryOp, operation, 1},
			{PrimitiveOp::StoreCell, TokenType::UNKNOWN, 0}};
}

InputPlan foldInputPrimitives(std::span<const Primitive> primitives)
{
	InputPlan plan;
	if (primitives.empty()) return plan;
	using Kind = InputPlan::Kind;
	switch (primitives.front().op) {
	case PrimitiveOp::WaitKey: plan.kind = Kind::EnterKey; break;
	case PrimitiveOp::WaitAnyKey: plan.kind = Kind::AnyKey; break;
	case PrimitiveOp::WaitTimed: plan.kind = Kind::TimedWait; break;
	case PrimitiveOp::WaitAsync: plan.kind = Kind::Async; break;
	case PrimitiveOp::InputValue: plan.kind = Kind::Value; break;
	case PrimitiveOp::InputButton: plan.kind = Kind::Button; break;
	case PrimitiveOp::InputAny: plan.kind = Kind::Any; break;
	case PrimitiveOp::InputMouseKey: plan.kind = Kind::MouseKey; break;
	default: return plan;   // 不是输入/等待族
	}
	for (const auto& step : primitives.subspan(1)) {
		switch (step.op) {
		case PrimitiveOp::ModifierForce:
		case PrimitiveOp::ModifierStopSkip: plan.stopSkip = true; break;
		case PrimitiveOp::ModifierTimed: plan.timed = true; break;
		case PrimitiveOp::ModifierOne: plan.oneInput = true; break;
		case PrimitiveOp::ModifierString: plan.string = true; break;
		case PrimitiveOp::ModifierNoFocus: plan.noFocus = true; break;
		default: break;
		}
	}
	return plan;
}

bool foldPrintPrimitives(std::span<const Primitive> primitives, PrintPlan& plan)
{
	if (primitives.empty() || primitives.front().op != PrimitiveOp::Print) return false;
	for (const auto& step : primitives.subspan(1)) {
		switch (step.op) {
		case PrimitiveOp::PrintForm: break;                 // 按模板展开（数据选择，见 print.source）
		case PrimitiveOp::PrintPlain: plan.output = PrintPlan::Output::Plain; break;
		case PrimitiveOp::PrintSingle: plan.output = PrintPlan::Output::Single; break;
		case PrimitiveOp::PrintRightCell: plan.output = PrintPlan::Output::RightCell; break;
		case PrimitiveOp::PrintLeftCell: plan.output = PrintPlan::Output::LeftCell; break;
		case PrimitiveOp::PrintContinue: plan.output = PrintPlan::Output::Continuing; break;
		case PrimitiveOp::ModifierNewline: plan.newline = true; break;
		case PrimitiveOp::ModifierWaitInput: plan.waitInput = true; break;
		case PrimitiveOp::ModifierKana: plan.kana = true; break;
		case PrimitiveOp::ModifierDefaultColor: plan.defaultColor = true; break;
		default: break;
		}
	}
	// 没有类别原语 = 普通文本输出。
	if (plan.output == PrintPlan::Output::None) plan.output = PrintPlan::Output::Text;
	return true;
}

InputPlan inputPlanOf(const InstructionToken& token)
{
	// 输入/等待只在一处展开（expandInputPrimitives），这里折叠回运行期读的结构。
	// 两个方向不可能漂移：Plan 是序列的折叠，不是第二条判据。
	const auto primitives = expandInputPrimitives(token);
	return foldInputPrimitives(primitives);
}

BareCommand bareCommandOf(const QString& name)
{
	const auto& table = bareCommandTable();
	const auto it = table.constFind(name);
	return it == table.constEnd() ? BareCommand::Other : it.value();
}

Instruction Instruction::lowerShell(const LogicalLine& line) {
	// 只复制运行期真会用到的事实（源位置不在其中：它在 IR 之外的 SourceTable）：
	//   kind —— executeLine 的非命令文分支；
	//   scopeId —— 换段时同步私有作用域；runnerInstruction/instructionToken
	//   —— 结构行（IF/ENDIF 等）的分派与配对查询。
	// 原文 raw、functionName/labelName/ownerFunction/assignOperator/scopeKey 留空：
	// 空行与注释没有任何按名分派，文本只会让 IR 永久持有整个源文件。
	Instruction result;
	result.kind = line.kind;
	result.scopeId = line.scopeId;
	// segmentLabel 由降级器按 SourceTable 填（行 -> 节点只在装载期发生）。
	result.runnerInstruction = line.runnerInstruction;
	result.instructionToken = line.instructionToken;
	result.input = inputPlanOf(line.instructionToken);
	return result;
}

Instruction Instruction::lower(const LogicalLine& line) {
	ExpressionLowering expressions;
	return lower(line, expressions);
}

Instruction Instruction::lower(const LogicalLine& line, ExpressionLowering& expressions,
							   const StringAssignment* stringAssignment, const QList<HtmlVariant>& htmlVariants) {
	expressions.beginInstruction();
	Instruction result;
	result.raw = line.raw;
	result.functionName = line.functionName;
	result.labelName = line.labelName;
	result.ownerFunction = line.ownerFunction;
	result.assignOperator = line.assignOperator;
	result.scopeKey = line.scopeKey;
	// segmentLabel 由降级器按 SourceTable 填（行 -> 节点只在装载期发生）。
	result.scopeId = line.scopeId;
	result.kind = line.kind;
	result.runnerInstruction = line.runnerInstruction;
	result.command = bareCommandOf(line.functionName);
	if (line.isInstruction() && !line.skipDebugExecution) result.guiEffect = classifyEffects(line, result);
	result.instructionToken = line.instructionToken;
	// 输入/等待族：展开一次，折叠一次。运行期读 input（折叠结果），装载期检查/
	// 测试读 primitives（有序序列）—— 两者是同一份展开的两种视图。
	result.primitives = expandInputPrimitives(line.instructionToken);
	result.input = foldInputPrimitives(result.primitives);
	result.isFunctionCall = line.isFunctionCall;
	result.conditionNeedsScope = line.conditionNeedsScope;
	result.conditionValidated = line.conditionValidated;
	result.isError = line.isError;
	result.skipDebugExecution = line.skipDebugExecution;
	result.imageEffect = instructionImageEffect(line);
	result.caseCacheReady = line.caseCacheReady;
	result.staticCallBound = line.staticCallBound;
	if (stringAssignment) {
		auto details = std::make_shared<Details>();
		details->stringAssignment = *stringAssignment;
		result.details = std::move(details);
		return result;
	}
	const auto lowerArgs = [&](const QList<Operand>& args) {
		QList<Argument> result;
		result.reserve(args.size());
		for (const auto& source : args) {
			Argument arg(source.raw);
			arg.isString = source.isString;
			arg.isVariable = source.isVariable;
			arg.omitted = source.omitted;
			arg.value = expressions.lower(source.ast);
			arg.realValue = source.realValue;
			result.append(std::move(arg));
		}
		return result;
	};
	result.arguments = lowerArgs(line.arguments);
	result.argument = {lowerArgs(line.argument.params), expressions.lower(line.argument.exprs),
					   line.argument.kind, line.argument.typeOk};
	QString typeError = line.argument.typeError;
	result.assignmentValues = expressions.lower(line.assignmentAsts);
	result.condition = expressions.lower(line.condition);
	QSharedPointer<const PrintTemplate> htmlOperations;
	const auto token = line.instructionToken;
	const bool printsHtml = token.keyword == InstructionKeyword::Html
		&& (token.mode<HtmlKind>() == HtmlKind::Print || token.mode<HtmlKind>() == HtmlKind::Island);
	if (printsHtml && !line.isError && !line.arguments.isEmpty()) {
		const auto& source = line.arguments.first().ast;
		const CompiledPrintTemplate* literalTemplate = line.printTemplate.data();
		if (literalTemplate && !PrintTemplateCompiler::isFullyLiteral(*literalTemplate)) literalTemplate = nullptr;
		// String propagation can expose a literal after the original template was built.
		const bool literalOperand = source && source->kind() == NodeKind::Literal && source->isString();
		if (!literalTemplate && literalOperand && source->markupTemplate
			&& PrintTemplateCompiler::isFullyLiteral(*source->markupTemplate))
			literalTemplate = source->markupTemplate.data();
		if (literalTemplate) {
			htmlOperations = QSharedPointer<PrintTemplate>::create(
				PrintTemplateCompiler::compileLiteral(*literalTemplate));
		} else if (literalOperand && !source->markupTemplate) {
			htmlOperations = QSharedPointer<PrintTemplate>::create(PrintTemplateCompiler::compileText(
				static_cast<const LiteralNode&>(*source).strValue()));
		}
	}
	const bool printsText = token.keyword == InstructionKeyword::Print && token.prefix != InstructionPrefix::Debug;
	const auto singleOperand = printsText ? singlePrintOperand(line) : std::nullopt;
	if (line.printTemplate && !printsHtml && !singleOperand)
		result.printTemplate = expressions.lower(*line.printTemplate);
	std::optional<CompiledPrintForms> compiledPrintForms;
	if (printsText) {
		const auto info = AstBuilder::printInfo(token);
		using Source = PrintPlan::Source;
		auto& print = result.print;
		const auto partCount = result.printTemplate ? result.printTemplate->parts.size() : 0;
		if (const auto* prepared = line.preparedPrintForms()) {
			if (prepared->context) {
				print.source = Source::CompiledForms;
				compiledPrintForms = CompiledPrintForms{expressions.lower(prepared->ast), *prepared->context};
			} else {
				print.source = Source::Literal;
				result.arguments.first().raw = static_cast<const LiteralNode&>(*prepared->ast).strValue();
				result.arguments.first().value.clear();
			}
		} else if (info.forms) print.source = Source::Forms;
		else if (singleOperand) print.source = *singleOperand;
		else if (partCount == 1) print.source = Source::Fragment;
		else if (partCount > 1) print.source = Source::Template;
		else if (info.mode == AstBuilder::PrintArgMode::PrintV) print.source = Source::Values;
		else if (info.mode != AstBuilder::PrintArgMode::Literal) print.source = Source::Value;

		// 输出类别与修饰位来自**有序原语序列**（PRINTFORMW -> Print, PrintForm,
		// ModifierNewline, ModifierWaitInput）。装载期只有这一处展开。
		result.primitives = expandPrintPrimitives(token);
		foldPrintPrimitives(result.primitives, print);

		// An invalid expression stays on the regular evaluation path for its diagnostic.
		if (!info.forms && !line.isError && line.argument.typeOk) {
			const auto valid = [](const ExprPtr& value) {
				return !value || validateExpression(*value).isEmpty();
			};
			if (partCount > 0) {
				print.operandsValidated = std::ranges::all_of(result.printTemplate->parts,
					[&](const MarkupFragment& part) {
						return part.kind != PrintTemplatePart::Kind::Expression || valid(part.expression);
					});
			} else {
				print.operandsValidated = std::ranges::all_of(result.arguments,
					[&](const Argument& arg) { return valid(arg.value); });
			}
		}
		if (print.operandsValidated && !line.isError && line.argument.typeOk) {
			if (const auto text = fixedPrintText(result)) {
				print.source = Source::Literal;
				result.arguments = {Argument(*text)};
				result.argument.params.clear();
				result.argument.exprs.clear();
				result.printTemplate.clear();
			}
		}
	}
	if (!line.caseCache.isEmpty()) {
		auto cases = std::make_shared<QList<CaseTest>>();
		cases->reserve(line.caseCache.size());
		for (const auto& clause : line.caseCache) {
			cases->append({clause.kind, clause.op,
				expressions.lower(clause.astA), expressions.lower(clause.astB), clause.isSimpleStr, clause.strLiteral});
		}
		result.cases = std::move(cases);
	}
	result.thisRelative = touchesThis(result.condition, 0);
	for (const auto& operand : result.arguments) {
		if (result.thisRelative) break;
		result.thisRelative = touchesThis(operand.value, 0);
	}
	for (const auto& value : result.assignmentValues) {
		if (result.thisRelative) break;
		result.thisRelative = touchesThis(value, 0);
	}
	if (result.argument.typeOk) {
		const QString error = validateLoweredStringAssignment(result);
		if (!error.isEmpty()) {
			result.argument.typeOk = false;
			typeError = error;
		}
	}
	auto integerCompound = lowerIntegerCompound(result);
	if (integerCompound) result.primitives = assignmentPrimitives(integerCompound->operation);
	const bool useHtmlVariants = printsHtml && !line.isError && !htmlOperations && !htmlVariants.isEmpty();
	if (!typeError.isEmpty() || htmlOperations || useHtmlVariants || compiledPrintForms || integerCompound || !line.errMes().isEmpty()
		|| !line.columnDefaults().isEmpty() || !line.printDataGroups().isEmpty() || line.staticCallee() || line.staticMethodCall()) {
		result.details = std::make_shared<Details>(Details{
			line.errMes(), expressions.lower(line.columnDefaults()), line.printDataGroups(),
			line.staticCallee(), std::move(integerCompound), std::nullopt, std::move(htmlOperations),
			useHtmlVariants ? htmlVariants : QList<HtmlVariant>{}, std::move(compiledPrintForms),
			line.staticMethodCall() ? std::optional(*line.staticMethodCall()) : std::nullopt, std::move(typeError)});
	}
	return result;
}

const QString& Instruction::typeError() const {
	static const QString empty;
	return details ? details->typeError : empty;
}

const QString& Instruction::errMes() const {
	static const QString empty;
	return details ? details->error : empty;
}

const QList<ExprPtr>& Instruction::columnDefaults() const {
	static const QList<ExprPtr> empty;
	return details ? details->columnDefaults : empty;
}

const QList<QList<int>>& Instruction::printDataGroups() const {
	static const QList<QList<int>> empty;
	return details ? details->printDataGroups : empty;
}

void Instruction::rebindPrintDataGroups(const std::function<int(int)>& map) {
	if (!details || details->printDataGroups.isEmpty()) return;
	auto copy = std::make_shared<Details>(*details);
	for (auto& group : copy->printDataGroups)
		for (int& row : group) row = map(row);
	details = std::move(copy);
}
} // namespace execution
