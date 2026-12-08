/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "execution_engine.h"
#include "era_parse_table.h"
#include "expression_evaluator.h"
#include "instruction_ir.h"
#include "ast/model/print_lines.h"
#include "ast/model/print_template.h"
#include "ast/syntax/strform_parser.h"
#include "GameView/console_types.h"
#include "text_encoding.h"
#include <stdexcept>

QString ExecutionEngine::expandPrintForms(const execution::Instruction& line) {
    const auto& args = line.arguments;
    if (args.isEmpty()) throw std::runtime_error("PRINTFORMS requires a string expression");
    ExpressionEvaluator& evaluator = getEvaluator();
    if (!args.first().value) throw std::runtime_error("Missing load-time operand AST");
    const QVariant value = evaluator.evaluate(*args.first().value, m_storage, m_gameBaseData, m_activeScope);
    if (!value.isValid()) throw std::runtime_error("Invalid operand expression");
    if (!isStringValue(value)) throw std::runtime_error("PRINTFORMS requires a string expression");

    const QString text = stringText(value);
    if (m_parseTable && StrFormParser::isPlainText(text))
        return text.isEmpty() ? QString{} : text;

    QString error;
    ParseDiagnostics diagnostics;
    auto form = m_parseTable ? m_parseTable->runtimePrintForm(text, diagnostics, &error) : nullptr;
    for (const auto& diagnostic : diagnostics.all()) {
        if (diagnostic.effect == DiagEffect::RejectLine) {
            error = diagnostic.message;
            form.clear();
            break;
        }
        if (diagnostic.code == QLatin1String(DiagCode::kFormMissingElse))
            reportDiagnostic(makeRuntimeDiagnostic(diagnostic.severity, diagnostic.code, diagnostic.message, &line.position, line.raw));
    }
    if (!form) {
        QString message = QStringLiteral("%1: FORM expansion failed").arg(line.functionName);
        if (!error.isEmpty()) message += QStringLiteral(": ") + error;
        throw std::runtime_error(message.toStdString());
    }
    const QVariant expanded = evaluator.evaluate(*form, m_storage, m_gameBaseData, m_activeScope);
    if (!expanded.isValid()) throw std::runtime_error("PRINTFORMS FORM evaluation failed");
    return stringText(expanded);
}

void ExecutionEngine::handlePrintInstruction(const execution::Instruction& line) {
    // SKIPDISP skips evaluation, output, and the W/N wait.
    if (m_skipDisp) return;

    using Source = execution::PrintPlan::Source;
    using Output = execution::PrintPlan::Output;
    const auto& print = line.print;
    const auto& args = line.arguments;
    const auto evaluateText = [&](const execution::Expr& expr) {
        auto& evaluator = getEvaluator();
        return stringText(print.operandsValidated
            ? evaluator.evaluateValidated(expr, m_storage, m_gameBaseData, m_activeScope)
            : evaluator.evaluate(expr, m_storage, m_gameBaseData, m_activeScope));
    };
    const auto valueOf = [&](const execution::Argument& arg) {
        return arg.value ? evaluateText(*arg.value) : arg.raw;
    };
    const auto fragmentText = [&](const execution::MarkupFragment& part) -> QString {
        if (part.kind == PrintTemplatePart::Kind::Text) return part.text;
        if (part.kind == PrintTemplatePart::Kind::Expression && part.expression)
            return evaluateText(*part.expression);
        return {};
    };

    QString text;
    switch (print.source) {
    case Source::Literal:
        if (!args.isEmpty()) text = args.first().raw;
        break;
    case Source::Value:
        if (!args.isEmpty()) text = valueOf(args.first());
        break;
    case Source::Values:
        for (const auto& arg : args) text += valueOf(arg);
        break;
    case Source::Fragment:
        text = fragmentText(line.printTemplate->parts.first());
        break;
    case Source::Template:
        for (const auto& part : line.printTemplate->parts) text += fragmentText(part);
        break;
    case Source::Forms:
        text = expandPrintForms(line);
        break;
    case Source::CompiledForms: {
        const auto& compiled = *line.details->compiledPrintForms;
        if (!m_parseTable || m_parseTable->ignoreTripleSymbols() != compiled.context.ignoreTriples
            || m_parseTable->strictLoadDiagnostics() != compiled.context.strictDiagnostics) {
            text = expandPrintForms(line);
            break;
        }
        const auto expanded = getEvaluator().evaluate(*compiled.value, m_storage, m_gameBaseData, m_activeScope);
        if (!expanded.isValid()) throw std::runtime_error("PRINTFORMS FORM evaluation failed");
        text = stringText(expanded);
        break;
    }
    }
    if (print.kana) text = convertPrintKana(text, true);

    switch (print.output) {
    case Output::Text:
        // PRINTD ignores SETCOLOR but retains font and layout settings.
        if (print.defaultColor) emit consolePrintDefaultColor(text, print.newline);
        else emit consolePrint(text, print.newline);
        break;
    case Output::Plain:
        emit consolePrintPlain(text);
        break;
    case Output::RightCell:
    case Output::LeftCell:
        if (!text.isEmpty()) printFormattedCell(text, print.output == Output::RightCell, print.defaultColor);
        break;
    case Output::Single:
        if (!text.isEmpty()) emit consolePrintSingleLine(text, print.defaultColor);
        break;
    case Output::Continuing:
        emit consolePrintContinuing(text);
        break;
    case Output::None:
        break;
    }
    // N and W publish the prompt before entering the same wait as WAIT.
    if (print.waitInput) {
        emit requestAnyKey();
        m_printWaitKey = true;
    }
}

