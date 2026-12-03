// SPDX-License-Identifier: GPL-3.0-or-later
#include "parallel_loop_execution.h"

#include "era_parse_table.h"
#include "program_analysis.h"
#include "variable_storage.h"

#include <QPointer>
#include <QThread>
#include <QtConcurrentRun>
#include <QtNumeric>
#include <algorithm>
#include <limits>
#include <vector>

namespace {
using Access = execution::Variable::AccessKind;
using Instruction = RunnerInstruction;
using Status = ParallelLoopExecution::Status;

constexpr int workBudget = 256 * 1024;
constexpr int codeBudget = 4096;
// Keep enough iterations in each task to amortize dispatch and result collection.
constexpr int minIterationsPerBatch = 128;
constexpr int minBatches = 2;

// All data reachable by a worker. Bindings map (iteration, access site) to a
// snapshot cell. The plan is frozen before launch, without AST or host handles.
enum class Op { Literal, Counter, Load, Store, Add, Subtract, Multiply, Divide, Remainder };
struct Operation { Op op; qint64 operand = 0; };
using Code = std::vector<Operation>;
struct WorkerPlan {
    Code code;
    std::vector<qint64> snapshot;
    std::vector<int> bindings;
    int sites = 0;
    int writes = 0;
    qint64 step = 1;
};
struct Write { int cell; qint64 value; };
using Batch = std::optional<std::vector<Write>>;

std::optional<Op> binaryOp(TokenType op) {
    switch (op) {
    case TokenType::PLUS: return Op::Add;
    case TokenType::MINUS: return Op::Subtract;
    case TokenType::MULTIPLY: return Op::Multiply;
    case TokenType::DIVIDE: return Op::Divide;
    case TokenType::MODULO: return Op::Remainder;
    default: return {};
    }
}

bool calculate(Op op, qint64 lhs, qint64 rhs, qint64& value) {
    switch (op) {
    case Op::Add: return !qAddOverflow(lhs, rhs, &value);
    case Op::Subtract: return !qSubOverflow(lhs, rhs, &value);
    case Op::Multiply: return !qMulOverflow(lhs, rhs, &value);
    case Op::Divide: case Op::Remainder:
        if (rhs == 0) return false;
        if (lhs == std::numeric_limits<qint64>::min() && rhs == -1) {
            value = 0;
            return op == Op::Remainder;
        }
        value = op == Op::Divide ? lhs / rhs : lhs % rhs;
        return true;
    default: return false;
    }
}

template<class Load, class Store>
bool evaluate(const Code& code, qint64 counter, std::vector<qint64>& stack, Load load, Store store) {
    for (const Operation& instruction : code) {
        switch (instruction.op) {
        case Op::Literal: stack.push_back(instruction.operand); break;
        case Op::Counter: stack.push_back(counter); break;
        case Op::Load: stack.push_back(load(int(instruction.operand))); break;
        case Op::Store:
            store(int(instruction.operand), stack.back());
            stack.pop_back();
            break;
        default: {
            const qint64 rhs = stack.back();
            stack.pop_back();
            const qint64 lhs = stack.back();
            if (!calculate(instruction.op, lhs, rhs, stack.back())) return false;
            break;
        }
        }
    }
    return true;
}

Batch runBatch(const WorkerPlan& plan, int begin, int end, qint64 counter) {
    std::vector<Write> writes;
    writes.reserve(size_t(end - begin) * plan.writes);
    std::vector<qint64> stack;
    QHash<int, qint64> overlay;
    for (int i = begin; i < end; ++i) {
        const int* sites = plan.sites ? plan.bindings.data() + size_t(i) * plan.sites : nullptr;
        overlay.clear();
        if (!evaluate(plan.code, counter, stack,
                      [&](int site) { return overlay.value(sites[site], plan.snapshot[sites[site]]); },
                      [&](int site, qint64 value) {
                          overlay.insert(sites[site], value);
                          writes.push_back({sites[site], value});
                      })) return {};
        if (i + 1 < end) counter += plan.step; // The owner validated the entire iteration space.
    }
    return writes;
}

struct Array {
    QString name;
    eravar::ScopeId scope;
    VariableStorage::VariableAccess access;
    bool system;
    bool written = false;
};
struct Site { int array; Code index; bool write; };
struct Cell { int array; int index; int firstIteration; bool written; };

const execution::Variable* variable(const execution::Expr* node) {
    return node && node->isInteger() && !node->markupTemplate && node->kind() == NodeKind::Variable
        ? static_cast<const execution::Variable*>(node) : nullptr;
}

struct Compiler {
    explicit Compiler(VariableStorage& live) : storage(live) {}
    VariableStorage& storage;
    std::vector<Array> arrays;
    std::vector<Site> sites;
    int counterArray = -1;
    int operations = 0;

