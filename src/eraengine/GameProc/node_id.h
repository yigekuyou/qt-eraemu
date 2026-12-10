/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_NODE_ID_H
#define ERAENGINE_GAMEPROC_NODE_ID_H

namespace execution {

// ---------------------------------------------------------------------------
// NodeId —— IR 自己的地址空间
//
// 一个 SsaIr 是一张控制流图：节点是「会执行的指令」，边是终结符给出的后继。
// **行号不是地址**：源行只在降级（lower）阶段用来读 AST，降级完成后节点只按
// NodeId 索引，控制转移只走 Exit 里的 NodeId 与 SsaNode::fallthrough。
//
// 这个类型刻意没有算术运算符，也没有到 int 的隐式转换：任何「row + 1」式的
// 行号行为都过不了编译。源行 -> 节点只在装载期查 SourceTable（IR 之外），
// IR 发布后那里会 qFatal。
//
// 放在独立头里是因为 Instruction（只依赖它，不依赖整个 SsaIr）也要用它：
// 段身份 segmentLabel 是一个节点地址，不是源行。
// ---------------------------------------------------------------------------
class NodeId {
public:
	constexpr NodeId() = default;
	explicit constexpr NodeId(int index) : m_index(index) {}
	[[nodiscard]] constexpr int index() const { return m_index; }
	[[nodiscard]] constexpr bool valid() const { return m_index >= 0; }
	friend constexpr bool operator==(NodeId, NodeId) = default;
private:
	int m_index = -1;
};

} // namespace execution
#endif // ERAENGINE_GAMEPROC_NODE_ID_H