// C# ExpressionMediator.ConvertStringType uses Japanese StrConv (LCID 0x0411).
// Wide maps individual characters and composes voiced half-width kana pairs.
// Applying NFKC to the whole string would also change unrelated characters (e.g. ①).
namespace {
QChar widenJapaneseChar(QChar ch) {
    const ushort u = ch.unicode();
    if (u >= 0x21 && u <= 0x7E && u != 0x5C) return QChar(u + 0xFEE0);
    switch (u) {
    case 0x0020: return QChar(0x3000);
    case 0x00A2: return QChar(0xFFE0);
    case 0x00A3: return QChar(0xFFE1);
    case 0x00A5: return QChar(0xFFE5);
    case 0x00A6: return QChar(0xFFE4);
    case 0x00AC: return QChar(0xFFE2);
    case 0x00AF: return QChar(0xFFE3);
    case 0x20A9: return QChar(0xFFE6);
    case 0x2985: return QChar(0xFF5F);
    case 0x2986: return QChar(0xFF60);
    case 0x309B: return QChar(0x3099);
    case 0x309C: return QChar(0x309A);
    default: break;
    }
    if (u >= 0xFF61 && u <= 0xFFDC && ch.decompositionTag() == QChar::Narrow)
        return ch.decomposition().at(0);
    return ch;
}
} // namespace

QString ExecutionEngine::convertPrintKana(const QString& text, bool kana) const {
    if (!kana || m_forceKana == 0 || text.isEmpty()) return text;

    QString converted;
    converted.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        QChar ch = text.at(i);
        if (m_forceKana == 3) {
            const ushort original = ch.unicode();
            ch = widenJapaneseChar(ch);
            if (original >= 0xFF66 && original <= 0xFF9D && i + 1 < text.size()) {
                const ushort mark = text.at(i + 1).unicode();
                if (mark == 0xFF9E || mark == 0xFF9F) {
                    const QString pair = QString(ch) + widenJapaneseChar(text.at(i + 1));
                    const QString composed = pair.normalized(QString::NormalizationForm_C);
                    if (composed.size() == 1) {
                        ch = composed.at(0);
                        ++i;
                    }
                }
            }
        }

        const ushort u = ch.unicode();
        constexpr int kanaOffset = 0x60;
        if (m_forceKana == 1) {
            if ((u >= 0x3041 && u <= 0x3096) || u == 0x309D || u == 0x309E)
                ch = QChar(u + kanaOffset);
        } else if ((u >= 0x30A1 && u <= 0x30F6) || u == 0x30FD || u == 0x30FE) {
            ch = QChar(u - kanaOffset);
        }
        converted.append(ch);
    }
    return converted;
}

// PRINTC / PRINTLC：按 PRINTCLENGTH 定宽补齐（对齐 C# CreateTypeCString）
//
// EMv18 uses Shift-JIS for the initial padding and the same field width
// for both alignments. Limit the padding using the projected display width.
QString ExecutionEngine::padPrintC(const QString& text, bool padLeft, qsizetype* padding) const {
    if (padding) *padding = padLeft ? -1 : 0;
    if (text.isEmpty()) return text;
    const int target = printCLength();
    const int width = ConsoleText::columns(text);
    if (width >= target) return text;

    bool encoded = false;
    const auto bytes = TextCodecUtil::encode(text, TextEncoding::ShiftJis, &encoded, /*report=*/false);
    const int initialWidth = encoded ? int(bytes.size()) : width;
    const int initialPadding = target + (padLeft ? 0 : 1) - initialWidth;
    const int count = qBound(0, initialPadding, target - width);
    if (padding) *padding = padLeft ? -qsizetype(count) - 1 : count;
    const QString pad(count, QLatin1Char(' '));
    return padLeft ? pad + text : text + pad;
}

