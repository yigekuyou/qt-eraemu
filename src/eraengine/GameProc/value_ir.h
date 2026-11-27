/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_VALUE_IR_H
#define ERAENGINE_GAMEPROC_VALUE_IR_H

#include "ast/expression_lexer.h"
#include "ast/operand_type.h"
#include "ast/name_interner.h"

#include <QList>
#include <QVariant>
#include <functional>
#include <initializer_list>
#include <span>

namespace execution {

// IDs are local to a segment. A cell is a promoted scalar or the shared state
// for effects that have no individual storage model. There is one definition
// per ID, including state versions. Phi operands are paired with predecessor
// rows in the same order. The synthetic entry predecessor has row -1.
class ValueFlow {
public:
    using Id = int;
    static constexpr Id invalid = -1;
    enum class Op : quint8 {
        Entry, Phi, Literal, Unary, Binary, Select, Load, StoreMemory, Store, Opaque, Clobber
    };
    struct Cell {
        OperandType type;
        eravar::VariableKey storage{};
        QVariant initial; // invalid for a value supplied by the caller / runtime
    };
    struct Observation {
        int row;
        Id input;
    };
    struct Value {
        Op op;
        OperandType type;
        TokenType token = TokenType::UNKNOWN;
        int row;
        int cell = -1;
        int first = 0;
        int count = 0;
        int literal = -1;
        eravar::VariableKey storage{};
    };

    class Row {
    public:
        Id current(int cell) const { return m_cells[cell]; }
        Id literal(OperandType, QVariant);
        // Binary preserves operand roles even for short-circuit operators.
        // Select inputs are [condition, true value, false value].
        Id operation(Op, OperandType, std::initializer_list<Id>, TokenType = TokenType::UNKNOWN);
        // Load inputs are [state, subscripts...]. Store inputs are
        // [state, written value, subscripts...]. No subscript means cell zero.
        Id load(OperandType, eravar::VariableKey, std::span<const Id> inputs);
        Id storeMemory(int cell, eravar::VariableKey, std::span<const Id> inputs);
        Id define(Op, int cell, Id input);
        Id opaque(std::span<const Id> inputs);
        void observe(Id);

        // Failed expression lowering may have emitted a prefix. The caller
        // commits row state and observations only on success.
        template<class Lower>
        bool attempt(Lower lower) {
            const auto values = m_flow.m_values.size();
            const auto inputs = m_flow.m_inputs.size();
            const auto literals = m_flow.m_literals.size();
            if (lower()) return true;
            m_flow.m_values.resize(values);
            m_flow.m_inputs.resize(inputs);
            m_flow.m_literals.resize(literals);
            return false;
        }

    private:
        friend class ValueFlow;
        Row(ValueFlow& flow, int row, std::span<Id> cells)
            : m_flow(flow), m_row(row), m_cells(cells) {}
        ValueFlow& m_flow;
        int m_row;
        std::span<Id> m_cells;
    };

    // Successors use segment-relative row indices. Only rows reached from 0
    // are lowered. All predecessor edges are known before any row is lowered.
    static ValueFlow lower(std::span<const QList<int>> successors, std::span<const Cell> cells,
                           const std::function<void(int, Row&)>& lowerRow);

    const Value& value(Id id) const { return m_values.at(id); }
    const QVariant& literal(Id id) const { return m_literals.at(value(id).literal); }
    std::span<const Id> operands(Id) const;
    const QList<int>& predecessors(int row) const { return m_predecessors.at(row); }
    const Cell& cell(int id) const { return m_cells.at(id); }
    const QList<Observation>& observations() const { return m_observations; }
    qsizetype size() const { return m_values.size(); }
    QList<bool> usedValues() const;

private:
    Id add(Value, std::span<const Id> inputs = {});
    QList<Value> m_values;
    QList<Id> m_inputs;
    QList<QVariant> m_literals;
    QList<QList<int>> m_predecessors;
    QList<Cell> m_cells;
    QList<Observation> m_observations;
};

} // namespace execution
#endif
