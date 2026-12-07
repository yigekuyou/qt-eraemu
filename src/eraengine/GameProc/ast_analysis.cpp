/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "ast_analysis.h"

#include "ast/ast_builder.h"
#include "ast/expression_ast.h"
#include "ast/name_pool.h"
#include "ast_optimizer.h"
#include "era_parse_table.h"
#include "game_base_data.h"
#include "load_passes.h"
#include "parse_checks.h"
#include "program_analysis.h"
#include "variable_storage.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QtConcurrentMap>
#include <QtConcurrentRun>
#include <algorithm>

namespace astanalysis {
namespace {

// ---------------------------------------------------------------------------
// 收尾步骤 7（可选）：定义了但从未被调用的函数（对齐 C# 的 FunctionNotCalledWarning）
//
// C# 的做法（ErbLoader.checkScript 后半段）：
//   * 「根」= 事件/系统标签（@EVENT…/@SYSTEM_…，Depth=0）+ 带 #FUNCTION(S) 的标签；
//   * setJumpTo 每解析出一个 CALL/JUMP 的**静态**目标，就把该标签的 Depth 记为
//     根深度 +1，于是从根出发做广度遍历就能得到「可达 = 被调用」的集合；
//   * 只要出现过 CALLFORM 系（名字运行期求值）或 TRYCALLLIST/TRYJUMPLIST，
//     就**整体放弃**这个判定（useCallForm）——名字在运行期才知道，静态没有依据；
//   * 剩下 Depth 仍为 -1 的标签就是「定义了但没被调用」。
//
// 本实现同判据（含 useCallForm 的整体放弃）。默认**关闭**：C#
// `関数が呼び出されなかった警告の扱い` 的默认值就是 IGNORE，eraTW 也显式写了 IGNORE，
// 而且它用了大量 CALLFORM —— 两条都命中，开着也不会有什么输出。
// ---------------------------------------------------------------------------
void checkNotCalledFunctions(const parsecheck::ParseIrView& view, ParseDiagnostics& sink) {
    const auto& scripts = *view.scripts;
    const auto& functions = *view.functions;

    // 1) 收集全部函数标签（含同名重复声明）与「是否是根」
    struct LabelInfo { QList<const LogicalLine*> declLines; bool root = false; bool called = false; };
    QHash<QString, LabelInfo> labels;
    QList<QString> order;
    for (auto script = scripts.constBegin(); script != scripts.constEnd(); ++script) {
        for (const LogicalLine& line : script.value().lines) {
            if (line.kind != LineKind::FunctionLabel) continue;
            const QString key = line.labelName.toUpper();
            auto it = labels.find(key);
            if (it == labels.end()) {
                it = labels.insert(key, LabelInfo{});
                order.append(key);
            }
            it->declLines.append(&line);
            if (const auto decl = functions.constFind(key); decl != functions.constEnd()) {
                if (decl->isEvent || decl->isSystem || decl->isMethod) it->root = true;
            }
        }
    }

    // 2) useCallForm：CALLFORM 系 / TRYCALLLIST 系一旦出现，名字就是运行期求值的，
    //    静态无从判定「没被调用」—— 整体放弃（与 C# 一致）。
    for (auto script = scripts.constBegin(); script != scripts.constEnd(); ++script) {
        for (const LogicalLine& line : script.value().lines) {
            switch (line.runnerInstruction) {
            case RunnerInstruction::StringCall:
            case RunnerInstruction::CALLFORM:
            case RunnerInstruction::CALLFORMF:
            case RunnerInstruction::JUMPFORM:
            case RunnerInstruction::GOTOFORM:
            case RunnerInstruction::TRYCALLLIST:
            case RunnerInstruction::TRYJUMPLIST:
            case RunnerInstruction::GOTOLIST:
                return;
            default:
                break;
            }
        }
    }

    // 3) 调用图：函数体 -> 静态目标（statement 的 CALL/JUMP 与表达式里的用户函数）
    QHash<QString, QSet<QString>> edges;
    for (auto script = scripts.constBegin(); script != scripts.constEnd(); ++script) {
        QString current;
        for (const LogicalLine& line : script.value().lines) {
            if (line.kind == LineKind::FunctionLabel) {
                current = line.labelName.toUpper();
                continue;
            }
            if (current.isEmpty()) continue;
            const auto mark = [&](const QString& target) {
                if (target.isEmpty()) return;
                edges[current].insert(target.toUpper());
            };
            switch (line.runnerInstruction) {
            case RunnerInstruction::CALL:
            case RunnerInstruction::CALLF:
            case RunnerInstruction::JUMP:
                if (!line.arguments.isEmpty()) {
                    QString name = line.arguments.first().raw.trimmed();
                    if (name.startsWith(QLatin1Char('@'))) name.remove(0, 1);
                    if (!name.contains(QLatin1Char('%')) && !name.contains(QLatin1Char('{'))
                        && !name.contains(QLatin1String("[[")))
                        mark(name);
                }
                break;
            default:
                break;
            }
            // 表达式里的用户函数调用（`X = USERFUNC(…)`）同样算「被调用」
            const auto scanAst = [&](const QSharedPointer<ExpressionNode>& ast) {
                if (!ast) return;
                walkExpression(std::as_const(*ast), [&](const ExpressionNode& node) {
                    if (node.kind() != NodeKind::Function) return;
                    const auto& fn = static_cast<const FunctionNode&>(node);
                    if (fn.isUserFunction()) mark(fn.name());
                });
            };
            for (const Operand& op : line.arguments) scanAst(op.ast);
            scanAst(line.condition);
            for (const auto& ast : line.assignmentAsts) scanAst(ast);
        }
    }

    // 4) 从根出发做广度遍历
    QList<QString> queue;
    for (auto it = labels.constBegin(); it != labels.constEnd(); ++it) {
        if (it->root) queue.append(it.key());
    }
    for (int i = 0; i < queue.size(); ++i) {
        const QString key = queue.at(i);
        auto lit = labels.find(key);
        if (lit != labels.end()) {
            if (lit->called) continue;
            lit->called = true;
        }
        for (const QString& next : edges.value(key)) {
            const auto nit = labels.constFind(next);
            if (nit == labels.constEnd() || nit->called) continue;
            queue.append(next);
        }
    }

    // 5) 报「定义了但没被调用」
    for (const QString& key : order) {
        const LabelInfo& info = labels.value(key);
        if (info.called || info.root) continue;
        for (const LogicalLine* line : info.declLines) {
            sink.add(DiagSeverity::Warning, DiagCode::kNotCalled,
                line->position.filename, line->position.lineNumber, line->position.column, 0,
                QCoreApplication::translate("ParseDiagnostics",
                    "函数 @%1 已定义但从未被调用").arg(line->labelName));
        }
    }
}

// Static edges are a priority hint. Dynamic dispatch still resolves through
// the runtime label index, including targets outside the startup closure.
QHash<QString, QSet<int>> startupFragments(const ProgramFacts& facts) {
    QHash<QString, QSet<int>> fragments;
    QList<int> pending;
    QList<bool> visited(facts.functions.size(), false);
    const auto add = [&](int id) {
        if (visited.at(id)) return;
        visited[id] = true;
        pending.append(id);
    };
    for (int root : facts.startupRoots) add(root);
    for (int i = 0; i < pending.size(); ++i) {
        const int id = pending.at(i);
        const auto& label = facts.functions.at(id).label;
        fragments[label.script].insert(label.line);
        const auto callees = facts.beforeWaitCallees.constFind(id);
        if (callees != facts.beforeWaitCallees.cend())
            for (int target : callees.value()) add(target);
    }
    return fragments;
}

GuiAccess instructionGuiAccess(const LogicalLine& line) {
    const auto token = line.instructionToken;
    using Key = InstructionKeyword;
    using Suffix = InstructionSuffix;
    switch (token.keyword) {
    case Key::Print:
        if (token.prefix == InstructionPrefix::Debug) return GuiAccess::None;
        if (token.has(Suffix::WaitInput) && !token.has(Suffix::PrintSingle)) return GuiAccess::Barrier;
        return GuiAccess::Write;
    case Key::PrintData:
        return token.has(Suffix::WaitInput) ? GuiAccess::Barrier : GuiAccess::Write;
    case Key::Html:
        return token.mode<HtmlKind>() == HtmlKind::TagSplit ? GuiAccess::None : GuiAccess::Write;
    case Key::PrintGraphic: case Key::PrintButton: case Key::PrintStatus: case Key::DrawLine:
    case Key::Line: case Key::Font: case Key::Color: case Key::BgImage: case Key::Tooltip:
    case Key::Button: case Key::TextBox: case Key::Extension: case Key::Kana:
    case Key::Call: case Key::Func: case Key::Jump:
        return GuiAccess::Write;
    case Key::Wait: case Key::Input: case Key::Begin: case Key::Quit:
        return GuiAccess::Barrier;
    case Key::Column:
        return token.mode<ColumnKind>() == ColumnKind::Wait || token.has(Suffix::WaitInput)
            ? GuiAccess::Barrier : GuiAccess::Write;
    case Key::Data:
        if (token.prefix == InstructionPrefix::Reset) return GuiAccess::Write;
        break;
    default:
        break;
    }
    using Op = RunnerInstruction;
    switch (line.runnerInstruction) {
    case Op::CALLEVENT: case Op::TRYCALLEVENT: case Op::StringCall:
        return GuiAccess::Write;
    case Op::SAVEGAME: case Op::LOADGAME: case Op::LOADDATA: case Op::THROW: case Op::DOTRAIN:
        return GuiAccess::Barrier;
    default:
        break;
    }
    if (line.is("CLEAR") || line.is("REDRAW") || line.is("NEWLINE") || line.is("REUSELASTLINE")
        || line.is("DOUBLEPRINT") || line.is("BAR") || line.is("BARL") || line.is("ALIGNMENT")
        || line.is("UPCHECK") || line.is("CUPCHECK") || line.is("FORCEKANA")
        || line.is("SKIPDISP") || line.is("NOSKIP") || line.is("ENDNOSKIP"))
        return GuiAccess::Write;
    return GuiAccess::None;
}

constexpr GuiAccess builtinGuiAccess(BuiltinOp op) {
    switch (op) {
    case BuiltinOp::LineIsEmpty: case BuiltinOp::GetLineStr: case BuiltinOp::HtmlGetPrintedStr:
    case BuiltinOp::GetColor: case BuiltinOp::GetBgColor: case BuiltinOp::GetStyle:
    case BuiltinOp::CurrentRedraw: case BuiltinOp::CurrentAlign: case BuiltinOp::GetFont:
    case BuiltinOp::Isskip:
        return GuiAccess::Read;
    case BuiltinOp::HtmlPopPrintingStr: case BuiltinOp::ResetBgColor: case BuiltinOp::Extension:
    case BuiltinOp::MoveTextbox: case BuiltinOp::ResumeTextbox:
    case BuiltinOp::CbgSetG: case BuiltinOp::CbgSetSprite: case BuiltinOp::CbgClear:
    case BuiltinOp::CbgClearButton: case BuiltinOp::CbgRemoveRange: case BuiltinOp::CbgRemoveBmap:
    case BuiltinOp::CbgSetBmapG: case BuiltinOp::CbgSetButtonSprite:
        return GuiAccess::Write;
    default:
        return GuiAccess::None;
    }
}

void insertPrintPositionVariable(ScriptData& script, const QSharedPointer<const VariableNode>& position) {
    for (auto& line : script.lines) {
        if (!line.isInstruction()) continue;
        auto access = instructionGuiAccess(line);
        if (access == GuiAccess::None || access == GuiAccess::Read) {
            const auto* target = !line.assignOperator.isEmpty() && !line.arguments.isEmpty()
                ? line.arguments.first().ast.data() : nullptr;
            detail::forEachExpression(line, [&](const ExpressionNode& root) {
                if (access == GuiAccess::Write) return;
                walkExpression(root, [&](const ExpressionNode& node) {
                    if (access == GuiAccess::Write) return;
                    if (node.kind() == NodeKind::Variable) {
                        const auto& var = static_cast<const VariableNode&>(node);
                        if (var.name().compare(QLatin1String("WINDOW_TITLE"), Qt::CaseInsensitive) == 0)
                            access = &node == target ? GuiAccess::Write : GuiAccess::Read;
                        else if (var.name().compare(QLatin1String("LINECOUNT"), Qt::CaseInsensitive) == 0)
                            access = GuiAccess::Read;
                    } else if (node.kind() == NodeKind::Function) {
                        const auto& fn = static_cast<const FunctionNode&>(node);
                        const auto* spec = fn.builtinSpec();
                        const auto effect = fn.isUserFunction() || !spec ? GuiAccess::Write : builtinGuiAccess(spec->op);
                        if (effect != GuiAccess::None) access = effect;
                    }
                });
            });
        }
        if (access != GuiAccess::None || line.printPositionVariable()) {
            auto& extras = line.ensureExtras();
            extras.guiAccess = access;
            extras.printPosition = access != GuiAccess::None ? position : QSharedPointer<const VariableNode>{};
        }
    }
}

void lowerExecutable(execution::SsaIr& ir, const ScriptData& script, const execution::SsaIr& cfg,
                     execution::ExpressionLowering& expressions, const VariableTable& variables,
                     const QString& title, const execution::SsaIr::HtmlVariants& variants,
                     const QHash<int, LoopFact>& loops, int begin, int end) {
    const auto assignments = optimizeStringAssignments(variables, script, cfg, title, begin, end);
    ir.lowerInstructions(script, &expressions, assignments, variants);
    ir.lowerExecutableValues(script);
    const auto apply = [&](int pc, const LoopFact& fact) {
        if (fact.stableCounter || fact.maxIterations)
            ir.setLoopPolicy(pc, {fact.maxIterations, fact.stableCounter});
    };
    if (loops.size() < end - begin) {
        for (auto loop = loops.cbegin(); loop != loops.cend(); ++loop)
            if (begin <= loop.key() && loop.key() < end) apply(loop.key(), loop.value());
    } else {
        for (int pc = begin; pc < end; ++pc) {
            const auto loop = loops.constFind(pc);
            if (loop != loops.cend()) apply(pc, loop.value());
        }
    }
}

using Phase = EraParseTable::LoadPhase;

// Each action receives only the view it needs. The sink belongs to this run
// and stays out of the views captured by long-lived loadpass providers.
template<class View>
struct DiagnosticPass {
    const char* label;
    std::reference_wrapper<void(View&, ParseDiagnostics&)> run;
    DiagOrigin origin;
    Phase phaseAfter = Phase::Bound;
    bool requiresNotCalledWarning = false;
    // 纯报告 pass：只写诊断 sink，不改脚本行、不定型任何 IR 事实，
    // 因此 EMUERA_LOAD_CHECKS=0 时可整趟跳过（见 runLoad 的门控分支）。
    bool reportOnly = false;
};

constexpr DiagnosticPass<loadpass::LoadContext> bindingPasses[] = {
    {"1/6 全局声明定稿(resolveGlobalDeclarations)", loadpass::resolveGlobalDeclarationsStep,
     DiagOrigin::Pass1, Phase::Loading},
    {"2/6 就地定型(finalizeBindings)", loadpass::finalizeBindings,
     DiagOrigin::Pass2, Phase::Loading},
    {"3/6 参数校验(finalizeValidation)", loadpass::finalizeValidation,
     DiagOrigin::Pass3, Phase::Bound},
};

constexpr DiagnosticPass<const parsecheck::ParseIrView> boundChecks[] = {
    {"4/6 跳转目标解析(resolveStaticTargets)", parsecheck::resolveStaticTargets, DiagOrigin::Pass4},
    {"5/6 结构配对检查(checkStructures)", parsecheck::checkStructures, DiagOrigin::Pass5,
     Phase::Bound, false, true},
    {"6/6 静态值检查(checkStaticValues)", parsecheck::checkStaticValues, DiagOrigin::Pass6,
     Phase::Bound, false, true},
    // pass 7 自带开关且默认关闭，不参与 reportOnly 门控（开启时仍应执行）。
    {"7(可选) 未被调用函数检查(checkNotCalledFunctions)", checkNotCalledFunctions,
     DiagOrigin::Pass7, Phase::Bound, true},
};

}  // namespace

void Input::forEachScript(const std::function<void(const QString&, const ScriptData&)>& visit) const {
    auto names = scripts.keys();
    std::sort(names.begin(), names.end());
    for (const auto& name : names) {
        visit(name, scripts.constFind(name).value());
    }
}

Results Pipeline::run(const Input& input) const {
    Results results;
    for (const auto& pass : m_passes) pass(input, results);
    return results;
}

void Pipeline::runLoad(EraParseTable& table, bool backgroundIr, bool releaseAst) const {
    const Input input{table.m_scripts, table.m_variables, table.m_functions,
                      table.m_variableStorage ? &table.m_variableStorage->variableConfig() : nullptr,
                      table.m_entryPoint, table.m_variableStorage};
    auto& results = table.m_astAnalysisResults;
    results = run(input);

    const auto runPasses = [&](const auto& passes, auto makeView) {
        for (const auto& pass : passes) {
            ParseDiagnostics sink;
            // 门控：pass 7 走它自己的开关；纯报告 pass 在 EMUERA_LOAD_CHECKS=0 时整趟跳过。
            const bool enabled =
                !(pass.requiresNotCalledWarning && !table.m_functionNotCalledWarning)
                && !(pass.reportOnly && !table.m_staticLoadChecks);
            if (enabled) {
                QElapsedTimer timer;
                timer.start();
                qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "开始";
                auto view = makeView();
                pass.run(view, sink);
                table.m_phase = pass.phaseAfter;
                qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "完成:"
                                  << timer.elapsed() << "ms";
            } else {
                qInfo().noquote() << "[parse] 收尾步骤" << pass.label << "被门控跳过（切片置空）";
            }
            // Replace even when gated off, to clear diagnostics from a previous load.
            table.m_diagnostics.replaceOrigin(pass.origin, sink.all());
        }
    };
    runPasses(bindingPasses, [&] { return table.makeLoadContext(); });
    runPasses(boundChecks, [&] { return table.makeIrView(); });

    QElapsedTimer optimizationTimer;
    const bool traceTiming = qEnvironmentVariableIsSet("EMUERA_STARTUP_TIMING");
    if (traceTiming) optimizationTimer.start();
    const auto mark = [&](const char* stage) {
        if (traceTiming)
            qInfo().nospace() << "[game-load] " << stage << ' '
                              << optimizationTimer.nsecsElapsed() / 1000000.0 << " ms";
    };
    struct ScriptWork {
        QString name;
        ScriptData* script;
        QList<LoopCandidate> loops;
        QList<FiniteStringReadFact> finiteReads;
    };
    QList<ScriptWork> scripts;
    scripts.reserve(table.m_scripts.size());
    for (auto it = table.m_scripts.begin(); it != table.m_scripts.end(); ++it)
        scripts.append({it.key(), &it.value(), {}, {}});
    std::sort(scripts.begin(), scripts.end(), [](const auto& a, const auto& b) { return a.name < b.name; });

    QList<ScriptWork*> scheduled;
    if (scripts.size() >= 4 && QThreadPool::globalInstance()->maxThreadCount() > 1) {
        scheduled.reserve(scripts.size());
        for (auto& job : scripts) scheduled.append(&job);
        // Start the expensive scripts early and retain the original order for
        // merging loop candidates and string facts after each barrier.
        std::stable_sort(scheduled.begin(), scheduled.end(), [](const auto* a, const auto* b) {
            return a->script->lines.size() > b->script->lines.size();
        });
    }
    const auto runScripts = [&](const auto& work) {
        if (scheduled.isEmpty()) {
            for (auto& job : scripts) work(job);
        } else {
            QtConcurrent::blockingMap(scheduled, [pool = eravar::currentNamePool(), &work](ScriptWork* job) {
                eravar::NamePoolScope names(pool);
                work(*job);
            });
        }
    };
    // Shared, immutable AST operand. Its name contains a character forbidden
    // in ERB variable names and it has no VariableStorage declaration.
    const QString positionName = QStringLiteral("<PRINT_POSITION>");
    auto position = QSharedPointer<VariableNode>::create(positionName, OperandType::Void);
    position->accessKey = {eravar::kGlobalScope, eravar::internName(positionName)};
    runScripts([&position](ScriptWork& job) {
        optimizeAst(*job.script);
        insertPrintPositionVariable(*job.script, position);
        job.loops = findLoopCandidates(*job.script);
        job.script->ssaIr = execution::SsaIr::lower(*job.script, true);
    });
    LoopCandidates candidates;
    for (auto& job : scripts)
        if (!job.loops.isEmpty()) candidates.insert(job.name, std::move(job.loops));
    mark("ast-cfg");

    auto locals = table.m_globalLocalizationEnabled && table.m_variableStorage
        ? localizeGlobals(input, table.m_scripts) : QList<VariableDecl>{};
    table.m_hasLocalizedGlobals = !locals.isEmpty();
    if (locals.isEmpty()) {
        analyzeProgram(input, candidates, results);
    } else {
        // Generated declarations describe keyed AST accesses and frames only.
        // Keep source-level name lookup and the save schema on the original table.
        auto optimizedVariables = table.m_variables;
        for (const auto& decl : locals) optimizedVariables.add(decl);
        const Input optimized{input.scripts, optimizedVariables, input.functions,
                              input.variableConfig, input.directEntry, input.variableStorage};
        analyzeProgram(optimized, candidates, results);
        table.m_variableStorage->installDynamicPrivateVars(optimizedVariables.declarationsRef());
    }
    mark("program-analysis");
    auto facts = *results.find<ProgramFacts>();
    ParseDiagnostics html;
    reportHtmlTraceProblems(input, facts, html);
    table.m_diagnostics.replaceOrigin(DiagOrigin::HtmlTrace, html.all());
    // Source-based facts and diagnostics are computed before substituting reads.
    // The replacements are visible to final instruction/expression lowering.
    runScripts([&](ScriptWork& job) {
        propagateFixedStrings(input.variables, job.name, *job.script, job.finiteReads);
    });
    // Merge analysis output in source order irrespective of worker completion.
    for (auto& job : scripts)
        facts.finiteStringReads.append(std::move(job.finiteReads));
    mark("string-propagation");
    auto storageContext = table.makeLoadContext();
    loadpass::initializeDeclaredStorage(storageContext);
    // PRINTFORMS consumes the final string value. Parse it after substitutions
    // and before source rows are split between foreground and background IR.
    runScripts([&](ScriptWork& job) {
        auto& script = *job.script;
        for (qsizetype pc = 0; pc < script.lines.size(); ++pc) {
            const auto& line = script.lines.at(pc);
            if (line.instructionToken.keyword != InstructionKeyword::Print || line.isError
                || !line.argument.typeOk || line.skipDebugExecution || line.arguments.isEmpty()
                || !AstBuilder::printInfo(line.instructionToken).forms) continue;
            const auto& source = line.arguments.first().ast;
            if (!source || !source->isString()) continue;
            const auto folded = foldPrintFormsExpression(source, storageContext.storage);
            const auto* literal = dynamic_cast<const LiteralNode*>(folded.data());
            if (!literal || literal->markupTemplate) continue;
            auto prepared = table.prepareConstantPrintForms(line, literal->strValue());
            if (!prepared.ast) continue;
            if (prepared.context)
                prepared.ast = foldPrintFormsExpression(prepared.ast, storageContext.storage);
            if (!releaseAst) script.beforeOptimization.append(line);
            script.lines[pc].ensureExtras().preparedPrintForms = std::move(prepared);
        }
    });
    mark("constant-printforms");
    QHash<QString, execution::SsaIr::HtmlVariants> htmlVariants;
    for (const auto& fact : facts.htmlStrings) {
        if (fact.hasDynamicMarkup) continue;
        auto& variants = htmlVariants[fact.line.script][fact.line.line];
        for (const auto& candidate : fact.candidates)
            variants.append({candidate.text, candidate.operations});
    }
    const auto& variantsByScript = std::as_const(htmlVariants);
    const auto& loopFacts = std::as_const(facts.loops);
    const QString title = table.m_gameBaseData ? table.m_gameBaseData->title() : QString{};
    if (!backgroundIr) {
        runScripts([&](ScriptWork& job) {
            auto& script = *job.script;
            if (releaseAst) script.beforeOptimization = QList<LogicalLine>();
            execution::ExpressionLowering expressions(table.m_variableStorage);
            lowerExecutable(*script.ssaIr, script, *script.ssaIr, expressions, input.variables, title,
                            variantsByScript.value(job.name), loopFacts.value(job.name), 0, script.sourceEnd());
            if (releaseAst) {
                script.keepSourceIndex();
                script.lines = QList<LogicalLine>();
            }
        });
    } else {
        const auto immediate = startupFragments(facts);
        const auto bindings = std::make_shared<const execution::CellBindingSnapshot>(table.m_variableStorage
            ? table.m_variableStorage->snapshotIrBindings() : execution::CellBindingSnapshot{});
        const auto variables = std::make_shared<const VariableTable>(input.variables);
        const auto names = eravar::currentNamePool();
        struct BackgroundFacts {
            execution::SsaIr cfg;
            execution::SsaIr::HtmlVariants variants;
            QHash<int, LoopFact> loops;
        };
        struct DeferredFragment {
            std::shared_ptr<const ScriptData> source;
            std::shared_ptr<const BackgroundFacts> facts;
            const ScriptData* destination;
            int begin;
            int end;
        };
        std::vector<DeferredFragment> deferred;
        qsizetype immediateCount = 0;
        for (const auto& job : scripts) {
            auto& script = *job.script;
            const int size = script.sourceEnd();
            if (size == 0) continue;
            const auto hot = immediate.value(job.name);
            const auto compileFacts = std::make_shared<const BackgroundFacts>(BackgroundFacts{
                std::move(*script.ssaIr), htmlVariants.take(job.name), loopFacts.value(job.name)});
            script.ssaIr.reset();
            script.irSourceRows = size;
            if (releaseAst) {
                script.beforeOptimization = QList<LogicalLine>();
                script.keepSourceIndex();
            }
            std::shared_ptr<const ScriptData> retainedSource;
            execution::ExpressionLowering expressions(*bindings);
            for (int begin = 0, end; begin < size; begin = end) {
                for (end = begin + 1; end < size && script.lines.at(end).kind != LineKind::FunctionLabel; ++end) {}
                auto& destination = script.irFragments[begin];
                if (hot.contains(begin)) {
                    ++immediateCount;
                    auto ir = execution::SsaIr::lower(script, true, begin, end);
                    lowerExecutable(ir, script, compileFacts->cfg, expressions, *variables, title,
                                    compileFacts->variants, compileFacts->loops, begin, end);
                    if (releaseAst)
                        for (int pc = begin; pc < end; ++pc) script.lines[pc] = LogicalLine{};
                    destination.executable = std::move(ir);
                } else {
                    if (!releaseAst) {
                        if (!retainedSource) {
                            auto snapshot = script;
                            snapshot.beforeOptimization.clear();
                            snapshot.irFragments.clear();
                            retainedSource = std::make_shared<const ScriptData>(std::move(snapshot));
                        }
                        deferred.push_back({retainedSource, compileFacts, &script, begin, end});
                        continue;
                    }
                    // Blocks are paired within a function by buildJumpMarkings.
                    // Share its immutable indexes and move only this job's AST rows.
                    auto source = std::make_shared<ScriptData>();
                    source->sourceBegin = begin;
                    source->loopEndLines = script.loopEndLines;
                    source->ifBranches = script.ifBranches;
                    source->catchLines = script.catchLines;
                    source->endCatchLines = script.endCatchLines;
                    source->endFuncLines = script.endFuncLines;
                    source->funcEntries = script.funcEntries;
                    source->lines.reserve(end - begin);
                    for (int pc = begin; pc < end; ++pc)
                        source->lines.append(std::move(script.lines[pc]));
                    deferred.push_back({std::move(source), compileFacts, &script, begin, end});
                }
            }
            if (releaseAst) script.lines = QList<LogicalLine>();
        }
        if (!deferred.empty()) {
            table.m_irWorkers = std::make_unique<QThreadPool>();
            table.m_irWorkers->setMaxThreadCount(qBound(1, QThread::idealThreadCount() / 2, 2));
            // Prefer large fragments so they overlap more of the runtime work.
            std::stable_sort(deferred.begin(), deferred.end(), [](const auto& a, const auto& b) {
                return a.end - a.begin > b.end - b.begin;
            });
            for (auto& job : deferred) {
                job.destination->irFragments.constFind(job.begin)->pending = QtConcurrent::run(table.m_irWorkers.get(),
                    [source = std::move(job.source), facts = std::move(job.facts),
                     begin = job.begin, end = job.end, title, bindings, variables, names](QPromise<execution::SsaIr>& promise) mutable {
                        if (promise.isCanceled()) return;
                        eravar::NamePoolScope scope(names);
                        execution::ExpressionLowering expressions(*bindings);
                        auto ir = execution::SsaIr::lower(*source, true, begin, end);
                        lowerExecutable(ir, *source, facts->cfg, expressions, *variables, title,
                                        facts->variants, facts->loops, begin, end);
                        source.reset();
                        promise.addResult(std::move(ir));
                    });
            }
        }
        if (traceTiming)
            qInfo() << "[parse] immediate IR fragments" << immediateCount
                    << "background IR fragments" << deferred.size();
    }
    table.m_astReleased = releaseAst;
    results.set(std::move(facts));
    mark(backgroundIr ? "startup-ir-ready" : "ir-ready");
}

}  // namespace astanalysis
