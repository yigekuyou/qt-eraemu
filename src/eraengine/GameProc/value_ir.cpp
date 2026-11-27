/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "value_ir.h"

#include <algorithm>
#include <utility>

namespace execution {

ValueFlow::Id ValueFlow::add(Value node, std::span<const Id> inputs) {
    node.first = int(m_inputs.size());
    node.count = int(inputs.size());
    for (const Id input : inputs) m_inputs.append(input);
    const auto id = int(m_values.size());
    m_values.append(node);
    return id;
}

std::span<const ValueFlow::Id> ValueFlow::operands(Id id) const {
    const auto& node = value(id);
    if (!node.count) return {};
    return {m_inputs.constData() + node.first, size_t(node.count)};
}

ValueFlow::Id ValueFlow::Row::literal(OperandType type, QVariant payload) {
    const int index = int(m_flow.m_literals.size());
    m_flow.m_literals.append(std::move(payload));
    Value value{Op::Literal, type, TokenType::UNKNOWN, m_row};
    value.literal = index;
    return m_flow.add(value);
}

ValueFlow::Id ValueFlow::Row::operation(Op op, OperandType type, std::initializer_list<Id> inputs,
                                         TokenType token) {
    return m_flow.add({op, type, token, m_row}, inputs);
}

ValueFlow::Id ValueFlow::Row::load(OperandType type, eravar::VariableKey storage, std::span<const Id> inputs) {
    Value value{Op::Load, type, TokenType::UNKNOWN, m_row};
    value.storage = storage;
    return m_flow.add(value, inputs);
}

ValueFlow::Id ValueFlow::Row::storeMemory(int cell, eravar::VariableKey storage, std::span<const Id> inputs) {
    Value value{Op::StoreMemory, OperandType::Void, TokenType::UNKNOWN, m_row, cell};
    value.storage = storage;
    return m_cells[cell] = m_flow.add(value, inputs);
}

ValueFlow::Id ValueFlow::Row::define(Op op, int cell, Id input) {
    return m_cells[cell] = m_flow.add({op, m_flow.m_cells.at(cell).type, TokenType::UNKNOWN, m_row, cell}, {&input, 1});
}

ValueFlow::Id ValueFlow::Row::opaque(std::span<const Id> inputs) {
    return m_flow.add({Op::Opaque, OperandType::Void, TokenType::UNKNOWN, m_row}, inputs);
}

void ValueFlow::Row::observe(Id id) {
    m_flow.m_observations.append({m_row, id});
}

ValueFlow ValueFlow::lower(std::span<const QList<int>> successors, std::span<const Cell> cells,
                           const std::function<void(int, Row&)>& lowerRow) {
    ValueFlow flow;
    if (successors.empty()) return flow;
    for (const auto& cell : cells) flow.m_cells.append(cell);
    flow.m_predecessors.resize(qsizetype(successors.size()));
    flow.m_predecessors[0].append(-1);

    QList<int> order{0};
    for (qsizetype i = 0; i < order.size(); ++i) {
        const int row = order.at(i);
        for (const int next : successors[row]) {
            auto& preds = flow.m_predecessors[next];
            if (preds.isEmpty()) order.append(next);
            preds.append(row);
        }
    }

    QList<Id> entry;
    for (int cell = 0; cell < int(cells.size()); ++cell)
        entry.append(flow.add({Op::Entry, cells[cell].type, TokenType::UNKNOWN, -1, cell}));
    QList<Id> outgoing(qsizetype(successors.size() * cells.size()), invalid);
    const auto state = [&](int row) {
        return std::span(outgoing.data(), size_t(outgoing.size())).subspan(size_t(row) * cells.size(), cells.size());
    };
    // A single predecessor is already available in BFS order. Allocate phi
    // IDs at joins and wire their inputs after lowering, including backedges.
    QList<Id> phis;
    for (const int row : std::as_const(order)) {
        const auto& preds = flow.m_predecessors.at(row);
        auto out = state(row);
        if (preds.size() == 1) {
            if (preds.first() < 0) std::copy(entry.cbegin(), entry.cend(), out.begin());
            else std::ranges::copy(state(preds.first()), out.begin());
        } else {
            for (int cell = 0; cell < int(cells.size()); ++cell) {
                out[cell] = flow.add({Op::Phi, cells[cell].type, TokenType::UNKNOWN, row, cell});
                phis.append(out[cell]);
            }
        }
        Row builder(flow, row, out);
        lowerRow(row, builder);
    }
    for (const Id id : std::as_const(phis)) {
        auto& phi = flow.m_values[id];
        const auto& preds = flow.m_predecessors.at(phi.row);
        phi.first = int(flow.m_inputs.size());
        phi.count = int(preds.size());
        for (const int pred : preds)
            flow.m_inputs.append(pred < 0 ? entry.at(phi.cell) : state(pred)[phi.cell]);
    }
    return flow;
}

QList<bool> ValueFlow::usedValues() const {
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