    int array(const execution::Variable& node, eravar::ScopeId scope) {
        const bool system = node.accessKind == Access::System;
        // This entry only binds ordinary preallocated one-dimensional integer
        // slots and the native scratch registers A/B/C/COUNT.
        if (node.readOnly || node.characterData || (!system &&
            (node.accessKind != Access::GlobalInt1 || node.accessKey.isPrivate()))) return -1;
        const QString name = system ? node.name().toUpper() : storage.storageKeyFor(node.accessKey);
        if (system && name != u"A" && name != u"B" && name != u"C" && name != u"COUNT") return -1;
        if (!system) scope = eravar::kGlobalScope;
        const auto access = storage.resolveReadIdentity(name, scope);
        if (access.kind != node.accessKind || (!system && access.key != node.accessKey)
            || storage.resolvedStorageName(name, scope) != name) return -1;
        const auto it = std::find_if(arrays.begin(), arrays.end(), [&](const Array& item) {
            return item.name == name && item.scope == scope;
        });
        if (it != arrays.end()) return int(it - arrays.begin());
        arrays.push_back({name, scope, access, system});
        return int(arrays.size() - 1);
    }

    bool expression(const execution::Expr* node, eravar::ScopeId scope, Code& code,
                    bool indexOnly = false, int depth = 0) {
        if (!node || !node->isInteger() || node->markupTemplate || depth > 64 || ++operations > codeBudget)
            return false;
        if (indexOnly && node->constantIndex.isInvalid()) return false;
        if (indexOnly && node->constantIndex.isValid()) {
            code.push_back({Op::Literal, node->constantIndex.value});
        } else if (node->kind() == NodeKind::Literal) {
            code.push_back({Op::Literal, static_cast<const execution::Literal&>(*node).intValue()});
        } else if (const auto* ref = variable(node)) {
            const int id = array(*ref, scope);
            if (id < 0 || ref->indices().size() > 1) return false;
            if (id == counterArray) {
                if (!zeroIndex(*ref)) return false;
                code.push_back({Op::Counter});
            } else {
                if (indexOnly || !access(*ref, id, scope, false, code)) return false;
            }
        } else if (node->kind() == NodeKind::BinaryOp) {
            const auto& binary = static_cast<const execution::Binary&>(*node);
            const auto op = binaryOp(binary.op().type());
            if (!op || !expression(binary.left().data(), scope, code, indexOnly, depth + 1)
                || !expression(binary.right().data(), scope, code, indexOnly, depth + 1)) return false;
            code.push_back({*op});
        } else if (node->kind() == NodeKind::UnaryOp) {
            const auto& unary = static_cast<const execution::Unary&>(*node);
            if (unary.op().type() == TokenType::PLUS)
                return expression(unary.operand().data(), scope, code, indexOnly, depth + 1);
            if (unary.op().type() != TokenType::MINUS) return false;
            code.push_back({Op::Literal, 0});
            if (!expression(unary.operand().data(), scope, code, indexOnly, depth + 1)) return false;
            code.push_back({Op::Subtract});
        } else {
            return false;
        }
        return true;
    }

    static bool zeroIndex(const execution::Variable& node) {
        if (node.indices().isEmpty()) return true;
        const auto& index = node.indices().first();
        return node.indices().size() == 1 && index && index->kind() == NodeKind::Literal
            && index->isInteger() && static_cast<const execution::Literal&>(*index).intValue() == 0;
    }

