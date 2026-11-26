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

#include <QtTest>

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

}  // namespace

class TestAstAnalysis : public QObject {
    Q_OBJECT

private slots:
    void standalonePipeline();
    void loadHookAndResultLifetime();
    void constExpressionWalk();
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

QTEST_APPLESS_MAIN(TestAstAnalysis)
#include "test_ast_analysis.moc"