void ExecutionEngine::printFormattedCell(const QString& text, bool padLeft, bool defaultColor) {
    forEachPrintLine(text, [&](const QString& body, bool lineBreak) {
        if (!body.isEmpty()) {
            qsizetype padding = 0;
            const QString padded = padPrintC(body, padLeft, &padding);
            emit consolePrintC(padded, defaultColor, printCLength(), padding);
        }
        if (lineBreak) emit consolePrint(QString(), true);
    });
}

bool ExecutionEngine::handleHtmlPrintInstruction(const execution::Instruction& line) {
    const auto token = line.instructionToken;
    const auto mode = token.mode<HtmlKind>();
    if (mode == HtmlKind::IslandClear) {
        emit consoleClearHtmlIsland();
        return true;
    }
    const bool htmlIsland = mode == HtmlKind::Island;
    const auto alignment = token.alignment();
    const bool htmlCell = !htmlIsland && alignment != InstructionAlignment::Default;
    if (m_skipDisp) return true;
    if (line.arguments.isEmpty() || !line.arguments.first().value) return false;
    const auto secondOperand = [&]() -> qint64 {
        if (line.arguments.size() < 2 || !line.arguments.at(1).value) return 0;
        return getEvaluator().evaluate(*line.arguments.at(1).value, m_storage, m_gameBaseData,
                                       m_activeScope).toLongLong();
    };
    // HTML_PRINT evaluates the buffer flag first. SK evaluates the cell width after the HTML.
    const bool toBuffer = !htmlCell && !htmlIsland && secondOperand() != 0;
    PrintTemplate runtimeMarkup;
    const PrintTemplate* markup = line.details ? line.details->htmlOperations.data() : nullptr;
    if (!markup) {
        const auto value = getEvaluator().evaluate(*line.arguments.first().value, m_storage,
                                                   m_gameBaseData, m_activeScope);
        if (!value.isValid() || !isStringValue(value)) return false;
        const QString text = stringText(value);
        runtimeMarkup = valueMarkup(value);
        if (PrintTemplateCompiler::coversText(runtimeMarkup, text)) {
            markup = &runtimeMarkup;
        } else {
            if (line.details) {
                for (const auto& variant : line.details->htmlVariants) {
                    if (variant.text != text) continue;
                    markup = variant.operations.data();
                    break;
                }
            }
            if (!markup) {
                runtimeMarkup = PrintTemplateCompiler::parseRuntimeMarkup(text);
                markup = &runtimeMarkup;
            }
        }
    }
    reportMarkupProblems(*markup, line);
    if (htmlCell) {
        const qint64 widthPx = secondOperand();
        emit consolePrintTemplateCell(*markup, alignment == InstructionAlignment::Right,
                                      printCLength(), widthPx);
    } else if (htmlIsland) {
        emit consolePrintHtmlIsland(*markup);
    } else if (toBuffer) {
        emit consolePrintTemplateBuffered(*markup);
    } else {
        emit consolePrintTemplate(*markup);
    }
    return true;
}

// 打印期是 HTML 结构问题的权威判定点。装载期只能证明 verified（整串一次分词）
// 的模板；`+=` 拼接 / 函数返回 / 读档恢复的值到这里才成为最终字符串。
// 与 C# 一致的是「报错」这件事（HtmlManager.cs:906-910 抛 UnexpectedCloseTag），
// 不一致的是强度：这里只告警，不中断打印，也不改变渲染结果。
void ExecutionEngine::reportMarkupProblems(const PrintTemplate& markup, const execution::Instruction& line) {
    if (markup.problems.isEmpty()) return;
    const QString position = line.position.toString();
    if (m_markupProblemsReported.contains(position)) return;   // 同一行只报一次
    m_markupProblemsReported.insert(position);
    for (const QString& problem : markup.problems)
        reportDiagnostic(makeRuntimeDiagnostic(DiagSeverity::Warning, DiagCode::kMarkup, problem, &line.position, line.raw));
}