    bool access(const execution::Variable& ref, int arrayId, eravar::ScopeId scope, bool write, Code& code) {
        if (ref.indices().size() > 1 || (write && arrayId == counterArray)) return false;
        Site site{arrayId, {}, write};
        if (ref.indices().isEmpty()) site.index.push_back({Op::Literal, 0});
        else if (!expression(ref.indices().first().data(), scope, site.index, true)) return false;
        code.push_back({write ? Op::Store : Op::Load, qint64(sites.size())});
        arrays[arrayId].written |= write;
        sites.push_back(std::move(site));
        return true;
    }
};

std::optional<qint64> literal(const execution::Expr* expr) {
    if (!expr || !expr->isInteger()) return {};
    if (expr->kind() == NodeKind::Literal) return static_cast<const execution::Literal&>(*expr).intValue();
    if (expr->kind() != NodeKind::UnaryOp) return {};
    const auto& unary = static_cast<const execution::Unary&>(*expr);
    const auto& operand = unary.operand();
    if (!operand || operand->kind() != NodeKind::Literal || !operand->isInteger()) return {};
    const qint64 value = static_cast<const execution::Literal&>(*operand).intValue();
    if (unary.op().type() == TokenType::PLUS) return value;
    qint64 negated;
    if (unary.op().type() == TokenType::MINUS && calculate(Op::Subtract, 0, value, negated)) return negated;
    return {};
}
} // namespace

struct ParallelLoopExecution::Impl {
    QPointer<const EraParseTable> table;
    QPointer<VariableStorage> storage;
    QThread* owner = nullptr;
    quint64 generation = 0;
    std::vector<Array> arrays;
    std::vector<Cell> cells;
    std::shared_ptr<const WorkerPlan> plan;
    qint64 finalCounter = 0;
    std::vector<QFuture<Batch>> batches;
    Status status = Status::Pending;

    static std::span<const qint64> readArray(const VariableStorage& storage, const Array& array) {
        const auto slot = storage.resolveSlot(array.name, {0}, array.scope, OperandType::Int);
        if (slot.access.kind != array.access.kind || slot.access.key != array.access.key
            || storage.resolvedStorageName(array.name, array.scope) != array.name
            || slot.elementType != OperandType::Int || slot.shape.dimension() != 1
            || slot.shape.lengthOf(0) <= 0 || slot.offset != 0)
            return {};
        return slot.integers.first(std::min(slot.integers.size(), size_t(slot.shape.lengthOf(0))));
    }

    static qint64* writableData(VariableStorage& storage, const Array& array) {
        if (array.system) {
            if (array.name == u"A") return storage.m_a.data();
            if (array.name == u"B") return storage.m_b.data();
            if (array.name == u"C") return storage.m_c.data();
            if (array.name == u"COUNT") return storage.m_count.data();
            return nullptr;
        }
        auto it = storage.m_intSlots.find(array.name);
        return it == storage.m_intSlots.end() ? nullptr : it->second.data();
    }
};

