/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ssa_ir.h"

#include <algorithm>
#include <utility>

namespace execution {

SsaIr::Segment::Id SsaIr::Segment::add(Value node, std::span<const Id> inputs) {
    node.first = int(m_inputs.size());
    node.count = int(inputs.size());
    for (const Id input : inputs) m_inputs.append(input);
    const auto id = int(m_values.size());
    m_values.append(node);
    return id;
}

std::span<const SsaIr::Segment::Id> SsaIr::Segment::operands(Id id) const {
    const auto& node = value(id);
    if (!node.count) return {};
    return {m_inputs.constData() + node.first, size_t(node.count)};
}

SsaIr::Segment::Id SsaIr::Segment::Row::literal(OperandType type, QVariant payload) {
    const int index = int(m_segment.m_literals.size());
    m_segment.m_literals.append(std::move(payload));
    Value value{Op::Literal, type, TokenType::UNKNOWN, m_row};
    value.literal = index;
    return m_segment.add(value);
}

SsaIr::Segment::Id SsaIr::Segment::Row::operation(Op op, OperandType type, std::initializer_list<Id> inputs,
                                         TokenType token) {
    return m_segment.add({op, type, token, m_row}, inputs);
}

SsaIr::Segment::Id SsaIr::Segment::Row::load(OperandType type, eravar::VariableKey storage, std::span<const Id> inputs) {
    Value value{Op::Load, type, TokenType::UNKNOWN, m_row};
    value.storage = storage;
    return m_segment.add(value, inputs);
}

SsaIr::Segment::Id SsaIr::Segment::Row::storeMemory(int cell, eravar::VariableKey storage, std::span<const Id> inputs) {
    Value value{Op::StoreMemory, OperandType::Void, TokenType::UNKNOWN, m_row, cell};
    value.storage = storage;
    return m_cells[cell] = m_segment.add(value, inputs);
}

SsaIr::Segment::Id SsaIr::Segment::Row::define(Op op, int cell, Id input) {
    return m_cells[cell] = m_segment.add({op, m_segment.m_cells.at(cell).type, TokenType::UNKNOWN, m_row, cell}, {&input, 1});
}

SsaIr::Segment::Id SsaIr::Segment::Row::opaque(std::span<const Id> inputs) {
    return m_segment.add({Op::Opaque, OperandType::Void, TokenType::UNKNOWN, m_row}, inputs);
}

void SsaIr::Segment::Row::observe(Id id) {
    m_segment.m_observations.append({m_row, id});
}

void SsaIr::Segment::lowerValues(std::span<const QList<int>> feasibleSuccessors, std::span<const Cell> cells,
                                 const std::function<void(int, Row&)>& lowerRow) {
    Q_ASSERT(!uncertain && feasibleSuccessors.size() == size_t(lines.size()) && m_predecessors.isEmpty());
    if (lines.isEmpty()) return;
    for (const auto& cell : cells) m_cells.append(cell);
    m_predecessors.resize(qsizetype(feasibleSuccessors.size()));
    m_predecessors[0].append(-1);

    QList<int> order{0};
    for (qsizetype i = 0; i < order.size(); ++i) {
        const int row = order.at(i);
        for (const int next : feasibleSuccessors[row]) {
            auto& preds = m_predecessors[next];
            if (preds.isEmpty()) order.append(next);
            preds.append(row);
        }
    }

    QList<Id> entry;
    for (int cell = 0; cell < int(cells.size()); ++cell)
        entry.append(add({Op::Entry, cells[cell].type, TokenType::UNKNOWN, -1, cell}));
    QList<Id> outgoing(qsizetype(feasibleSuccessors.size() * cells.size()), invalid);
    const auto state = [&](int row) {
        return std::span(outgoing.data(), size_t(outgoing.size())).subspan(size_t(row) * cells.size(), cells.size());
    };
    // A single predecessor is already available in BFS order. Allocate phi
    // IDs at joins and wire their inputs after lowering, including backedges.
    QList<Id> phis;
    for (const int row : std::as_const(order)) {
        const auto& preds = m_predecessors.at(row);
        auto out = state(row);
        if (preds.size() == 1) {
            if (preds.first() < 0) std::copy(entry.cbegin(), entry.cend(), out.begin());
            else std::ranges::copy(state(preds.first()), out.begin());
        } else {
            for (int cell = 0; cell < int(cells.size()); ++cell) {
                out[cell] = add({Op::Phi, cells[cell].type, TokenType::UNKNOWN, row, cell});
                phis.append(out[cell]);
            }
        }
        Row builder(*this, row, out);
        lowerRow(row, builder);
    }
    for (const Id id : std::as_const(phis)) {
        auto& phi = m_values[id];
        const auto& preds = m_predecessors.at(phi.row);
        phi.first = int(m_inputs.size());
        phi.count = int(preds.size());
        for (const int pred : preds)
            m_inputs.append(pred < 0 ? entry.at(phi.cell) : state(pred)[phi.cell]);
    }
}

QList<bool> SsaIr::Segment::usedValues() const {
    QList<bool> used(size(), false);
    QList<Id> work;
    work.reserve(m_observations.size());
    for (const auto& observation : m_observations) work.append(observation.input);
    while (!work.isEmpty()) {
        const Id id = work.takeLast();
        if (used.at(id)) continue;
        used[id] = true;
        for (const Id input : operands(id)) work.append(input);
    }
    return used;
}

} // namespace execution
