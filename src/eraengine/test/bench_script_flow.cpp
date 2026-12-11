/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <QCoreApplication>
#include <QElapsedTimer>
#include <algorithm>
#include <cstdio>

#include "ast/eval/expression_evaluator.h"
#include "era_parse_table.h"
#include "ast/model/runner_instruction.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

int main(int argc, char** argv) {
	QCoreApplication app(argc, argv);
	VariableStorage storage;
	ExpressionEvaluator evaluator;
	ProcessState state;
	EraParseTable table(&state);
	ExecutionEngine engine(&storage, nullptr);
	table.setVariableStorage(&storage);
	table.setExpressionEvaluator(&evaluator);
	engine.setParseTable(&table);
	engine.setExpressionEvaluator(&evaluator);
	ScriptRunner runner(&table, &engine, &state, &storage);
	runner.setExpressionEvaluator(&evaluator);
	const QString script = QStringLiteral("bench_script_flow.ERB");
	QStringList source{
		"@BENCH_BRANCHES", "LOCAL:0 = 0", "REPEAT 200000", "IF 0", "THROW bad IF", "ELSEIF 0",
		"THROW bad ELSEIF", "ELSEIF COUNT & 1", "LOCAL:0 += 2", "ELSEIF 1", "LOCAL:0 += 1",
		"ELSE", "THROW bad ELSE", "ENDIF", "SIF 0", "THROW bad SIF", "REND", "RETURN LOCAL:0",
		"@BENCH_DYNAMIC", "LOCAL:0 = 0", "REPEAT 200000", "SELECTCASE COUNT & 3", "CASE 0",
		"LOCAL:0 += 1", "CASE 1", "LOCAL:0 += 2", "CASE 2", "LOCAL:0 += 3", "CASEELSE",
		"LOCAL:0 += 4", "ENDSELECT", "REND", "RETURN LOCAL:0",
		"@BENCH_MELDED", "LOCAL:0 = 0", "REPEAT 200000", "IF COUNT & 1",
		"LOCAL:1 = 7", "ELSE", "LOCAL:1 = 9", "ENDIF", "LOCAL:0 += LOCAL:1", "REND", "RETURN LOCAL:0",
		"@BENCH_SELECT", "LOCAL:0 = 0", "REPEAT 200000", "LOCAL:1 = (COUNT & 1) ? 7 # 9",
		"LOCAL:0 += LOCAL:1", "REND", "RETURN LOCAL:0",
		"@BENCH_LINEAR", "LOCAL:0 = 0", "REPEAT 200000", "LOCAL:0 += 1", "LOCAL:0 += 2",
		"LOCAL:0 += 3", "LOCAL:0 += 4", "REND", "RETURN LOCAL:0",
		"@BENCH_CONCAT", "LOCALS:0 '= \"ab\"", "LOCALS:1 '= \"猫😀\"", "REPEAT 200000",
		"LOCALS:2 '= LOCALS:0 + \"-\" + LOCALS:1 + \"-\" + LOCALS:0 + \"!\"",
		"REND", "RETURN LOCALS:2 == \"ab-猫😀-ab!\"",
	};
	const bool shortLead = app.arguments().contains(QStringLiteral("--if-lookahead-short"));
	const bool lookaheadOnly = shortLead || app.arguments().contains(QStringLiteral("--if-lookahead"));
	if (lookaheadOnly) {
		QString sum = QStringLiteral("LOCAL:0");
		for (int i = 0; i < 7; ++i) sum = QStringLiteral("(%1 + %1)").arg(sum);
		source = {"@BENCH_IF_LOOKAHEAD", "LOCAL:1 = 0", "REPEAT 10000", "LOCAL:0 = COUNT & 1"};
		for (int i = 0; i < (shortLead ? 16 : 64); ++i) source.append(QStringLiteral("LOCAL:2 += 1"));
		source.append({QStringLiteral("IF ") + sum + QStringLiteral(" == 128"), "LOCAL:1 += 1",
					   "ENDIF", "REND", "RETURN LOCAL:1"});
	}
	if (!table.loadScript(script, table.buildScriptAst(script, source))) return 1;
	table.markLoadComplete();
	if (lookaheadOnly) {
		// 按节点找 IF 的前瞻计划（IR 只按 NodeId 寻址）。
		const auto& ir = table.script(script)->ir();
		// 前瞻按**发起节点**索引：找一条计划，它的目标节点是 IF。
		bool found = false;
		for (int i = 0; i < ir.nodeCount() && !found; ++i) {
			const auto* plan = ir.lookahead(execution::NodeId(i), execution::SsaIr::LookaheadKind::Condition);
			if (!plan) continue;
			const auto* target = ir.instructionAt(plan->target);
			found = target && target->runnerInstruction == RunnerInstruction::If;
		}
		if (!found) return 1;
	}
	const struct { const char* entry; qint64 result; } scenarios[] = {
		{"BENCH_BRANCHES", 300000}, {"BENCH_DYNAMIC", 500000}, {"BENCH_MELDED", 1600000},
		{"BENCH_SELECT", 1600000}, {"BENCH_LINEAR", 2000000}, {"BENCH_CONCAT", 1},
		{"BENCH_IF_LOOKAHEAD", 5000},
	};
	for (const auto& scenario : scenarios) {
		if (lookaheadOnly != (QLatin1String(scenario.entry) == u"BENCH_IF_LOOKAHEAD")) continue;
		QList<qint64> samples;
		for (int run = 0; run < 8; ++run) {
			table.setEntryPoint(QString::fromLatin1(scenario.entry));
			QElapsedTimer timer;
			timer.start();
			const auto result = runner.runToCompletion();
			const qint64 elapsed = timer.nsecsElapsed();
			if (result != ExecState::Halt
				|| storage.getSystemVariable(QStringLiteral("RESULT"), 0) != scenario.result)
				return 1;
			if (run != 0) samples.append(elapsed);
		}
		std::sort(samples.begin(), samples.end());
		std::printf("%s median %.3f ms\n", scenario.entry, samples.at(3) / 1e6);
	}
}
