/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_PRIMITIVE_OP_H
#define ERAENGINE_GAMEPROC_PRIMITIVE_OP_H

#include "ast/syntax/expression_lexer.h"   // TokenType

#include <QList>

namespace execution {

// ---------------------------------------------------------------------------
// 原语（primitive）：复合 token 在降级期展开出来的**有序**执行步骤
//
// ERB 的指令拼写允许「基词 + 修饰」自由组合：WAITANYKEY / ONEBINPUT /
// TINPUTS / PRINTFORMW / A += 5 …… 这些拼写对运行期没有内在意义 —— 运行期
// 只关心「等什么、交什么、打不打换行、读算写哪三步」。
//
// 这件事**只在降级期做一次**：Instruction::lower 把复合 token 拆成原语序列，
// 按执行顺序存进 IR（Instruction::primitives）。运行期按序列逐条执行，
// 不再拿整串拼写（或修饰位）反推语义。于是：
//   * 复合拼写不再是一条「要解释两次」的事实；
//   * 序列本身就是 IR 的一部分，可被装载期检查与测试逐项断言；
//   * 新增一种修饰 = 在展开里多一条原语，运行期的分派表不需要知道拼写。
//
// 序列的顺序就是执行顺序，第一个原语说明「这是哪一族指令」，其余是修饰
// 或赋值步骤。Atomic 表示「没有可拆的东西」——单 token 指令的序列长度恒为 1。
// ---------------------------------------------------------------------------
enum class PrimitiveOp : quint8 {
	Atomic,             // 单 token 指令：按 Instruction::command / token 直接执行

	// ---- 等待族（WAIT / FORCEWAIT / TWAIT / AWAIT / WAITANYKEY）------------
	WaitKey,            // WAIT：等一个键（Enter / 点击）
	WaitAnyKey,         // WAITANYKEY：等任意键
	WaitTimed,          // TWAIT：可被按键打断的定时等待
	WaitAsync,          // AWAIT：纯延时，不可打断、不可跳过

	// ---- 输入族（INPUT / BINPUT / INPUTANY / INPUTMOUSEKEY / ONEBINPUT …）--
	InputValue,         // INPUT：交一个值
	InputButton,        // BINPUT：交按钮值
	InputAny,           // INPUTANY：任意类型的值
	InputMouseKey,      // INPUTMOUSEKEY：原始鼠标键

	// ---- 修饰（跟在等待/输入之后；顺序 = 拼写里修饰的语义顺序）------------
	ModifierForce,      // FORCE 前缀：跳过功能不可略过
	ModifierStopSkip,   // AWAIT：同样不可跳过
	ModifierTimed,      // T 前缀：带超时
	ModifierOne,        // ONE 前缀：只收一次
	ModifierString,     // S 后缀：字符串值
	ModifierNoFocus,    // NF 后缀：输入框不抢焦点

	// ---- 打印族（PRINT / PRINTFORM / PRINTFORMW / PRINTV …）--------------
	Print,              // 打印本体
	PrintForm,          // FORM：按模板展开
	PrintPlain,         // 原样输出（不解释表达式）
	PrintSingle,        // 单行输出（不换行）
	PrintRightCell,     // 右对齐单元
	PrintLeftCell,      // 左对齐单元
	PrintContinue,      // 续行
	ModifierNewline,    // W：输出后换行
	ModifierWaitInput,  // W：输出后等待输入
	ModifierKana,       // K：假名转换
	ModifierDefaultColor, // D：恢复默认颜色

	// ---- 赋值族（A op= E）：读 -> 算 -> 写 -------------------------------
	ReadCell,           // 读左值当前值
	BinaryOp,           // 与右值做二元运算（token = 运算符）
	StoreCell,          // 写回左值

	Count
};

// 原语的 this：这条原语在**谁**上执行。
//
// 一次复合 token 展开出来的多条原语是「同一次操作」的步骤 —— PRINTFORMW 的
// Print / PrintForm / Newline / WaitInput 操作的是同一份操作数、同一个执行帧；
// A += E 的读/算/写操作的是同一个单元、同一个帧。所以它们共享一个 this。
// 没有 this，展开出来的有序序列就是一堆互不相干的步骤：既说不出「这一步属于
// 哪次打印」，也说不出「这次打印在谁的帧上」。
//
// 装载期（Instruction::lower）先给 0（= 本条指令自己的操作数）；建成 IR 时
// SsaIr 把所有 this 收进一张表（SsaIr::primitiveGroups），把序号改写成表下标。
// 于是 IR 里每一原语都能回答「我在操作谁」，运行期只需按 this 取操作数。
struct ThisRef {
	static constexpr quint32 kUnbound = ~quint32(0);
	quint32 index = kUnbound;   // SsaIr::primitiveGroups() 的下标；kUnbound = 尚未进表
	[[nodiscard]] constexpr bool bound() const { return index != kUnbound; }
	friend bool operator==(const ThisRef&, const ThisRef&) = default;
};

struct Primitive {
	// 只写 op 的构造是常态（绝大多数原语不带运算子/实参）：显式给默认值，
	// 避免 -Wmissing-field-initializers 在每个展开点上重复写一遍。
	constexpr Primitive() = default;
	constexpr Primitive(PrimitiveOp operation, TokenType operationToken = TokenType::UNKNOWN,
						int operand = -1)
		: op(operation), token(operationToken), argument(operand) {}

	PrimitiveOp op = PrimitiveOp::Atomic;
	// 只有 BinaryOp 使用：A op= E 的运算符（PLUS / MINUS / BIT_AND …）。
	TokenType token = TokenType::UNKNOWN;
	// 该原语作用的实参下标（0 = 第一个操作数）；无实参意义的原语为 -1。
	int argument = -1;
	// 这一条在操作谁（同一次展开的步骤共享同一个 this）。
	ThisRef self;

	friend bool operator==(const Primitive&, const Primitive&) = default;
};

// 诊断/测试用的稳定名字。Count 与未知值返回 nullptr（同 bareCommandName）。
[[nodiscard]] const char* primitiveName(PrimitiveOp op);

// 序列是否「无复合」：空（单 token 指令的唯一表示）或恰好一条 Atomic。
[[nodiscard]] inline bool isAtomicSequence(const QList<Primitive>& primitives) {
	return primitives.isEmpty()
		|| (primitives.size() == 1 && primitives.first().op == PrimitiveOp::Atomic);
}

// 序列里是否有某个原语。
[[nodiscard]] inline bool hasPrimitive(const QList<Primitive>& primitives, PrimitiveOp op) {
	for (const auto& step : primitives)
		if (step.op == op) return true;
	return false;
}

} // namespace execution

#endif