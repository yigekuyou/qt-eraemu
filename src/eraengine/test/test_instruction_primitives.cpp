/* SPDX-License-Identifier: GPL-3.0-or-later */
// 复合 token 的降级契约测试。
//
// 三件事：
//   1. 展开：复合拼写 -> **有序**原语序列（WAITANYKEY / ONEBINPUT / PRINTFORMW /
//      A += E 的读-算-写），顺序就是执行顺序；
//   2. 折叠：序列 -> InputPlan / PrintPlan，与旧字段逐项一致（展开与折叠是一份
//      事实的两种视图，不允许漂移）；
//   3. 空序列是「单 token 指令」的唯一表示，Atomic 只出现在 primitiveSequence()
//      的稳定视图里。
#include "instruction_ir.h"

#include "ast/build/ast_builder.h"

#include <QCoreApplication>
#include <QStringList>

#include <cstdio>

namespace {

int failures = 0;

void expect(bool ok, const char* what) {
	if (ok) return;
	std::printf("FAIL %s\n", what);
	++failures;
}

QString sequence(const QList<execution::Primitive>& primitives)
{
	QStringList names;
	names.reserve(primitives.size());
	for (const auto& step : primitives) names.append(QString::fromLatin1(execution::primitiveName(step.op)));
	return names.join(u',');
}

InstructionToken tokenOf(const char* spelling)
{
	return AstBuilder::tokenizeInstruction(QString::fromLatin1(spelling));
}

struct Case {
	const char* spelling;
	const char* sequence;
};

// 输入 / 等待 / 打印族：拼写 -> 序列。顺序 = 执行顺序（族别在前，修饰在后）。
const Case cases[] = {
	{"WAIT", "WaitKey"},
	{"WAITANYKEY", "WaitAnyKey"},
	{"FORCEWAIT", "WaitKey,ModifierForce"},
	{"TWAIT", "WaitTimed,ModifierTimed"},
	{"AWAIT", "WaitAsync,ModifierTimed,ModifierStopSkip"},
	{"INPUT", "InputValue"},
	{"INPUTS", "InputValue,ModifierString"},
	{"BINPUT", "InputButton"},
	{"ONEBINPUT", "InputButton,ModifierOne"},
	{"TINPUT", "InputValue,ModifierTimed"},
	{"TINPUTS", "InputValue,ModifierTimed,ModifierString"},
	{"TONEINPUT", "InputValue,ModifierTimed,ModifierOne"},
	{"INPUTANY", "InputAny"},
	{"INPUTMOUSEKEY", "InputMouseKey"},
	{"PRINT", "Print"},
	{"PRINTS", "Print"},
	{"PRINTL", "Print,ModifierNewline"},
	{"PRINTW", "Print,ModifierNewline,ModifierWaitInput"},
	{"PRINTC", "Print,PrintRightCell"},
	{"PRINTSINGLE", "Print,PrintSingle"},
	{"PRINTPLAIN", "Print,PrintPlain"},
	{"PRINTFORMS", "Print,PrintForm"},
};

void checkExpansion()
{
	for (const auto& item : cases) {
		const auto token = tokenOf(item.spelling);
		const auto primitives = execution::expandInputPrimitives(token);
		QList<execution::Primitive> merged = primitives;
		if (merged.isEmpty()) merged = execution::expandPrintPrimitives(token);
		const QString got = sequence(merged);
		if (got != QLatin1String(item.sequence)) {
			std::printf("FAIL sequence %s: got=%s want=%s\n",
						item.spelling, qUtf8Printable(got), item.sequence);
			++failures;
		}
	}
}

// 折叠回去必须与旧的 InputPlan 判据逐项相等。
struct PlanCase {
	const char* spelling;
	execution::InputPlan::Kind kind;
	bool string;
	bool oneInput;
	bool noFocus;
	bool stopSkip;
	bool timed;
};

const PlanCase plans[] = {
	{"WAIT", execution::InputPlan::Kind::EnterKey, false, false, false, false, false},
	{"WAITANYKEY", execution::InputPlan::Kind::AnyKey, false, false, false, false, false},
	{"FORCEWAIT", execution::InputPlan::Kind::EnterKey, false, false, false, true, false},
	{"TWAIT", execution::InputPlan::Kind::TimedWait, false, false, false, false, true},
	{"AWAIT", execution::InputPlan::Kind::Async, false, false, false, true, true},
	{"INPUT", execution::InputPlan::Kind::Value, false, false, false, false, false},
	{"INPUTS", execution::InputPlan::Kind::Value, true, false, false, false, false},
	{"BINPUT", execution::InputPlan::Kind::Button, false, false, false, false, false},
	{"ONEBINPUT", execution::InputPlan::Kind::Button, false, true, false, false, false},
	{"TINPUTS", execution::InputPlan::Kind::Value, true, false, false, false, true},
	{"INPUTANY", execution::InputPlan::Kind::Any, false, false, false, false, false},
	{"INPUTMOUSEKEY", execution::InputPlan::Kind::MouseKey, false, false, false, false, false},
};

void checkFold()
{
	for (const auto& item : plans) {
		const auto plan = execution::inputPlanOf(tokenOf(item.spelling));
		const bool same = plan.kind == item.kind && plan.string == item.string
			&& plan.oneInput == item.oneInput && plan.noFocus == item.noFocus
			&& plan.stopSkip == item.stopSkip && plan.timed == item.timed;
		if (!same) {
			std::printf("FAIL plan %s: kind=%d string=%d one=%d noFocus=%d stopSkip=%d timed=%d\n",
						item.spelling, int(plan.kind), int(plan.string), int(plan.oneInput),
						int(plan.noFocus), int(plan.stopSkip), int(plan.timed));
			++failures;
		}
	}
	// 非输入/等待指令没有展开，也没有计划。
	expect(execution::expandInputPrimitives(tokenOf("PRINTW")).isEmpty(),
		   "print spelling is not an input plan");
	expect(!execution::inputPlanOf(tokenOf("PRINTW")).present(), "print has no input plan");
}

// 打印族的折叠：输出类别与修饰位只由序列给出。
void checkPrintFold()
{
	struct Expect {
		const char* spelling;
		execution::PrintPlan::Output output;
		bool newline;
		bool waitInput;
	};
	const Expect expects[] = {
		{"PRINT", execution::PrintPlan::Output::Text, false, false},
		{"PRINTW", execution::PrintPlan::Output::Text, true, true},
		{"PRINTL", execution::PrintPlan::Output::Text, true, false},
		{"PRINTSINGLE", execution::PrintPlan::Output::Single, false, false},
		{"PRINTC", execution::PrintPlan::Output::RightCell, false, false},
	};
	for (const auto& item : expects) {
		execution::PrintPlan plan;
		expect(execution::foldPrintPrimitives(execution::expandPrintPrimitives(tokenOf(item.spelling)), plan),
			   "print sequence folds");
		expect(plan.output == item.output, "print output class");
		expect(plan.newline == item.newline, "print newline flag");
		expect(plan.waitInput == item.waitInput, "print wait-input flag");
	}
}

// 赋值族：A op= E 在降级期就被拆成读、算、写三步。
void checkAssignment()
{
	const auto primitives = execution::assignmentPrimitives(TokenType::PLUS);
	expect(sequence(primitives) == QLatin1String("ReadCell,BinaryOp,StoreCell"),
		   "compound assignment is read-binary-store");
	expect(primitives.at(1).token == TokenType::PLUS, "binary step carries the operator");
	expect(primitives.at(0).argument == 0 && primitives.at(2).argument == 0,
		   "read and store act on the first operand");
}

// 空序列 = 单 token 指令；唯一可见的 Atomic 来自稳定视图。
void checkAtomic()
{
	execution::Instruction instruction;
	expect(!instruction.isCompound(), "fresh instruction is not compound");
	const auto view = instruction.primitiveSequence();
	expect(view.size() == 1 && view.front().op == execution::PrimitiveOp::Atomic,
		   "empty sequence exposes one Atomic");
	expect(execution::isAtomicSequence(instruction.primitives), "empty list is atomic");
}

} // namespace

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	checkExpansion();
	checkFold();
	checkPrintFold();
	checkAssignment();
	checkAtomic();
	std::printf("instruction_primitives failures=%d result=%s\n", failures, failures == 0 ? "PASS" : "FAIL");
	return failures == 0 ? 0 : 1;
}