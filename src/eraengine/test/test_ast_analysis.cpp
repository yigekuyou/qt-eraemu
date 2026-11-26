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
#include "script_runner.h"
#include "program_analysis.h"
#include "parallel_loop_execution.h"
#include "variable_storage.h"

#include <QtTest>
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
    void callGraph();
    void dynamicCallGraph();
    void privateDefaultsAndDeadStores();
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
    void htmlStringPaths();
    void htmlTraceDiagnostics();
    void globalDefaultsInStorage();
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

void TestAstAnalysis::callGraph() {
    EraParseTable table(nullptr);
    const QString main = QStringLiteral("MAIN.ERB");
    const QString sub = QStringLiteral("SUBS.ERB");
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
    QCOMPARE(fact.tail, findLine(table, script, loop.last()));
    QCOMPARE(int(fact.reason), reason);
    QCOMPARE(fact.parallelizable(), fact.dependence == astanalysis::LoopDependence::Independent);
    QCOMPARE(fact.reasonLines.isEmpty(), fact.parallelizable());
    for (const auto& location : fact.reasonLines) {
        QCOMPARE(location.script, script);
        QVERIFY(location.line >= opener && location.line <= fact.tail.line);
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

void TestAstAnalysis::parallelLoopCommit_data() {
    QTest::addColumn<QStringList>("body");
    QTest::newRow("ascending") << QStringList{"FOR B, 0, 8", "A:B = INPUTS_DATA:0 + B", "A:B = A:B * 2", "NEXT"};
    QTest::newRow("descending stride") << QStringList{"FOR B, 7, 0, -2", "A:B = INPUTS_DATA:0 + B", "A:B = A:B * 2", "NEXT"};
    QTest::newRow("repeat") << QStringList{"REPEAT 8", "A:COUNT = INPUTS_DATA:0 + COUNT", "A:COUNT = A:COUNT * 2", "REND"};
    QTest::newRow("zero iterations") << QStringList{"FOR B, 4, 4", "A:B = INPUTS_DATA:0 + B", "NEXT"};
}

void TestAstAnalysis::parallelLoopCommit() {
    QFETCH(QStringList, body);
    using Status = ParallelLoopExecution::Status;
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
    const QString script = QStringLiteral("PARALLEL.ERB");
    const QString input = QStringLiteral("INPUTS_DATA");
    QVERIFY(loadFixture(table, QStringLiteral("PARALLEL.ERH"), {"#DIM INPUTS_DATA = 5"}, true));
    QVERIFY(loadFixture(table, script, QStringList{"@MAIN"} + body + QStringList{"QUIT"}));
    table.markLoadComplete();
    const auto line = findLine(table, script, body.first());
    QThreadPool pool;
    pool.setMaxThreadCount(3);
    QSemaphore entered, release;
    for (int i = 0; i < 3; ++i) pool.start([&] { entered.release(); release.acquire(); });
    entered.acquire(3);
    storage.setB(0, -90);
    storage.setCount(0, -90);
    auto job = ParallelLoopExecution::start(table, storage, line, &pool);
    const auto before = job ? job->tryCommit() : Status::Failed;
    const auto previousA = storage.getA(0);
    const auto previousB = storage.getB(0);
    const auto previousCount = storage.getCount(0);
    release.release(3);
    QVERIFY(pool.waitForDone(5000));
    QVERIFY(job);
    const bool empty = body.first().contains(u"4, 4");
    QCOMPARE(before, empty ? Status::Committed : Status::Pending);
    QCOMPARE(previousA, 0);
    QCOMPARE(previousB, empty ? 4 : -90);
    QCOMPARE(previousCount, -90);
    if (!empty) {
        for (int i = 0; i < 8; ++i) QCOMPARE(storage.getA(i), 0);
        QCOMPARE(storage.getB(0), -90);
        QCOMPARE(storage.getCount(0), -90);
        auto foreign = Status::Pending;
        pool.start([&] { foreign = job->tryCommit(); });
        QVERIFY(pool.waitForDone(5000));
        QCOMPARE(foreign, Status::WrongThread);
    }
    QCOMPARE(job->tryCommit(), Status::Committed);
    QCOMPARE(job->tryCommit(), Status::Committed);
    QList<qint64> values;
    for (int i = 0; i < 8; ++i) {
        values.append(storage.getA(i));
        storage.setA(i, 0);
    }
    const qint64 counterB = storage.getB(0);
    const qint64 counterCount = storage.getCount(0);
    storage.setB(0, -90);
    storage.setCount(0, -90);
    table.setEntryPoint(QStringLiteral("MAIN"));
    QCOMPARE(runner.runToCompletion(), ExecState::Halt);
    for (int i = 0; i < 8; ++i) QCOMPARE(storage.getA(i), values.at(i));
    QCOMPARE(storage.getB(0), counterB);
    QCOMPARE(storage.getCount(0), counterCount);
    QCOMPARE(storage.getGlobalInt1D(input, 0, eravar::kGlobalScope), 5);
}

void TestAstAnalysis::parallelLoopDiscard_data() {
    QTest::addColumn<QString>("mode");
    for (const char* mode : {"arithmetic failure", "input changed", "output changed", "reload",
                             "dependent", "unsupported", "abandoned"})
        QTest::newRow(mode) << QString::fromLatin1(mode);
}

void TestAstAnalysis::parallelLoopDiscard() {
    QFETCH(QString, mode);
    using Status = ParallelLoopExecution::Status;
    VariableStorage storage;
    EraParseTable table(nullptr);
    table.setVariableStorage(&storage);
    const QString script = QStringLiteral("PARALLEL_FAIL.ERB");
    const QString open = QStringLiteral("FOR B, 1, 7");
    QStringList body{"A:B = B", "C:B = A:B + INPUT_DATA:B"};
    if (mode == u"dependent") body = {"A:B = A:(B - 1)"};
    if (mode == u"unsupported") body = {"IF B", "A:B = B", "ENDIF"};
    QVERIFY(loadFixture(table, QStringLiteral("PARALLEL_FAIL.ERH"), {"#DIM INPUT_DATA, 8"}, true));
    QVERIFY(loadFixture(table, script, QStringList{"@MAIN", open} + body + QStringList{"NEXT", "QUIT"}));
    table.markLoadComplete();
    storage.setSaveVariableTable(&table.variableTable());
    const auto line = findLine(table, script, open);
    const QString input = QStringLiteral("INPUT_DATA");
    storage.setB(0, 91);
    storage.setGlobalInt1D(input, 7, 0, eravar::kGlobalScope);
    if (mode == u"arithmetic failure")
        storage.setGlobalInt1D(input, 5, std::numeric_limits<qint64>::max(), eravar::kGlobalScope);
    QThreadPool pool;
    pool.setMaxThreadCount(3);
    auto job = ParallelLoopExecution::start(table, storage, line, &pool);
    if (mode == u"dependent" || mode == u"unsupported") {
        QVERIFY(!job);
        QCOMPARE(storage.getB(0), 91);
        return;
    }
    const auto* program = table.astAnalysisResults().find<astanalysis::ProgramFacts>();
    QVERIFY(program);
    const auto fact = program->loops.value(script).value(line.line);
    QCOMPARE(fact.reason, astanalysis::LoopReason::None);
    QVERIFY(job);
    if (mode == u"input changed") storage.setGlobalInt1D(input, 5, 400, eravar::kGlobalScope);
    if (mode == u"output changed") storage.setA(5, 400);
    if (mode == u"reload") {
        QVERIFY(table.beginIncrementalLoad());
        table.markLoadComplete();
    }
    if (mode == u"abandoned") job.reset();
    QVERIFY(pool.waitForDone(5000));
    if (job) {
        const auto expected = mode == u"arithmetic failure" ? Status::Failed : Status::Stale;
        QCOMPARE(job->tryCommit(), expected);
        QCOMPARE(job->tryCommit(), expected);
    }
    QCOMPARE(storage.getB(0), 91);
    for (int i = 0; i < 8; ++i) {
        QCOMPARE(storage.getA(i), i == 5 && mode == u"output changed" ? 400 : 0);
        QCOMPARE(storage.getC(i), 0);
    }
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
