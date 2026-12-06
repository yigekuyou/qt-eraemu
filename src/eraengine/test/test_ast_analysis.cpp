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
#include "era_parse_table.h"
#include "execution_engine.h"
#include "ast/expression_evaluator.h"
#include "ast/print_template.h"
#include "script_runner.h"
#include "program_analysis.h"
#include "ssa_ir.h"
#include "command_id.h"
#include "parallel_loop_execution.h"
#include "variable_storage.h"
#include "game_base_data.h"
#include "GameView/graphics_store.h"

#include <QtTest>
#include <QScopeGuard>
#include <QSemaphore>
#include <QThreadPool>
#include <algorithm>
#include <limits>

namespace {

struct ScriptOrder {
    QStringList names;
};

struct LoadFacts {
    qsizetype lineCount = 0;
    QList<int> gotoTargets;
    bool hasTargetFunction = false;
};

void collectScriptOrder(const astanalysis::Input& input, astanalysis::Results& results) {
    ScriptOrder order;
    input.forEachScript([&](const QString& name, const ScriptData&) { order.names.append(name); });
    results.set(std::move(order));
}

void collectLoadFacts(const astanalysis::Input& input, astanalysis::Results& results) {
    const auto* order = results.find<ScriptOrder>();
    if (!order) return;
    LoadFacts facts;
    for (const auto& name : order->names) {
        const auto& lines = input.scripts.constFind(name)->lines;
        facts.lineCount += lines.size();
        for (const auto& line : lines) {
            if (line.is("GOTO")) facts.gotoTargets.append(line.staticGotoLine);
        }
    }
    facts.hasTargetFunction = input.functions.contains(QStringLiteral("TARGET"));
    results.set(std::move(facts));
}

bool loadFixture(EraParseTable& table, const QString& script, const QStringList& source,
                 bool header = false) {
    return table.loadScript(script, table.buildScriptAst(script, source, QString(), header), header);
}

astanalysis::LineId findLine(const EraParseTable& table, const QString& script, QStringView source) {
    if (const auto* data = table.script(script)) {
        for (int i = 0; i < data->lines.size(); ++i) {
            if (data->lines.at(i).raw.trimmed() == source) return {script, i};
        }
    }
    return {script, -1};
}

template<class Fact>
const Fact* findLineFact(const QList<Fact>& facts, const astanalysis::LineId& line, QStringView variable) {
    const auto it = std::find_if(facts.cbegin(), facts.cend(), [&](const Fact& fact) {
        return fact.line == line && fact.variable == variable;
    });
    return it == facts.cend() ? nullptr : &*it;
}

const astanalysis::VariableFacts* findVariable(const astanalysis::ProgramFacts& facts, QStringView name) {
    const auto it = std::find_if(facts.variables.cbegin(), facts.variables.cend(), [&](const auto& var) {
        return var.name == name;
    });
    return it == facts.variables.cend() ? nullptr : &*it;
}

int functionIndex(const astanalysis::ProgramFacts& facts, const astanalysis::LineId& label) {
    const auto it = std::find_if(facts.functions.cbegin(), facts.functions.cend(), [&](const auto& fn) {
        return fn.label == label;
    });
    return it == facts.functions.cend() ? -1 : int(it - facts.functions.cbegin());
}

}  // namespace

class TestAstAnalysis : public QObject {
    Q_OBJECT

private slots:
    void standalonePipeline();
    void loadHookAndResultLifetime();
    void constExpressionWalk();
    void staticJumpAndLiteralBranches();
    void loweredBranchesPreserveTrace();
    void publishesBackgroundIr();
    void releasesCompiledAst_data();
    void releasesCompiledAst();
    void convertsSimpleBranches();
    // 语句命令分派表的双向一致性（command_id.h / instruction_ir.cpp）。
    void commandIdDispatchTable();
    // 空行/注释行的最小 IR：不再复制原文与作用域文本。
    void nullRowsCarryNoSourceText();
    // 常量查表的空表先退：四类常量表各自独立，捷径必须与完整遍历同答案。
    void constLookupEmptyTableGuard();
    // 常量入口的 find() 判据：mayHaveConst / 浮点常量标志 / 数组探查的三源判据。
    void constEntryGuardsSkipLookup();
    void optimizesValidatedExpressions();
    void localizesScratchGlobals();
    void keepsGlobalsWithUnmodeledAccess();
    void callGraph_data();
    void callGraph();
    void dynamicCallGraph();
    void privateDefaultsAndDeadStores();
    void ssaDefinitions();
    void ssaPrintDependencies();
    void ssaImageDependencies();
    void executeImageDependencies();
    void ssaPrunesUntakenEdges();
    void ssaPrunesTrivialPhisAndUnusedCells();
    void exclusiveForBounds();
    void scopedEffectsAndLoopFacts();
    void loopDependence_data();
    void loopDependence();
    void loopAfterCountedBreak();
    void systemArrayLoopBounds_data();
    void systemArrayLoopBounds();
    void runtimeLoopGuards_data();
    void runtimeLoopGuards();
    void parallelLoopCommit_data();
    void parallelLoopCommit();
    void parallelLoopDiscard_data();
    void parallelLoopDiscard();
    void stringVariableUses();
    void fixedStringReads();
    void stringWritesAndJoin();
    void optimizedStringAssignments();
    void htmlStringPaths();
    void htmlFiniteStringAsts();
    void htmlLowersToOperations();
    void htmlBindsLayoutAttributes();
    void htmlStringLoopsAndLimits();
    void htmlTraceDiagnostics();
    void globalDefaultsInStorage();
    void bindsExecutableVariables();
    void directEntryAndConfiguredBounds();
    void dynamicPrivateAllocation();
};

void TestAstAnalysis::standalonePipeline() {
    QHash<QString, ScriptData> scripts;
    scripts[QStringLiteral("Z.ERB")].lines.resize(2);
    scripts[QStringLiteral("A.ERB")].lines.resize(1);
    const VariableTable variables;
    const QHash<QString, UserFunctionDecl> functions;
    const astanalysis::Input input{scripts, variables, functions};

    const astanalysis::Pipeline pipeline{collectScriptOrder, collectLoadFacts};
    const auto first = pipeline.run(input);
    QVERIFY(first.find<ScriptOrder>());
    QCOMPARE(first.find<ScriptOrder>()->names, (QStringList{QStringLiteral("A.ERB"), QStringLiteral("Z.ERB")}));
    QVERIFY(first.find<LoadFacts>());
    QCOMPARE(first.find<LoadFacts>()->lineCount, 3);

    const astanalysis::Pipeline reverse{collectLoadFacts, collectScriptOrder};
    QVERIFY(!reverse.run(input).find<LoadFacts>());
    QVERIFY(!astanalysis::Pipeline{}.run(input).find<ScriptOrder>());

    scripts.clear();
    const auto second = pipeline.run(input);
    QVERIFY(second.find<LoadFacts>());
    QCOMPARE(second.find<LoadFacts>()->lineCount, 0);
    QCOMPARE(first.find<LoadFacts>()->lineCount, 3);
}

void TestAstAnalysis::loadHookAndResultLifetime() {
    EraParseTable table(nullptr);
    table.setAstAnalysisPipeline({collectScriptOrder, collectLoadFacts});
    const QString main = QStringLiteral("MAIN.ERB");
    const QString other = QStringLiteral("OTHER.ERB");
    const QStringList source{QStringLiteral("@MAIN"), QStringLiteral("GOTO DONE"), QStringLiteral("$DONE")};
    QVERIFY(table.loadScript(main, table.buildScriptAst(main, source)));
    QVERIFY(table.loadScript(other, table.buildScriptAst(other, QStringList{QStringLiteral("@TARGET")})));
    QVERIFY(!table.astAnalysisResults().find<LoadFacts>());

    table.markLoadComplete();
    QVERIFY(table.isFinalized());
    auto facts = table.astAnalysisResults().find<LoadFacts>();
    QVERIFY(facts);
    QCOMPARE(facts->lineCount, 4);
    QVERIFY(facts->hasTargetFunction);
    QCOMPARE(facts->gotoTargets, QList<int>{LogicalLine::kUnboundGoto});
    QCOMPARE(table.scripts().constFind(main)->lines.at(1).staticGotoLine, 2);

    table.markLoadComplete();
    QCOMPARE(table.astAnalysisResults().find<LoadFacts>(), facts);

    QVERIFY(table.beginIncrementalLoad());
    QVERIFY(!table.astAnalysisResults().find<LoadFacts>());
    QVERIFY(table.loadScript(other, QList<LogicalLine>{}));
    table.markLoadComplete();
    facts = table.astAnalysisResults().find<LoadFacts>();
    QVERIFY(facts);
    QCOMPARE(facts->lineCount, 3);
    QVERIFY(!facts->hasTargetFunction);
    table.clear();
    QVERIFY(!table.astAnalysisResults().find<LoadFacts>());
}

void TestAstAnalysis::constExpressionWalk() {
    auto indexed = QSharedPointer<VariableNode>::create(QStringLiteral("ARRAY"));
    indexed->addIndex(QSharedPointer<VariableNode>::create(QStringLiteral("INDEX")));
    StrFormPart part = StrFormPart::makeExpr(indexed);
    part.width = QSharedPointer<VariableNode>::create(QStringLiteral("WIDTH"));
    const StrFormNode expression({part});
    QList<NodeKind> nodes;
    QStringList names;
    walkExpression(expression, [&](const ExpressionNode& node) {
        nodes.append(node.kind());
        if (node.kind() == NodeKind::Variable) {
            names.append(static_cast<const VariableNode&>(node).name());
        }
    });
    QCOMPARE(nodes, (QList<NodeKind>{NodeKind::StrForm, NodeKind::Variable, NodeKind::Variable, NodeKind::Variable}));
    QCOMPARE(names, (QStringList{QStringLiteral("ARRAY"), QStringLiteral("INDEX"), QStringLiteral("WIDTH")}));
}

void TestAstAnalysis::staticJumpAndLiteralBranches() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("FLOW.ERB");
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE",
        "GOTO RUN",
        "PRINTL skipped by GOTO",
        "$RUN",
        "IF 0",
        "PRINTL skipped by IF",
        "ELSEIF 1",
        "PRINTL kept by ELSEIF",
        "ELSE",
        "PRINTL skipped by ELSE",
        "ENDIF",
        "SELECTCASE 2",
        "CASE 1",
        "PRINTL skipped by CASE",
        "CASE 2",
        "PRINTL kept by CASE",
        "CASEELSE",
        "PRINTL skipped by CASEELSE",
        "ENDSELECT",
        "RETURN",
        "PRINTL skipped by RETURN",
    }));
    QVERIFY(!table.astAnalysisResults().find<astanalysis::ProgramFacts>());
    table.markLoadComplete();
    QVERIFY(table.isFinalized());
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    const auto jump = findLine(table, script, u"GOTO RUN");
    const auto target = findLine(table, script, u"$RUN");
    QVERIFY(jump.line >= 0 && target.line >= 0);
    QCOMPARE(table.script(script)->lines.at(jump.line).staticGotoLine, target.line);
    for (const QStringView source : {u"PRINTL skipped by GOTO", u"PRINTL skipped by IF",
                                    u"PRINTL skipped by ELSE", u"PRINTL skipped by CASE",
                                    u"PRINTL skipped by CASEELSE", u"PRINTL skipped by RETURN"}) {
        const auto line = findLine(table, script, source);
        QVERIFY2(line.line >= 0 && facts->unreachable.contains(line), qPrintable(source.toString()));
    }
    for (const QStringView source : {u"PRINTL kept by ELSEIF", u"PRINTL kept by CASE", u"RETURN"}) {
        const auto line = findLine(table, script, source);
        QVERIFY2(line.line >= 0 && !facts->unreachable.contains(line), qPrintable(source.toString()));
    }

    const int title = functionIndex(*facts, findLine(table, script, u"@SYSTEM_TITLE"));
    QVERIFY(title >= 0);
    const auto& fn = facts->functions.at(title);
    QVERIFY(fn.reachableInstructions > 0);
    QVERIFY(fn.reachableInstructions < fn.instructionCount);
}

void TestAstAnalysis::loweredBranchesPreserveTrace() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(100);

    const QString script = QStringLiteral("LOWERING.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "LOCAL:0 = 0", "IF 0", "THROW bad IF", "ELSEIF 0", "THROW bad ELSEIF",
        "ELSEIF ++LOCAL:0 == 2", "THROW bad dynamic branch", "ELSEIF 1", "LOCAL:0 += 20",
        "ELSEIF ++LOCAL:0 == 22", "THROW bad later branch", "ENDIF",
        "SIF 0", "; comment before SIF target", "THROW bad SIF", "RETURN LOCAL:0",
    }));
    const int head = findLine(table, script, u"IF 0").line;
    const int probe = findLine(table, script, u"ELSEIF ++LOCAL:0 == 2").line;
    const int body = findLine(table, script, u"LOCAL:0 += 20").line;
    const int sif = findLine(table, script, u"SIF 0").line;
    QVERIFY(head >= 0 && probe >= 0 && body >= 0 && sif >= 0);

    QList<int> executed;
    QList<int> positions;
    connect(&runner, &ScriptRunner::instructionExecuted, this,
            [&](const QString&, int pc) { executed.append(pc); });
    connect(&table, &EraParseTable::positionChanged, this,
            [&](const QString&, int pc) { positions.append(pc); });
    const auto run = [&] {
        table.setEntryPoint(QStringLiteral("MAIN"));
        executed.clear();
        positions.clear();
        return runner.runToCompletion();
    };

    QCOMPARE(run(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(21));
    const auto before = executed;
    const auto positionsBefore = positions;
    const auto& generic = table.script(script)->ir();
    QCOMPARE(generic.arms(generic.exit(head)).size(), size_t(4));
    QCOMPARE(generic.exit(head).test, execution::Test::Evaluate);

    table.markLoadComplete();
    const auto& lowered = table.script(script)->ir();
    const auto& exit = lowered.exit(head);
    QCOMPARE(exit.test, execution::Test::Never);
    QCOMPARE(exit.target, body);
    QCOMPARE(lowered.arms(exit).size(), size_t(1));
    QCOMPARE(lowered.arms(exit).front().source, probe);
    QCOMPARE(lowered.exit(sif).test, execution::Test::Never);

    QCOMPARE(run(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(21));
    QCOMPARE(executed, before);
    QCOMPARE(positions, positionsBefore);
}

void TestAstAnalysis::publishesBackgroundIr() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);

    const QString title = QStringLiteral("TITLE.ERB");
    const QString helper = QStringLiteral("HELPER.ERB");
    const QString cold = QStringLiteral("COLD.ERB");
    const QString unused = QStringLiteral("UNUSED.ERB");
    QVERIFY(loadFixture(table, title, {"@SYSTEM_TITLE", "CALL HELPER", "WAIT", "CALL SAME_FILE", "QUIT",
                                       "@SAME_FILE", "RETURN 41"}));
    QVERIFY(loadFixture(table, helper, {"@HELPER", "CALLFORM BACKGROUND_{FLAG:1}", "RETURN RESULT:0"}));
    QVERIFY(loadFixture(table, cold, {"@BACKGROUND_7", "RETURN FLAG:0 + 3"}));
    QVERIFY(loadFixture(table, unused, {"@UNUSED", "RETURN 99"}));
    table.setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
    table.markLoadComplete(EraParseTable::IrLoadMode::Background);

    const auto& titleFragments = table.script(title)->irFragments;
    const auto coldFragmentIt = table.script(cold)->irFragments.constFind(0);
    const auto& coldFragment = coldFragmentIt.value();
    QVERIFY(table.executableIrReady(title, 1));
    QVERIFY(table.executableIrReady(helper, 1));
    QVERIFY(titleFragments.constFind(0)->executable.has_value());
    QVERIFY(titleFragments.constFind(5)->pending.isValid());
    QVERIFY(coldFragment.pending.isValid());
    QVERIFY(table.script(unused)->irFragments.constFind(0)->pending.isValid());
    QVERIFY(!table.executableIrReady(title, 7));
    QVERIFY(!table.executableIrReady(QStringLiteral("MISSING.ERB"), 0));
    // A position/AST query does not consume the scheduled IR.
    QVERIFY(table.lineAt(cold, 0));
    QVERIFY(!coldFragment.executable.has_value());
    // Resolve a dynamic cross-file target in the runner. The pending IR must
    // publish once and read the current values, with original source PCs.
    storage.setFlag(0, 8);
    storage.setFlag(1, 7);
    QCOMPARE(runner.runToCompletion(), ExecState::WaitInput);
    QCOMPARE(storage.getResult(0), qint64(11));
    QVERIFY(coldFragment.executable.has_value());
    QVERIFY(!coldFragment.pending.isValid());
    QVERIFY(!titleFragments.constFind(5)->executable.has_value());
    QVERIFY(table.executableIrReady(cold, 1));
    const auto* instruction = table.instructionAt(cold, 1);
    QVERIFY(instruction && instruction->is("RETURN"));
    QCOMPARE(table.instructionAt(cold, 1), instruction);

    state.setExecState(ExecState::Continue);
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(41));
    QVERIFY(titleFragments.constFind(5)->executable.has_value());

    const auto* titleIr = table.script(title)->executableIrAt(0);
    QVERIFY(!titleIr->instructionAt(5));
    const auto* sameFileIr = table.script(title)->executableIrAt(6);
    QVERIFY(sameFileIr != titleIr);
    QVERIFY(sameFileIr->instructionAt(6)->is("RETURN"));
    QVERIFY(!sameFileIr->instructionAt(0));

    // Retire a generation with an unconsumed future and replace that source.
    QVERIFY(table.beginIncrementalLoad());
    QVERIFY(loadFixture(table, unused, {"@UNUSED", "RETURN 27"}));
    table.markLoadComplete(EraParseTable::IrLoadMode::Background);
    table.setEntryPoint(QStringLiteral("UNUSED"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(27));
    table.clear();
    QVERIFY(!table.executableIrReady(unused, 0));
}

void TestAstAnalysis::releasesCompiledAst_data() {
    QTest::addColumn<bool>("background");
    QTest::newRow("eager") << false;
    QTest::newRow("background") << true;
}

