/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ssa_ir.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace execution {

SsaIr::Values::Id SsaIr::Values::add(Value node, std::span<const Id> inputs) {
    node.first = int(m_inputs.size());
    node.count = int(inputs.size());
    for (const Id input : inputs) m_inputs.append(input);
    const auto id = int(m_values.size());
    m_values.append(node);
    return id;
}

std::span<const SsaIr::Values::Id> SsaIr::Values::operands(Id id) const {
    const auto& node = value(id);
    if (!node.count) return {};
    return {m_inputs.constData() + node.first, size_t(node.count)};
}

SsaIr::Values::Id SsaIr::Values::addLiteral(int row, OperandType type, QVariant payload) {
    const int index = int(m_literals.size());
    m_literals.append(std::move(payload));
    Value value{Op::Literal, type, TokenType::UNKNOWN, row};
    value.literal = index;
    return add(value);
}

SsaIr::Segment::Id SsaIr::Segment::Row::literal(OperandType type, QVariant payload) {
    return m_segment.addLiteral(m_row, type, std::move(payload));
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
    return write(cell, m_segment.add(value, inputs));
}

SsaIr::Segment::Id SsaIr::Segment::Row::define(Op op, int cell, Id input) {
    return define(op, cell, {&input, 1});
}

SsaIr::Segment::Id SsaIr::Segment::Row::define(Op op, int cell, std::span<const Id> inputs) {
    return write(cell, m_segment.add({op, m_segment.m_cells.at(cell).type, TokenType::UNKNOWN, m_row, cell}, inputs));
}

SsaIr::Segment::Id SsaIr::Segment::Row::write(int cell, Id definition) {
    auto& state = m_cells[cell];
    if (state.row != m_row) m_writes.append(cell);
    state = {m_row, definition};
    return definition;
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
    for (int slot = 0; slot < int(cells.size()); ++slot) {
        m_cells.append(cells[slot]);
        m_cells.last().sourceSlot = slot;
    }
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

    // Lower only actual operations. Negative incoming references survive only
    // if a committed operand or observation uses the cell before a local write.
    struct Definition { int row; Id id; };
    std::vector<QList<Definition>> definitions(cells.size());
    std::vector<Row::State> state(cells.size());
    QList<int> writes;
    QList<int> linearStart(lines.size(), 0);
    for (int row = 0; row < lines.size(); ++row) {
        const auto& preds = m_predecessors.at(row);
        if (preds.isEmpty()) continue;
        linearStart[row] = row > 0 && preds.size() == 1 && preds.first() == row - 1
            ? linearStart.at(row - 1) : row;
        Row builder(*this, row, state, writes);
        lowerRow(row, builder);
        for (int cell : std::as_const(writes)) definitions[cell].append({row, state[cell].definition});
        writes.clear();
    }

    QList<Id> entries(qsizetype(cells.size()), invalid);
    const auto entry = [&](int cell) {
        auto& id = entries[cell];
        if (id == invalid) id = add({Op::Entry, cells[cell].type, TokenType::UNKNOWN, -1, cell});
        return id;
    };
    const auto key = [](int row, int cell) { return (quint64(cell) << 32) | quint32(row); };
    QHash<quint64, Id> incoming;
    QList<Id> phis;
    QList<int> path;
    // Search an entire consecutive single-predecessor run using its sparse
    // writes. Memoize only run entries, never a per-cell state for every row.
    const auto read = [&](int row, int cell, bool outgoing) {
        const auto& defs = definitions[cell];
        if (defs.isEmpty()) return entry(cell);
        Id id;
        while (true) {
            const int first = linearStart.at(row);
            const auto next = std::ranges::lower_bound(defs, row + int(outgoing), {}, &Definition::row);
            if (next != defs.cbegin() && (next - 1)->row >= first) {
                id = (next - 1)->id;
                break;
            }
            const auto& preds = m_predecessors.at(first);
            if (const auto found = incoming.constFind(key(first, cell)); found != incoming.cend()) {
                id = *found;
                break;
            }
            if (preds.size() > 1) {
                // Publish the provisional ID before visiting backedges.
                id = add({Op::Phi, cells[cell].type, TokenType::UNKNOWN, first, cell});
                phis.append(id);
                incoming.insert(key(first, cell), id);
                break;
            }
            path.append(first);
            row = preds.first();
            if (row < 0) {
                id = entry(cell);
                break;
            }
            outgoing = true;
        }
        for (int passed : std::as_const(path)) incoming.insert(key(passed, cell), id);
        path.clear();
        return id;
    };
    const auto resolve = [&](int row, Id input) { return input < invalid ? read(row, -2 - input, false) : input; };
    const auto operations = size();
    for (Id id = 0; id < operations; ++id) {
        const auto node = value(id);
        for (int i = node.first; i < node.first + node.count; ++i) {
            const Id input = resolve(node.row, m_inputs.at(i));
            m_inputs[i] = input;
        }
    }
    for (auto& observation : m_observations) observation.input = resolve(observation.row, observation.input);
    for (qsizetype i = 0; i < phis.size(); ++i) {
        const Id id = phis.at(i);
        const auto node = value(id);
        const int first = int(m_inputs.size());
        const auto& preds = m_predecessors.at(node.row);
        for (int pred : preds)
            m_inputs.append(pred < 0 ? entry(node.cell) : read(pred, node.cell, true));
        m_values[id].first = first;
        m_values[id].count = int(preds.size());
    }
    if (!phis.isEmpty()) prunePhis({phis.constData(), size_t(phis.size())});
    compactCells();
}

void SsaIr::Segment::prunePhis(std::span<const Id> phis) {
    QList<Id> replacements(size(), invalid);
    const auto resolve = [&](Id id) {
        Id root = id;
        while (replacements.at(root) != invalid) root = replacements.at(root);
        while (id != root) id = std::exchange(replacements[id], root);
        return root;
    };
    QHash<Id, QList<Id>> users;
    for (Id phi : phis) {
        for (Id input : operands(phi)) {
            if (input != phi && value(input).op == Op::Phi) users[input].append(phi);
        }
    }
    QList<Id> work;
    for (Id phi : phis) work.append(phi);
    bool changed = false;
    while (!work.isEmpty()) {
        const Id phi = work.takeLast();
        if (replacements.at(phi) != invalid) continue;
        Id same = invalid;
        for (Id operand : operands(phi)) {
            const Id input = resolve(operand);
            if (input == phi) continue;
            if (same != invalid && same != input) {
                same = invalid;
                break;
            }
            same = input;
        }
        if (same == invalid) continue;
        changed = true;
        replacements[phi] = same;
        auto dependents = users.take(phi);
        work.append(dependents);
        if (value(same).op == Op::Phi) users[same].append(dependents);
    }

    if (!changed) return;

    // Preserve stores for dead-store diagnostics. Retain merge nodes and
    // entries only when a surviving operation or observation uses them.
    const auto isStateInput = [&](Id id) { return value(id).op == Op::Entry || value(id).op == Op::Phi; };
    QList<bool> keep(size(), false);
    const auto markState = [&](Id operand) {
        const Id id = resolve(operand);
        if (isStateInput(id) && !keep.at(id)) {
            keep[id] = true;
            work.append(id);
        }
    };
    for (Id id = 0; id < size(); ++id) {
        if (isStateInput(id)) continue;
        keep[id] = true;
        for (Id input : operands(id)) markState(input);
    }
    for (const auto& observation : std::as_const(m_observations)) markState(observation.input);
    while (!work.isEmpty()) {
        const Id id = work.takeLast();
        for (Id input : operands(id)) markState(input);
    }

    QList<Id> valueIds(size(), invalid);
    Id nextValue = 0;
    for (Id id = 0; id < size(); ++id) {
        if (keep.at(id)) valueIds[id] = nextValue++;
    }
    qsizetype nextInput = 0;
    for (Id id = 0; id < size(); ++id) {
        if (!keep.at(id)) continue;
        auto node = value(id);
        for (int i = node.first; i < node.first + node.count; ++i) {
            const Id input = valueIds.at(resolve(m_inputs.at(i)));
            m_inputs[nextInput++] = input;
        }
        node.first = int(nextInput) - node.count;
        m_values[valueIds.at(id)] = node;
    }
    m_inputs.resize(nextInput);
    m_values.resize(nextValue);
    for (auto& observation : m_observations) observation.input = valueIds.at(resolve(observation.input));
}

void SsaIr::Segment::compactCells() {
    QList<int> cellIds(m_cells.size(), -1);
    for (const auto& node : std::as_const(m_values)) {
        if (node.cell >= 0) cellIds[node.cell] = 0;
    }
    int count = 0;
    for (int slot = 0; slot < cellIds.size(); ++slot) {
        if (cellIds.at(slot) < 0) continue;
        cellIds[slot] = count;
        if (slot != count) m_cells[count] = std::move(m_cells[slot]);
        ++count;
    }
    if (count == m_cells.size()) return;
    m_cells.resize(count);
    for (auto& node : m_values) {
        if (node.cell >= 0) node.cell = cellIds.at(node.cell);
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
