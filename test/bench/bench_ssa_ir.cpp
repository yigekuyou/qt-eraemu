/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "ast/eval/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <algorithm>
#include <array>
#include <cstdio>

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

	constexpr int rounds = 200000;
	const QString repeat = QStringLiteral("REPEAT %1").arg(rounds);
	const QString script = QStringLiteral("bench_ssa_ir.ERB");
	const QStringList source{
		"@BENCH_INT_CASE", "LOCAL:0 = 0", "LOCAL:1 = 0", repeat,
		"SELECTCASE COUNT & 7", "CASE 0, 1, 2, 3, 5, 6, 7", "LOCAL:0 += 1",
		"CASE LOCAL:1++, 4", "LOCAL:0 += 3", "ENDSELECT", "REND", "RETURN LOCAL:0 + LOCAL:1",
		"@BENCH_STRING_CASE", "LOCAL:0 = 0", "LOCALS:0 '= \"缺席\"", "LOCALS:1 '= \"缺席\"", repeat,
		"SELECTCASE LOCALS:0",
		"CASE \"apple\", \"bird\", \"camel\", \"dog\", \"eel\", \"fox\", \"goat\", \"中\"", "LOCAL:0 += 2",
		"CASE LOCALS:1", "LOCAL:0 += 1", "ENDSELECT", "REND", "RETURN LOCAL:0",
		"@BENCH_CONST", repeat, "LOCAL:0 = TOLOWER(\"A中\") == TOUPPER(\"a中\")", "REND", "RETURN LOCAL:0",
		"@BENCH_PRINT", repeat, "PRINTVL 12345, \"中\", 67890", "REND", "RETURN 0",
	};
	QElapsedTimer timer;
	timer.start();
	if (!table.loadScript(script, table.buildScriptAst(script, source))) return 1;
	table.markLoadComplete();
	// Include completion of any asynchronous fragment builds in the load sample.
	if (!table.script(script)) return 1;
	(void)table.script(script)->ir();
	std::printf("load %.3f ms\n", timer.nsecsElapsed() / 1e6);

	qint64 prints = 0;
	QObject::connect(&engine, &ExecutionEngine::consolePrint, &app, [&](const QString& text, bool newline) {
		if (newline && text == u"12345中67890") ++prints;
		else std::fprintf(stderr, "unexpected print payload\n");
	});
	const struct { const char* name; qint64 result; qint64 prints; } scenarios[]{
		{"BENCH_INT_CASE", rounds + rounds * 3 / 8, 0},
		{"BENCH_STRING_CASE", rounds, 0},
		{"BENCH_CONST", 0, 0},
		{"BENCH_PRINT", 0, rounds},
	};
	for (const auto& scenario : scenarios) {
		std::array<qint64, 7> samples{};
		for (std::size_t run = 0; run <= samples.size(); ++run) {
			prints = 0;
			table.setEntryPoint(QString::fromLatin1(scenario.name));
			timer.restart();
			const auto result = runner.runToCompletion();
			const auto elapsed = timer.nsecsElapsed();
			if (result != ExecState::Halt || prints != scenario.prints
				|| storage.getSystemVariable(QStringLiteral("RESULT"), 0) != scenario.result) {
				std::fprintf(stderr, "%s incorrect result=%lld prints=%lld\n", scenario.name,
					static_cast<long long>(storage.getSystemVariable(QStringLiteral("RESULT"), 0)),
					static_cast<long long>(prints));
				return 1;
			}
			if (run != 0) samples[run - 1] = elapsed;
		}
		std::ranges::sort(samples);
		std::printf("%s median %.3f ms (%d iterations)\n", scenario.name, samples[samples.size() / 2] / 1e6, rounds);
	}
}