void TestAstAnalysis::releasesCompiledAst() {
    QFETCH(bool, background);
    using Mode = EraParseTable::IrLoadMode;
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("AST.ERB");
    QVERIFY(loadFixture(table, script, {"@SYSTEM_TITLE", "RETURN 19", "@COLD", "PRINTL cold", "RETURN 27"}));
    QWeakPointer<ExpressionNode> title = table.lineAt(script, 1)->arguments.first().ast;
    QWeakPointer<ExpressionNode> cold = table.lineAt(script, 4)->arguments.first().ast;
    QVERIFY(!title.isNull());
    QVERIFY(!cold.isNull());
    table.setEntryPoint(QStringLiteral("SYSTEM_TITLE"));
    table.markLoadComplete(background ? Mode::Background : Mode::Eager, EraParseTable::AstRetention::Release);

    const auto* data = table.script(script);
    QVERIFY(title.isNull());
    QVERIFY(data->lines.isEmpty());
    QVERIFY(data->beforeOptimization.isEmpty());
    QVERIFY(!table.lineAt(script, 1));
    QCOMPARE(table.scriptLineCount(script), 5);
    QCOMPARE(table.labelNameAt(script, 2), QStringLiteral("COLD"));
    QCOMPARE(table.instructionAt(script, 1)->position.lineNumber, 2);
    if (background) {
        const auto it = data->irFragments.constFind(2);
        QVERIFY(it != data->irFragments.cend());
        const auto& fragment = it.value();
        QVERIFY(!fragment.executable.has_value());
        QVERIFY(fragment.pending.isValid());
        auto finished = fragment.pending;
        finished.waitForFinished();
        // The worker must drop the AST even if this function is never called.
        QVERIFY(!fragment.executable.has_value());
        QVERIFY(table.executableIrReady(script, 3));
    }
    QVERIFY(cold.isNull());
    const auto* print = table.instructionAt(script, 3);
    QVERIFY(print && print->is("PRINTL"));
    QVERIFY(!print->printPosition.isNull());
    QVERIFY(table.instructionAt(script, 4)->is("RETURN"));
    QCOMPARE(table.instructionAt(script, 3)->position.lineNumber, 4);
}