ParallelLoopExecution::ParallelLoopExecution(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
ParallelLoopExecution::~ParallelLoopExecution() = default;

std::unique_ptr<ParallelLoopExecution> ParallelLoopExecution::start(
    const EraParseTable& table, VariableStorage& storage, const astanalysis::LineId& opener, QThreadPool* pool) {
    if (table.thread() != QThread::currentThread() || storage.thread() != table.thread()
        || !table.isFinalized() || table.variableStorage() != &storage) return {};
    const auto* program = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    if (!program) return {};
    const auto loops = program->loops.constFind(opener.script);
    if (loops == program->loops.cend()) return {};
    const auto found = loops->constFind(opener.line);
    if (found == loops->cend() || !found->parallelizable() || !found->stableCounter) return {};
    const auto& fact = found.value();
    if (!fact.maxIterations || *fact.maxIterations < minBatches * minIterationsPerBatch) return {};
    const auto* script = table.script(opener.script);
    if (!script || fact.tail.line <= opener.line) return {};
    const auto* ir = script->executableIrAt(opener.line);
    const auto* closing = ir ? ir->instructionAt(fact.tail.line) : nullptr;
    if (!closing) return {};
    const auto& head = *ir->instructionAt(opener.line);
    const auto& tail = *closing;
    const bool repeat = head.runnerInstruction == Instruction::REPEAT && tail.runnerInstruction == Instruction::REND;
    const auto& params = head.argument.params;
    const execution::Variable* counterNode = nullptr;
    std::optional<qint64> start = 0, end, step = 1;
    if (repeat) {
        end = literal(head.condition.data());
    } else if (head.runnerInstruction == Instruction::FOR && tail.runnerInstruction == Instruction::NEXT
               && (params.size() == 3 || params.size() == 4)) {
        counterNode = variable(params.at(0).value.data());
        if (!counterNode || !Compiler::zeroIndex(*counterNode)) return {};
        start = literal(params.at(1).value.data());
        end = literal(params.at(2).value.data());
        if (params.size() == 4) step = literal(params.at(3).value.data());
    } else {
        return {};
    }
    if (!start || !end || !step || step != fact.step || *step == 0) return {};
    const quint64 count = astanalysis::countedIterations(*start, *end, *step);
    if (count > *fact.maxIterations || count > workBudget || count < minBatches * minIterationsPerBatch) return {};
    pool = pool ? pool : QThreadPool::globalInstance();
    const int chunks = std::min(int(count) / minIterationsPerBatch, std::min(pool->maxThreadCount(), 32));
    if (chunks < minBatches) return {};
    // Compute both the last body-entry value and the post-loop counter with
    // checked signed arithmetic. Decline wraparound loops to the serial runner.
    qint64 distance, finalCounter;
    if (qMulOverflow(qint64(count), *step, &distance) || qAddOverflow(*start, distance, &finalCounter)) return {};
    const qint64 last = finalCounter - *step;
    if (!fact.counterRange || std::min(*start, last) < fact.counterRange->min
        || std::max(*start, last) > fact.counterRange->max) return {};

    Compiler compiler(storage);
    if (repeat) {
        execution::Variable countNode(QStringLiteral("COUNT"));
        countNode.accessKind = Access::System;
        compiler.counterArray = compiler.array(countNode, head.scopeId);
    } else {
        compiler.counterArray = compiler.array(*counterNode, head.scopeId);
    }
    if (compiler.counterArray < 0) return {};
    auto plan = std::make_shared<WorkerPlan>();
    plan->step = *step;
    for (int pc = opener.line + 1; pc < fact.tail.line; ++pc) {
        const auto& line = *ir->instructionAt(pc);
        if (line.isError || !line.argument.typeOk) return {};
        if (line.skipDebugExecution || line.kind == LineKind::Null) continue;
        if (line.scopeId != head.scopeId) return {};
        const auto& args = line.arguments;
        if (!line.isInstruction() || line.assignOperator != u"=" || args.size() != 2 || line.assignmentValues.size() > 1)
            return {};
        const auto* target = variable(args.first().value.data());
        const auto* source = line.assignmentValues.isEmpty() ? args.at(1).value.data() : line.assignmentValues.first().data();
        const int arrayId = target ? compiler.array(*target, line.scopeId) : -1;
        if (arrayId < 0 || !compiler.expression(source, line.scopeId, plan->code)
            || !compiler.access(*target, arrayId, line.scopeId, true, plan->code)) return {};
        ++plan->writes;
    }
    plan->sites = int(compiler.sites.size());
    if (plan->writes == 0 || count * (quint64(compiler.operations) + plan->sites + 1) > workBudget) return {};

    auto impl = std::make_unique<Impl>();
    impl->owner = table.thread();
    impl->table = &table;
    impl->storage = &storage;
    impl->generation = table.m_runtimeRefEpoch;
    impl->finalCounter = finalCounter;
    impl->arrays = std::move(compiler.arrays);
    impl->arrays[compiler.counterArray].written = true;
    std::vector<std::span<const qint64>> inputs;
    for (const auto& array : impl->arrays) {
        auto input = Impl::readArray(storage, array);
        if (input.empty()) return {};
        inputs.push_back(input);
    }
    // Cell 0 is the induction cell. The body uses the iteration coordinate
    // directly so the only physical write to that cell is the final counter.
    impl->cells.push_back({compiler.counterArray, 0, -1, true});
    plan->snapshot.push_back(inputs[compiler.counterArray][0]);
    QHash<std::pair<int, int>, int> uniqueCells;
    std::vector<qint64> stack;
    plan->bindings.reserve(size_t(count) * plan->sites);
    qint64 counter = *start;
    for (int i = 0; i < int(count); ++i, counter += *step) {
        for (const Site& site : compiler.sites) {
            stack.clear();
            if (!evaluate(site.index, counter, stack, [](int) { return qint64(0); }, [](int, qint64) {})) return {};
            const qint64 index = stack.back();
            if (index < 0 || quint64(index) >= inputs[site.array].size()) return {};
            const std::pair address{site.array, int(index)};
            auto it = uniqueCells.constFind(address);
            int id;
            if (it == uniqueCells.cend()) {
                id = int(impl->cells.size());
                uniqueCells.insert(address, id);
                impl->cells.push_back({site.array, int(index), i, site.write});
                plan->snapshot.push_back(inputs[site.array][size_t(index)]);
            } else {
                id = it.value();
                auto& cell = impl->cells[id];
                // Recheck the concrete addresses before dispatch. Cross-iteration
                // read/read is allowed; any cross-iteration writer is rejected.
                if (cell.firstIteration != i && (site.write || cell.written)) return {};
                cell.written |= site.write;
            }
            plan->bindings.push_back(id);
        }
    }

    impl->plan = std::move(plan);
    impl->batches.reserve(chunks);
    for (int chunk = 0; chunk < chunks; ++chunk) {
        const int begin = int(count) * chunk / chunks;
        const int finish = int(count) * (chunk + 1) / chunks;
        const qint64 first = *start + *step * begin;
        impl->batches.push_back(QtConcurrent::run(pool, [plan = impl->plan, begin, finish, first] {
            return runBatch(*plan, begin, finish, first);
        }));
    }
    return std::unique_ptr<ParallelLoopExecution>(new ParallelLoopExecution(std::move(impl)));
}

ParallelLoopExecution::Status ParallelLoopExecution::tryCommit() {
    auto& job = *m_impl;
    if (QThread::currentThread() != job.owner) return Status::WrongThread;
    if (job.status != Status::Pending) return job.status;
    for (const auto& batch : job.batches)
        if (!batch.isFinished()) return Status::Pending;

    try {
        // Collect every result before obtaining mutable storage. Each batch is
        // already in iteration and statement order, regardless of finish order.
        std::vector<std::vector<Write>> buffers;
        buffers.reserve(job.batches.size());
        for (auto& batch : job.batches) {
            if (batch.isCanceled() || batch.resultCount() != 1) return job.status = Status::Failed;
            auto result = batch.takeResult();
            if (!result) return job.status = Status::Failed;
            buffers.push_back(std::move(*result));
        }
        if (!job.table || !job.storage || job.table->thread() != job.owner || job.storage->thread() != job.owner
            || !job.table->isFinalized() || job.table->m_runtimeRefEpoch != job.generation
            || job.table->variableStorage() != job.storage.data()) return job.status = Status::Stale;
        auto& storage = *job.storage;
        std::vector<std::span<const qint64>> inputs;
        for (const auto& array : job.arrays) inputs.push_back(Impl::readArray(storage, array));
        for (size_t i = 0; i < job.cells.size(); ++i) {
            const Cell& cell = job.cells[i];
            const auto source = inputs[cell.array];
            if (size_t(cell.index) >= source.size() || source[cell.index] != job.plan->snapshot[i])
                return job.status = Status::Stale;
        }
        std::vector<qint64*> destinations(job.arrays.size(), nullptr);
        for (size_t i = 0; i < job.arrays.size(); ++i) {
            if (!job.arrays[i].written) continue;
            destinations[i] = Impl::writableData(storage, job.arrays[i]);
            if (!destinations[i]) return job.status = Status::Stale;
        }
        // All checks and potential allocations are complete. Plain integer
        // stores cannot report an error or call back into the interpreter.
        const auto store = [&](const Write& write) {
            const Cell& cell = job.cells[write.cell];
            destinations[cell.array][cell.index] = write.value;
        };
        for (const auto& buffer : buffers)
            for (const Write& write : buffer) store(write);
        store({0, job.finalCounter});
        return job.status = Status::Committed;
    } catch (...) {
        return job.status = Status::Failed;
    }
}
