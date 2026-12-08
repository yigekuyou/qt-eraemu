/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <algorithm>
#include <cstdio>
#include <vector>

#include "ast/build/ast_builder.h"
#include "ast/eval/expression_evaluator.h"
#include "console_backend.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

// One warmup followed by the requested number of samples; report the median.
// Script cases include the real REPEAT/REND runner, but exclude loading and entry
// selection. UI-model cases publish every 128 lines and once at the end; they
// do not instantiate QML or measure rendering. No wall-clock threshold is used.
namespace {
constexpr int lineCount = 10000;
constexpr int frameLines = 128;

bool run(const char* label, const QString& command, const QString& text,
         bool useConsole, bool publish, int samples,
         std::optional<execution::PrintPlan::Source> expectedSource = std::nullopt)
{
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    ExecutionEngine engine(&storage);
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    ScriptRunner runner(&table, &engine, &state, &storage);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(lineCount * 4);
    storage.setLocalStr(0, text);
    storage.setLocalStr(1, QStringLiteral("Status {123 + COUNT - COUNT}: ready"));
    const auto script = QStringLiteral("BENCH_PRINT.ERB");
    const auto entry = QStringLiteral("BENCH_PRINT");
    if (!command.isEmpty()) {
        const QStringList source{QStringLiteral("@BENCH_PRINT"),
                                 QStringLiteral("REPEAT %1").arg(lineCount), command,
                                 QStringLiteral("REND"), QStringLiteral("RETURN")};
        if (!table.loadScript(script, table.buildScriptAst(script, source))) return false;
        table.markLoadComplete();
        const auto* loaded = table.script(script);
        if (!loaded || std::any_of(loaded->lines.cbegin(), loaded->lines.cend(),
                                   [](const auto& line) { return line.isError; })) return false;
        if (expectedSource) {
            const auto* instruction = table.instructionAt(script, 2);
            if (!instruction || instruction->print.source != *expectedSource) {
                qCritical() << label << "did not lower to the expected print source";
                return false;
            }
        }
    }

    std::vector<qint64> durations;
    for (int sample = 0; sample <= samples; ++sample) {
        ConsoleBackend console;
        console.setWrappingEnabled(true);
        console.setMaxLog(lineCount + 100);
        console.setStageMode(publish);
        int emitted = 0;
        bool valid = true;
        const auto output = [&](const QString& body, bool newline) {
            ++emitted;
            if (!newline || body != text) valid = false;
            if (useConsole) {
                console.print(body);
                console.newline();
                if (publish && emitted % frameLines == 0) console.flush();
            }
        };
        QObject::connect(&engine, &ExecutionEngine::consolePrint, &console, output);
        QObject::connect(&engine, &ExecutionEngine::errorOccurred, &console,
                         [&](const QString& error) { valid = false; qCritical() << error; });
        QObject::connect(&runner, &ScriptRunner::errorOccurred, &console,
                         [&](const QString& error) { valid = false; qCritical() << error; });

        if (!command.isEmpty()) table.setEntryPoint(entry);
        QElapsedTimer timer;
        timer.start();
        if (command.isEmpty()) {
            for (int row = 0; row < lineCount; ++row) output(text, true);
        } else if (runner.runToCompletion() != ExecState::Halt) {
            valid = false;
        }
        if (publish) console.flush();
        const qint64 elapsed = timer.nsecsElapsed();
        if (!valid || emitted != lineCount) return false;
        if (useConsole && (console.lineCount() != lineCount
                           || console.lineText(0) != text
                           || console.lineText(lineCount - 1) != text)) return false;
        if (publish && console.documentModel()->rowCount() != lineCount) return false;
        if (sample > 0) durations.push_back(elapsed);
    }
    std::sort(durations.begin(), durations.end());
    std::printf("%-27s %8.3f ms / %d lines\n", label,
                durations[durations.size() / 2] / 1e6, lineCount);
    return true;
}

// Assert the installed IR shape independently of timing and output equality.
bool checkFormLowering(EraParseTable::IrLoadMode mode)
{
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExpressionEvaluator evaluator;
    table.setVariableStorage(&storage);
    table.setExpressionEvaluator(&evaluator);
    const auto script = QStringLiteral("FORM_IR.ERB");
    const QStringList source{
        QStringLiteral("@FORM_IR"),
        QStringLiteral("PRINTFORML total {2 + 3}"),
        QStringLiteral("PRINTFORML total {2 + 3}: {COUNT}"),
        QStringLiteral(R"(PRINTSL TOSTR(STRLENU(@"x{2 + 3}")))"),
        QStringLiteral(R"(HTML_PRINT @"<button value='{7 + 1}'>{2 + 3}</button>")"),
        QStringLiteral("RETURN")};
    if (!table.loadScript(script, table.buildScriptAst(script, source))) return false;
    table.markLoadComplete(mode, EraParseTable::AstRetention::Release);
    const auto operand = [&](int pc) -> execution::ExprPtr {
        const auto* line = table.instructionAt(script, pc);
        return line && !line->isError && !line->arguments.isEmpty() ? line->arguments.first().value : nullptr;
    };
    const auto constant = operand(1);
    const auto mixed = operand(2);
    const auto call = operand(3);
    const auto html = operand(4);
    if (!constant || constant->kind() != NodeKind::Literal || !mixed || mixed->kind() != NodeKind::StrForm
        || !call || call->kind() != NodeKind::Function || !html || !html->markupTemplate) return false;
    if (static_cast<const execution::Literal&>(*constant).strValue() != QStringLiteral("total 5")) return false;
    const auto& fragments = static_cast<const execution::Form&>(*mixed).parts();
    if (fragments.size() != 2 || fragments.first().text != QStringLiteral("total 5: ")
        || !fragments.last().expression || fragments.last().expression->kind() != NodeKind::Variable) return false;
    const auto& inner = static_cast<const execution::Call&>(*call).arguments().first();
    if (!inner || inner->kind() != NodeKind::Function
        || static_cast<const execution::Call&>(*inner).arguments().first()->kind() != NodeKind::Literal) return false;
    const auto& raw = html->markupTemplate->rawParts;
    const auto occurrences = std::ranges::count_if(raw, [](const auto& part) { return bool(part.expression); });
    return occurrences == 2 && std::ranges::all_of(raw, [](const auto& part) {
        return !part.expression || part.expression->kind() == NodeKind::Literal;
    });
}

bool runLowering(int samples)
{
    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    const AstResolver resolve = [&table](const QString& text) { return table.expressionAst(text); };
    QList<LogicalLine> source;
    for (const auto& command : {QStringLiteral("PRINTL Status: ready"), QStringLiteral("PRINTSL LOCALS:0"),
                                QStringLiteral("PRINTFORML Status {COUNT}: ready")}) {
        source.append(AstBuilder::build(command, {}, resolve));
        if (source.last().isError || !source.last().printTemplate) return false;
    }

    std::vector<qint64> durations;
    for (int sample = 0; sample <= samples; ++sample) {
        execution::ExpressionLowering lowering(&storage);
        QList<execution::Instruction> instructions;
        instructions.reserve(lineCount);
        QElapsedTimer timer;
        timer.start();
        for (int row = 0; row < lineCount; ++row)
            instructions.append(execution::Instruction::lower(source.at(row % source.size()), lowering));
        const qint64 elapsed = timer.nsecsElapsed();
        if (std::ranges::any_of(std::as_const(instructions), [](const auto& line) {
            return line.print.output != execution::PrintPlan::Output::Text || !line.print.newline;
        })) return false;
        if (sample > 0) durations.push_back(elapsed);
    }
    std::sort(durations.begin(), durations.end());
    std::printf("%-27s %8.3f ms / %d lines\n", "Lower PRINT AST to IR",
                durations[durations.size() / 2] / 1e6, lineCount);
    return true;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    auto args = app.arguments();
    const bool lower = args.size() > 1 && args.at(1) == QStringLiteral("--lower");
    if (lower) args.removeAt(1);
    bool ok = true;
    const int samples = args.size() == 2 ? args.at(1).toInt(&ok) : 7;
    if (args.size() > 2 || !ok || samples <= 0) {
        qCritical() << "Usage: bench_print [--lower] [positive samples]";
        return 1;
    }
    if (!checkFormLowering(EraParseTable::IrLoadMode::Eager)
        || !checkFormLowering(EraParseTable::IrLoadMode::Background)) {
        qCritical() << "FORM lowering verification failed";
        return 1;
    }
    if (lower) {
        if (runLowering(samples)) return 0;
        qCritical() << "Benchmark lowering verification failed";
        return 1;
    }
    const auto text = QStringLiteral("Status 123: ready");
    const auto cjk = QStringLiteral("状态 123：准备就绪");
    const auto literal = QStringLiteral("PRINTL ") + text;
    const auto form = QStringLiteral("PRINTFORML Status {123 + COUNT - COUNT}: ready");
    using Source = execution::PrintPlan::Source;
    if (!run("IR PRINTL, signal", literal, text, false, false, samples)
        || !run("IR PRINTFORML, signal", form, text, false, false, samples)
        || !run("IR PRINTFORMSL, plain", QStringLiteral("PRINTFORMSL LOCALS:0"), text, false, false, samples)
        || !run("IR PRINTFORMSL, template", QStringLiteral("PRINTFORMSL LOCALS:1"), text, false, false, samples)
        || !run("IR PRINTFORMSL, literal", QStringLiteral("PRINTFORMSL \"Status \" + \"123: ready\""),
                text, false, false, samples, Source::Literal)
        || !run("IR PRINTFORMSL, compiled", QStringLiteral("PRINTFORMSL \"Status {123 + COUNT\" + \" - COUNT}: ready\""),
                text, false, false, samples, Source::CompiledForms)
        || !run("C++ console, ASCII", {}, text, true, false, samples)
        || !run("C++ console, CJK", {}, cjk, true, false, samples)
        || !run("C++ console + UI model", {}, text, true, true, samples)
        || !run("IR PRINTL + UI model", literal, text, true, true, samples)
        || !run("IR PRINTFORML + UI model", form, text, true, true, samples)) {
        qCritical() << "Benchmark output verification failed";
        return 1;
    }
    return 0;
}