void TestAstAnalysis::convertsSimpleBranches() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);

    const QString script = QStringLiteral("PREDICATION.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "LOCAL:0 = 0", "LOCAL:1 = 0", "LOCAL:3 = 0",
        "IF ++LOCAL:0", "LOCAL:2 = 20 + 1", "ELSE", "LOCAL:2 = -5", "ENDIF",
        "IF ++LOCAL:0 == 1", "LOCAL:2 = 33", "ELSE", "LOCAL:2 = LOCAL:2", "ENDIF",
        "IF ++LOCAL:1", "ELSE", "ENDIF",
        "IF LOCAL:0 == 2", "LOCAL:4 = 88", "ELSE", "LOCAL:4 = 99", "ENDIF",
        "IF LOCAL:0 == 1", "LOCAL:5 = 77", "ELSE", "LOCAL:5 = 44", "ENDIF",
        "LOCAL:6 = (++LOCAL:1 == 2) ? 7 # -9",
        "LOCAL:9 = 0", "LOCAL:7 = 1 ? ++LOCAL:3 # 1 / LOCAL:9",
        "LOCAL:8 = LOCAL:0 ? 5 # 1 / LOCAL:9",
        "RETURN LOCAL:2, LOCAL:0, LOCAL:1, LOCAL:3, LOCAL:4, LOCAL:5, LOCAL:6, LOCAL:7, LOCAL:8",
        "@REJECT", "IF LOCAL:0", "LOCAL:(++LOCAL:1) = 1", "ELSE", "LOCAL:(++LOCAL:1) = 2", "ENDIF",
        "IF LOCAL:1", "LOCAL:2 = 1", "ELSE", "LOCAL:3 = 2", "ENDIF", "RETURN",
        "@FAILURE", "LOCAL:1 = 10", "LOCAL:9 = 0", "IF 1 / LOCAL:9",
        "LOCAL:1 = 21", "ELSE", "LOCAL:1 = 22", "ENDIF", "RETURN",
        "@SCOPED", "#DIM DYNAMIC TEMP_CHOICE", "IF PICK()",
        "TEMP_CHOICE = 13", "ELSE", "TEMP_CHOICE = 17", "ENDIF", "RETURN TEMP_CHOICE",
        "@PICK", "#FUNCTION", "RETURNF 1",
    }));
    const auto row = [&](QStringView raw) { return findLine(table, script, raw).line; };
    const auto plan = [&](QStringView raw) {
        const auto& ir = table.script(script)->ir();
        return ir.ifConversion(ir.exit(row(raw)));
    };
    QVERIFY(!plan(u"IF ++LOCAL:0"));
    table.markLoadComplete();
    const auto* melded = plan(u"IF ++LOCAL:0");
    QVERIFY(melded && melded->hasStore());
    QCOMPARE(melded->source[true], row(u"LOCAL:2 = 20 + 1"));
    QCOMPARE(melded->values[true], qint64(21));
    QCOMPARE(melded->values[false], qint64(-5));
    const auto* empty = plan(u"IF ++LOCAL:1");
    QVERIFY(empty && !empty->hasStore());
    QCOMPARE(empty->continuation, row(u"IF LOCAL:0 == 2"));
    QVERIFY(plan(u"IF LOCAL:0 == 1"));
    QVERIFY(!plan(u"IF ++LOCAL:0 == 1"));
    QVERIFY(!plan(u"IF LOCAL:0"));
    QVERIFY(!plan(u"IF LOCAL:1"));
    QVERIFY(plan(u"IF 1 / LOCAL:9"));

    const QList<qint64> expected{21, 2, 2, 1, 88, 44, 7, 1, 5};
    const auto results = [&] {
        QList<qint64> values;
        for (int i = 0; i < expected.size(); ++i) values.append(storage.getResult(i));
        return values;
    };
    table.setEntryPoint(QStringLiteral("MAIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(results(), expected);

    // The observers force the original dispatch and preserve the source PCs.
    QList<int> executed, positions;
    const auto executedConnection = connect(&runner, &ScriptRunner::instructionExecuted, this,
        [&](const QString&, int pc) { executed.append(pc); });
    const auto positionConnection = connect(&table, &EraParseTable::positionChanged, this,
        [&](const QString&, int pc) { positions.append(pc); });
    table.setEntryPoint(QStringLiteral("MAIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(results(), expected);
    for (const auto& trace : {executed, positions}) {
        QVERIFY(trace.contains(row(u"LOCAL:2 = 20 + 1")));
        QVERIFY(trace.contains(row(u"LOCAL:5 = 44")));
        QVERIFY(!trace.contains(row(u"LOCAL:2 = -5")));
        QVERIFY(!trace.contains(row(u"LOCAL:5 = 77")));
    }
    disconnect(executedConnection);
    disconnect(positionConnection);

    table.setEntryPoint(QStringLiteral("MAIN"));
    table.setPosition(script, row(u"IF LOCAL:0 == 2"), false);
    storage.setLocalInt(0, 2);
    storage.setLocalInt(4, 0);
    state.setExecState(ExecState::Continue);
    QCOMPARE(runner.runSlice(1, 1000), ExecState::Continue);
    QCOMPARE(table.currentLine(), row(u"LOCAL:4 = 88"));
    QCOMPARE(storage.getLocalInt(4), qint64(0));
    table.setPosition(script, row(u"IF LOCAL:0 == 2"), false);
    QCOMPARE(runner.runSlice(3, 1000), ExecState::Continue);
    QCOMPARE(table.currentLine(), row(u"IF LOCAL:0 == 1"));
    QCOMPARE(storage.getLocalInt(4), qint64(88));

    table.setEntryPoint(QStringLiteral("FAILURE"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QCOMPARE(storage.getLocalInt(1), qint64(10));

    QVERIFY(plan(u"IF PICK()"));
    table.setEntryPoint(QStringLiteral("SCOPED"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(13));

    QVERIFY(table.beginIncrementalLoad());
    QVERIFY(!plan(u"IF ++LOCAL:0"));
    table.markLoadComplete();
    QVERIFY(plan(u"IF ++LOCAL:0"));
}

void TestAstAnalysis::commandIdDispatchTable() {
    // 反向表（id -> 原文）与分派用的前向哈希必须互逆：
    //   * 加了 id 忘了名字 / 两个 id 抢同一个名字 → 这里失败
    //   （-Wswitch 只保证前者编译期不漏，重名与顺序漂移要靠运行期核对）；
    //   * ExecutionEngine 的每条指令分派都用这个 id，见 command_id.h 的契约说明。
    QVERIFY(execution::bareCommandName(execution::BareCommand::Other) == nullptr);
    QVERIFY(execution::bareCommandName(execution::BareCommand::Count) == nullptr);
    QSet<QString> seen;
    for (int i = 1; i < static_cast<int>(execution::BareCommand::Count); ++i) {
        const auto id = static_cast<execution::BareCommand>(i);
        const char* raw = execution::bareCommandName(id);
        QVERIFY2(raw != nullptr, QByteArray::number(i));
        const QString name = QString::fromUtf8(raw);
        QVERIFY2(!seen.contains(name), qPrintable(name));
        seen.insert(name);
        QCOMPARE(execution::bareCommandOf(name), id);
    }
    // 未登记的名字（用户函数、扩展命令、空名）一律 Other，不会误命中内部分派。
    QCOMPARE(execution::bareCommandOf(QStringLiteral("GET_WEAPON_MATERIAL_NEEDS")),
             execution::BareCommand::Other);
    QCOMPARE(execution::bareCommandOf(QString()), execution::BareCommand::Other);
    // 与原 `name == "字面量"` 一致：大小写敏感。
    QCOMPARE(execution::bareCommandOf(QStringLiteral("addchara")), execution::BareCommand::Other);
}

void TestAstAnalysis::nullRowsCarryNoSourceText() {
    // 空行/注释行的最小 IR 只保留位置与行类别：原文、命令名、作用域文本都不再复制，
    // 否则「释放 AST」之后每个注释行仍占着一份文本。
    LogicalLine blank;
    blank.kind = LineKind::Null;
    blank.position = ScriptPosition(QStringLiteral("NULLROW.ERB"), 7, 3);
    blank.raw = QStringLiteral("   // 这是注释");
    blank.functionName = QStringLiteral("SHOULD_NOT_APPEAR");
    blank.ownerFunction = QStringLiteral("@SHOULD_NOT_APPEAR");
    blank.scopeKey = QStringLiteral("SHOULD_NOT_APPEAR");
    blank.labelName = QStringLiteral("SHOULD_NOT_APPEAR");
    const auto shell = execution::Instruction::lowerShell(blank);
    QVERIFY(!shell.isInstruction());
    QCOMPARE(shell.kind, LineKind::Null);
    QCOMPARE(shell.position.filename, QStringLiteral("NULLROW.ERB"));
    QCOMPARE(shell.position.lineNumber, 7);
    QVERIFY(shell.raw.isEmpty());
    QVERIFY(shell.functionName.isEmpty());
    QVERIFY(shell.ownerFunction.isEmpty());
    QVERIFY(shell.scopeKey.isEmpty());
    QVERIFY(shell.labelName.isEmpty());
    // 标签行仍要留下名字：stepOnce 按 labelName 取函数声明做自然返回。
    LogicalLine label;
    label.kind = LineKind::FunctionLabel;
    label.labelName = QStringLiteral("@MAIN");
    label.raw = QStringLiteral("@MAIN");
    const auto lowered = execution::Instruction::lower(label);
    QCOMPARE(lowered.labelName, QStringLiteral("@MAIN"));
    QCOMPARE(lowered.kind, LineKind::FunctionLabel);
}


void TestAstAnalysis::constLookupEmptyTableGuard() {
    // 常量按 `#DIM CONST` 的类型分登在四张表里（m_constInt / m_constStr /
    // m_constArray / m_constStrArray）。VariableTable::findScopedConst 在**该类别
    // 的表为空**时直接返回 nullptr（空表先退）—— 这条捷径不是微优化：每次变量读
    // 都要走完整条回查（shadowedByVariable 即又一次 find、nk(name)、
    // scope.toUpper() 的临时串、m_localScopeByUpper、nk(owner)、外层+内层哈希）。
    // 实测一次 bench_script_flow：标量侧 constantValue 调 6 400 000 次 × 两张表
    // ≈ 12 800 000 条链，全部落在空表上（数组侧那 8 000 048 次**不进**本函数，
    // 它在 resolveNamedArraySize 开头先 find()，见下面的 constEntryGuardsSkipLookup）。
    // 捷径必须与完整遍历给出**同一个答案**，两个方向都在这里钉住。
    VariableTable empty;
    qint64 iv = 12345;
    QString sv = QStringLiteral("untouched");
    QVERIFY(!empty.constInt(QStringLiteral("MISSING"), iv));
    QVERIFY(iv == 12345);
    QVERIFY(!empty.constStr(QStringLiteral("MISSING"), sv));
    QVERIFY(sv == QStringLiteral("untouched"));
    QVERIFY(!empty.constArrayAt(QStringLiteral("MISSING"), 0, iv));
    QVERIFY(!empty.constStrArrayAt(QStringLiteral("MISSING"), 0, sv));
    // 带私有作用域同样是空表。
    QVERIFY(!empty.constInt(QStringLiteral("MISSING"), iv, QStringLiteral("HOLDER")));

    // 某一类别一旦有条目，该类别立刻读得到；**其它类别仍是空表**。
    // 若把早退做成整张表一个开关，这一条就退化成「有任一常量时四类全遍历」。
    empty.setConstInt(QStringLiteral("HAS_INT"), 77);
    QVERIFY(empty.constInt(QStringLiteral("HAS_INT"), iv));
    QVERIFY(iv == 77);
    QVERIFY(!empty.constStr(QStringLiteral("HAS_INT"), sv));
    QVERIFY(!empty.constArrayAt(QStringLiteral("HAS_INT"), 0, iv));
    QVERIFY(!empty.constStrArrayAt(QStringLiteral("HAS_INT"), 0, sv));

    const QList<qint64> ints{1, 2, 3};
    empty.setConstArray(QStringLiteral("HAS_ARR"), ints, QStringLiteral("HOLDER"));
    QVERIFY(empty.constArrayAt(QStringLiteral("HAS_ARR"), 1, iv, QStringLiteral("HOLDER")));
    QVERIFY(iv == 2);
    // 私有常量只对它的段可见。
    QVERIFY(!empty.constArrayAt(QStringLiteral("HAS_ARR"), 1, iv, QStringLiteral("OTHER")));

    const QStringList strs{QStringLiteral("a"), QStringLiteral("b")};
    empty.setConstStrArray(QStringLiteral("HAS_STRS"), strs);
    QVERIFY(empty.constStrArrayAt(QStringLiteral("HAS_STRS"), 1, sv));
    QVERIFY(sv == QStringLiteral("b"));
    QVERIFY(!empty.constArrayAt(QStringLiteral("HAS_STRS"), 1, iv));
}

void TestAstAnalysis::constEntryGuardsSkipLookup() {
    // 常量入口的按名 find() 判据。两个 provider 入口在 readConst 里对**每次变量读**
    // 都跑（实测一次 bench_script_flow：constantValue 6 400 000 次、
    // resolveNamedArraySize 8 000 048 次），且各自开头都要一次按名 find()：
    //   · resolveNamedArraySize 先查「这条声明是不是 const」；
    //   · constantValue 的尾部只为**浮点**常量查声明。
    // 判据必须覆盖常量的全部三种存放处，否则浮点常量会被静默查没——这里逐个钉住。
    VariableTable bare;
    QVERIFY(!bare.mayHaveConst());
    bare.setConstInt(QStringLiteral("K"), 9);
    QVERIFY(bare.mayHaveConst());
    QCOMPARE(bare.constantValue(QStringLiteral("K")).toLongLong(), 9LL);
    // 只有标量整数常量时数组探查的三源判据仍成立（m_constArray / m_constStrArray
    // 皆空、无浮点声明）-> 直接返回 0，不去查声明表。`无名深潜` 那 1969 条
    // `#DIM CONST X = 1` 全是这种形状。
    QVERIFY(bare.resolveNamedArraySize(QStringLiteral("K")) == 0);

    // 浮点常量是第四种存放处：值只在 decl->defaultFloat，四张常量表里没有它。
    VariableDecl f;
    f.name = QStringLiteral("FCONST");
    f.type = OperandType::Float;
    f.isConst = true;
    f.defaultFloat = {2.5};
    VariableTable floats;
    QVERIFY(floats.add(f));
    QVERIFY(floats.mayHaveConst());
    QCOMPARE(floats.constantValue(QStringLiteral("FCONST")).toDouble(), 2.5);
    QCOMPARE(floats.resolveNamedArraySize(QStringLiteral("FCONST")), 1);

    // 私有段的浮点常量按段身份同样查得到（判据是表级的，不区分作用域）。
    VariableDecl pf = f;
    pf.name = QStringLiteral("PFCONST");
    pf.scope = VarScope::Local;
    pf.scopeKey = QStringLiteral("12:test.ERB:40");
    VariableTable pfloats;
    QVERIFY(pfloats.add(pf));
    QVERIFY(pfloats.mayHaveConst());
    QCOMPARE(pfloats.constantValue(QStringLiteral("PFCONST"), pf.scopeKey).toDouble(), 2.5);

    // 什么都不登记时两个入口都给出「无值」，与完整遍历同答案。
    VariableTable none;
    QVERIFY(!none.mayHaveConst());
    QVERIFY(!none.constantValue(QStringLiteral("ANY"), QStringLiteral("SEG")).isValid());
    QVERIFY(none.resolveNamedArraySize(QStringLiteral("ANY"), QStringLiteral("SEG")) == 0);
}

void TestAstAnalysis::optimizesValidatedExpressions() {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(100);

    const QString script = QStringLiteral("FOLD.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "LOCAL:0 = 0", "SIF (1 + 1) == 3 && ++LOCAL:0", "THROW skipped",
        "LOCAL:1 = ((3 * 2) > 1) ? 7 # ++LOCAL:0", "LOCAL:2 = (++LOCAL:0) * 1",
        "LOCALS:0 '= (\"A\" + \"猫\") + \"😀\"",
        "RETURN LOCAL:0 + LOCAL:1 + LOCAL:2", "@ERRORS",
        "LOCAL:0 = 1 / 0", "LOCAL:1 = 0x7fffffffffffffff + 1", "LOCAL:2 = 0 && MISSING_METHOD()",
    }));
    const int sif = findLine(table, script, u"SIF (1 + 1) == 3 && ++LOCAL:0").line;
    const int ternary = findLine(table, script, u"LOCAL:1 = ((3 * 2) > 1) ? 7 # ++LOCAL:0").line;
    const int identity = findLine(table, script, u"LOCAL:2 = (++LOCAL:0) * 1").line;
    const int division = findLine(table, script, u"LOCAL:0 = 1 / 0").line;
    const int overflow = findLine(table, script, u"LOCAL:1 = 0x7fffffffffffffff + 1").line;
    const int invalid = findLine(table, script, u"LOCAL:2 = 0 && MISSING_METHOD()").line;
    const int concat = findLine(table, script, u"LOCALS:0 '= (\"A\" + \"猫\") + \"😀\"").line;
    QVERIFY(concat >= 0);
    const auto line = [&](int pc) -> const LogicalLine& { return table.script(script)->lines.at(pc); };
    const auto rhs = [&](int pc) -> const ExpressionNode& { return *line(pc).assignmentAsts.first(); };
    QVERIFY(sif >= 0 && ternary >= 0 && identity >= 0 && division >= 0 && overflow >= 0 && invalid >= 0);
    const auto span = line(sif).condition->span();
    QVERIFY(span.valid());
    table.markLoadComplete();

    QCOMPARE(line(sif).condition->kind(), NodeKind::Literal);
    QCOMPARE(line(sif).condition->span().begin, span.begin);
    QCOMPARE(line(sif).condition->span().end, span.end);
    const auto& flow = table.script(script)->ir();
    QCOMPARE(flow.exit(sif).test, execution::Test::Never);
    QCOMPARE(rhs(ternary).kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const LiteralNode&>(rhs(ternary)).intValue(), qint64(7));
    QCOMPARE(rhs(identity).kind(), NodeKind::UnaryOp);
    QCOMPARE(rhs(concat).kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const LiteralNode&>(rhs(concat)).strValue(), QStringLiteral("A猫😀"));
    QCOMPARE(rhs(division).kind(), NodeKind::BinaryOp);
    QCOMPARE(rhs(overflow).kind(), NodeKind::BinaryOp);
    QVERIFY(line(invalid).isError);
    QCOMPARE(rhs(invalid).kind(), NodeKind::BinaryOp);
    table.setEntryPoint(QStringLiteral("MAIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(9));

    QVERIFY(table.beginIncrementalLoad());
    QCOMPARE(line(sif).condition->kind(), NodeKind::BinaryOp);
    QCOMPARE(table.script(script)->ir().exit(sif).test, execution::Test::Evaluate);
    QCOMPARE(rhs(ternary).kind(), NodeKind::If);
    QCOMPARE(rhs(concat).kind(), NodeKind::BinaryOp);
    QCOMPARE(rhs(identity).kind(), NodeKind::BinaryOp);
    table.markLoadComplete();
    QCOMPARE(table.script(script)->ir().exit(sif).test, execution::Test::Never);
}

void TestAstAnalysis::callGraph_data() {
    QTest::addColumn<int>("threads");
    QTest::newRow("serial") << 1;
    QTest::newRow("parallel") << 4;
}

void TestAstAnalysis::callGraph() {
    QFETCH(int, threads);
    auto* pool = QThreadPool::globalInstance();
    const auto restoreThreads = qScopeGuard([pool, previous = pool->maxThreadCount()] {
        pool->setMaxThreadCount(previous);
    });
    pool->setMaxThreadCount(threads);
    EraParseTable table(nullptr);
    const QString main = QStringLiteral("MAIN.ERB");
    const QString sub = QStringLiteral("SUBS.ERB");
    const QString earlier = QStringLiteral("A.ERB");
    const QString later = QStringLiteral("Z.ERB");
    QVERIFY(loadFixture(table, later, {"@LAST_FN", "#DIM LAST_VAR = 2", "HTML_PRINT \"last\"", "RETURN LAST_VAR"}));
    QVERIFY(loadFixture(table, earlier, {"@FIRST_FN", "#DIM FIRST_VAR = 1", "HTML_PRINT \"first\"", "RETURN FIRST_VAR"}));
    QVERIFY(loadFixture(table, main, {
        "@SYSTEM_TITLE", "CALL CYCLE_A", "CALL DUPLICATE",
        "I = 0", "IF I > 1", "CALL UNUSED_FN", "ENDIF", "RETURN",
        "@EVENTFIRST", "RETURN",
    }));
    QVERIFY(loadFixture(table, sub, {
        "@CYCLE_A", "CALL CYCLE_B", "RETURN",
        "@CYCLE_B", "CALL CYCLE_A", "RETURN",
        "@DUPLICATE", "RETURN 1",
        "@DUPLICATE", "RETURN 2",
        "@UNUSED_FN", "RETURN",
        "@EVENTFIRST", "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    QCOMPARE(facts->functions.first().label.script, earlier);
    QCOMPARE(facts->functions.last().label.script, later);
    QCOMPARE(facts->htmlStrings.size(), 2);
    QCOMPARE(facts->htmlStrings.at(0).line.script, earlier);
    QCOMPARE(facts->htmlStrings.at(0).candidates.first().text, QStringLiteral("first"));
    QCOMPARE(facts->htmlStrings.at(1).line.script, later);
    QCOMPARE(facts->htmlStrings.at(1).candidates.first().text, QStringLiteral("last"));
    const auto* firstVar = findVariable(*facts, u"FIRST_VAR");
    const auto* lastVar = findVariable(*facts, u"LAST_VAR");
    QVERIFY(firstVar && lastVar);
    QCOMPARE(firstVar->defaultValue.toLongLong(), 1);
    QCOMPARE(lastVar->defaultValue.toLongLong(), 2);

    const int title = functionIndex(*facts, findLine(table, main, u"@SYSTEM_TITLE"));
    const int cycleA = functionIndex(*facts, findLine(table, sub, u"@CYCLE_A"));
    const int cycleB = functionIndex(*facts, findLine(table, sub, u"@CYCLE_B"));
    const int unused = functionIndex(*facts, findLine(table, sub, u"@UNUSED_FN"));
    QVERIFY(title >= 0 && cycleA >= 0 && cycleB >= 0 && unused >= 0);

    const auto& root = facts->functions.at(title);
    QVERIFY(root.entry);
    QCOMPARE(root.entryDepth, 0);
    QVERIFY(!root.recursive && !root.dynamicCall);
    QVERIFY(root.callees.contains(cycleA));
    QVERIFY(!root.callees.contains(unused));
    QCOMPARE(facts->functions.at(unused).entryDepth, -1);
    QCOMPARE(facts->functions.at(cycleA).entryDepth, 1);
    QCOMPARE(facts->functions.at(cycleB).entryDepth, 2);
    QVERIFY(facts->functions.at(cycleA).callees.contains(cycleB));
    QVERIFY(facts->functions.at(cycleB).callees.contains(cycleA));
    for (const int member : {cycleA, cycleB}) {
        QVERIFY(facts->functions.at(member).recursive);
        QVERIFY(!facts->functions.at(member).callDepth.has_value());
    }

    // Both definitions have facts. The static CALL binds to the first label.
    const int first = functionIndex(*facts, findLine(table, sub, u"@DUPLICATE"));
    const int secondBody = findLine(table, sub, u"RETURN 2").line;
    QVERIFY(secondBody > 0);
    const int second = functionIndex(*facts, {sub, secondBody - 1});
    QVERIFY(first >= 0 && second >= 0 && first != second);
    QCOMPARE(facts->functions.at(first).name, QStringLiteral("DUPLICATE"));
    QCOMPARE(facts->functions.at(second).name, QStringLiteral("DUPLICATE"));
    QVERIFY(root.callees.contains(first));
    QVERIFY(!root.callees.contains(second));
    QCOMPARE(facts->functions.at(first).entryDepth, 1);
    QCOMPARE(facts->functions.at(second).entryDepth, -1);

    for (const auto& script : {main, sub}) {
        const int event = functionIndex(*facts, findLine(table, script, u"@EVENTFIRST"));
        QVERIFY(event >= 0);
        QVERIFY(facts->functions.at(event).entry);
        QCOMPARE(facts->functions.at(event).entryDepth, 0);
    }
}

void TestAstAnalysis::dynamicCallGraph() {
    EraParseTable table(nullptr);
    const QString header = QStringLiteral("NAMES.ERH");
    const QString script = QStringLiteral("DYNAMIC.ERB");
    QVERIFY(loadFixture(table, header, {"#DIMS TARGET_NAME"}, true));
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE", "CALLFORM %TARGET_NAME%", "RETURN",
        "@POSSIBLE_CALLEE", "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    const int title = functionIndex(*facts, findLine(table, script, u"@SYSTEM_TITLE"));
    const int callee = functionIndex(*facts, findLine(table, script, u"@POSSIBLE_CALLEE"));
    QVERIFY(title >= 0 && callee >= 0);
    QVERIFY(facts->functions.at(title).dynamicCall);
    QVERIFY(facts->callableTargets.contains(callee));
    QCOMPARE(facts->functions.at(callee).entryDepth, 1);
}

void TestAstAnalysis::privateDefaultsAndDeadStores() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("LOCALS.ERB");
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE", "CALL WORK", "RETURN",
        "@WORK",
        "#DIM DYNAMIC ZERO_LOCAL",
        "#DIM DYNAMIC SEEDED_LOCAL = 7",
        "#DIM FIXED_LOCAL",
        "PRINTV ZERO_LOCAL",
        "PRINTV SEEDED_LOCAL",
        "ZERO_LOCAL = 1",
        "ZERO_LOCAL = 2",
        "FIXED_LOCAL = 3",
        "FIXED_LOCAL = 4",
        "PRINTV ZERO_LOCAL + FIXED_LOCAL",
        "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    const auto* zero = findVariable(*facts, u"ZERO_LOCAL");
    const auto* seeded = findVariable(*facts, u"SEEDED_LOCAL");
    const auto* fixed = findVariable(*facts, u"FIXED_LOCAL");
    QVERIFY(zero && seeded && fixed);
    QVERIFY(!zero->scope.isEmpty());
    QCOMPARE(zero->scope, seeded->scope);
    QVERIFY(zero->pureLocal && seeded->pureLocal);
    QVERIFY(!fixed->pureLocal);
    QCOMPARE(zero->declaredType, OperandType::Int);
    QCOMPARE(zero->writtenTypes, QList<OperandType>{OperandType::Int});
    QCOMPARE(zero->defaultValue, QVariant::fromValue(qint64(0)));
    QCOMPARE(seeded->defaultValue, QVariant::fromValue(qint64(7)));
    QVERIFY(zero->values.has_value());
    QCOMPARE(zero->values->min, qint64(0));
    QCOMPARE(zero->values->max, qint64(2));

    const auto* beforeZero = findLineFact(facts->values, findLine(table, script, u"PRINTV ZERO_LOCAL"), u"ZERO_LOCAL");
    const auto* beforeSeeded = findLineFact(facts->values, findLine(table, script, u"PRINTV SEEDED_LOCAL"), u"SEEDED_LOCAL");
    QVERIFY(beforeZero && beforeSeeded);
    QCOMPARE(beforeZero->value.min, qint64(0));
    QCOMPARE(beforeZero->value.max, qint64(0));
    QCOMPARE(beforeSeeded->value.min, qint64(7));
    QCOMPARE(beforeSeeded->value.max, qint64(7));

    const auto overwritten = findLine(table, script, u"ZERO_LOCAL = 1");
    const auto consumed = findLine(table, script, u"ZERO_LOCAL = 2");
    const auto persistent = findLine(table, script, u"FIXED_LOCAL = 3");
    QVERIFY(overwritten.line >= 0 && consumed.line >= 0 && persistent.line >= 0);
    QVERIFY(findLineFact(facts->deadStores, overwritten, u"ZERO_LOCAL"));
    QVERIFY(!findLineFact(facts->deadStores, consumed, u"ZERO_LOCAL"));
    QVERIFY(!findLineFact(facts->deadStores, persistent, u"FIXED_LOCAL"));
}

void TestAstAnalysis::ssaDefinitions() {
    using Graph = execution::SsaIr::Segment;
    using Op = Graph::Op;
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("VALUE_FLOW.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("VALUE_FLOW.ERH"), {"#DIM CELLS, 32"}, true));
    QVERIFY(loadFixture(table, script, {
        "@WORK", "#DIM DYNAMIC TEMP_VALUE = 7",
        "IF RAND:2", "TEMP_VALUE = 11", "ELSE", "TEMP_VALUE = 22", "ENDIF",
        "CELLS:TEMP_VALUE = TEMP_VALUE",
        "WHILE RAND:2", "TEMP_VALUE += 1", "WEND",
        "FOR TEMP_VALUE, 0, TEMP_VALUE + 3", "NEXT",
        "CALLFORM WORK_{TEMP_VALUE}", "TEMP_VALUE = CELLS:TEMP_VALUE", "PRINTV TEMP_VALUE", "RETURN",
    }));
    table.markLoadComplete();

    astanalysis::Results results;
    const astanalysis::Input input{table.scripts(), table.variableTable(), table.userFunctions()};
    bool visited = false;
    astanalysis::analyzeProgram(input, {}, results, [&](const auto& start, const Graph& graph) {
        if (start != findLine(table, script, u"@WORK")) return;
        visited = true;
        const auto row = [&](QStringView text) { return findLine(table, script, text).line - start.line; };
        const auto node = [&](QStringView text, Op op, int cell = -1) {
            for (Graph::Id id = 0; id < graph.size(); ++id) {
                const auto& value = graph.value(id);
                if (value.row == row(text) && value.op == op && (cell < 0 || value.cell == cell)) return id;
            }
            return Graph::invalid;
        };
        const auto writtenOnTrue = node(u"TEMP_VALUE = 11", Op::Store);
        const auto writtenOnFalse = node(u"TEMP_VALUE = 22", Op::Store);
        QVERIFY(writtenOnTrue >= 0 && writtenOnFalse >= 0);
        const int cell = graph.value(writtenOnTrue).cell;
        QCOMPARE(graph.cell(cell).initial.toLongLong(), qint64(7));

        const auto write = node(u"CELLS:TEMP_VALUE = TEMP_VALUE", Op::StoreMemory);
        QVERIFY(write >= 0);
        QCOMPARE(eravar::nameOf(graph.value(write).storage.name), QStringLiteral("CELLS"));
        const auto writeInputs = graph.operands(write);
        QCOMPARE(writeInputs.size(), size_t(3)); // memory, value, subscript
        const auto join = writeInputs[1];
        QCOMPARE(writeInputs[2], join);
        QCOMPARE(graph.value(join).op, Op::Phi);
        const auto joinedValues = graph.operands(join);
        QCOMPARE(joinedValues.size(), size_t(2));
        QVERIFY(std::ranges::find(joinedValues, writtenOnTrue) != joinedValues.end());
        QVERIFY(std::ranges::find(joinedValues, writtenOnFalse) != joinedValues.end());

        const auto increment = node(u"TEMP_VALUE += 1", Op::Binary);
        const auto updated = node(u"TEMP_VALUE += 1", Op::Store, cell);
        QVERIFY(increment >= 0 && updated >= 0);
        const auto loopPhi = graph.operands(increment)[0];
        QCOMPARE(graph.value(loopPhi).op, Op::Phi);
        QCOMPARE(graph.value(loopPhi).row, row(u"WHILE RAND:2"));
        const int head = row(u"WHILE RAND:2");
        const int latch = row(u"WEND");
        QVERIFY(graph.lines.at(latch).next.contains(head));
        const auto& incoming = graph.predecessors(head);
        QCOMPARE(incoming.size(), 2);
        const auto backedge = incoming.indexOf(latch);
        QVERIFY(backedge >= 0);
        QCOMPARE(graph.operands(loopPhi)[size_t(backedge)], updated);
        QCOMPARE(graph.operands(loopPhi)[size_t(1 - backedge)], join);

        const auto forStart = node(u"FOR TEMP_VALUE, 0, TEMP_VALUE + 3", Op::Store, cell);
        const auto forEnd = node(u"FOR TEMP_VALUE, 0, TEMP_VALUE + 3", Op::Binary);
        QVERIFY(forStart >= 0 && forEnd >= 0);
        QCOMPARE(graph.operands(forEnd)[0], forStart);

        const auto clobber = node(u"CALLFORM WORK_{TEMP_VALUE}", Op::Clobber, cell);
        const auto load = node(u"TEMP_VALUE = CELLS:TEMP_VALUE", Op::Load);
        const auto callState = node(u"CALLFORM WORK_{TEMP_VALUE}", Op::Clobber, graph.value(write).cell);
        QVERIFY(clobber >= 0 && load >= 0 && callState >= 0);
        const auto call = graph.operands(callState).front();
        QCOMPARE(graph.value(call).op, Op::Opaque);
        QCOMPARE(graph.value(call).row, row(u"CALLFORM WORK_{TEMP_VALUE}"));
        QCOMPARE(graph.operands(clobber)[0], call);
        const auto loadInputs = graph.operands(load);
        QCOMPARE(loadInputs.size(), size_t(2)); // current memory and subscript
        QCOMPARE(loadInputs[0], callState);
        QCOMPARE(loadInputs[1], clobber);
    });
    QVERIFY(visited);
}

void TestAstAnalysis::ssaPrintDependencies() {
    using Graph = execution::SsaIr::Segment;
    using Op = Graph::Op;
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("PRINT_EFFECTS.ERB");
    QVERIFY(loadFixture(table, script, {"@WORK", "PRINT before", "INPUT", "PRINTW prompt",
        "PRINT after", "IF RAND:2", "WAIT", "ENDIF", "SKIPDISP 0", "PRINT merged",
        "RESULT = LINECOUNT", "LOCAL:0 = 42", "RESULT:1 = LINEISEMPTY()", "CLEARLINE 1",
        "SETCOLOR 0x112233", "SETBGIMAGE face, 0", "BREAKBUTTON", "QUIT"}));
    table.markLoadComplete();
    const auto access = [&](QStringView text) {
        const auto* line = table.instructionAt(script, findLine(table, script, text).line);
        return line ? line->guiAccess : GuiAccess::None;
    };
    QCOMPARE(access(u"INPUT"), GuiAccess::Barrier);
    QCOMPARE(access(u"PRINTW prompt"), GuiAccess::Barrier);
    QCOMPARE(access(u"RESULT = LINECOUNT"), GuiAccess::Read);
    QCOMPARE(access(u"SETCOLOR 0x112233"), GuiAccess::Write);
    QCOMPARE(access(u"LOCAL:0 = 42"), GuiAccess::None);
    astanalysis::Results results;
    bool visited = false;
    astanalysis::analyzeProgram({table.scripts(), table.variableTable(), table.userFunctions()}, {}, results,
        [&](const auto& start, const Graph& graph) {
            if (start != findLine(table, script, u"@WORK")) return;
            visited = true;
            const auto effect = [&](QStringView text, Op op = Op::PrintEffect) {
                const int row = findLine(table, script, text).line - start.line;
                for (Graph::Id id = 0; id < graph.size(); ++id)
                    if (graph.value(id).row == row && graph.value(id).op == op) return id;
                return Graph::invalid;
            };
            const auto before = effect(u"PRINT before");
            const auto input = effect(u"INPUT", Op::GuiBarrier);
            const auto prompt = effect(u"PRINTW prompt", Op::GuiBarrier);
            const auto after = effect(u"PRINT after");
            const auto wait = effect(u"WAIT", Op::GuiBarrier);
            const auto display = effect(u"SKIPDISP 0");
            const auto merged = effect(u"PRINT merged");
            const auto quit = effect(u"QUIT", Op::GuiBarrier);
            const auto count = effect(u"RESULT = LINECOUNT", Op::GuiRead);
            const auto isEmpty = effect(u"RESULT:1 = LINEISEMPTY()", Op::GuiRead);
            const auto clear = effect(u"CLEARLINE 1");
            const auto color = effect(u"SETCOLOR 0x112233");
            const auto background = effect(u"SETBGIMAGE face, 0");
            const auto button = effect(u"BREAKBUTTON");
            QVERIFY(before >= 0 && input >= 0 && prompt >= 0 && after >= 0);
            QVERIFY(count >= 0 && isEmpty >= 0 && clear >= 0 && color >= 0 && background >= 0 && button >= 0);
            QVERIFY(wait >= 0 && display >= 0 && merged >= 0 && quit >= 0);
            const auto preceding = [&](Graph::Id id) { return graph.operands(id).front(); };
            QCOMPARE(graph.value(preceding(before)).op, Op::Entry);
            QCOMPARE(graph.value(before).type, OperandType::Void);
            QCOMPARE(preceding(input), before);
            QCOMPARE(preceding(prompt), input);
            QCOMPARE(preceding(after), prompt);
            QCOMPARE(preceding(wait), after);
            QCOMPARE(preceding(merged), display);
            QCOMPARE(preceding(count), merged);
            QCOMPARE(preceding(isEmpty), merged);
            QCOMPARE(graph.operands(isEmpty).back(), count);
            QCOMPARE(preceding(clear), merged);
            QCOMPARE(graph.operands(clear).back(), isEmpty);
            QCOMPARE(preceding(color), clear);
            QCOMPARE(preceding(background), color);
            QCOMPARE(graph.value(graph.operands(background)[1]).op, Op::ImageEffect);
            QCOMPARE(preceding(button), background);
            QCOMPARE(preceding(quit), button);
            const auto join = preceding(display);
            QCOMPARE(graph.value(join).op, Op::Phi);
            const auto branches = graph.operands(join);
            QCOMPARE(branches.size(), size_t(2));
            QVERIFY(std::ranges::find(branches, after) != branches.end());
            QVERIFY(std::ranges::find(branches, wait) != branches.end());
        });
    QVERIFY(visited);
}

void TestAstAnalysis::ssaImageDependencies() {
    using Graph = execution::SsaIr::Segment;
    using Op = Graph::Op;
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("IMAGE_FLOW.ERB");
    const QString first = QStringLiteral("GCLEAR 1, 0xFFFF0000");
    const QString second = QStringLiteral("GCLEAR 1, 0xFF00FF00");
    const QString read = QStringLiteral("PRINTV GGETCOLOR(1, 0, 0), LOCALS");
    const QString present = QStringLiteral("PRINT_IMG \"face\"");
    const QString html = QStringLiteral("HTML_PRINT \"<img src='face'>\"");
    QVERIFY(loadFixture(table, script, {"@WORK", "IF RAND:2", first, "PRINTL text",
        "ELSE", second, "CLEARLINE 1", "ENDIF", read, "DEBUGPRINTL log", present,
        "WHILE RAND:2", html, "WEND", "RESULT = LINECOUNT", "RETURN"}));
    table.markLoadComplete();
    const auto* ast = table.lineAt(script, findLine(table, script, present).line);
    QVERIFY(ast && ast->printPositionVariable());
    const auto* position = ast->printPositionVariable();
    QCOMPARE(position->kind(), NodeKind::Variable);
    QCOMPARE(position->name(), QStringLiteral("<PRINT_POSITION>"));
    QVERIFY(!position->accessKey.isNull());
    const auto checkOperand = [&](QStringView text, bool usesPosition) {
        const int pc = findLine(table, script, text).line;
        const auto* line = table.lineAt(script, pc);
        const auto* instruction = table.instructionAt(script, pc);
        QVERIFY(line && instruction);
        QCOMPARE(line->printPositionVariable(), usesPosition ? position : nullptr);
        QCOMPARE(instruction->printPosition, usesPosition ? position->accessKey : eravar::VariableKey{});
    };
    checkOperand(present, true);
    checkOperand(read, true);
    checkOperand(html, true);
    checkOperand(u"PRINTL text", true);
    checkOperand(u"RESULT = LINECOUNT", true);
    checkOperand(u"DEBUGPRINTL log", false);
    checkOperand(first, false);

    astanalysis::Results results;
    const astanalysis::Input input{table.scripts(), table.variableTable(), table.userFunctions()};
    bool visited = false;
    astanalysis::analyzeProgram(input, {}, results, [&](const auto& start, const Graph& graph) {
        if (start != findLine(table, script, u"@WORK")) return;
        visited = true;
        const auto row = [&](QStringView text) { return findLine(table, script, text).line - start.line; };
        const auto effect = [&](QStringView text, Op op) {
            for (Graph::Id id = 0; id < graph.size(); ++id)
                if (graph.value(id).row == row(text) && graph.value(id).op == op) return id;
            return Graph::invalid;
        };
        const auto yes = effect(first, Op::ImageEffect);
        const auto no = effect(second, Op::ImageEffect);
        const auto query = effect(read, Op::ImageEffect);
        const auto frame = effect(present, Op::ImageEffect);
        const auto store = [&](QStringView text) {
            const int pc = row(text);
            for (Graph::Id id = 0; id < graph.size(); ++id) {
                const auto& value = graph.value(id);
                if (value.row == pc && value.op == Op::PrintEffect
                    && graph.cell(value.cell).storage == position->accessKey)
                    return id;
            }
            return Graph::invalid;
        };
        const auto queryPosition = store(read);
        const auto framePosition = store(present);
        const auto textPosition = store(u"PRINTL text");
        const auto clearedPosition = store(u"CLEARLINE 1");
        const auto htmlPosition = store(html);
        const auto updateInputs = [&](Graph::Id id) { return graph.operands(id); };
        QVERIFY(yes >= 0 && no >= 0 && query >= 0 && frame >= 0);
        QVERIFY(queryPosition >= 0 && framePosition >= 0 && textPosition >= 0 && clearedPosition >= 0 && htmlPosition >= 0);
        QCOMPARE(graph.operands(yes).size(), size_t(1)); // pixel writes are independent of the cursor
        const auto checkJoin = [&](Graph::Id join, Graph::Id a, Graph::Id b) {
            QCOMPARE(graph.value(join).op, Op::Phi);
            const auto branches = graph.operands(join);
            QCOMPARE(branches.size(), size_t(2));
            QVERIFY(std::ranges::find(branches, a) != branches.end());
            QVERIFY(std::ranges::find(branches, b) != branches.end());
        };
        checkJoin(graph.operands(query).front(), yes, no);
        checkJoin(updateInputs(queryPosition).front(), textPosition, clearedPosition);
        QCOMPARE(graph.operands(frame).size(), size_t(2));
        QCOMPARE(graph.operands(frame)[0], query);
        QCOMPARE(graph.operands(frame)[1], queryPosition);
        QCOMPARE(updateInputs(framePosition).size(), size_t(3));
        QCOMPARE(updateInputs(framePosition)[0], queryPosition);
        QCOMPARE(updateInputs(framePosition)[1], frame);
        const auto backedge = updateInputs(htmlPosition).front();
        QCOMPARE(graph.value(backedge).row, row(u"WHILE RAND:2"));
        checkJoin(backedge, framePosition, htmlPosition);
        const auto used = graph.usedValues();
        QVERIFY(used.at(yes) && used.at(no) && used.at(query) && used.at(frame) && used.at(htmlPosition));
    });
    QVERIFY(visited);
}

void TestAstAnalysis::executeImageDependencies() {
    GraphicsStore::clearAll();
    const auto cleanup = qScopeGuard([] { GraphicsStore::clearAll(); });
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    const QString script = QStringLiteral("IMAGE_RUNTIME.ERB");
    QVERIFY(loadFixture(table, script, {"@MAIN", "GCLEAR 1, 0xFFFF0000", "GSETCOLOR 1, 0xFF00FF00, 1, 0",
        "PRINTV GGETCOLOR(1, 1, 0)", "GCLEAR 1, 0xFF0000FF", "ONEINPUT"}));
    table.markLoadComplete();
    QVERIFY(GraphicsStore::gCreate(1, 2, 2));
    QVERIFY(GraphicsStore::spriteCreate("face", 1));
    (void)GraphicsStore::takeDirtySpriteNames();
    int repaints = 0;
    QList<int> repaintsAtDrawing;
    connect(&GraphicsStore::instance(), &GraphicsStore::spritePixelsDirty, &runner, [&] { ++repaints; });
    connect(&runner, &ScriptRunner::instructionExecuted, &runner, [&](const QString&, int pc) {
        if (pc == findLine(table, script, u"GCLEAR 1, 0xFFFF0000").line
            || pc == findLine(table, script, u"GSETCOLOR 1, 0xFF00FF00, 1, 0").line)
            repaintsAtDrawing.append(repaints);
    });
    QRgb printPixel = 0;
    QRgb waitPixel = 0;
    connect(&engine, &ExecutionEngine::consolePrint, &runner, [&](const QString& text, bool) {
        printPixel = text.toUInt();
    });
    connect(&runner, &ScriptRunner::inputRequested, &runner, [&] {
        waitPixel = GraphicsStore::spriteImage("face").pixel(1, 0);
    });
    table.setEntryPoint(QStringLiteral("MAIN"));
    state.setExecState(ExecState::Continue);
    QCOMPARE(runner.runSlice(100, 1'000), ExecState::WaitInput);
    QCOMPARE(repaintsAtDrawing, (QList<int>{0, 0}));
    QCOMPARE(printPixel, qRgb(0, 255, 0));
    QCOMPARE(waitPixel, qRgb(0, 0, 255));
}

void TestAstAnalysis::ssaPrunesUntakenEdges() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("VALUE_EDGE.ERB");
    QVERIFY(loadFixture(table, script, {
        "@WORK", "#DIM DYNAMIC TAKE_BRANCH = 1", "#DIM DYNAMIC TEMP_VALUE",
        "TEMP_VALUE = 11", "IF TAKE_BRANCH", "TEMP_VALUE = 22", "ENDIF", "PRINTV TEMP_VALUE", "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    QVERIFY(findLineFact(facts->deadStores, findLine(table, script, u"TEMP_VALUE = 11"), u"TEMP_VALUE"));
    QVERIFY(!findLineFact(facts->deadStores, findLine(table, script, u"TEMP_VALUE = 22"), u"TEMP_VALUE"));

    astanalysis::Results results;
    const astanalysis::Input input{table.scripts(), table.variableTable(), table.userFunctions()};
    bool visited = false;
    astanalysis::analyzeProgram(input, {}, results, [&](const auto& start, const auto& segment) {
        if (start != findLine(table, script, u"@WORK")) return;
        visited = true;
        const int branch = findLine(table, script, u"IF TAKE_BRANCH").line - start.line;
        const int body = findLine(table, script, u"TEMP_VALUE = 22").line - start.line;
        const int join = findLine(table, script, u"PRINTV TEMP_VALUE").line - start.line;
        const auto& block = segment.lines.at(branch);
        QCOMPARE(block.whenTrue, body);
        QCOMPARE(block.whenFalse, join);
        QVERIFY(block.next.contains(join));
        QVERIFY(segment.predecessors(body).contains(branch));
        QVERIFY(!segment.predecessors(join).contains(branch));
    });
    QVERIFY(visited);
}

void TestAstAnalysis::ssaPrunesTrivialPhisAndUnusedCells() {
    using Graph = execution::SsaIr::Segment;
    using Op = Graph::Op;
    Graph graph;
    const QList<int> successors[]{{1}, {2, 3}, {4}, {4}, {5}, {6, 8}, {7}, {5}, {}};
    graph.lines.resize(std::size(successors));
    QList<Graph::Cell> cells(64, Graph::Cell{OperandType::Int, {}, {}});
    graph.lowerValues(successors, {cells.constData(), size_t(cells.size())}, [](int pc, Graph::Row& row) {
        if (pc == 1 || pc == 2 || pc == 3 || pc == 4) {
            const auto literal = row.literal(OperandType::Int, QVariant(pc));
            row.define(Op::Store, pc == 1 ? 4 : 12, literal);
        }
        if (pc == 4) {
            row.observe(row.current(4));         // The diamond carries an unchanged definition.
            row.attempt([&] {                    // Rolled-back reads don't allocate a slot.
                row.operation(Op::Unary, OperandType::Int, {row.current(42)}, TokenType::MINUS);
                return false;
            });
        }
        if (pc == 8) {
            row.observe(row.current(4));         // So does the loop with no write to this slot.
            row.observe(row.current(12));        // Both branch definitions were overwritten.
            row.observe(row.current(28));        // A read-only slot needs just one Entry.
        }
    });
    QCOMPARE(graph.cellCount(), 3);
    qsizetype entries = 0;
    for (Graph::Id id = 0; id < graph.size(); ++id) {
        QVERIFY(graph.value(id).op != Op::Phi);
        if (graph.value(id).op == Op::Entry) ++entries;
    }
    QCOMPARE(entries, 1);
    const auto& reads = graph.observations();
    QCOMPARE(reads.size(), 4);
    QCOMPARE(reads.at(0).input, reads.at(1).input);
    QCOMPARE(graph.value(reads.at(0).input).row, 1);
    QCOMPARE(graph.value(reads.at(2).input).row, 4);
    QCOMPARE(graph.value(reads.at(3).input).op, Op::Entry);
}

void TestAstAnalysis::exclusiveForBounds() {
    EraParseTable table(nullptr);
    const QString header = QStringLiteral("ARRAYS.ERH");
    const QString script = QStringLiteral("INDEX.ERB");
    QVERIFY(loadFixture(table, header, {"#DIM CELLS, 4"}, true));
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE",
        "N = 2 + 2",
        "FOR I, 0, N",
        "PRINTV CELLS:I",
        "PRINTV CELLS:(I + 1)",
        "NEXT",
        "PRINTV CELLS:(I)",
        "FOR I, 0, N",
        "I += 10",
        "PRINTV CELLS:(I + 2)",
        "NEXT",
        "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    const auto indexAt = [&](QStringView source) {
        return findLineFact(facts->indices, findLine(table, script, source), u"CELLS");
    };
    const auto* inside = indexAt(u"PRINTV CELLS:I");
    const auto* shifted = indexAt(u"PRINTV CELLS:(I + 1)");
    const auto* after = indexAt(u"PRINTV CELLS:(I)");
    QVERIFY(inside && shifted && after);
    using Bounds = indexbounds::IntervalBounds;
    QCOMPARE(inside->index, 0);
    QCOMPARE(inside->size, 4);
    QCOMPARE(inside->bounds, Bounds::InBounds);
    QCOMPARE(inside->value.min, qint64(0));
    QCOMPARE(inside->value.max, qint64(3));
    QCOMPARE(shifted->bounds, Bounds::MayBeOutOfBounds);
    QCOMPARE(shifted->value.min, qint64(1));
    QCOMPARE(shifted->value.max, qint64(4));
    QCOMPARE(after->bounds, Bounds::OutOfBounds);
    QCOMPARE(after->value.min, qint64(4));
    QCOMPARE(after->value.max, qint64(4));
    QVERIFY(!indexAt(u"PRINTV CELLS:(I + 2)")); // the body can change the counter
}

void TestAstAnalysis::scopedEffectsAndLoopFacts() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("LIMITS.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("LIMITS.ERH"), {"#DIM SHARED_VALUE"}, true));
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "CALL WORK", "CALL WRITE_SHARED", "RETURN",
        "@WORK", "#DIM DYNAMIC PRIVATE_VALUE = 7",
        "OTHER_GLOBAL = 12", "PRIVATE_VALUE += 1", "CALL WRITE_SHARED", "PRINTV PRIVATE_VALUE",
        "FOR I, 8, -2, -3", "PRINTV I", "NEXT",
        "REPEAT 5", "PRINTV COUNT", "REND",
        "REPEAT OTHER_GLOBAL", "COUNT -= 1", "LOOP",
        "WHILE 0", "PRINTV I", "WEND",
        "DO", "PRINTV I", "LOOP 0", "RETURN",
        "@WRITE_SHARED", "SHARED_VALUE = 91", "RETURN",
        "@ESCAPING", "#DIM DYNAMIC ESCAPED_VALUE = 4",
        "CALL WRITE_REF, ESCAPED_VALUE", "PRINTV ESCAPED_VALUE", "RETURN",
        "@WRITE_REF(REF_VALUE)", "#DIM REF REF_VALUE", "REF_VALUE:0 = 15", "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto& worker = facts->functions.at(functionIndex(*facts, findLine(table, script, u"@WORK")));
    QVERIFY(!worker.globalReads.contains(QStringLiteral("PRIVATE_VALUE")));
    QVERIFY(!worker.globalWrites.contains(QStringLiteral("PRIVATE_VALUE")));
    QVERIFY(worker.globalWrites.contains(QStringLiteral("OTHER_GLOBAL")));
    QVERIFY(worker.globalWrites.contains(QStringLiteral("COUNT")));
    QVERIFY(!worker.globalWrites.contains(QStringLiteral("SHARED_VALUE")));
    QVERIFY(!worker.unknownVariableEffects);
    const auto* local = findVariable(*facts, u"PRIVATE_VALUE");
    QVERIFY(local && local->pureLocal);
    const auto* read = findLineFact(facts->values, findLine(table, script, u"PRINTV PRIVATE_VALUE"), u"PRIVATE_VALUE");
    QVERIFY(read);
    QCOMPARE(read->value.min, qint64(8));
    QCOMPARE(read->value.max, qint64(8));
    const auto* escaped = findVariable(*facts, u"ESCAPED_VALUE");
    QVERIFY(escaped && !escaped->pureLocal);
    QVERIFY(!findLineFact(facts->values, findLine(table, script, u"PRINTV ESCAPED_VALUE"), u"ESCAPED_VALUE"));
    const auto& main = facts->functions.at(functionIndex(*facts, findLine(table, script, u"@MAIN")));
    QVERIFY(!main.globalWrites.contains(QStringLiteral("SHARED_VALUE")));
    QVERIFY(main.mayWriteGlobals);

    const auto loop = [&](QStringView text) { return facts->loops.value(script).value(findLine(table, script, text).line); };
    QCOMPARE(loop(u"FOR I, 8, -2, -3").maxIterations, std::optional<quint64>(4));
    QCOMPARE(loop(u"REPEAT 5").maxIterations, std::optional<quint64>(5));
    QVERIFY(!loop(u"REPEAT OTHER_GLOBAL").stableCounter);
    QVERIFY(!loop(u"REPEAT OTHER_GLOBAL").maxIterations);
    QCOMPARE(loop(u"WHILE 0").maxIterations, std::optional<quint64>(0));
    QCOMPARE(loop(u"DO").maxIterations, std::optional<quint64>(1));
    QCOMPARE(astanalysis::countedIterations(std::numeric_limits<qint64>::min(),
                                          std::numeric_limits<qint64>::max(), 1),
             std::numeric_limits<quint64>::max());
    QCOMPARE(astanalysis::countedIterations(std::numeric_limits<qint64>::max(),
                                          std::numeric_limits<qint64>::min(),
                                          std::numeric_limits<qint64>::min()), quint64(2));
}

void TestAstAnalysis::loopDependence_data() {
    using Dependence = astanalysis::LoopDependence;
    using Reason = astanalysis::LoopReason;
    QTest::addColumn<QStringList>("loop");
    QTest::addColumn<int>("dependence");
    QTest::addColumn<int>("possibleReads");
    QTest::addColumn<int>("possibleWrites");
    QTest::addColumn<int>("reason");
    const auto row = [](const char* name, QStringList loop, Dependence result, int reads, int writes,
                        Reason reason = Reason::None) {
        if (result == Dependence::MayDepend) reason = Reason::OverlappingAccesses;
        QTest::newRow(name) << loop << int(result) << reads << writes << int(reason);
    };
    row("copy", {"FOR I, 0, 4", "A:I = B:I", "NEXT"}, Dependence::Independent, 0, 0);
    row("same-array-same-iteration", {"FOR I, 0, 4", "CELLS:I = CELLS:I", "NEXT"},
        Dependence::Independent, 0, 0);
    row("same-array-carried-read", {"FOR I, 1, 4", "CELLS:I = CELLS:(I - 1)", "NEXT"},
        Dependence::MayDepend, 1, 0);
    row("earlier-read", {"FOR I, 1, 4", "OTHER:I = CELLS:(I + 1)", "CELLS:I = 1", "NEXT"},
        Dependence::MayDepend, 1, 0);
    row("overlapping-writes", {"FOR I, 0, 4", "CELLS:I = 1", "CELLS:(I + 1) = 2", "NEXT"},
        Dependence::MayDepend, 0, 1);
    row("scalar-accumulation", {"FOR I, 0, 4", "TOTAL += CELLS:I", "NEXT"},
        Dependence::MayDepend, 1, 1);
    row("increment", {"FOR I, 0, 4", "TOTAL++", "NEXT"}, Dependence::MayDepend, 1, 1);
    row("overwrite-not-a-read", {"FOR I, 0, 4", "TOTAL = 1", "NEXT"},
        Dependence::MayDepend, 0, 1);
    row("lvalue-index-read", {"FOR I, 0, 4", "CELLS:(CELLS:I) = 1", "NEXT"},
        Dependence::Unknown, 1, 1, Reason::UnknownSubscript);
    row("non-unit-decreasing-stride", {"FOR I, 6, 0, -2", "CELLS:I = CELLS:(I + 1)", "NEXT"},
        Dependence::Independent, 0, 0);
    row("nonzero-shift-outside-trip-count", {"FOR I, 0, 4, 3", "CELLS:I = CELLS:(I + 6)", "NEXT"},
        Dependence::Independent, 0, 0);
    row("multidimensional", {"FOR I, 0, 4", "GRID:0:I = GRID:1:I", "NEXT"},
        Dependence::Independent, 0, 0);
    row("scoped-storage-key", {"FOR PRIVATE_COUNTER, 0, 4", "PRIVATE_CELLS:PRIVATE_COUNTER = CELLS:PRIVATE_COUNTER", "NEXT"},
        Dependence::Independent, 0, 0);
    row("nested", {"FOR I, 0, 4", "REPEAT 4", "CELLS:I = COUNT", "REND", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnsupportedControl);
    row("repeat", {"REPEAT 4", "CELLS:(2 * COUNT) = CELLS:(2 * COUNT + 1)", "REND"},
        Dependence::Independent, 0, 0);
    row("single-iteration", {"FOR I, 0, 1", "TOTAL += 1", "NEXT"}, Dependence::Independent, 0, 0);
    row("condition-read", {"FOR I, 0, 4", "IF TOTAL", "TOTAL = 1", "ENDIF", "NEXT"},
        Dependence::MayDepend, 1, 1);
    row("while-guard", {"WHILE TOTAL", "TOTAL = 1", "WEND"}, Dependence::MayDepend, 1, 1);
    row("do-guard", {"DO", "TOTAL = 1", "LOOP TOTAL"}, Dependence::MayDepend, 1, 1);
    row("different-coefficients", {"FOR I, 0, 4", "CELLS:(2 * I) = CELLS:(4 * I + 1)", "NEXT"},
        Dependence::Independent, 0, 0);
    row("unknown-bound-scalar", {"FOR I, 0, TOTAL", "TOTAL += 1", "NEXT"}, Dependence::MayDepend, 1, 1);
    row("narrowing-collision", {"FOR I, 0, 4", "CELLS:(I * 4294967296) = 1", "NEXT"},
        Dependence::Unknown, 0, 1, Reason::UnknownSubscript);
    row("out-of-bounds", {"FOR I, 12, 20", "CELLS:I = OTHER:I", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnprovenIndexBounds);
    row("invalid-geometry", {"FOR I, 0, 4", "HUGE:0:I = 1", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnprovenIndexBounds);
    row("counter-write", {"FOR I, 0, 4", "I = 0", "NEXT"}, Dependence::Unknown, 0, 0, Reason::UnstableCounter);
    row("output", {"FOR I, 0, 4", "PRINTV I", "NEXT"}, Dependence::Unknown, 0, 0, Reason::UnmodeledEffect);
    row("random", {"FOR I, 0, 4", "CELLS:I = RAND:4", "NEXT"}, Dependence::Unknown, 0, 0, Reason::UnmodeledEffect);
    row("call", {"FOR I, 0, 4", "CALL WORK", "NEXT"}, Dependence::Unknown, 0, 0, Reason::UnmodeledEffect);
    row("dynamic-call", {"FOR I, 0, 4", "CALLFORM WORK_{I}", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnmodeledEffect);
    row("reference", {"FOR I, 0, 4", "CELLS:I = REF_VALUE:I", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnknownStorage);
    row("break", {"FOR I, 0, 4", "IF I == 2", "BREAK", "ENDIF", "CELLS:I = 1", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnsupportedControl);
    row("continue", {"FOR I, 0, 4", "SIF I == 2", "CONTINUE", "CELLS:I = 1", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnsupportedControl);
    row("unreachable-output", {"FOR I, 0, 4", "SIF 0", "PRINTV I", "CELLS:I = 1", "NEXT"},
        Dependence::Independent, 0, 0);
    row("folded-branch-removes-effect", {"FOR I, 0, 2 + 2", "IF (1 + 2 == 4) && RAND:2", "PRINTV I",
        "ELSEIF 2 * 3 == 6", "CELLS:I = 1", "ELSE", "TOTAL += 1", "ENDIF", "NEXT"},
        Dependence::Independent, 0, 0);
    row("unpaired-opener", {"FOR I, 0, 4", "CELLS:I = 1"},
        Dependence::Unknown, 0, 0, Reason::InvalidLoop);
    row("conditional-per-element-write", {"FOR I, 0, 4", "IF TOTAL", "CELLS:I = 1", "ELSE", "CELLS:I = 2", "ENDIF", "NEXT"},
        Dependence::Independent, 0, 0);
    row("unknown-index-disjoint-storage", {"FOR I, 0, 4", "CELLS:I = OTHER:TOTAL", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnknownSubscript);
    row("value-proven-stride", {"FOR I, 1, 6, I + 1", "CELLS:I = OTHER:I", "NEXT"},
        Dependence::Independent, 0, 0);
    row("unknown-trip-count", {"FOR I, 0, TOTAL", "IF CELLS:0", "ENDIF", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UnprovenIterationSpace);
    row("external-entry", {"FOR I, 0, 4", "$INSIDE", "CELLS:I = 1", "NEXT"},
        Dependence::Unknown, 0, 0, Reason::UncertainControlFlow);
}

void TestAstAnalysis::loopDependence() {
    QFETCH(QStringList, loop);
    QFETCH(int, dependence);
    QFETCH(int, possibleReads);
    QFETCH(int, possibleWrites);
    QFETCH(int, reason);
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("LOOP_DEPENDENCE.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("LOOP_DEPENDENCE.ERH"),
                        {"#DIM CELLS, 16", "#DIM OTHER, 16", "#DIM GRID, 2, 4",
                         "#DIM TOTAL", "#DIM HUGE, 4000000, 2"}, true));
    QStringList source{"@TEST(REF_VALUE)", "#DIM REF REF_VALUE",
                       "#DIM DYNAMIC PRIVATE_COUNTER", "#DIM DYNAMIC PRIVATE_CELLS, 4"};
    if (loop.contains(QStringLiteral("$INSIDE"))) source.append(QStringLiteral("GOTO INSIDE"));
    source.append(loop);
    source.append({"RETURN", "@WORK", "RETURN"});
    QVERIFY(loadFixture(table, script, source));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto opener = findLine(table, script, loop.first()).line;
    QVERIFY(opener >= 0);
    QVERIFY(facts->loops.value(script).contains(opener));
    const auto fact = facts->loops.value(script).value(opener);
    QCOMPARE(int(fact.dependence), dependence);
    QCOMPARE(fact.head, (astanalysis::LineId{script, opener}));
    const auto tail = reason == int(astanalysis::LoopReason::InvalidLoop)
        ? astanalysis::LineId{script, -1} : findLine(table, script, loop.last());
    QCOMPARE(fact.tail, tail);
    QCOMPARE(int(fact.reason), reason);
    QCOMPARE(fact.parallelizable(), fact.dependence == astanalysis::LoopDependence::Independent);
    QCOMPARE(fact.reasonLines.isEmpty(), fact.parallelizable());
    for (const auto& location : fact.reasonLines) {
        QCOMPARE(location.script, script);
        QVERIFY(location.line >= opener && location.line <= std::max(opener, fact.tail.line));
    }
    int reads = 0, writes = 0;
    for (const auto& pair : fact.accessPairs) {
        QVERIFY(fact.accesses.at(pair.writer).write);
        QVERIFY(fact.accesses.at(pair.writer).line > opener);
        QVERIFY(fact.accesses.at(pair.other).line >= opener);
        if (!pair.mayDepend) continue;
        if (fact.dependence == astanalysis::LoopDependence::MayDepend) {
            QVERIFY(fact.reasonLines.contains({script, fact.accesses.at(pair.writer).line}));
            QVERIFY(fact.reasonLines.contains({script, fact.accesses.at(pair.other).line}));
        }
        if (fact.accesses.at(pair.other).write) ++writes;
        else ++reads;
    }
    QCOMPARE(reads, possibleReads);
    QCOMPARE(writes, possibleWrites);
    if (loop.at(1) == u"A:I = B:I") {
        QCOMPARE(fact.counter, QStringLiteral("I"));
        QCOMPARE(eravar::nameOf(fact.counterStorage.name), fact.counter);
        QCOMPARE(fact.step, std::optional<qint64>(1));
        QCOMPARE(fact.maxIterations, std::optional<quint64>(4));
        QVERIFY(fact.counterRange);
        QCOMPARE(fact.counterRange->min, 0);
        QCOMPARE(fact.counterRange->max, 3);
        QCOMPARE(fact.accesses.size(), 2);
        QCOMPARE(fact.accessPairs.size(), 2);
        QCOMPARE(eravar::nameOf(fact.accesses.at(0).storage.name), QStringLiteral("A"));
        QCOMPARE(eravar::nameOf(fact.accesses.at(1).storage.name), QStringLiteral("B"));
        const auto& index = fact.accesses.first().subscripts.first();
        QCOMPARE(index.coefficient, 1);
        QCOMPARE(index.offset, 0);
        QVERIFY(index.range);
        QCOMPARE(index.range->min, 0);
        QCOMPARE(index.range->max, 3);
    }
}

void TestAstAnalysis::loopAfterCountedBreak() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("BREAK_RANGE.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("BREAK_RANGE.ERH"), {"#DIM TOTAL"}, true));
    QVERIFY(loadFixture(table, script, {"@MAIN", "FOR I, 0, 5", "BREAK", "NEXT",
        "FOR J, 0, I + 1", "TOTAL += 1", "NEXT", "RETURN"}));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto later = facts->loops.value(script).value(findLine(table, script, u"FOR J, 0, I + 1").line);
    QVERIFY(!later.maxIterations);
    QVERIFY(!later.counterRange);
    QCOMPARE(later.dependence, astanalysis::LoopDependence::MayDepend);
}

void TestAstAnalysis::systemArrayLoopBounds_data() {
    QTest::addColumn<int>("requestedSize");
    QTest::addColumn<bool>("valid");
    QTest::newRow("installed") << 1002 << true;
    QTest::newRow("allocation-rejected") << 4000001 << false;
}

void TestAstAnalysis::systemArrayLoopBounds() {
    QFETCH(int, requestedSize);
    QFETCH(bool, valid);
    VariableStorage storage;
    QVERIFY(storage.loadVariableSizesFromText(QStringLiteral("A,%1").arg(requestedSize), QStringLiteral("bounds fixture")));
    EraParseTable table(nullptr);
    table.setVariableStorage(&storage);
    const QString script = QStringLiteral("REAL_BOUNDS.ERB");
    QVERIFY(loadFixture(table, script, {"@MAIN", "FOR I, 1000, 1002", "A:I = 7", "NEXT", "RETURN"}));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto& loop = facts->loops.value(script).value(findLine(table, script, u"FOR I, 1000, 1002").line);
    QCOMPARE(loop.parallelizable(), valid);
    QCOMPARE(loop.reason, valid ? astanalysis::LoopReason::None : astanalysis::LoopReason::UnprovenIndexBounds);
    const auto* index = findLineFact(facts->indices, findLine(table, script, u"A:I = 7"), u"A");
    QVERIFY(index);
    QCOMPARE(index->size, valid ? 1002 : 1000);
    QCOMPARE(index->bounds, valid ? indexbounds::IntervalBounds::InBounds : indexbounds::IntervalBounds::OutOfBounds);
}

void TestAstAnalysis::runtimeLoopGuards_data() {
    QTest::addColumn<QStringList>("body");
    QTest::addColumn<qint64>("visits");
    QTest::addColumn<bool>("limited");
    QTest::addColumn<int>("diagnosticLine");
    QTest::newRow("proven FOR") << QStringList{"FOR I, 0, 5", "VISITS += 1", "NEXT"} << qint64(5) << false << -1;
    QTest::newRow("runtime FOR exact limit") << QStringList{"FOR I, 0, LIMIT_VALUE", "VISITS += 1", "NEXT"} << qint64(3) << false << -1;
    QTest::newRow("FOR counter reassignment") << QStringList{"FOR I, 0, 2", "VISITS += 1", "I = 0", "NEXT"} << qint64(3) << true << 0;
    QTest::newRow("REPEAT counter reassignment") << QStringList{"REPEAT 2", "VISITS += 1", "COUNT = 0", "REND"} << qint64(3) << true << 0;
    QTest::newRow("WHILE with CONTINUE") << QStringList{"WHILE 1", "VISITS += 1", "CONTINUE", "WEND"} << qint64(3) << true << 0;
    QTest::newRow("counted BREAK changes REPEAT bound")
        << QStringList{"FOR I, 0, 5", "BREAK", "NEXT", "REPEAT I", "COUNT = 0", "VISITS += 1", "COUNT = 1", "REND"}
        << qint64(1) << false << -1;
    QTest::newRow("DO with BREAK") << QStringList{"DO", "VISITS += 1", "SIF VISITS == 3", "BREAK", "LOOP 1"} << qint64(3) << false << -1;
    QTest::newRow("infinite DO") << QStringList{"DO", "VISITS += 1", "LOOP 1"} << qint64(3) << true << 0;
    QTest::newRow("side-effectful FOR bound") << QStringList{"FOR I, 0, LIMIT_METHOD()", "VISITS += 1", "NEXT"} << qint64(3) << false << -1;
    QTest::newRow("backward GOTO") << QStringList{"$AGAIN", "VISITS += 1", "GOTO AGAIN"} << qint64(4) << true << 2;
    QTest::newRow("RESTART") << QStringList{"VISITS += 1", "RESTART"} << qint64(4) << true << 1;
}

void TestAstAnalysis::runtimeLoopGuards() {
    QFETCH(QStringList, body);
    QFETCH(qint64, visits);
    QFETCH(bool, limited);
    QFETCH(int, diagnosticLine);
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    runner.setLoopIterationLimit(3);
    runner.setStepLimit(100);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    const QString script = QStringLiteral("RUNTIME.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("RUNTIME.ERH"), {"#DIM VISITS", "#DIM LIMIT_VALUE", "#DIM BOUND_CALLS"}, true));
    QVERIFY(loadFixture(table, script, QStringList{"@MAIN"} + body
        + QStringList{"QUIT", "@LIMIT_METHOD", "#FUNCTION", "BOUND_CALLS += 1", "RETURNF LIMIT_VALUE"}));
    table.markLoadComplete();
    storage.setGlobalInt1D(QStringLiteral("LIMIT_VALUE"), 0, 3, eravar::kGlobalScope);
    table.setEntryPoint(QStringLiteral("MAIN"));
    state.setExecState(ExecState::Continue);
    QList<ScriptDiagnostic> diagnostics;
    connect(&runner, &ScriptRunner::diagnosticReported, this,
            [&](const ScriptDiagnostic& diagnostic) { diagnostics.append(diagnostic); });
    ExecState result = ExecState::Continue;
    for (int i = 0; i < 100 && result == ExecState::Continue; ++i) result = runner.runSlice(1, 25);
    QCOMPARE(result, limited ? ExecState::Error : ExecState::Halt);
    QCOMPARE(storage.getGlobalInt1D(QStringLiteral("BOUND_CALLS"), 0, eravar::kGlobalScope),
             body.first().contains(u"LIMIT_METHOD()") ? qint64(1) : qint64(0));
    QCOMPARE(storage.getGlobalInt1D(QStringLiteral("VISITS"), 0, eravar::kGlobalScope), visits);
    QCOMPARE(diagnostics.size(), limited ? 1 : 0);
    if (limited) {
        QVERIFY(diagnostics.first().message.contains(QStringLiteral("迭代上限")));
        const auto opener = findLine(table, script, body.at(diagnosticLine));
        QCOMPARE(diagnostics.first().position, table.script(script)->lines.at(opener.line).position.toString());
    }
}

namespace {
const QString parallelScript = QStringLiteral("PARALLEL.ERB");
const QString parallelInput = QStringLiteral("INPUTS_DATA");

struct CountedLoopFixture {
    VariableStorage storage;
    ProcessState state;
    EraParseTable table{&state};
    ExecutionEngine engine{&storage, nullptr};
    ExpressionEvaluator evaluator;
    ScriptRunner runner{&table, &engine, &state, &storage};

    bool load(const QStringList& body) {
        engine.setParseTable(&table);
        engine.setExpressionEvaluator(&evaluator);
        runner.setExpressionEvaluator(&evaluator);
        table.setExpressionEvaluator(&evaluator);
        table.setVariableStorage(&storage);
        if (!loadFixture(table, QStringLiteral("PARALLEL.ERH"), {"#DIM INPUTS_DATA, 1000"}, true)
            || !loadFixture(table, parallelScript, QStringList{"@MAIN"} + body
                + QStringList{"RESULT = A:0 + C:999 + B + COUNT", "QUIT"})) return false;
        table.markLoadComplete();
        storage.setSaveVariableTable(&table.variableTable());
        table.setEntryPoint(QStringLiteral("MAIN"));
        storage.setB(0, -90);
        storage.setCount(0, -91);
        for (int i = 0; i < 1000; ++i) {
            storage.setA(i, -1000 - i);
            storage.setC(i, 2000 + i);
        }
        return true;
    }

    void seedInput(bool overflow = false) {
        for (int i = 0; i < 1000; ++i)
            storage.setGlobalInt1D(parallelInput, i, i + 5, eravar::kGlobalScope);
        if (overflow)
            storage.setGlobalInt1D(parallelInput, 210, std::numeric_limits<qint64>::max(), eravar::kGlobalScope);
    }

    const astanalysis::LoopFact* loopFact(int head) const {
        const auto* program = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
        if (!program) return nullptr;
        const auto loops = program->loops.constFind(parallelScript);
        if (loops == program->loops.cend()) return nullptr;
        const auto fact = loops->constFind(head);
        return fact == loops->cend() ? nullptr : &fact.value();
    }

    QMap<QString, QList<qint64>> values() const {
        QMap<QString, QList<qint64>> snapshot;
        for (const auto& name : {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C"),
                                QStringLiteral("COUNT"), QStringLiteral("RESULT"), parallelInput}) {
            const auto slot = storage.resolveSlot(name, {0}, eravar::kGlobalScope, OperandType::Int);
            snapshot.insert(name, QList<qint64>(slot.integers.begin(), slot.integers.end()));
        }
        return snapshot;
    }
};

enum class ParallelOutcome { Declined, Committed, Failed };
} // namespace

void TestAstAnalysis::parallelLoopCommit_data() {
    using Dependence = astanalysis::LoopDependence;
    using Outcome = ParallelOutcome;
    QTest::addColumn<QStringList>("body");
    QTest::addColumn<Dependence>("dependence");
    QTest::addColumn<Outcome>("outcome");
    QTest::addColumn<int>("threads");
    QTest::addColumn<int>("liveSize");
    const auto forRow = [](const char* name, const char* opener, Outcome outcome,
                           int threads = 3, int liveSize = 1000) {
        QTest::newRow(name) << QStringList{opener, "A:B = INPUTS_DATA:B + B", "A:B = A:B * 2", "NEXT"}
                            << Dependence::Independent << outcome << threads << liveSize;
    };
    forRow("empty FOR", "FOR B, 4, 4", Outcome::Declined);
    forRow("single iteration", "FOR B, 4, 5", Outcome::Declined);
    forRow("below dispatch threshold", "FOR B, 0, 255", Outcome::Declined);
    forRow("at dispatch threshold", "FOR B, 0, 256", Outcome::Committed);
    forRow("folded dispatch threshold", "FOR B, 3 - 3, 2 * 128", Outcome::Committed);
    forRow("one available thread", "FOR B, 0, 256", Outcome::Declined, 1);
    forRow("both legal index boundaries", "FOR B, 0, 1000", Outcome::Committed);
    forRow("negative step", "FOR B, 511, -1, -1", Outcome::Committed);
    forRow("positive stride", "FOR B, 0, 800, 2", Outcome::Committed);
    forRow("negative stride past end", "FOR B, 999, 1, -3", Outcome::Committed);
    forRow("runtime allocation boundary", "FOR B, 0, 512", Outcome::Declined, 3, 510);
    QTest::newRow("empty REPEAT") << QStringList{"REPEAT 0", "A:COUNT = 1", "REND"}
        << Dependence::Independent << Outcome::Declined << 3 << 1000;
    QTest::newRow("repeat") << QStringList{"REPEAT 512", "A:COUNT = COUNT + 7", "REND"}
        << Dependence::Independent << Outcome::Committed << 3 << 1000;
    QTest::newRow("no writes") << QStringList{"FOR B, 0, 512", "NEXT"}
        << Dependence::Independent << Outcome::Declined << 3 << 1000;
    QTest::newRow("index below zero") << QStringList{"FOR B, -1, 512", "A:B = B", "NEXT"}
        << Dependence::Unknown << Outcome::Declined << 3 << 1000;
    QTest::newRow("index at upper bound") << QStringList{"FOR B, 512, 1001", "A:B = B", "NEXT"}
        << Dependence::Unknown << Outcome::Declined << 3 << 1000;
    QTest::newRow("cross-iteration write-write overlap")
        << QStringList{"FOR B, 0, 512", "A:B = B", "A:(B + 1) = B * 2", "NEXT"}
        << Dependence::MayDepend << Outcome::Declined << 3 << 1000;
    QTest::newRow("disjoint writes with affine indices")
        << QStringList{"FOR B, 0, 400", "A:(2 * B) = B", "A:(2 * B + 1) = B * 2", "NEXT"}
        << Dependence::Independent << Outcome::Committed << 3 << 1000;
    QTest::newRow("branch fallback")
        << QStringList{"FOR B, 0, 512", "IF B < 128", "A:B = B", "ELSEIF B < 256", "C:B = B + 1",
                       "ELSE", "A:B = C:B + 2", "ENDIF", "NEXT"}
        << Dependence::Independent << Outcome::Declined << 3 << 1000;
    QTest::newRow("worker failure then replay")
        << QStringList{"FOR B, 0, 512", "A:B = B", "C:B = A:B + INPUTS_DATA:B", "NEXT"}
        << Dependence::Independent << Outcome::Failed << 3 << 1000;
}

void TestAstAnalysis::parallelLoopCommit() {
    QFETCH(QStringList, body);
    QFETCH(astanalysis::LoopDependence, dependence);
    QFETCH(ParallelOutcome, outcome);
    QFETCH(int, threads);
    QFETCH(int, liveSize);
    using Status = ParallelLoopExecution::Status;
    CountedLoopFixture serial, candidate;
    QVERIFY(serial.load(body));
    QVERIFY(candidate.load(body));
    const bool failure = outcome == ParallelOutcome::Failed;
    serial.seedInput(failure);
    candidate.seedInput(failure);
    if (liveSize != 1000) {
        for (auto* fixture : {&serial, &candidate}) {
            QVERIFY(fixture->storage.loadVariableSizesFromText(QStringLiteral("A,%1").arg(liveSize),
                                                               QStringLiteral("live size fixture")));
            QCOMPARE(fixture->storage.fixedSystemIntSize(QStringLiteral("A")), std::optional<int>(liveSize));
        }
    }
    const auto before = candidate.values();
    QCOMPARE(before, serial.values());
    const ExecState serialResult = serial.runner.runToCompletion();
    if (failure) {
        QCOMPARE(serialResult, ExecState::Halt);
        QCOMPARE(serial.storage.getC(210), std::numeric_limits<qint64>::max());
    }

    const auto opener = findLine(candidate.table, parallelScript, body.first());
    const auto* fact = candidate.loopFact(opener.line);
    QVERIFY(fact);
    QCOMPARE(fact->dependence, dependence);
    const int resume = fact->tail.line + 1;
    QSemaphore entered, release;
    QThreadPool pool;
    pool.setMaxThreadCount(threads);
    for (int i = 0; i < threads; ++i) pool.start([&] { entered.release(); release.acquire(); });
    const bool allEntered = entered.tryAcquire(threads, 5000);
    auto job = allEntered ? ParallelLoopExecution::start(candidate.table, candidate.storage, opener, &pool) : nullptr;
    const auto queued = job ? job->tryCommit() : Status::Failed;
    const auto whileQueued = candidate.values();
    release.release(threads);
    QVERIFY(allEntered);
    QVERIFY(pool.waitForDone(5000));
    QCOMPARE(bool(job), outcome != ParallelOutcome::Declined);
    QCOMPARE(whileQueued, before);
    QCOMPARE(candidate.values(), before);
    if (job) {
        QCOMPARE(queued, Status::Pending);
        auto foreign = Status::Pending;
        pool.start([&] { foreign = job->tryCommit(); });
        QVERIFY(pool.waitForDone(5000));
        QCOMPARE(foreign, Status::WrongThread);
        const auto commit = failure ? Status::Failed : Status::Committed;
        QCOMPARE(job->tryCommit(), commit);
        QCOMPARE(job->tryCommit(), commit);
        if (failure) QCOMPARE(candidate.values(), before);
        else candidate.table.setPosition(parallelScript, resume, false);
    }
    QCOMPARE(candidate.runner.runToCompletion(), serialResult);
    QCOMPARE(candidate.values(), serial.values());
}

void TestAstAnalysis::parallelLoopDiscard_data() {
    QTest::addColumn<QString>("mode");
    for (const char* mode : {"input changed", "output changed", "reload", "abandoned"})
        QTest::newRow(mode) << QString::fromLatin1(mode);
}

void TestAstAnalysis::parallelLoopDiscard() {
    QFETCH(QString, mode);
    using Status = ParallelLoopExecution::Status;
    const QString open = QStringLiteral("FOR B, 0, 512");
    const QStringList body{open, "A:B = B", "C:B = A:B + INPUTS_DATA:B", "NEXT"};
    CountedLoopFixture serial, candidate;
    QVERIFY(serial.load(body));
    QVERIFY(candidate.load(body));
    serial.seedInput();
    candidate.seedInput();
    const auto line = findLine(candidate.table, parallelScript, open);
    QThreadPool pool;
    pool.setMaxThreadCount(3);
    auto job = ParallelLoopExecution::start(candidate.table, candidate.storage, line, &pool);
    QVERIFY(job);
    for (auto* fixture : {&serial, &candidate}) {
        if (mode == u"input changed") fixture->storage.setGlobalInt1D(parallelInput, 5, 400, eravar::kGlobalScope);
        if (mode == u"output changed") fixture->storage.setA(5, 400);
    }
    if (mode == u"reload") {
        QVERIFY(candidate.table.beginIncrementalLoad());
        candidate.table.markLoadComplete();
        candidate.table.setEntryPoint(QStringLiteral("MAIN"));
    }
    if (mode == u"abandoned") job.reset();
    QVERIFY(pool.waitForDone(5000));
    if (job) {
        QCOMPARE(job->tryCommit(), Status::Stale);
        QCOMPARE(job->tryCommit(), Status::Stale);
    }
    QCOMPARE(candidate.values(), serial.values());
    QCOMPARE(candidate.runner.runToCompletion(), serial.runner.runToCompletion());
    QCOMPARE(candidate.values(), serial.values());
}

void TestAstAnalysis::stringVariableUses() {
    VariableStorage storage;
    ExecutionEngine engine(&storage, nullptr); // installs GETVAR in the expression registry
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("STRINGS.ERB");
    QVERIFY(loadFixture(table, script, {
        "@FORMAT_TEXT",
        "#DIMS MESSAGE_TEXT",
        "#DIM NAMED_LOCAL",
        "PRINTFORML text: %MESSAGE_TEXT% {NAMED_LOCAL}",
        "PRINTV GETVAR(\"NAMED_LOCAL:0\")",
        "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto form = findLine(table, script, u"PRINTFORML text: %MESSAGE_TEXT% {NAMED_LOCAL}");
    const auto lookup = findLine(table, script, u"PRINTV GETVAR(\"NAMED_LOCAL:0\")");
    QVERIFY(findLineFact(facts->stringVariables, form, u"MESSAGE_TEXT"));
    QVERIFY(findLineFact(facts->stringVariables, form, u"NAMED_LOCAL"));
    QVERIFY(findLineFact(facts->stringVariables, lookup, u"NAMED_LOCAL"));
}

void TestAstAnalysis::fixedStringReads() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("FIXED_STRINGS.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "#DIMS WORDS, 3", "#DIMS GRID_WORDS, 2, 3", "#DIMS CONST WORD = \"fixed\"",
        "GRID_WORDS:1:(1 + 1) '= WORD", "PRINTSL GRID_WORDS:1:2",
        "WORDS:(1 + 1) '= WORD", "PRINTSL WORDS:2",
        "IF LOCAL:0", "WORDS:1 '= \"left\"", "ELSE", "WORDS:1 '= \"right\"", "ENDIF",
        "PRINTSL WORDS:1", "CALL MUTATE", "PRINTS WORDS:2", "RETURN",
        "@MUTATE", "RETURN",
    }));
    table.markLoadComplete();
    const auto astAt = [&](QStringView source, int arg) {
        const int pc = findLine(table, script, source).line;
        return pc < 0 ? QSharedPointer<ExpressionNode>{} : table.script(script)->lines.at(pc).arguments.at(arg).ast;
    };
    const auto fixedGrid = astAt(u"PRINTSL GRID_WORDS:1:2", 0);
    QVERIFY(fixedGrid);
    QCOMPARE(fixedGrid->kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const LiteralNode&>(*fixedGrid).strValue(), QStringLiteral("fixed"));
    const auto fixed = astAt(u"PRINTSL WORDS:2", 0);
    const auto finite = astAt(u"PRINTSL WORDS:1", 0);
    const auto afterCall = astAt(u"PRINTS WORDS:2", 0);
    const auto lhs = astAt(u"WORDS:(1 + 1) '= WORD", 0);
    QVERIFY(fixed && finite && afterCall && lhs);
    QCOMPARE(fixed->kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const LiteralNode&>(*fixed).strValue(), QStringLiteral("fixed"));
    QCOMPARE(finite->kind(), NodeKind::Variable);
    QCOMPARE(afterCall->kind(), NodeKind::Variable);
    QCOMPARE(lhs->kind(), NodeKind::Variable);
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const auto* fact = findLineFact(facts->finiteStringReads, findLine(table, script, u"PRINTSL WORDS:1"), u"WORDS");
    QVERIFY(fact);
    QCOMPARE(fact->candidates, (QStringList{QStringLiteral("left"), QStringLiteral("right")}));
}

void TestAstAnalysis::stringWritesAndJoin() {
    ProcessState state;
    VariableStorage storage;
    ExecutionEngine engine(&storage, nullptr);
    EraParseTable table(&state, &engine);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    const QString header = QStringLiteral("STRING_WRITES.ERH");
    const QString script = QStringLiteral("STRING_WRITES.ERB");
    QVERIFY(loadFixture(table, header, {"#DIMS WORDS, 2, 3", "#DIMS LINEAR_WORDS, 2"}, true));
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "LOCAL:0 = 0", "WORDS:1:(LOCAL:0++) = raw", "WORDS:1:(LOCAL:0++) '= \"expr\"",
        "WORDS:1:0 += CHANGE()", "WORDS:1:1 '= STRJOIN(WORDS:1:2, \"|\", 0, COUNT_CHANGE())",
        "WORDS:1:2 '= STRJOIN(WORDS:1:2, \"|\", 3, 0)", "RETURN LOCAL:0",
        "@CHANGE", "#FUNCTIONS", "WORDS:1:0 '= \"intermediate\"", "RETURNF \"+append\"",
        "@COUNT_CHANGE", "#FUNCTION", "WORDS:1:0 '= WORDS:1:0 + \"+count\"", "RETURNF 2",
        "@BAD_WRITE", "LOCAL:0 = 4294967296", "WORDS:1:0 '= \"guard\"",
        "WORDS:1:(LOCAL:0) '= \"wrong\"", "RETURN",
        "@BAD_LINEAR", "LOCAL:0 = 2", "LINEAR_WORDS:(LOCAL:0) '= \"wrong\"", "RETURN",
        "@BAD_LIST", "LOCAL:0 = 2", "WORDS:1:2 '= \"end\"",
        "WORDS:1:(LOCAL:0) '= \"wrong\", \"extra\"", "RETURN",
        "@BAD_JOIN", "LOCAL:0 = 9223372036854775807", "WORDS:1:0 '= \"guard\"",
        "WORDS:1:0 '= STRJOIN(WORDS:1:2, \"|\", 1, LOCAL:0)", "RETURN",
        "@NEGATIVE_JOIN", "LOCAL:0 = -1", "WORDS:1:0 '= STRJOIN(WORDS:1:2, \"|\", 0, LOCAL:0)", "RETURN",
    }));
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();
    const auto pc = findLine(table, script, u"WORDS:1:0 += CHANGE()").line;
    const auto* instruction = table.instructionAt(script, pc);
    QVERIFY(instruction && instruction->arguments.first().value);
    const auto& target = static_cast<const execution::Variable&>(*instruction->arguments.first().value);
    QVERIFY(target.fixedOffset.has_value());
    QCOMPARE(*target.fixedOffset, qint64(3));
    const auto valueAt = [&](int index) { return storage.getStringSlot(QStringLiteral("WORDS"), {1, index}, 0).text; };
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(2));
    QCOMPARE(valueAt(0), QStringLiteral("raw+append+count"));
    QCOMPARE(valueAt(1), QStringLiteral("raw+append+count|expr"));
    QVERIFY(valueAt(2).isEmpty());
    table.setEntryPoint(QStringLiteral("BAD_WRITE"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QCOMPARE(valueAt(0), QStringLiteral("guard"));
    table.setEntryPoint(QStringLiteral("BAD_LINEAR"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QVERIFY(storage.getStringSlot(QStringLiteral("LINEAR_WORDS"), {2}, 0).text.isEmpty());
    table.setEntryPoint(QStringLiteral("BAD_LIST"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QCOMPARE(valueAt(2), QStringLiteral("end"));
    table.setEntryPoint(QStringLiteral("BAD_JOIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QCOMPARE(valueAt(0), QStringLiteral("guard"));
    table.setEntryPoint(QStringLiteral("NEGATIVE_JOIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Error);
    QCOMPARE(valueAt(0), QStringLiteral("guard"));
}

void TestAstAnalysis::optimizedStringAssignments() {
    ProcessState state;
    VariableStorage storage;
    GameBaseData gameBase;
    gameBase.set(QStringLiteral("タイトル"), QStringLiteral("Test game"));
    gameBase.set(QStringLiteral("バージョン"), QStringLiteral("1.2"));
    storage.setWindowTitle(gameBase.windowTitle());
    QSignalSpy titleChanges(&storage, &VariableStorage::windowTitleChanged);
    ExecutionEngine engine(&storage, &gameBase);
    EraParseTable table(&state, &engine);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setGameBaseData(&gameBase);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    const QString script = QStringLiteral("TITLE.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("TITLE.ERH"), {
        "#DIMS TITLE_OUTPUT, 2", "#DIMS CONST eraTW_Version = \"1.2\"", "#DIMS CONST eraTW_SubVersion = \"beta\"",
    }, true));
    QVERIFY(loadFixture(table, script, {
        "@MAIN",
        "WINDOW_TITLE = %GAMEBASE_TITLE% %eraTW_Version% %eraTW_SubVersion%",
        "TITLE_OUTPUT:0 '= WINDOW_TITLE",
        "TITLE_OUTPUT:1 '= \"first\"", "PRINTSL TITLE_OUTPUT:1", "TITLE_OUTPUT:1 '= \"second\"",
        "WINDOW_TITLE '= NEXT_TITLE()", "TITLE_OUTPUT:1 '= WINDOW_TITLE", "RETURN",
        "@NEXT_TITLE", "#FUNCTIONS", "RETURNF WINDOW_TITLE + \"!\"",
    }));
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();
    const auto irAt = [&](QStringView source) { return table.instructionAt(script, findLine(table, script, source).line); };
    const auto* title = irAt(u"WINDOW_TITLE = %GAMEBASE_TITLE% %eraTW_Version% %eraTW_SubVersion%");
    const auto* dead = irAt(u"TITLE_OUTPUT:1 '= \"first\"");
    const auto* dynamic = irAt(u"WINDOW_TITLE '= NEXT_TITLE()");
    using Kind = execution::Instruction::StringAssignment::Kind;
    QVERIFY(title && title->details && title->details->stringAssignment);
    QCOMPARE(title->details->stringAssignment->kind, Kind::SetWindowTitle);
    QCOMPARE(title->details->stringAssignment->title, QStringLiteral("Test game 1.2 beta"));
    QVERIFY(title->arguments.isEmpty());
    QVERIFY(dead && dead->details && dead->details->stringAssignment);
    QCOMPARE(dead->details->stringAssignment->kind, Kind::Elide);
    QVERIFY(dead->arguments.isEmpty());
    QVERIFY(dynamic && !dynamic->arguments.isEmpty());
    const auto* last = irAt(u"TITLE_OUTPUT:1 '= WINDOW_TITLE");
    QVERIFY(last && !last->arguments.isEmpty());
    const int deadPc = findLine(table, script, u"TITLE_OUTPUT:1 '= \"first\"").line;
    QCOMPARE(table.script(script)->lines.at(deadPc).arguments.size(), 2);
    QCOMPARE(storage.windowTitle(), QStringLiteral("Test game 1.2"));
    QVERIFY(titleChanges.isEmpty());
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getStringSlot(QStringLiteral("TITLE_OUTPUT"), {0}, 0).text, QStringLiteral("Test game 1.2 beta"));
    QCOMPARE(storage.getStringSlot(QStringLiteral("TITLE_OUTPUT"), {1}, 0).text, QStringLiteral("Test game 1.2 beta!"));
    QCOMPARE(titleChanges.size(), 2);
    QCOMPARE(storage.windowTitle(), QStringLiteral("Test game 1.2 beta!"));
}

void TestAstAnalysis::htmlStringPaths() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("HTML.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN",
        "IF LOCAL:0",
        "LOCALS:0 '= \"<b><img src='images/\"",
        "LOCALS:1 '= \"red.png' srcb='images/red_hover.png'></b>\"",
        "ELSE",
        "LOCALS:0 '= \"<i><img src='images/\"",
        "LOCALS:1 '= \"blue.png'></i>\"",
        "ENDIF",
        "LOCALS:2 '= LOCALS:0",
        "LOCALS:2 += LOCALS:1",
        "HTML_PRINTC LOCALS:2, 10",
        "GOTO REACHABLE",
        "LOCALS:2 '= \"unreachable\"",
        "$REACHABLE",
        "HTML_PRINT_ISLAND LOCALS:2",
        "RETURN",
        "@OTHER",
        "SIF LOCAL:0",
        "LOCALS:2 '= \"<b>\"",
        "HTML_PRINT LOCALS:2",
        "LOCALS:2 '= \"<b>\"",
        "CALL MAY_WRITE",
        "HTML_PRINTLC LOCALS:2",
        "RETURN",
        "@MAY_WRITE",
        "LOCALS:2 '= \"changed\"",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    QCOMPARE(facts->htmlStrings.size(), 2);
    QCOMPARE(facts->htmlStrings.at(0).line, findLine(table, script, u"HTML_PRINTC LOCALS:2, 10"));
    QCOMPARE(facts->htmlStrings.at(1).line, findLine(table, script, u"HTML_PRINT_ISLAND LOCALS:2"));
    for (const auto& fact : facts->htmlStrings) {
        QCOMPARE(fact.candidates.size(), 2);
        QCOMPARE(fact.candidates.at(0).text, QStringLiteral("<b><img src='images/red.png' srcb='images/red_hover.png'></b>"));
        QCOMPARE(fact.candidates.at(0).imageSources,
                 (QStringList{"images/red.png", "images/red_hover.png"}));
        QCOMPARE(fact.candidates.at(1).text, QStringLiteral("<i><img src='images/blue.png'></i>"));
        QCOMPARE(fact.candidates.at(1).imageSources, QStringList{"images/blue.png"});
        QVERIFY(fact.candidates.at(0).problems.isEmpty());
        QVERIFY(fact.candidates.at(1).problems.isEmpty());
    }
}

void TestAstAnalysis::htmlLowersToOperations() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("HTML_IR.ERB");
    const QString literal = QStringLiteral(R"erb(HTML_PRINTC "&lt;<b>x</b><br>y\nz\nq")erb");
    const QString traced = QStringLiteral("HTML_PRINT LOCALS:1");
    const QString dynamic = QStringLiteral("HTML_PRINTLC LOCALS:0");
    QVERIFY(loadFixture(table, script, {"@MAIN", literal,
        R"erb(LOCALS:1 '= (LOCAL:0 ? "a<br>b" # "c\nd"))erb", traced, dynamic, "RETURN"}));
    table.markLoadComplete();
    const auto* compiled = table.instructionAt(script, findLine(table, script, literal).line);
    QVERIFY(compiled && compiled->details && compiled->details->htmlOperations);
    const auto& parts = compiled->details->htmlOperations->parts;
    using Kind = PrintTemplatePart::Kind;
    QCOMPARE(parts.size(), 10);
    QCOMPARE(parts.at(0).text, QStringLiteral("<"));
    QCOMPARE(parts.at(1).kind, Kind::Style);
    QCOMPARE(parts.at(4).kind, Kind::Break);
    QCOMPARE(parts.at(5).text, QStringLiteral("y"));
    QCOMPARE(parts.at(6).kind, Kind::Break);
    QCOMPARE(parts.at(7).text, QStringLiteral("z"));
    QCOMPARE(parts.at(8).kind, Kind::Break);
    QCOMPARE(parts.at(9).text, QStringLiteral("q"));
    const auto* variants = table.instructionAt(script, findLine(table, script, traced).line);
    QVERIFY(variants && variants->details);
    QCOMPARE(variants->details->htmlVariants.size(), 2);
    for (const auto& candidate : variants->details->htmlVariants) {
        QVERIFY(candidate.operations);
        QCOMPARE(candidate.operations->parts.size(), 3);
        QCOMPARE(candidate.operations->parts.at(1).kind, Kind::Break);
    }
    const auto* runtime = table.instructionAt(script, findLine(table, script, dynamic).line);
    QVERIFY(runtime && (!runtime->details || (!runtime->details->htmlOperations
                                               && runtime->details->htmlVariants.isEmpty())));
}

void TestAstAnalysis::htmlBindsLayoutAttributes() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("LAYOUT_IR.ERB");
    const QString literal = QStringLiteral(R"erb(HTML_PRINT_ISLAND "<p align='CeNtEr'><nobr><div rect='10px,20,120px,80' margin='5,2px' padding='3px' border='1px' radius='4px,10'><font color='red'><b><button value='007' title='a<br>b'><img src='icon' srcb='hover' width='90' height='16px'></button></b></font><shape type='space' param='1, 2'><br/></div></nobr></p>")erb");
    const QString mixed = QStringLiteral(R"erb(HTML_PRINT @"<b><img src='%LOCALS:0%' height='11' %LOCALS:1% width='90' %LOCALS:2%>[%LOCALS:3,1,LEFT%]</b>")erb");
    const QString bad = QStringLiteral(R"erb(HTML_PRINTLC "<button pos='bad'>text</button>")erb");
    const QString propagated = QStringLiteral("HTML_PRINT LOCALS:3");
    QVERIFY(loadFixture(table, script, {"@MAIN", literal, mixed, bad,
        R"erb(LOCALS:3 '= "<p align='right'><button value='abc'>text</button></p>")erb", propagated, "RETURN"}));
    table.markLoadComplete();
    using Kind = PrintTemplatePart::Kind;
    using Align = PrintTemplatePart::Align;
    const auto* instruction = table.instructionAt(script, findLine(table, script, literal).line);
    QVERIFY(instruction && instruction->details && instruction->details->htmlOperations);
    const auto& operations = *instruction->details->htmlOperations;
    QVERIFY(operations.problems.isEmpty());
    QList<Kind> kinds;
    for (const auto& part : operations.parts) kinds.append(part.kind);
    QCOMPARE(kinds, (QList<Kind>{Kind::Alignment, Kind::NoWrap, Kind::Division, Kind::Style, Kind::Style,
                                 Kind::Button, Kind::Image, Kind::EndButton, Kind::EndStyle, Kind::EndStyle,
                                 Kind::Shape, Kind::Break, Kind::EndDivision, Kind::EndNoWrap, Kind::EndAlignment}));
    QCOMPARE(operations.parts.at(0).align, Align::Center);
    const auto& div = operations.parts.at(2);
    QCOMPARE(div.x, 10);
    QCOMPARE(div.width, 120);
    QVERIFY(div.xposIsPixels && div.widthIsPixels && !div.yposIsPixels && !div.heightIsPixels);
    QCOMPARE(div.insetPxSum, (QList<int>{4, 6, 4, 6}));
    QCOMPARE(div.insetRelSum, (QList<int>{5, 0, 5, 0}));
    QCOMPARE(div.radiusPx, (QList<int>{4, 0, 4, 0}));
    QCOMPARE(div.radiusRel, (QList<int>{0, 10, 0, 10}));
    QCOMPARE(operations.parts.at(3).style.color, QColor("red"));
    QVERIFY(operations.parts.at(4).style.bold);
    const auto& button = operations.parts.at(5);
    QVERIFY(button.buttonNumber && *button.buttonNumber == 7);
    QCOMPARE(button.buttonValue, QStringLiteral("007"));
    QCOMPARE(button.tooltip, QStringLiteral("a<br>b"));
    QCOMPARE(button.tooltipText, QStringLiteral("a\nb"));
    const auto& image = operations.parts.at(6);
    QCOMPARE(image.text, QStringLiteral("icon"));
    QCOMPARE(image.imageAlt, QStringLiteral("hover"));
    QCOMPARE(image.width, 90);
    QCOMPARE(image.height, 16);
    QCOMPARE(image.divisionLine, 0);
    QVERIFY(!image.widthIsPixels && image.heightIsPixels);
    QCOMPARE(operations.parts.at(10).shapeParams, (QList<int>{1, 2}));
    QVERIFY(operations.parts.at(10).transparentShape);

    const auto* mixedInstruction = table.instructionAt(script, findLine(table, script, mixed).line);
    QVERIFY(mixedInstruction && !mixedInstruction->arguments.isEmpty());
    const auto expr = mixedInstruction->arguments.first().value;
    QVERIFY(expr && expr->markupTemplate);
    const auto& program = *expr->markupTemplate;
    QCOMPARE(program.parts.at(0).kind, Kind::Style);
    QVERIFY(program.parts.at(0).style.bold && program.parts.at(0).attributes.isEmpty());
    const auto& imageOp = program.parts.at(1);
    QCOMPARE(imageOp.kind, Kind::Image);
    QCOMPARE(imageOp.literalAttributes.value(QStringLiteral("width")), QStringLiteral("90"));
    QCOMPARE(imageOp.attributeOrder, QStringList{QStringLiteral("src")});
    QCOMPARE(imageOp.tagHoleIds, (QList<int>{1, 2}));
    const QStringList values{QStringLiteral("width='999px'"),
                             QStringLiteral("WIDTH='99px' height='15px'"),
                             QStringLiteral("height='16px'"), QStringLiteral("<em>&#10;</em>")};
    const auto expanded = PrintTemplateCompiler::evaluateOccurrences(program, [&](const execution::Expr&, int id) {
        return QVariant(values.at(id));
    });
    QCOMPARE(expanded.parts.at(1).text, values.first());
    QCOMPARE(expanded.parts.at(1).width, 90); // Explicit width overrides the earlier hole.
    QVERIFY(!expanded.parts.at(1).widthIsPixels);
    QCOMPARE(expanded.parts.at(1).height, 16); // Last hole overrides both earlier heights.
    QVERIFY(expanded.parts.at(1).heightIsPixels);
    QCOMPARE(expanded.parts.at(3).kind, Kind::Text);
    QCOMPARE(expanded.parts.at(3).text, QStringLiteral("<em>&#10;</em>"));
    QCOMPARE(expanded.parts.at(1).divisionLine, -1);

    const auto nested = PrintTemplateCompiler::compileText(QStringLiteral(
        "<div rect='0,0,100,100'><br><div rect='5,5,50,50'><br><br><img src='inner'></div>"
        "<img src='outer'></div><img src='body'>"));
    QList<int> imageLines;
    for (const auto& part : nested.parts)
        if (part.kind == Kind::Image) imageLines.append(part.divisionLine);
    QCOMPARE(imageLines, (QList<int>{2, 1, -1}));

    const auto* fixed = table.instructionAt(script, findLine(table, script, propagated).line);
    QVERIFY(fixed && fixed->details && fixed->details->htmlOperations);
    const auto& fixedParts = fixed->details->htmlOperations->parts;
    QCOMPARE(fixedParts.at(0).align, Align::Right);
    QCOMPARE(fixedParts.at(1).buttonValue, QStringLiteral("abc"));
    QVERIFY(!fixedParts.at(1).buttonNumber);

    const auto* invalid = table.instructionAt(script, findLine(table, script, bad).line);
    QVERIFY(invalid && invalid->details && invalid->details->htmlOperations);
    QCOMPARE(invalid->details->htmlOperations->problems,
             QStringList{QStringLiteral("AttributeCanNotInterpretNum: pos")});
    int loadWarnings = 0;
    for (const auto& diagnostic : table.parseDiagnostics().all())
        if (diagnostic.message.contains(QStringLiteral("AttributeCanNotInterpretNum: pos"))) ++loadWarnings;
    QCOMPARE(loadWarnings, 1);
}

void TestAstAnalysis::htmlFiniteStringAsts() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("HTML.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN",
        "LOCALS:0 '= LOCAL:0 ? \"a\" # \"b\"",
        "HTML_PRINT LOCALS:0 + LOCALS:0",
        "HTML_PRINT (LOCAL:0 ? \"\" # \"x\")",
        "HTML_PRINT @\"value={LOCAL:0 ? 1 # 2}\"",
        "HTML_PRINT (LOCAL:0 ? \"same\" # \"same\")",
        "HTML_PRINT (LOCAL:0 ? \"known\" # LOCALS:1)",
        "HTML_PRINT (LOCAL:0++ ? \"a\" # \"b\")",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const QList<QStringList> expected{{"aa", "bb"}, {"", "x"}, {"value=1", "value=2"}, {"same"}};
    QCOMPARE(facts->htmlStrings.size(), expected.size());
    const auto& lines = table.script(script)->lines;
    for (qsizetype i = 0; i < expected.size(); ++i) {
        const auto& fact = facts->htmlStrings.at(i);
        const auto& operand = lines.at(fact.line.line).arguments.first().ast;
        QVERIFY(operand);
        QCOMPARE(fact.candidates.size(), expected.at(i).size());
        for (qsizetype j = 0; j < fact.candidates.size(); ++j) {
            const auto& candidate = fact.candidates.at(j);
            QCOMPARE(candidate.text, expected.at(i).at(j));
            QCOMPARE(candidate.span.begin, operand->span().begin);
            QCOMPARE(candidate.span.end, operand->span().end);
        }
    }
}

void TestAstAnalysis::htmlStringLoopsAndLimits() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("HTML.ERB");
    QStringList source{
        "@MAIN",
        "LOCALS:0 '= \"before\"",
        "WHILE LOCAL:0",
        "SIF LOCAL:1",
        "LOCALS:0 '= \"inside\"",
        "WEND",
        "HTML_PRINT LOCALS:0",
        "LOCALS:1 '= \"\"",
        "WHILE LOCAL:0",
        "LOCALS:1 += \"x\"",
        "WEND",
        "HTML_PRINT LOCALS:1",
        "RETURN",
        "@LIMIT",
    };
    QStringList parts;
    for (int i = 0; i < 4; ++i) parts.append(QStringLiteral("(LOCAL:%1 ? \"a\" # \"b\")").arg(i));
    const auto atLimit = QStringLiteral("HTML_PRINT ") + parts.join(QStringLiteral(" + "));
    source.append(atLimit);
    source.append(atLimit + QStringLiteral(" + (LOCAL:4 ? \"a\" # \"b\")"));
    QVERIFY(loadFixture(table, script, source));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    QCOMPARE(facts->htmlStrings.size(), 2);
    const auto& loop = facts->htmlStrings.at(0);
    QCOMPARE(loop.line, findLine(table, script, u"HTML_PRINT LOCALS:0"));
    QCOMPARE(loop.candidates.size(), 2);
    QCOMPARE(loop.candidates.at(0).text, QStringLiteral("before"));
    QCOMPARE(loop.candidates.at(1).text, QStringLiteral("inside"));
    const auto& limit = facts->htmlStrings.at(1);
    QCOMPARE(limit.line, findLine(table, script, atLimit));
    QCOMPARE(limit.candidates.size(), 16);
    QCOMPARE(limit.candidates.first().text, QStringLiteral("aaaa"));
    QCOMPARE(limit.candidates.last().text, QStringLiteral("bbbb"));
}

void TestAstAnalysis::htmlTraceDiagnostics() {
    EraParseTable table(nullptr);
    const QString script = QStringLiteral("HTML.ERB");
    QVERIFY(loadFixture(table, script, {
        "@MAIN",
        "LOCALS = <font>",
        "IF LOCAL:0",
        "LOCALS += \"a\"",
        "ELSE",
        "LOCALS += \"b\"",
        "ENDIF",
        "HTML_PRINT LOCALS",
        "SIF LOCAL:0",
        "LOCALS += \"</font>\"",
        "HTML_PRINT LOCALS, 1",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    QCOMPARE(facts->htmlStrings.size(), 2);
    QCOMPARE(facts->htmlStrings.at(1).candidates.size(), 4);
    QList<ParseDiagnostic> warnings;
    for (const auto& item : table.parseDiagnostics().all())
        if (item.origin == DiagOrigin::HtmlTrace) warnings.append(item);
    QCOMPARE(warnings.size(), 1);
    QCOMPARE(warnings.first().line, 8);
    QVERIFY(warnings.first().message.contains(QStringLiteral("UnclosedTag <font>")));

    QVERIFY(table.beginIncrementalLoad());
    QVERIFY(loadFixture(table, script, {"@MAIN", "HTML_PRINT LOCALS"}));
    table.markLoadComplete();
    QVERIFY(table.astAnalysisResults().find<astanalysis::ProgramFacts>()->htmlStrings.isEmpty());
    for (const auto& item : table.parseDiagnostics().all()) QVERIFY(item.origin != DiagOrigin::HtmlTrace);
}

void TestAstAnalysis::globalDefaultsInStorage() {
    VariableStorage storage;
    EraParseTable table(nullptr);
    table.setVariableStorage(&storage);
    const QString header = QStringLiteral("GLOBALS.ERH");
    const QString script = QStringLiteral("GLOBALS.ERB");
    QVERIFY(loadFixture(table, header, {
        "#DIM IMPLICIT_COUNT",
        "#DIM EXPLICIT_COUNT = 17",
        "#DIMS EXPLICIT_TEXT = \"ready\"",
    }, true));
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE", "IMPLICIT_COUNT = 1", "EXPLICIT_COUNT = 2",
        "EXPLICIT_TEXT '= \"later\"", "RETURN",
    }));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);

    const auto* implicit = findVariable(*facts, u"IMPLICIT_COUNT");
    const auto* explicitCount = findVariable(*facts, u"EXPLICIT_COUNT");
    const auto* text = findVariable(*facts, u"EXPLICIT_TEXT");
    QVERIFY(implicit && explicitCount && text);
    QVERIFY(implicit->scope.isEmpty() && explicitCount->scope.isEmpty() && text->scope.isEmpty());
    QCOMPARE(implicit->defaultValue, QVariant::fromValue(qint64(0)));
    QVERIFY(implicit->integerWrite && implicit->writtenValues.has_value());
    QCOMPARE(implicit->writtenValues->min, qint64(1));
    QCOMPARE(implicit->writtenValues->max, qint64(1));
    QCOMPARE(explicitCount->defaultValue, QVariant::fromValue(qint64(17)));
    QCOMPARE(text->defaultValue, QVariant(QStringLiteral("ready")));
    QCOMPARE(storage.getGlobalInt1DRaw(QStringLiteral("IMPLICIT_COUNT"), 0), qint64(0));
    QCOMPARE(storage.getGlobalInt1DRaw(QStringLiteral("EXPLICIT_COUNT"), 0), qint64(17));
    QCOMPARE(storage.getGlobalStr1DRaw(QStringLiteral("EXPLICIT_TEXT"), 0), QStringLiteral("ready"));
}

void TestAstAnalysis::bindsExecutableVariables() {
    VariableStorage storage;
    ProcessState state;
    ExecutionEngine engine(&storage, nullptr);
    EraParseTable table(&state, &engine);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);

    const QString script = QStringLiteral("BINDING.ERB");
    const QString header = QStringLiteral("BINDING.ERH");
    QVERIFY(loadFixture(table, header, {"#DIM GRID_DATA, 2, 3", "#DIM CONST COLUMN_INDEX = 1"}, true));
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "GRID_DATA:1:(COLUMN_INDEX + 1) = 40", "LOCAL:0 = 1",
        "GRID_DATA:1:(LOCAL:0++) += 3",
        "RETURN GRID_DATA:1:(COLUMN_INDEX + 1) + GRID_DATA:1:1, LOCAL:0",
    }));
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();

    const auto targetAt = [&](QStringView source) -> execution::ExprPtr {
        const auto* line = table.instructionAt(script, findLine(table, script, source).line);
        return line && !line->arguments.isEmpty() ? line->arguments.first().value : execution::ExprPtr{};
    };
    const auto expr = targetAt(u"GRID_DATA:1:(COLUMN_INDEX + 1) = 40");
    const auto update = targetAt(u"GRID_DATA:1:(LOCAL:0++) += 3");
    QVERIFY(expr && update && expr->kind() == NodeKind::Variable && update->kind() == NodeKind::Variable);
    const auto& grid = static_cast<const execution::Variable&>(*expr);
    const auto& gridUpdate = static_cast<const execution::Variable&>(*update);
    QVERIFY(grid.binding);
    QCOMPARE(grid.binding->key, QStringLiteral("GRID_DATA"));
    QCOMPARE(grid.binding->rank, 2);
    QCOMPARE(grid.binding, gridUpdate.binding);
    QCOMPARE(grid.indices().at(1)->kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const execution::Literal&>(*grid.indices().at(1)).intValue(), qint64(2));
    QCOMPARE(gridUpdate.indices().at(1)->kind(), NodeKind::UnaryOp);
    QVERIFY(grid.fixedOffset.has_value());
    QCOMPARE(*grid.fixedOffset, qint64(5));
    QVERIFY(!gridUpdate.fixedOffset.has_value());
    QVERIFY(storage.resolveCell(grid, {1, 2}, eravar::kGlobalScope, OperandType::Int).integers.size() >= 6);


    // Also exercise a typed index whose value is known but whose AST still
    // contains an operator, as can happen for operands skipped by optimizeAst.
    auto astIndex = QSharedPointer<BinaryOpNode>::create(
        QSharedPointer<LiteralNode>::create(qint64(1)), ExpressionToken(TokenType::PLUS, "+"),
        QSharedPointer<LiteralNode>::create(qint64(1)));
    astIndex->constantIndex = {2, indexbounds::ConstantIndexState::Value};
    VariableNode astGrid(QStringLiteral("GRID_DATA"));
    astGrid.addIndex(QSharedPointer<LiteralNode>::create(qint64(1)));
    astGrid.addIndex(astIndex);
    const auto lowered = execution::ExpressionLowering(&storage).lower(astGrid);
    const auto& loweredIndex = static_cast<const execution::Variable&>(*lowered).indices().at(1);
    QCOMPARE(loweredIndex->kind(), NodeKind::Literal);
    QCOMPARE(static_cast<const execution::Literal&>(*loweredIndex).intValue(), qint64(2));
    QCOMPARE(astGrid.indices().at(1)->kind(), NodeKind::BinaryOp);

    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(43));
    QCOMPARE(storage.getResult(1), qint64(2));

    // Rehashing the owner's dictionary and detaching the array buffer must
    // both leave the compiled binding pointing at the current values.
    for (int i = 0; i < 256; ++i)
        storage.setGlobalInt1DRaw(QStringLiteral("OTHER_%1").arg(i), 0, i);
    QCOMPARE(storage.readInt(storage.resolveCell(grid, {1, 2}, 0, OperandType::Int)), qint64(40));
    storage.resetGlobals();
    storage.writeInt(storage.resolveCell(grid, {1, 2}, 0, OperandType::Int), 82);
    QCOMPARE(storage.readInt(storage.resolveCell(grid, {1, 2}, 0, OperandType::Int)), qint64(82));
    QCOMPARE(storage.getGlobalInt2D(QStringLiteral("GRID_DATA"), 1, 2, 0), qint64(82));

    // Hosts can change live aliases after lowering. A compiled binding must
    // still address the same cell as the name-based API in that case.
    storage.setReference(QStringLiteral("GRID_DATA"), QStringLiteral("ALTERNATE"));
    storage.setGlobalInt1DRaw(QStringLiteral("ALTERNATE"), 1, 90);
    const auto slot = storage.resolveCell(grid, {1, 2}, eravar::kGlobalScope, OperandType::Int);
    QCOMPARE(storage.readInt(slot), qint64(90));
}

void TestAstAnalysis::directEntryAndConfiguredBounds() {
    VariableStorage storage;
    QVERIFY(storage.loadVariableSizesFromText(QStringLiteral("FLAG,4"), QStringLiteral("bounds fixture")));
    EraParseTable table(nullptr);
    table.setVariableStorage(&storage);
    const QString script = QStringLiteral("ENTRY.ERB");
    QVERIFY(loadFixture(table, script, {
        "@EXPLICIT_ENTRY", "#DIM DYNAMIC SEEDED = 7", "PRINTV SEEDED",
        "FOR I, 0, 4", "PRINTV FLAG:I", "NEXT", "CALL HELPER", "RETURN",
        "@HELPER", "RETURN",
    }));
    table.setEntryPoint(QStringLiteral("EXPLICIT_ENTRY"));
    table.markLoadComplete();
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    const int entry = functionIndex(*facts, findLine(table, script, u"@EXPLICIT_ENTRY"));
    const int helper = functionIndex(*facts, findLine(table, script, u"@HELPER"));
    QVERIFY(entry >= 0 && helper >= 0);
    QCOMPARE(facts->functions.at(entry).entryDepth, 0);
    QCOMPARE(facts->functions.at(helper).entryDepth, 1);
    QCOMPARE(facts->functions.at(helper).callDepth, std::optional<int>(0));
    QVERIFY(!findLineFact(facts->values, findLine(table, script, u"PRINTV SEEDED"), u"SEEDED"));
    const auto* index = findLineFact(facts->indices, findLine(table, script, u"PRINTV FLAG:I"), u"FLAG");
    QVERIFY(index);
    QCOMPARE(index->bounds, indexbounds::IntervalBounds::InBounds);
    QCOMPARE(index->size, 4);
}

void TestAstAnalysis::localizesScratchGlobals() {
    ProcessState state;
    VariableStorage storage;
    ExecutionEngine engine(&storage, nullptr);
    EraParseTable table(&state, &engine);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    storage.setSaveVariableTable(&table.variableTable());
    table.setGlobalLocalizationEnabled(true);

    const QString script = QStringLiteral("SCRATCH.ERB");
    QVERIFY(loadFixture(table, QStringLiteral("GLOBALS.ERH"), {
        "#DIM SCRATCH_CELL = 99", "#DIM CARRY_CELL = 3", "#DIM SAVEDATA SAVED_CELL",
        "#DIM CONDITIONAL_CELL = 5", "#DIM CALL_CELL = 0",
    }, true));
    QVERIFY(loadFixture(table, script, {
        "@MAIN", "CALL CALC, 0", "CALL OTHER", "CALL CALC, 1", "RETURN RESULT",
        "@CALC(ARG)", "CALL_CELL = 7", "CALL NESTED", "LOCAL = ARG",
        "IF ARG", "SCRATCH_CELL = 9 + LOCAL", "ELSE", "SCRATCH_CELL = 20", "ENDIF",
        "CARRY_CELL = CARRY_CELL + 1", "SAVED_CELL = 4",
        "SIF ARG", "CONDITIONAL_CELL = 8",
        "RETURN SCRATCH_CELL + CARRY_CELL + SAVED_CELL + CONDITIONAL_CELL + CALL_CELL",
        "@OTHER", "SCRATCH_CELL = 30 + 0", "RETURN SCRATCH_CELL",
        "@NESTED", "CALL_CELL = 9", "RETURN",
    }));
    table.setEntryPoint(QStringLiteral("MAIN"));
    table.markLoadComplete();
    const auto access = [&](QStringView source) {
        const auto* line = table.lineAt(script, findLine(table, script, source).line);
        if (!line || line->arguments.isEmpty() || !line->arguments.first().ast
            || line->arguments.first().ast->kind() != NodeKind::Variable) return eravar::VariableKey{};
        return static_cast<const VariableNode&>(*line->arguments.first().ast).accessKey;
    };
    const auto first = access(u"SCRATCH_CELL = 9 + LOCAL");
    const auto second = access(u"SCRATCH_CELL = 30 + 0");
    QVERIFY(first.isPrivate());
    QVERIFY(second.isPrivate());
    QVERIFY(first.scope != second.scope);
    const auto* lowered = table.instructionAt(script, findLine(table, script, u"SCRATCH_CELL = 9 + LOCAL").line);
    QVERIFY(lowered && lowered->arguments.first().value->kind() == NodeKind::Variable);
    const auto& variable = static_cast<const execution::Variable&>(*lowered->arguments.first().value);
    QVERIFY(variable.binding);
    QCOMPARE(variable.binding->key, eravar::storageKeyOf(first));
    for (const auto source : {u"CARRY_CELL = CARRY_CELL + 1", u"SAVED_CELL = 4",
                              u"CONDITIONAL_CELL = 8", u"CALL_CELL = 7", u"CALL_CELL = 9"}) {
        const auto key = access(source);
        QVERIFY(!key.isNull());
        QVERIFY(!key.isPrivate());
    }
    const auto* facts = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(facts);
    QVERIFY(std::any_of(facts->variables.cbegin(), facts->variables.cend(), [](const auto& var) {
        return var.name == u"SCRATCH_CELL" && !var.scope.isEmpty();
    }));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    QCOMPARE(storage.getResult(0), qint64(36));
    QCOMPARE(storage.getGlobalInt1D(QStringLiteral("SCRATCH_CELL"), 0, eravar::kGlobalScope), qint64(99));
    QCOMPARE(storage.allocatedSlots(eravar::storageKeyOf(first)), 0);

    QVERIFY(table.beginIncrementalLoad());
    QVERIFY(!access(u"SCRATCH_CELL = 9 + LOCAL").isPrivate());
    QVERIFY(loadFixture(table, QStringLiteral("NEW.ERB"), {"@OBSERVE", "RETURN SCRATCH_CELL"}));
    table.markLoadComplete();
    QVERIFY(!access(u"SCRATCH_CELL = 9 + LOCAL").isPrivate());
    QVERIFY(!access(u"SCRATCH_CELL = 30 + 0").isPrivate());
    QVERIFY(!storage.hasDynamicPrivateVars(first.scope));
}

void TestAstAnalysis::keepsGlobalsWithUnmodeledAccess() {
    for (const bool enabled : {false, true}) {
        VariableStorage storage;
        EraParseTable table(nullptr);
        table.setVariableStorage(&storage);
        table.setGlobalLocalizationEnabled(enabled);
        const QString script = QStringLiteral("REFLECTION.ERB");
        QVERIFY(loadFixture(table, QStringLiteral("GLOBALS.ERH"), {"#DIM SCRATCH_CELL"}, true));
        QVERIFY(loadFixture(table, script, {"@WORK", "SCRATCH_CELL = 1", "RETURN SCRATCH_CELL"}));
        if (enabled) {
            QVERIFY(loadFixture(table, QStringLiteral("REFLECTION_USER.ERB"), {
                "@OBSERVE", "RETURN GETVAR(\"SCRATCH_CELL\")",
            }));
        }
        table.markLoadComplete();
        const auto* write = table.lineAt(script, findLine(table, script, u"SCRATCH_CELL = 1").line);
        QVERIFY(write && write->arguments.first().ast->kind() == NodeKind::Variable);
        const auto& lhs = static_cast<const VariableNode&>(*write->arguments.first().ast);
        QVERIFY(!lhs.accessKey.isNull());
        QVERIFY(!lhs.accessKey.isPrivate());
    }
}

void TestAstAnalysis::dynamicPrivateAllocation() {
    VariableStorage storage;
    ExpressionEvaluator evaluator;
    EraParseTable table(nullptr);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    storage.setSaveVariableTable(&table.variableTable());
    const QString script = QStringLiteral("DYNAMIC.ERB");
    QVERIFY(loadFixture(table, script, {
        "@SYSTEM_TITLE",
        "#DIM SOURCE_ARRAY, 9",
        "#DIM DYNAMIC FROM_LOCAL, VARSIZE(\"SOURCE_ARRAY\"), 2",
        "#DIM DYNAMIC REF ALIAS, 0",
        "#DIM DYNAMIC ZERO_LENGTH, 0",
        "#DIM DYNAMIC OVER_LIMIT, 3000, 2000",
        "RETURN",
    }));
    QTest::ignoreMessage(QtWarningMsg, "[var] 动态变量 ZERO_LENGTH 声明尺寸未解析或非正数，拒绝分配");
    QTest::ignoreMessage(QtWarningMsg, "[var] 动态变量 OVER_LIMIT 声明尺寸 3000 × 2000 的元素数超过上限 4000000，拒绝分配");
    QTest::failOnWarning();
    table.markLoadComplete();

    const QString owner = table.lineAt(script, 0)->scopeKey;
    const auto scope = eravar::internName(owner);
    const auto key = [&owner](const QString& name) { return eravar::makePrivateStorageKey(owner, name); };
    const QString name = QStringLiteral("FROM_LOCAL");
    const auto* decl = table.variableTable().find(name, owner);
    QVERIFY(decl);
    QCOMPARE(decl->lengths, (QList<int>{9, 2}));
    QCOMPARE(decl->elementCount, qint64(18));

    storage.enterDynamicPrivateScope(scope);
    QCOMPARE(storage.allocatedSlots(key(name)), 18);
    QCOMPARE(storage.allocatedSlots(key(QStringLiteral("OVER_LIMIT"))), 0);
    QCOMPARE(storage.allocatedSlots(key(QStringLiteral("ZERO_LENGTH"))), 0);
    QCOMPARE(storage.allocatedSlots(key(QStringLiteral("ALIAS"))), 0);
    storage.setGlobalInt2DRaw(key(name), 8, 1, 42);
    storage.enterDynamicPrivateScope(scope);
    QCOMPARE(storage.getGlobalInt2DRaw(key(name), 8, 1), qint64(0));
    storage.leaveDynamicPrivateScope(scope);
    QCOMPARE(storage.getGlobalInt2DRaw(key(name), 8, 1), qint64(42));
    storage.leaveDynamicPrivateScope(scope);
}

QTEST_APPLESS_MAIN(TestAstAnalysis)
#include "test_ast_analysis.moc"
