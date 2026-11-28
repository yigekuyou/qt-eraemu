#include <QSaveFile>
#include "../GameData/game_paths.h"
#include "../GameData/file_system_io.h"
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
#include "execution_engine.h"
#include "ssa_ir.h"
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include "expression_evaluator.h"
#include "extension_save_adapter.h"   // ExtensionSaveAdapter::restore（读档恢复 EM 扩展段）
#include "ast/expression_ast.h"
#include "ast/name_interner.h"
#include "ast/ast_builder.h"
#include "ast/script_time.h"
#include "ast/function_types.h"   // 函数语句（isBuiltinFunction / builtinFunctionReturnType）
#include "ast/print_template.h"
#include "ast/strform_parser.h"
#include "era_parse_table.h"
#include "extension_catalog.h"
#include "extension_registry.h"
#include "constant_table.h"
#include "eraengine_log.h"
#include "GameView/graphics_store.h"
#include "GameView/audio_pipeline_pool.h"
#include "GameView/console_types.h"
#include "../GameData/ast/text_path.h"
#include "text_encoding.h"
#include <QCoreApplication>

namespace {
QVariant evaluateOperand(ExpressionEvaluator& evaluator, const execution::Argument& operand,
                         VariableStorage* storage, GameBaseData* gameBaseData,
                         eravar::ScopeId scope) {
    if (!operand.value) throw std::runtime_error("Missing load-time operand AST");
    const auto value = evaluator.evaluate(*operand.value, storage, gameBaseData, scope);
    if (!value.isValid()) throw std::runtime_error("Invalid operand expression");
    return value;
}

// C# PRINTFORMS runs CheckEscape before reading FORM text to end of line.
// Keep FORM escapes and conditional delimiters, and protect other backslashes
// from being decoded a second time (e.g. a literal \n or a path separator).
QString printFormsSource(QStringView text) {
    QString source;
    source.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (ch.isNull() || ch == QLatin1Char('\n')) break;
        source += ch;
        if (ch != QLatin1Char('\\')) continue;

        if (++i == text.size()) {
            source += QLatin1Char('\\');
            break;
        }
        const QChar next = text.at(i);
        if (!QLatin1String("\\{}%@").contains(next)) source += QLatin1Char('\\');
        if (next.isNull() || next == QLatin1Char('\n')) break;
        source += next;
    }
    return source;
}
} // namespace

// 求值器统一入口：注入的优先，否则惰性创建 fallback（只服务未接线的裸测环境）
ExpressionEvaluator& ExecutionEngine::getEvaluator() {
    if (!m_expressionEvaluator && !m_fallbackEvaluator)
        m_fallbackEvaluator = std::make_unique<ExpressionEvaluator>();
    ExpressionEvaluator& ev = m_expressionEvaluator ? *m_expressionEvaluator : *m_fallbackEvaluator;
    ev.setVariableStorage(m_storage);   // 幂等：维数 provider + 节点级整数分派
    return ev;
}

ExecutionEngine::ExecutionEngine(VariableStorage* storage, GameBaseData* gameBaseData, QObject* parent)
    : QObject(parent), m_storage(storage), m_gameBaseData(gameBaseData), m_running(false), m_currentLine(0), m_executionPosition(0), m_totalInstructionsExecuted(0) {
    m_state.setParent(this);
    m_erbLoader.setParent(this);
    connect(&m_erbLoader, &ErbLoader::objectNameChanged, this, &ExecutionEngine::objectNameChanged);

    // ParseTable reference (installed later via setParseTable)
    m_parseTable = nullptr;

    // Initialize function system

    // 扩展运行期能力（ExtensionContext）：本类只填「自己就能提供」的三项；
    // 其余（内省 / 宿主 / 变量名 / 诊断）由 EraEngine 装配后逐字段注入。
    // 逐字段赋值而非聚合初始化：字段会随扩展增加，按位置列举极易漏项。
    m_extensionContext.storage = m_storage;
    m_extensionContext.unsupportedInstruction = [this](const QString& message) {
        emit unsupportedInstruction(message);
    };
    // 存档目录用惰性 provider —— setGameDirectory 之后才可知。
    m_extensionContext.savDirectory = [this] {
        return m_gameDirectory.isEmpty()
            ? QString() : GamePaths::join(m_gameDirectory, QStringLiteral("sav"));
    };
    // 语句形实参（式中函数裸写）：AST 直接求值。
    m_extensionContext.evaluateNode = [this](const execution::Expr* node) -> QVariant {
        if (node == nullptr) return QVariant();
        return getEvaluator().evaluate(*node, m_storage, m_gameBaseData, m_activeScope);
    };
    m_extensionContext.sql.connect = [this](const QString& name, const QString& connection) {
        QString resolvedConnection = connection;
        const QString prefix = QStringLiteral("Data Source=");
        if (connection.startsWith(prefix, Qt::CaseInsensitive)) {
            const QString path = connection.mid(prefix.size()).trimmed();
            if (!path.isEmpty() && path != QLatin1String(":memory:")
                && !QFileInfo(path).isAbsolute()) {
                const QString resolvedPath = erapath::resolveUnderBase(m_sqlBaseDirectory, path);
                if (resolvedPath.isEmpty()) return false;
                resolvedConnection = prefix + resolvedPath;
            }
        }
        return m_sqlProvider.connect(name, resolvedConnection);
    };
    m_extensionContext.sql.openFileConnection = [this](const QString& name, const QString& path) {
        const QString sav = m_gameDirectory.isEmpty() ? QString() : GamePaths::join(m_gameDirectory, QStringLiteral("sav"));
        const QString sqlDir = sav.isEmpty() ? QString() : GamePaths::join(sav, QStringLiteral("sql"));
        if (sqlDir.isEmpty()) return false;
        QDir().mkpath(sqlDir);
        return m_sqlProvider.openFileConnection(name, GamePaths::join(sqlDir, path + QStringLiteral(".db")));
    };
    m_extensionContext.sql.disconnect = [this](const QString& name) {
        return m_sqlProvider.disconnect(name);
    };
    m_extensionContext.sql.closeAll = [this] { m_sqlProvider.closeAll(); };
    m_extensionContext.sql.executeNonQuery = [this](const QString& name, const QString& sql) {
        return m_sqlProvider.executeNonQuery(name, sql);
    };
    m_extensionContext.sql.executeReader = [this](const QString& name, const QString& sql) {
        return m_sqlProvider.executeReader(name, sql);
    };
    m_extensionContext.sql.executeScalar = [this](const QString& name, const QString& sql) {
        const auto result = m_sqlProvider.executeScalar(name, sql);
        return result.hasValue ? result.value : QVariant();
    };
    m_extensionContext.sql.executeParamNonQuery = [this](const QString& name, const QString& sql,
                                                          const QList<QVariant>& parameters) {
        return m_sqlProvider.executeParamNonQuery(name, sql, parameters);
    };
    m_extensionContext.sql.executeParamReader = [this](const QString& name, const QString& sql,
                                                        const QList<QVariant>& parameters) {
        return m_sqlProvider.executeParamReader(name, sql, parameters);
    };
    m_extensionContext.sql.executeParamScalar = [this](const QString& name, const QString& sql,
                                                        const QList<QVariant>& parameters) {
        const auto result = m_sqlProvider.executeParamScalar(name, sql, parameters);
        return result.hasValue ? result.value : QVariant();
    };
    m_extensionContext.sql.importMapXml = [this](const QString& name, const QString& table,
                                                  const QString& path) {
        return m_sqlProvider.importMapXml(name, table, path);
    };
    m_extensionContext.sql.importDataTableXml = [this](const QString& name, const QString& table,
                                                        const QString& schema, const QString& data) {
        return m_sqlProvider.importDataTableXml(name, table, schema, data);
    };
    m_extensionContext.sql.exportMapXml = [this](const QString& name, const QString& table,
                                                  const QString& path) {
        return m_sqlProvider.exportMapXml(name, table, path);
    };
    m_extensionContext.sql.exportDataTableXml = [this](const QString& name, const QString& table,
                                                        const QString& schema, const QString& data) {
        return m_sqlProvider.exportDataTableXml(name, table, schema, data);
    };
    m_extensionContext.sql.importXmlCustom = [this](const QString& name, const QString& table,
                                                     const QString& path, const QString& rowPath,
                                                     const QString& mappings) {
        return m_sqlProvider.importXmlCustom(name, table, path, rowPath, mappings);
    };
    m_extensionContext.sql.readerRead = [this](int id) { return m_sqlProvider.readerRead(id); };
    m_extensionContext.sql.readerIsNull = [this](int id, int column) {
        return m_sqlProvider.readerIsNull(id, column);
    };
    m_extensionContext.sql.readerValue = [this](int id, int column) {
        return m_sqlProvider.readerValue(id, column);
    };
    m_extensionContext.sql.readerClose = [this](int id) { return m_sqlProvider.readerClose(id); };
    m_extensionContext.sql.lastError = [this] { return m_sqlProvider.lastError(); };

    m_extensionContext.setConsoleArgb = [this](bool background, quint32 argb) {
        const QString color = QColor::fromRgba(argb).name(QColor::HexArgb);
        if (background) {
            m_bgColorValue = argb;
            emit consoleBgColor(color);
        } else {
            m_colorUsesDefault = false;
            m_colorValue = argb;
            emit consoleColor(color);
        }
    };
    m_extensionContext.consoleArgb = [this](bool background) -> quint32 {
        return background ? (m_bgColorValue < 0 ? 0 : static_cast<quint32>(m_bgColorValue))
                          : static_cast<quint32>(m_colorUsesDefault
                              ? 0xFF000000LL | (defaultColorValue() & 0xFFFFFF) : m_colorValue);
    };

    // 装配扩展目录（EE + EM/Emuera.NET fork 族）：唯一知道「装哪些扩展」的地方。
    // 「默认全启用」= 这里无条件调用；注册表自身不再装任何扩展（无构造函数副作用，
    // 也不再反向 include 扩展头文件）。
    ExtensionCatalog::install(m_extensions, m_extensionAst, m_extensionContext);
    // Keep EE/FL3.8 shallow-first as the default; EraEngine applies a game's
    // explicit DirectoryLoadMode after reading its configuration.
    m_erbLoader.setDirectoryLoadOrder(ErbLoader::DirectoryLoadOrder::ShallowFirst);
}

ExecutionEngine::~ExecutionEngine() {
    m_sqlProvider.closeAll();
}

void ExecutionEngine::setParseTable(EraParseTable* parseTable) {
    m_parseTable = parseTable;
    if (m_storage) m_storage->setSaveVariableTable(parseTable ? &parseTable->variableTable() : nullptr);
}

bool ExecutionEngine::executeScript(const QString& scriptName) {
    // This function is kept for backward compatibility
    // The new signal/slot architecture handles execution
    // This function now just validates and returns true
    
    // Resolve script name (case-insensitive) to stored key
    const QString resolved = m_erbLoader.resolveScriptName(scriptName);
    if (resolved.isEmpty()) {
        setError("Script not loaded: " + scriptName);
        return false;
    }
    
    m_currentScript = resolved;
    m_running = true;
    m_executionPosition = 0;
    
    // Emit signal when execution starts (connects parsing system to state management)
    emit executionStarted(scriptName);
    
    qDebug() << "Script loaded (signal/slot architecture handles execution):" << scriptName;
    
    // Get cached logical lines from ErbLoader
    QList<LogicalLine> logicalLines = m_erbLoader.getLogicalLinesCI(scriptName);
    
    if (logicalLines.isEmpty()) {
        setError("No logical lines found for script: " + scriptName);
        m_running = false;
        emit executionFinished();
        return false;
    }
    
    qDebug() << "Execution will be driven by signal/slot chain for script:" << scriptName;
    
    // Note: Actual execution is now driven by ParseTable's executeInstruction signals
    // ExecutionEngine just receives and executes via receiveInstruction()
    
    return true;
}

void ExecutionEngine::executeLogicalLine(const LogicalLine& line) {
    executeLogicalLine(execution::Instruction::lower(line));
}

void ExecutionEngine::executeLogicalLine(const execution::Instruction& line) {
    if (line.kind == LineKind::FunctionLabel || line.kind == LineKind::GotoLabel) {
        // 标签只是跳转目标，不执行
        return;
    }
    if (line.kind != LineKind::Instruction) {
        return;   // 空行 / 注释 / 预处理指令
    }

    qCDebug(eraTrace) << "[executeLogicalLine]   Executing Instruction:" << line.functionName;
    if (!executeInstruction(line, eravar::internName(line.scopeKey))) {
        qCDebug(eraTrace) << "[executeLogicalLine]   executeInstruction returned false";
    }
}

// FOR loop control - handles FOR LOCAL, start, end
// NEXT loop control - handles NEXT variable
// LOOP control - handles LOOP [condition]
int ExecutionEngine::lhsDimension(const QString& name) const
{
    return m_expressionEvaluator ? m_expressionEvaluator->variableDimension(name) : 1;
}

// 消费装载期变量节点，统一求值数值/CSV字符串下标。
ExecutionEngine::LhsRef ExecutionEngine::resolveLhsRef(const execution::Expr* ast)
{
    LhsRef ref;
    if (!ast || ast->kind() != NodeKind::Variable) {
        const execution::Instruction* line = m_activeInstruction;
        if (!line && m_parseTable)
            line = m_parseTable->instructionAt(m_parseTable->currentScript(), m_parseTable->currentLine());
        QStringList parameters;
        if (line) for (const auto& operand : line->arguments) parameters.append(operand.raw);
        reportError(QCoreApplication::translate("ExecutionWarnings", "变量引用缺少装载期 VariableNode；指令 %1；参数 [%2]；节点 %3")
            .arg(line ? line->functionName : QStringLiteral("<unknown>"),
                 parameters.join(QStringLiteral(" | ")),
                 ast ? ast->toString() : QStringLiteral("<null>")));
        return ref;
    }
    const auto& variable = static_cast<const execution::Variable&>(*ast);
    ref.name = variable.name();
    try {
        ref.indices = getEvaluator().resolveIndices(variable, m_storage, m_gameBaseData, m_activeScope);
        // 标量（0 维）变量的「左边」不带下标，resolveIndices 会给出空表；但
        // resolveIntLocus 用 indices.value(0) 定位（空 -> -1 -> 写被忽略）。
        // 赋值语句走的是 accessKind 分支（自带 e0=0），而 PRINTDATA/STRDATA 这类
        // 「指令级写变量」走这里 —— 不补 0 的话 `PRINTDATAW LOCAL:0` 之外的
        // 标量写法（`PRINTDATA IDX`）永远写不进去。空表按标量第 0 元素处理。
        if (ref.indices.isEmpty()) ref.indices.append(0);
        ref.valid = true;
    } catch (const std::exception& error) {
        reportError(QString::fromUtf8(error.what()));
    }
    return ref;
}

// 读/写：路由与求值器一致（LOCAL/ARG -> 局部槽；系统变量 -> 系统槽；
// 否则按声明维度走 1D / 2D / 3D）
qint64 ExecutionEngine::readLhs(const LhsRef& ref) {
    if (!ref.valid) throw std::runtime_error("Invalid variable reference");
    if (!m_storage) return 0;
    return m_storage->readIntByName(ref.name, ref.indices, m_activeScope);
}

void ExecutionEngine::writeLhs(const LhsRef& ref, qint64 value) {
    if (!ref.valid) throw std::runtime_error("Invalid variable reference");
    if (!m_storage) return;
    qCDebug(eraTrace) << "[var] write" << ref.name << ref.indices << "=" << value;
    // 唯一实现：VariableStorage::writeIntByName。顺序照旧：
    // hasParameter -> 角色数据 -> ARG/LOCAL -> ARGS/LOCALS/RESULTS(忽略)
    // -> 系统变量 -> 声明维数 >= 2 的 2D/3D -> 全局 1D。
    m_storage->writeIntByName(ref.name, ref.indices, value, m_activeScope);
}

bool ExecutionEngine::handleCompoundAssignment(const execution::Expr* lhs, const QString& op, const QString& rhs, const QSharedPointer<execution::Expr>& ast) {
    Q_UNUSED(rhs);
    ExpressionEvaluator& evaluator = getEvaluator();
    const QVariant rhsVar = ast ? evaluator.evaluate(*ast, m_storage, m_gameBaseData, m_activeScope)
        : throw std::runtime_error("Missing compound RHS AST");
    if (!rhsVar.isValid() || isStringValue(rhsVar)) return false;
    const LhsRef ref = resolveLhsRef(lhs);
    if (!ref.valid || !m_storage) return false;
    const auto& target = static_cast<const execution::Variable&>(*lhs);
    if (target.readOnly) return false;
    const auto slot = m_storage->resolveCell(target, ref.indices, m_activeScope, asNumeric(target.valueType()));
    const QVariant current = m_storage->readValue(slot);
    const auto numericLiteral = [](const QVariant& value) {
        if (value.typeId() == QMetaType::Double) {
            return QSharedPointer<execution::Literal>::create(execution::Literal::floating(value.toDouble()));
        }
        return QSharedPointer<execution::Literal>::create(value.toLongLong());
    };
    const auto operationType = execution::compoundAssignmentToken(op);
    if (operationType == TokenType::UNKNOWN) return false;
    // Division and remainder retain the AST path for expression diagnostics.
    if (current.typeId() != QMetaType::Double && rhsVar.typeId() != QMetaType::Double
        && operationType != TokenType::DIVIDE && operationType != TokenType::MODULO) {
        return m_storage->writeValue(slot, ExpressionEvaluator::evaluateIntBinary(
            operationType, current.toLongLong(), rhsVar.toLongLong()));
    }
    execution::Binary operation(numericLiteral(current), ExpressionToken(operationType, op), numericLiteral(rhsVar));
    const QVariant result = evaluator.evaluate(operation, m_storage, m_gameBaseData, m_activeScope);
    // The borrowed slot stays valid because the arithmetic above uses literals.
    return m_storage->writeValue(slot, result);
}

// ===========================================================================
// VARSET 族
//
//   SET / VARSET / SETS / VAR_SET ：<可変変数>, <式>[, <範囲初値>, <範囲終値>]
//   CVARSET                       ：<角色変数>, <要素>[, <式>[, <範囲初値>, <範囲終値>]]
//
// 语义对齐 C# GameProc/Function/Instraction.Child.cs 的 VARSET_Instruction /
// CVARSET_Instruction 与 GameData/Variable/VariableEvaluator.cs 的
// SetValueAll / SetValueAllEachChara，以及各 VariableToken.SetValueAll：
//
//   * end 省略且目标是 **1 次元**数组 -> end = 该变量的长度（var.GetLength()）
//   * start > end 时**交换**（需求约定；C# 原码 `int t=start; start=end; end=start;`
//     实际会把区间收成空，这里按「交换」的可预期语义实现）
//   * 2 次元 / 3 次元数组的 SetValueAll **忽略范围**，整体赋值
//     （Int2D/3DVariableToken.SetValueAll 就是无脑双重/三重循环）
//   * 角色变量按 (角色号, 元素下标) 路由；**标量**角色变量只写一个槽
//   * 字符串 / 整数由**目标变量类型**决定右值的求值方式
// ===========================================================================
bool ExecutionEngine::isStringVariable(const QString& name, const QString& function) const {
    if (m_storage) {
        // 角色变量：NAME/CALLNAME/… 与用户 #DIMS CHARADATA
        if (m_storage->isCharaDataVariable(name)) return m_storage->isCharaDataString(name);
        const QString upper = name.toUpper();
        // 内建字符串变量/数组（与 handleStringAssignment 保持一致）
        if (upper == QLatin1String("RESULTS") || upper == QLatin1String("ARGS")
            || upper == QLatin1String("LOCALS") || upper == QLatin1String("SAVEDATA_TEXT")) {
            return true;
        }
    }
    if (m_parseTable) {
        const OperandType t = m_parseTable->variableTable().typeOf(name, function);
        if (t == OperandType::Str) return true;
        if (t == OperandType::Int) return false;
    }
    return false;
}

QList<int> ExecutionEngine::declaredLengths(const QString& name, const QString& function) const {
    if (m_parseTable) {
        if (const VariableDecl* d = m_parseTable->variableTable().find(name, function)) {
            return d->lengths;
        }
    }
    return {};
}

int ExecutionEngine::variableLength1D(const QString& name, const QString& function) const {
    return m_storage ? m_storage->shapeOf(name, eravar::internName(function)).lengthOf(0) : 0;
}

bool ExecutionEngine::handleVarSet(const execution::Instruction& line, bool eachChara) {
    if (!m_storage) return true;

    // 参数（剔除分隔符）。VarSet 走 argument_parser 的 params；兜底用 line.arguments。
    QList<const execution::Argument*> a;
    if (!line.argument.params.isEmpty()) {
        for (const execution::Argument& o : line.argument.params) a.append(&o);
    } else {
        for (const execution::Argument& o : line.arguments) {
            if (o.raw != QLatin1String(",") && o.raw != QLatin1String(":")) a.append(&o);
        }
    }
    if (a.isEmpty()) {
        qWarning() << QCoreApplication::translate("ExecutionWarnings", "[varset] 参数为空，忽略:") << line.functionName;
        return true;
    }

    ExpressionEvaluator& ev = getEvaluator();
    const auto evalInt = [&](const execution::Argument& o) -> qint64 {
        if (o.isString) return o.raw.toLongLong();
        if (o.value) return ev.evaluate(*o.value, m_storage, m_gameBaseData, m_activeScope).toLongLong();
        return evaluateOperand(ev, o, m_storage, m_gameBaseData, m_activeScope).toLongLong();
    };
    const LhsRef ref = resolveLhsRef(a[0]->value.data());
    if (ref.name.isEmpty()) {
        qWarning() << QCoreApplication::translate("ExecutionWarnings", "[varset] 左值无法解析，忽略:") << a[0]->raw;
        return true;
    }
    const QString name = ref.name;
    const QString upper = name.toUpper();
    const QString fn = line.scopeKey;
    // 本行的段身份：下面按名写用户变量时显式带的解析位置。
    const eravar::ScopeId varScope = eravar::internName(fn);
    const bool isString = isStringVariable(name, fn);
    const bool isChara = m_storage->isCharaDataVariable(name);

    // CVARSET uses registered character slots, with an exclusive end.
    if (eachChara) {
        if (!ref.valid) return true;
        const auto& target = static_cast<const execution::Variable&>(*a[0]->value);
        const int dimension = m_storage->charaDataDimension(name);
        if (!isChara || dimension > 1 || target.readOnly) {
            reportError(QStringLiteral("CVARSET requires a writable character scalar or one-dimensional character array: %1").arg(name));
            return true;
        }
        const QVariant element = a.size() >= 2
            ? evaluateOperand(ev, *a[1], m_storage, m_gameBaseData, m_activeScope)
            : QVariant::fromValue<qint64>(0);
        if (!element.isValid()) return true;
        const int charaNum = m_storage->charaNum();
        qint64 start = a.size() >= 4 ? evalInt(*a[3]) : 0;
        if (a.size() >= 4 && (start < 0 || start >= charaNum)) {
            reportError(QStringLiteral("CVARSET argument 4 is outside the character range: %1").arg(start));
            return true;
        }
        qint64 end = a.size() >= 5 ? evalInt(*a[4]) : charaNum;
        if (end < 0 || end > charaNum) {
            reportError(QStringLiteral("CVARSET argument 5 is outside the character range: %1").arg(end));
            return true;
        }
        if (start > end) std::swap(start, end);
        qint64 index = 0;
        if (dimension == 1) {
            if (isStringValue(element)) {
                const auto* constants = ev.constantTable();
                index = constants ? constants->indexForVariable(name, stringText(element), 1, 2) : -1;
                if (index < 0) {
                    reportError(QStringLiteral("CVARSET unknown element key for %1: %2").arg(name, stringText(element)));
                    return true;
                }
            } else {
                index = element.toLongLong();
            }
        }
        const OperandType type = asNumeric(target.valueType());
        const QVariant fill = a.size() >= 3
            ? evaluateOperand(ev, *a[2], m_storage, m_gameBaseData, m_activeScope)
            : type == OperandType::Str ? QVariant(QString())
            : type == OperandType::Float ? QVariant(0.0) : QVariant::fromValue<qint64>(0);
        if (!fill.isValid() || charaNum == 0) return true;
        if (dimension == 1 && (index < 0 || index >= variableLength1D(name, fn))) {
            reportError(QStringLiteral("CVARSET element index is outside the range for %1: %2").arg(name).arg(index));
            return true;
        }
        for (qint64 cid = start; cid < end; ++cid) {
            const QList<int> indices = dimension == 0 ? QList<int>{int(cid)} : QList<int>{int(cid), int(index)};
            const auto slot = m_storage->resolveCell(target, indices, varScope, type);
            if (!m_storage->writeValue(slot, fill)) {
                reportError(QStringLiteral("CVARSET could not write %1").arg(name));
                return true;
            }
        }
        return true;
    }

    // ---------------- VARSET：一个变量的区间赋值 ----------------
    const auto& target = static_cast<const execution::Variable&>(*a[0]->value);
    const OperandType type = asNumeric(target.valueType());
    const QVariant fill = a.size() >= 2
        ? evaluateOperand(ev, *a[1], m_storage, m_gameBaseData, m_activeScope)
        : type == OperandType::Str ? QVariant(QString()) : QVariant::fromValue<qint64>(0);
    if (!fill.isValid() || target.readOnly) return false;
    const qint64 value = type == OperandType::Float ? 0 : fill.toLongLong();
    const QString svalue = stringText(fill);
    int start = a.size() >= 3 ? static_cast<int>(evalInt(*a[2])) : 0;
    int end = a.size() >= 4 ? static_cast<int>(evalInt(*a[3])) : -1;

    // ---- 角色变量 ----
    if (isChara) {
        const int cdim = m_storage->charaDataDimension(name);
        int charaId = 0;
        QList<int> elems;
        m_storage->reduceCharaArgs(name, ref.indices, charaId, elems);
        if (cdim == 0) {
            // 标量角色变量：忽略范围，只写一个槽
            qCDebug(eraTrace) << "[varset] VARSET 标量角色变量" << name << "角色" << charaId;
            if (isString) m_storage->setCharaStr(name, charaId, 0, svalue);
            else m_storage->setCharaInt(name, charaId, 0, value);
            return true;
        }
        if (cdim >= 2) {
            // 二维角色数组：整体赋值（忽略范围）
            const QList<int> lens = declaredLengths(name, fn);
            const int n0 = lens.size() >= 1 && lens.at(0) > 0 ? lens.at(0) : 1;
            const int n1 = lens.size() >= 2 && lens.at(1) > 0 ? lens.at(1) : 1;
            qCDebug(eraTrace) << "[varset] VARSET 二维角色数组" << name << "角色" << charaId
                     << "尺寸" << n0 << "x" << n1;
            for (int x = 0; x < n0; ++x)
                for (int y = 0; y < n1; ++y)
                    m_storage->setCharaInt3D(name, charaId, x, y, value);
            return true;
        }
        if (end < 0) end = variableLength1D(name, fn);
        if (start > end) std::swap(start, end);
        qCDebug(eraTrace) << "[varset] VARSET 角色数组" << name << "角色" << charaId
                 << "区间[" << start << "," << end << ") 值"
                 << (isString ? svalue : QString::number(value));
        for (int i = start; i < end; ++i) {
            if (isString) m_storage->setCharaStr(name, charaId, i, svalue);
            else m_storage->setCharaInt(name, charaId, i, value);
        }
        return true;
    }

    // ---- 引用变量（参数别名）----
    if (m_storage->hasParameter(name)) {
        const auto slot = m_storage->resolveCell(target, {}, varScope, OperandType::Unknown);
        return m_storage->writeValue(slot, isString ? QVariant(svalue) : fill);
    }

    // ---- LOCAL / LOCALS / ARG / ARGS ----
    if (upper == QLatin1String("LOCAL") || upper == QLatin1String("LOCALS")
        || upper == QLatin1String("ARG") || upper == QLatin1String("ARGS")) {
        const bool strSlot = (upper == QLatin1String("LOCALS") || upper == QLatin1String("ARGS"));
        // LOCAL/LOCALS/ARG/ARGS use frame-owned slots (including #LOCALSIZE),
        // not a declared global shape. shapeOf() can be empty for these arrays.
        if (end < 0) end = m_storage->arraySize(name, varScope);
        if (start > end) std::swap(start, end);
        if (end <= 0) return true;
        qCDebug(eraTrace) << "[varset] VARSET" << upper << "区间[" << start << "," << end << ")";
        for (int i = start; i < end; ++i) {
            if (strSlot) {
                if (upper == QLatin1String("ARGS")) m_storage->setArgStr(i, svalue);
                else m_storage->setLocalStr(i, svalue);
            } else {
                if (upper == QLatin1String("ARG")) m_storage->setArgInt(i, value);
                else m_storage->setLocalInt(i, value);
            }
        }
        return true;
    }

    // ---- RESULTS：**全局**字符串数组（C# VariableData.cs:202 Str1DVariableToken，
    //      跨函数共享；LOCALS 才是函数局部）----
    if (upper == QLatin1String("RESULTS")) {
        m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, svalue, eravar::kGlobalScope);
        return true;
    }

    // User arrays share the typed slot lookup with assignment and expression reads.
    const auto write = [&](const QList<int>& indices) {
        const auto slot = m_storage->resolveCell(target, indices, varScope, type);
        return m_storage->writeValue(slot, type == OperandType::Str ? QVariant(svalue) : fill);
    };
    const auto lengths = m_storage->shapeOf(name, varScope).lengths;
    if (lengths.size() >= 2) {
        // 2D/3D arrays fill their whole declared shape.
        QList<int> indices(lengths.size(), 0);
        for (int x = 0; x < lengths.at(0); ++x) {
            indices[0] = x;
            for (int y = 0; y < lengths.at(1); ++y) {
                indices[1] = y;
                if (lengths.size() == 2) {
                    if (!write(indices)) return false;
                    continue;
                }
                for (int z = 0; z < lengths.at(2); ++z) {
                    indices[2] = z;
                    if (!write(indices)) return false;
                }
            }
        }
        return true;
    }
    if (end < 0) end = lengths.value(0);
    if (start > end) std::swap(start, end);
    for (int i = start; i < end; ++i)
        if (!write({i})) return false;
    return true;
}

bool ExecutionEngine::isRunning() const {
    return m_running;
}

int ExecutionEngine::getCurrentLine() const {
    return m_currentLine;
}

QString ExecutionEngine::getCurrentScript() const {
    return m_currentScript;
}

int ExecutionEngine::getTotalInstructionsExecuted() const {
    return m_totalInstructionsExecuted;
}

bool ExecutionEngine::loadScripts(const QString& scriptDir) {
    return m_erbLoader.loadDirectory(scriptDir, 0);
}

QHash<QString, QList<LogicalLine>> ExecutionEngine::getLoadedScripts() const {
    return m_erbLoader.getLoadedScripts();
}



QVariant ExecutionEngine::runDiagnostic(const std::function<QVariant()>& probe) {
    QScopedValueRollback<QString> script(m_currentScript);
    QScopedValueRollback<int> line(m_currentLine);
    QScopedValueRollback<int> position(m_executionPosition);
    QScopedValueRollback<bool> printWait(m_printWaitKey);
    const ExecState savedState = m_state.getExecState();
    const auto restore = qScopeGuard([this, savedState] { m_state.setExecState(savedState); });
    return probe();
}

bool ExecutionEngine::executeInstruction(const LogicalLine& line, eravar::ScopeId scope) {
    return executeInstruction(execution::Instruction::lower(line), scope);
}

bool ExecutionEngine::executeInstruction(const execution::Instruction& line, eravar::ScopeId scope,
                                         const execution::SsaIr* ir, int pc) {
    if (line.skipDebugExecution) return true;
    QScopedValueRollback<const execution::Instruction*> context(m_activeInstruction, &line);
    QScopedValueRollback<eravar::ScopeId> scopeContext(m_activeScope, scope);
    const QString& name = line.functionName;
    const auto token = line.instructionToken;
    using Key = InstructionKeyword;
    using Prefix = InstructionPrefix;
    using Suffix = InstructionSuffix;
    const QList<execution::Argument>& args = line.arguments;
    m_totalInstructionsExecuted++;
    m_executionPosition++;

    if (line.details && line.details->stringAssignment) {
        const auto& assignment = *line.details->stringAssignment;
        if (assignment.kind == execution::Instruction::StringAssignment::Kind::SetWindowTitle) {
            if (!m_storage) return false;
            m_storage->setWindowTitle(assignment.title);
        }
        return true;
    }
    if (line.details && line.details->integerCompound) {
        if (!m_storage) return false;
        const auto& update = *line.details->integerCompound;
        const auto& target = static_cast<const execution::Variable&>(*args.at(0).value);
        // Resolve the live cell each time so call frames and REF bindings stay valid.
        const auto slot = m_storage->resolveCell(target, update.indices, scope, OperandType::Int);
        const auto value = ExpressionEvaluator::evaluateIntBinary(
            update.operation, m_storage->readInt(slot), update.value);
        if (slot.elementType != OperandType::Int || slot.access.kind == VariableNode::AccessKind::Const)
            return false;
        m_storage->writeInt(slot, value.toLongLong());
        return true;
    }

    // PRINT is frequent and its suffix parser excludes other PRINT* commands.
    // DEBUGPRINT has its own dispatch below and never goes to the console.
    const auto printInfo = AstBuilder::printInfo(line.instructionToken);
    if (!printInfo.debugPrefix && printInfo.mode != AstBuilder::PrintArgMode::NotPrint
        && handlePrintInstruction(line)) {
        return true;
    }

    // 只处理「非控制流」指令：控制流（IF/SIF/REPEAT/LOOP/WHILE/WEND/FOR/NEXT/
    // GOTO/CALL/RETURN/BEGIN/INPUT/…）由 ScriptRunner 根据 SSA IR 执行。
    if (name == QLatin1String("REF") || name == QLatin1String("REFBYNAME")) {
        QList<const execution::Argument*> operands;
        for (const execution::Argument& operand : args) {
            if (!operand.isString && operand.raw == QLatin1String(",")) continue;
            operands.append(&operand);
        }
        if (operands.size() != 2 || !operands.at(0)->value || !operands.at(1)->value
            || operands.at(0)->value->kind() != NodeKind::Variable) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "%1 需要引用变量和变量名字符串").arg(name));
            return true;
        }
        const auto& refNode = static_cast<const execution::Variable&>(*operands.at(0)->value);
        const VariableDecl* refDecl = m_parseTable
            ? m_parseTable->variableTable().find(refNode.name(), line.scopeKey) : nullptr;
        if (!refDecl || (!refDecl->isReference && !refDecl->isReferenceByName)) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "%1 第一个参数不是引用型变量").arg(name));
            return true;
        }
        QString targetName;
        if (!getEvaluator().evaluateStr(*operands.at(1)->value, m_storage, targetName, m_activeScope)) {
            m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 0);
            return true;
        }
        const VariableDecl* targetDecl = m_parseTable
            ? m_parseTable->variableTable().find(targetName, line.scopeKey) : nullptr;
        if (!targetDecl || targetDecl->isConst || targetDecl->isCharaData
            || targetDecl->type != refDecl->type || targetDecl->dimension != refDecl->dimension) {
            if (m_storage) m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 0);
            return true;
        }
        m_storage->setReference(refNode.name(),
                                m_storage->resolvedStorageName(targetName, m_activeScope));
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, 1);
        return true;
    }
    if (token.keyword == Key::Data && token.prefix == Prefix::Reset) return handleResetData();
    if (token.keyword == Key::Global) {
        if (token.prefix == Prefix::Load) return handleLoadGlobal();
        if (token.prefix == Prefix::Save) return handleSaveGlobal();
        if (token.prefix == Prefix::Reset) {
            if (m_storage) m_storage->resetGlobals();
            return true;
        }
    }

    // C# INT_ANY: additions evaluate each argument as they append. Deletions
    // resolve all original indices first, then remove those characters together.
    if (name == "ADDCHARA" || name == "ADDSPCHARA" || name == "DELCHARA") {
        if (!m_storage) return true;
        ExpressionEvaluator& ev = getEvaluator();
        QList<int> deletions;
        for (const execution::Argument& operand : args) {
            if (!operand.isString && operand.raw == QLatin1String(",")) continue;
            const qint64 value = evaluateOperand(ev, operand, m_storage,
                                                m_gameBaseData, m_activeScope).toLongLong();
            if (value < 0 || value > std::numeric_limits<int>::max()
                || (name == "DELCHARA" && value >= m_storage->charaNum())) {
                reportError(QCoreApplication::translate("ExecutionWarnings", "%1 的角色番号无效: %2").arg(name).arg(value));
                return true;
            }
            if (name == "DELCHARA") {
                const int index = static_cast<int>(value);
                if (deletions.contains(index)) {
                    reportError(QCoreApplication::translate("ExecutionWarnings", "DELCHARA 的角色番号重复: %1").arg(value));
                    return true;
                }
                deletions.append(index);
            } else if (name == "ADDSPCHARA") {
                m_storage->addSpChara(static_cast<int>(value));
            } else {
                m_storage->addChara(static_cast<int>(value));
            }
        }
        // Descending removal preserves the indices resolved before any mutation.
        std::sort(deletions.begin(), deletions.end(), std::greater<int>());
        for (const int index : deletions) m_storage->delChara(index);
        return true;
    }

    // ---- 角色列表扩展（对齐 C# ADDVOIDCHARA / ADDDEFCHARA / DELALLCHARA）----
    if (name == "ADDVOIDCHARA" || name == "ADDDEFCHARA"
        || name == "DELALLCHARA") {
        if (!m_storage) return true;
        if (name == "ADDVOIDCHARA") {
            m_storage->addVoidChara();          // 无任何设置的空角色（NO = 0）
        } else if (name == "DELALLCHARA") {
            m_storage->delAllChara();
        } else if (name == "ADDDEFCHARA") {
            // C#：只允许在 @SYSTEM_TITLE 里用；添加 0 号角色，
            // 且 GameBase.csv「最初からいるキャラ」> 0 时再添加它
            m_storage->addChara(0);
            const qint64 def = m_gameBaseData
                ? m_gameBaseData->get(QStringLiteral("最初からいるキャラ")).toLongLong() : -1;
            if (def > 0) m_storage->addChara(static_cast<int>(def));
        }
        return true;
    }

    // TIMES：装载期 double 常量，写回 qint64 时应用配置中的取整方式。
    if (name == "TIMES") {
        if (!m_storage) return true;
        const auto& ops = line.argument.params;
        if (!line.argument.typeOk || ops.size() != 2 || !ops.at(1).realValue) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "TIMES 的实数参数未通过装载期校验"));
            return true;
        }
        const LhsRef ref = resolveLhsRef(ops.first().value.data());
        if (ref.valid) {
            const double product = static_cast<double>(readLhs(ref)) * *ops.at(1).realValue;
            const RealRounding mode = m_realRoundingProvider ? m_realRoundingProvider() : RealRounding::Round;
            // qFloor/qCeil 返回 int；用标准库同义操作保留 qint64 的范围。
            const double rounded = mode == RealRounding::Floor ? std::floor(product)
                : mode == RealRounding::Ceil ? std::ceil(product) : std::round(product);
            // double(qint64::max()) 等于 2^63，所以用严格上界，避免未定义转换。
            if (!std::isfinite(rounded) || rounded < -0x1p63 || rounded >= 0x1p63) {
                reportError(QCoreApplication::translate("ExecutionWarnings", "TIMES 的计算结果超出 qint64 范围"));
                return true;
            }
            writeLhs(ref, mode == RealRounding::Round ? qRound64(product) : static_cast<qint64>(rounded));
        }
        return true;
    }

    // ---- POWER <变量>, <X>, <Y>（对齐 C# SP_POWER_Instruction：变量 = X^Y）----
    // 语句形式（3 参、首参变量），与式中函数 POWER(X, Y)（2 参）并存；
    // ast_builder 已把语句形式按指令解析（不走 isFunctionCall）。
    if (name == "POWER") {
        if (!m_storage) return true;
        QList<const execution::Argument*> ops;
        for (const execution::Argument& a : args) {
            if (a.isString || a.raw != QLatin1String(",")) ops.append(&a);
        }
        if (ops.size() >= 3) {
            const LhsRef ref = resolveLhsRef(ops.first()->value.data());
            if (ref.valid) {
                ExpressionEvaluator& ev = getEvaluator();
                const qint64 x = ops.at(1)->value
                    ? ev.evaluate(*ops.at(1)->value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                    : evaluateOperand(ev, *ops.at(1), m_storage, m_gameBaseData, m_activeScope).toLongLong();
                const qint64 y = ops.at(2)->value
                    ? ev.evaluate(*ops.at(2)->value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                    : evaluateOperand(ev, *ops.at(2), m_storage, m_gameBaseData, m_activeScope).toLongLong();
                // 对齐 C# PowerMethod.GetIntValue：double 幂，非数值/无穷/超 64 位范围报错
                const double pow = std::pow(static_cast<double>(x), static_cast<double>(y));
                if (std::isnan(pow)) {
                    m_state.setErrorState();
                    reportError(QCoreApplication::translate("ExecutionWarnings", "幂运算结果不是数值（POWER %1, %2）").arg(x).arg(y));
                } else if (std::isinf(pow) || pow >= 9223372036854775807.0 || pow <= -9223372036854775808.0) {
                    m_state.setErrorState();
                    reportError(QCoreApplication::translate("ExecutionWarnings", "幂运算结果(%1)超出 64 位有符号整数范围（POWER %2, %3）")
                                           .arg(QString::number(pow, 'g', 17)).arg(x).arg(y));
                } else {
                    writeLhs(ref, static_cast<qint64>(pow));
                }
            }
        }
        return true;
    }

    // ---- SAVENOS / PRINTCPERLINE <数值变量>（对齐 C# SP_GETINT 指令形式）----
    // 语句形式是「把配置值**写进**该变量」：
    //   Process.ScriptProc.cs:560  case SAVENOS:
    //       ((SpGetIntArgument)func.Argument).VarToken.SetValue(Config.SaveDataNos, exm);
    //   Process.ScriptProc.cs:554  case PRINTCPERLINE: 同上，写 Config.PrintCPerLine
    // 与 0 参式中函数 SAVENOS() / PRINTCPERLINE() 同名不同形：ast_builder 已把语句
    // 形式按指令解析，argument_parser.h 用 ArgKind::GetInt 保证首参是可赋值变量。
    if (name == "SAVENOS" || name == "PRINTCPERLINE") {
        if (!m_storage) return true;
        QList<const execution::Argument*> ops;
        for (const execution::Argument& a : args) {
            if (a.isString || a.raw != QLatin1String(",")) ops.append(&a);
        }
        if (ops.isEmpty()) return true;          // 裸写：C# 会报缺参，这里按宽容处理
        const LhsRef ref = resolveLhsRef(ops.first()->value.data());
        if (ref.valid) {
            ExpressionEvaluator& ev = getEvaluator();
            writeLhs(ref, name == QLatin1String("SAVENOS")
                              ? ev.saveDataNos()          // Config.SaveDataNos（默认 20）
                              : ev.printCLayout().second); // Config.PrintCPerLine（默认 3）
        }
        return true;
    }

    // ---- CUPCHECK <角色编号>（对齐 C# CUpdateInUpcheck）----
    //   把 CUP/CDOWN 累计值应用到 PALAM 并打印「名 值+上-下=新值」，然后清零。
    if (name == "CUPCHECK") {
        if (!m_storage) return true;
        ExpressionEvaluator& ev = getEvaluator();
        const qint64 target = args.isEmpty() ? -1
            : evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong();
        if (target < 0 || target >= m_storage->charaNum()) return true;
        // 角色变量的元素数来自 VariableSize.csv（arraySize 只查全局数组，对
        // 角色变量恒为 0 —— 此前 CUPCHECK 因此从未真正应用过 CUP/CDOWN）
        const int length = variableLength1D("PALAM", QString());
        const int cupLength = variableLength1D("CUP", QString());
        for (int i = 0; i < length; ++i) {
            const qint64 up = m_storage->getCharaInt("CUP", static_cast<int>(target), i);
            const qint64 down = m_storage->getCharaInt("CDOWN", static_cast<int>(target), i);
            if (up <= 0 && down <= 0) continue;
            qint64 param = m_storage->getCharaInt("PALAM", static_cast<int>(target), i);
            const QString pname = m_storage->getGlobalStr1D("PALAMNAME", i, eravar::kGlobalScope);
            param += up - down;   // C#：负值同样参与（unchecked 加减）
            if (!m_skipDisp) {
                QString text = pname + ' ' + QString::number(m_storage->getCharaInt("PALAM", static_cast<int>(target), i));
                if (up > 0) text += '+' + QString::number(up);
                if (down > 0) text += '-' + QString::number(down);
                text += '=' + QString::number(param);
                emit consolePrint(text, true);
            }
            m_storage->setCharaInt("PALAM", static_cast<int>(target), i, param);
        }
        for (int i = 0; i < cupLength; ++i) {
            m_storage->setCharaInt("CUP", static_cast<int>(target), i, 0);
            m_storage->setCharaInt("CDOWN", static_cast<int>(target), i, 0);
        }
        return true;
    }

    // ---- SKIPDISP <n>（对齐 C#：skipPrint = (iValue != 0)，并写 RESULT）----
    if (name == "SKIPDISP") {
        ExpressionEvaluator& ev = getEvaluator();
        const qint64 value = args.isEmpty() ? 0
            : evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong();
        m_skipDisp = (value != 0);
        const qint64 result = m_skipDisp ? 1 : 0;
        if (m_storage) {
            m_storage->setSystemVariable("RESULT", 0, result);
            m_storage->setGlobalInt1D("RESULT", 0, result, eravar::kGlobalScope);
        }
        return true;
    }

    // ---- FORCEKANA <n> / NOSKIP / ENDNOSKIP ----
    // NOSKIP / ENDNOSKIP（C# Process.ScriptProc.cs:581-594）：
    //   NOSKIP     saveSkip = skipPrint; if (skipPrint) skipPrint = false;
    //   ENDNOSKIP  if (saveSkip) skipPrint = true;
    // 也就是「这段内容即使在跳过中也必须显示」（SKIPDISP 1 之后的 MODE 设定画面等）。
    // 此前这两条被当成纯显示状态忽略 —— eraMegaten 的 STRIP_THEATER.ERB 就靠
    // NOSKIP…ENDNOSKIP 在跳过中显示内容。
    if (name == QLatin1String("NOSKIP")) {
        m_savedSkip = m_skipDisp;
        m_skipDisp = false;
        return true;
    }
    if (name == QLatin1String("ENDNOSKIP")) {
        if (m_savedSkip) m_skipDisp = true;
        m_savedSkip = false;
        return true;
    }
    // FORCEKANA <n>（C# ExpressionMediator.ForceKana）：0 关闭 / 1 片假名 /
    // 2 平假名 / 3 平假名 + 半角转全角；PRINT…K 后缀对它生效。
    if (name == QLatin1String("FORCEKANA")) {
        qint64 flag = 0;
        if (!args.isEmpty()) {
            ExpressionEvaluator& ev = getEvaluator();
            flag = evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong();
        }
        if (flag < 0 || flag > 3) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "FORCEKANA 的第 1 引数超出范围(0..3)：%1").arg(flag));
            return false;
        }
        m_forceKana = static_cast<int>(flag);
        qCDebug(eraTrace) << "[display] FORCEKANA" << m_forceKana;
        return true;
    }

    // ---- OUTPUTLOG（对齐 C#：显示行日志写进 emuera.log）----
    if (name == "OUTPUTLOG") {
        emit consoleOutputLog();
        return true;
    }

    // ---- PRINT_RECT / PRINT_SPACE（对齐 C# Console.PrintShape）----
    if (token.keyword == Key::PrintGraphic && token.mode<PrintGraphicKind>() == PrintGraphicKind::Rectangle) {
        if (m_skipDisp) return true;
        if (!line.argument.typeOk) {
            reportError(line.argument.typeError);
            return false;
        }
        ExpressionEvaluator& ev = getEvaluator();
        QList<int> params;
        params.reserve(line.argument.exprs.size());
        for (const auto& expr : line.argument.exprs) {
            params.append(static_cast<int>(ev.evaluate(*expr, m_storage, m_gameBaseData, m_activeScope).toLongLong()));
        }
        emit consolePrintShape(PrintGraphicKind::Rectangle, params);
        return true;
    }
    if (token.keyword == Key::PrintGraphic && token.mode<PrintGraphicKind>() == PrintGraphicKind::Space) {
        if (m_skipDisp) return true;
        QList<int> param;
        for (const execution::Argument& a : args) {
            if (!a.isString && a.raw == QLatin1String(",")) continue;
            ExpressionEvaluator& ev = getEvaluator();
            param.append(static_cast<int>(a.value
                ? ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                : evaluateOperand(ev, a, m_storage, m_gameBaseData, m_activeScope).toLongLong()));
            if (param.size() == 4) break;
        }
        if (!param.isEmpty()) emit consolePrintShape(PrintGraphicKind::Space, param.mid(0, 1));
        return true;
    }

    // ---- TOOLTIP 族（C# Instraction.Child.cs:2858-3010 的 TOOLTIP_* 指令）----
    // 都是「设定 WinForms ToolTip 的某个属性」：渲染在 QML 侧（共享 ToolTip 实例，
    // Qt 文档 qml-qtquick-controls-tooltip 的 Attached Tool Tips），这里只把值
    // 求出来交给 ConsoleBackend 的 toolTip* 属性。
    if (token.keyword == Key::Tooltip) {
        ExpressionEvaluator& ev = getEvaluator();
        // 取第一个**非分隔符**操作数（`TOOLTIP_SETCOLOR a, b` 之外的单参指令；
        // 逗号族切分产生的 "," 没有 AST，不能拿它求值）
        execution::Argument noOperand;
        const execution::Argument* firstPtr = &noOperand;
        for (const execution::Argument& a : args) {
            if (!a.isString && (a.raw == QLatin1String(",") || a.raw == QLatin1String(":"))) continue;
            firstPtr = &a;
            break;
        }
        const execution::Argument& first = *firstPtr;
        const auto evalInt = [&]() -> qint64 {
            return first.value ? ev.evaluate(*first.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                             : evaluateOperand(ev, first, m_storage, m_gameBaseData, m_activeScope).toLongLong();
        };
        const auto evalStr = [&]() -> QString {
            return first.value ? stringText(ev.evaluate(*first.value, m_storage, m_gameBaseData, m_activeScope))
                             : first.raw;
        };
        switch (token.mode<TooltipKind>()) {
        case TooltipKind::Font:
            emit consoleToolTipFontFamily(evalStr());
            break;
        case TooltipKind::FontSize:
            emit consoleToolTipPointSize(static_cast<int>(evalInt()));
            break;
        case TooltipKind::Format:
            emit consoleToolTipFormat(static_cast<int>(evalInt()));
            break;
        case TooltipKind::Custom:
            emit consoleToolTipCustom(evalInt() != 0);
            break;
        case TooltipKind::Image:
            emit consoleToolTipImage(evalInt() != 0);
            break;
        case TooltipKind::Delay:
            emit consoleToolTipDelay(static_cast<int>(evalInt()));
            break;
        case TooltipKind::Duration:
            emit consoleToolTipDuration(static_cast<int>(evalInt()));
            break;
        case TooltipKind::Color: {
            // C# SetToolTipColor(fore, back)：两个**颜色整数**（ARGB，同 GSETBRUSH）。
            // 逗号族切分会把「,」本身也作为操作数（无 AST）—— 必须跳过，
            // 否则 evaluateOperand 会抛「Missing load-time operand AST」（FL3.8 崩溃点）。
            QList<qint64> colors;
            for (const execution::Argument& a : args) {
                if (!a.isString && (a.raw == QLatin1String(",") || a.raw == QLatin1String(":")))
                    continue;
                if (!a.value && a.raw.trimmed().isEmpty()) continue;
                colors.append(a.value ? ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                                    : evaluateOperand(ev, a, m_storage, m_gameBaseData, m_activeScope).toLongLong());
            }
            if (colors.size() >= 2) {
                const QColor fore = QColor::fromRgba(static_cast<QRgb>(colors.at(0)));
                const QColor back = QColor::fromRgba(static_cast<QRgb>(colors.at(1)));
                emit consoleToolTipColors(fore, back);
            }
            break;
        }
        }
        return true;
    }

    // ---- BREAKBUTTON（C# Console.forceUpdateGeneration）----
    // 作废屏上全部按钮：世代号自增，旧按钮的点击/输入判定一律失效。
    if (token.keyword == Key::Button) {
        emit consoleBreakButtons();
        return true;
    }

    // ENCODETOUNI command: expand FORM and fill RESULT:0..N. The expression
    // function remains a separate scalar operation in ExpressionEvaluator.
    if (name == "ENCODETOUNI") {
        if (!m_storage) return true;
        QString text;
        if (!args.isEmpty()) {
            const execution::Argument& a = args.first();
            if (a.value) {
                const QVariant value = getEvaluator().evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope);
                if (!value.isValid()) return false;
                text = stringText(value);
            } else {
                text = a.raw;
            }
        }
        const int capacity = variableLength1D(QStringLiteral("RESULT"), QString());
        if (text.size() > capacity - 1) {
            m_state.setErrorState();
            reportError(QCoreApplication::translate("ExecutionWarnings", "ENCODETOUNI 的参数过长（当前 %1 个字符，最多 %2 个字符）")
                               .arg(text.size()).arg(capacity - 1));
            return false;
        }
        // C# iterates UTF-16 indices using char.ConvertToUtf32. Validate all
        // indices before writing so an invalid surrogate leaves RESULT intact.
        QList<qint64> codes;
        for (qsizetype i = 0; i < text.size(); ++i) {
            const QChar c = text.at(i);
            if (c.isLowSurrogate() || (c.isHighSurrogate()
                && (i + 1 == text.size() || !text.at(i + 1).isLowSurrogate()))) {
                m_state.setErrorState();
                reportError(QCoreApplication::translate("ExecutionWarnings", "ENCODETOUNI 的 UTF-16 代理字符无效"));
                return false;
            }
            codes.append(c.isHighSurrogate() ? QChar::surrogateToUcs4(c, text.at(i + 1))
                                            : c.unicode());
        }
        m_storage->setSystemVariable("RESULT", 0, codes.size());
        for (qsizetype i = 0; i < codes.size(); ++i)
            m_storage->setSystemVariable("RESULT", i + 1, codes.at(i));
        return true;
    }

    // ---- REUSELASTLINE <FORM文本>（C# REUSELASTLINE_Instruction：
    //   FORM_STR_NULLABLE，与 PUTFORM 同形）----
    //   整个实参是**格式串**（文本 + {…}/%…% 展开）：`REUSELASTLINE %RESULTS:0%`
    //   （DQPRINT 逐字动画）此前按表达式归约失败 -> 文本完全丢失、只打印空行。
    //   对齐 C#：实参按 FORM 语义展开后单行输出（PrintTemporaryLine）。
    if (name == "REUSELASTLINE") {
        if (m_skipDisp) return true;
        QString text;
        ExpressionEvaluator& ev = getEvaluator();
        if (!args.isEmpty()) {
            const execution::Argument& a = args.first();
            if (a.value) {
                text = stringText(ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope));
            } else {
                reportError(QCoreApplication::translate("ExecutionWarnings", "REUSELASTLINE 缺少装载期字符串 AST"));
                return true;
            }
        }
        // C# PrintSingleLine：空文本不产生任何输出（IsNullOrEmpty 早退）；
        // 非空按「一時行」单行输出（下一次显示行输出替换它）
        if (!text.isEmpty()) emit consoleReuseLastLine(text);
        return true;
    }

    // ---- SETBIT / CLEARBIT / INVERTBIT（对齐 C# SETBIT_Instruction）----
    //   SETBIT  <变量>[, <位0-63>]…   置位
    //   CLEARBIT<变量>[, <位0-63>]…   清位
    //   INVERTBIT<变量>[, <位0-63>]…  取反
    // eraTW 用 `SETBIT CFLAG:C_ID:口上実装状況, 口上カウント` 记录口上实现状况，
    // 以前没有实现 -> 那些标志位永远是 0。
    if (token.keyword == Key::Bit) {
        if (!m_storage) return true;
        QList<const execution::Argument*> ops;
        if (line.argument.kind == ArgKind::Bit && !line.argument.params.isEmpty()) {
            for (const execution::Argument& a : line.argument.params) ops.append(&a);
        } else {
            for (const execution::Argument& a : line.arguments) {
                if (a.isString || a.raw != QLatin1String(",")) ops.append(&a);
            }
        }
        if (ops.isEmpty()) return true;
        const LhsRef ref = resolveLhsRef(ops.first()->value.data());
        if (!ref.valid) return true;
        ExpressionEvaluator& ev = getEvaluator();
        qint64 bits = readLhs(ref);
        for (int i = 1; i < ops.size(); ++i) {
            const qint64 x = ops.at(i)->value
                ? ev.evaluate(*ops.at(i)->value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                : ops.at(i)->raw.toLongLong();
            if (x < 0 || x > 63) {
                reportError(QCoreApplication::translate("ExecutionWarnings", "SETBIT 的第 %1 引数超出位范围(0..63)：%2")
                                       .arg(i + 1).arg(x));
                continue;
            }
            const qint64 shift = static_cast<qint64>(1) << static_cast<int>(x);
            switch (token.prefix) {
            case Prefix::Set: bits |= shift; break;
            case Prefix::Clear: bits &= ~shift; break;
            case Prefix::Invert: bits ^= shift; break;
            default: Q_UNREACHABLE();
            }
        }
        writeLhs(ref, bits);
        return true;
    }

    // ---- 命令式字符串内置函数 ----
    // ERB 既支持 STRLENS(VERSION) 表达式，也支持
    //   STRLENS VERSION
    //   SUBSTRING VERSION, RESULT - 3, 3
    // 后一种形式由 AST 保留为普通指令，必须在执行阶段把结果写回
    // RESULT / RESULTS；否则 TITLE.ERB 的版本号会退化成 0.0。
    const bool stringLength = token.keyword == InstructionKeyword::StrLen && token.has(InstructionSuffix::String);
    if (stringLength || token.keyword == InstructionKeyword::Substring) {
        // perf：实参解析（扫空白 / split / trimmed / expressionAst 查表）只在
        // 首次执行做一次，缓存进 LogicalLine::strArgs —— eraTW 地图逐字符时
        // 这几条指令一次绘制执行上万次，重复解析是最大热点。行内容装载后不可变。
        // The function-call AST is produced by AstBuilder during script load.
        // There is deliberately no first-execution tokenizer or expression fallback.
        if (line.arguments.isEmpty() || !line.arguments.first().value) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "字符串内置命令缺少装载期 AST"));
            return true;
        }
        const QVariant value = getEvaluator().evaluate(*line.arguments.first().value,
                                                        m_storage, m_gameBaseData, m_activeScope);
        if (stringLength) {
            if (m_storage) m_storage->setSystemVariable(QStringLiteral("RESULT"), 0,
                                                          value.toLongLong());
        } else if (m_storage) {
            m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, stringText(value), eravar::kGlobalScope);
        }
        return true;
    }

    if (token.keyword == InstructionKeyword::Var && token.has(InstructionSuffix::Size)) {
        if (!m_storage || args.isEmpty() || !args.first().value
            || args.first().value->kind() != NodeKind::Variable) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "VARSIZE 的参数必须是装载期变量节点"));
            return true;
        }
        const auto& variable = static_cast<const execution::Variable&>(*args.first().value);
        // Array identity, not element value: do not evaluate any supplied indices.
        // 形状的唯一入口（声明 -> 装载期尺寸表）。REF 形参的键
        // 已在 storageName 里解析成目标数组，所以 VARSIZE 拿到的是目标的形状。
        // 语义不变：各维长度逐项写进 RESULT 槽（RESULT:0..d-1）。
        // 作用域 = 本行作用域；直接构造的指令（单测 / 内建路径）没有行作用域，
        // 按**当前执行位置**的段身份解析（否则私有名会落到广域查不到）。
        eravar::ScopeId sizeScope = m_activeScope;
        if (sizeScope == eravar::kGlobalScope && m_parseTable)
            sizeScope = m_parseTable->executionScopeId();
        // C# Creator.Method.cs:2372-2375: null target token throws
        // CodeEE(trerror.NotVariableName). Check the REF target before writing RESULT;
        // cells/geometry alone do not make a variable. Do not evaluate indices.
        if (!m_storage->isDeclaredVariable(variable.name(), sizeScope)) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "VARSIZE：第1个参数(\"%1\")不是变量名")
                                   .arg(m_storage->resolvedStorageName(variable.name(), sizeScope)));
            return false;
        }
        const QList<int> lengths = m_storage->arrayLengths(variable.name(), sizeScope);
        for (int dim = 0; dim < lengths.size(); ++dim)
            m_storage->setSystemVariable(QStringLiteral("RESULT"), dim, lengths[dim]);
        return true;
    }

    const AstBuilder::HtmlPrintInfo htmlInfo = AstBuilder::htmlPrintInfo(token);
    if (htmlInfo.mode == AstBuilder::HtmlPrintMode::Default
        || htmlInfo.mode == AstBuilder::HtmlPrintMode::Right
        || htmlInfo.mode == AstBuilder::HtmlPrintMode::Left) {
        // HTML_PRINTC/HTML_PRINTLC use the same template pipeline. Their
        // optional second argument is a cell width and is intentionally not
        // interpreted as HTML_PRINT's buffer flag until alignment rendering is
        // available in the console backend.
        // 第 2 实参非 0 时保留待提交的 HTML 行，由显式换行或输出类型切换提交。
        const bool cellVariant = htmlInfo.isCellVariant();
        const bool toBuffer = !cellVariant && line.arguments.size() >= 2
            && line.arguments.at(1).value
            && getEvaluator()
                   .evaluate(*line.arguments.at(1).value, m_storage, m_gameBaseData, m_activeScope)
                   .toLongLong() != 0;
        if (line.arguments.isEmpty() || !line.arguments.first().value) return false;
        const auto value = getEvaluator().evaluate(*line.arguments.first().value, m_storage, m_gameBaseData, m_activeScope);
        if (!value.isValid() || !isStringValue(value)) return false;
        const QString text = stringText(value);
        PrintTemplate markup = valueMarkup(value);
        // 可证明的静态骨架复用装载期 Template IR；跨分支、跨函数、正则
        // 修改后的完整字符串没有可靠骨架时，使用同一个 compileMarkup lexer
        // 对最终值解析一次。两条路径共享词法器，不存在第二套 HTML 规则。
        if (!PrintTemplateCompiler::coversText(markup, text))
            markup = PrintTemplateCompiler::parseRuntimeMarkup(text);
        // 打印期是结构问题的**权威判定点**：此刻手里的 text 才是最终字符串。
        // 装载期只能诊断 verified（整串一次分词）的情形，动态值到这里才见分晓。
        reportMarkupProblems(markup, line);
        emit toBuffer ? consolePrintTemplateBuffered(markup) : consolePrintTemplate(markup);
        return true;
    }
    // ---- HTML_PRINT_ISLAND（C# EmueraConsole.PrintHTMLIsland：完全独立的 HTML 层，
    //      不进正文缓冲、不随滚动；HTML_PRINT_ISLAND_CLEAR 清空该层）----
    if (htmlInfo.mode == AstBuilder::HtmlPrintMode::Island) {
        if (m_skipDisp) return true;
        if (line.arguments.isEmpty() || !line.arguments.first().value) return false;
        const auto value = getEvaluator().evaluate(*line.arguments.first().value, m_storage, m_gameBaseData, m_activeScope);
        if (!value.isValid() || !isStringValue(value)) return false;
        const QString text = stringText(value);
        PrintTemplate markup = valueMarkup(value);
        // HTML island 与 HTML_PRINT 共享同一 compileMarkup lexer；动态完整值
        // 只在结构无法由装载期模板证明时解析一次。
        if (!PrintTemplateCompiler::coversText(markup, text))
            markup = PrintTemplateCompiler::parseRuntimeMarkup(text);
        reportMarkupProblems(markup, line);   // 与 HTML_PRINT 同一判定点
        emit consolePrintHtmlIsland(markup);
        return true;
    }
    if (htmlInfo.mode == AstBuilder::HtmlPrintMode::IslandClear) {
        emit consoleClearHtmlIsland();
        return true;
    }
    // ---- SETBGIMAGE 族（C# SETBGIMAGE_Instruction -> AddBackgroundImage）----
    if (token.keyword == Key::BgImage) {
        ExpressionEvaluator& ev = getEvaluator();
        // C# 是 FORM_STR_ANY：全部实参按 FORM 文本解析（深度/不透明度 long.Parse）。
        // 移植侧：带引号/%…% 的实参走 AST 求值；**裸文本**（资源名惯用写法）
        // AST 为空 -> 按原文取（FORM 字面量语义）。
        // ArgKind::Expressions 会把顶层逗号也留成一个操作数，先剔除分隔符再按下标取，
        // 否则 `SETBGIMAGE bg_room.png, 10, 128` 的深度会落到分隔符上。
        QList<const execution::Argument*> operands;
        operands.reserve(line.arguments.size());
        for (const execution::Argument& a : line.arguments) {
            if (!a.isString && (a.raw == QLatin1String(",") || a.raw == QLatin1String(":"))) continue;
            operands.append(&a);
        }
        const auto argText = [&](int i) -> QString {
            if (i < 0 || i >= operands.size()) return QString();
            const execution::Argument& a = *operands.at(i);
            return a.value ? stringText(ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope)) : a.raw;
        };
        const auto argInt = [&](int i, qint64 fallback) -> qint64 {
            const QString t = argText(i).trimmed();
            bool ok = false;
            const qint64 v = t.toLongLong(&ok);
            return ok ? v : fallback;   // C# long.Parse 失败抛 FormatException；这里按缺省
        };
        if (token.prefix == Prefix::Set) {
            const QString res = argText(0).trimmed();
            if (res.isEmpty()) return true;   // C#：找不到图片 -> 静默什么都不做
            emit consoleSetBackgroundImage(res,
                                           static_cast<int>(argInt(1, 0)),
                                           static_cast<int>(argInt(2, 255)));
        } else if (token.prefix == Prefix::Remove) {
            emit consoleRemoveBackgroundImage(argText(0).trimmed().toUpper());
        } else {
            emit consoleClearBackgroundImages();
        }
        return true;
    }

    if (token.keyword == Key::PrintGraphic && token.mode<PrintGraphicKind>() == PrintGraphicKind::Image) {
        if (m_skipDisp) return true;
        if (args.isEmpty()) return true;
        // C#：ArgBuilder = STR_EXPRESSION，实参是**字符串表达式**
        // （`func.Argument.IsConst ? ConstStr : Term.GetStrValue(exm)`）。
        // 因此必须按字符串求值：`PRINT_IMG SV`（#DIMS 字符串变量）要拿到变量内容，
        // 而不是按整数上下文求值得到 0。此前一律 `evaluate()`（整数上下文）：
        //   PRINT_IMG 画像名   -> 0     （QML 就去找 image://emuera/0，日志刷 provider 失败）
        //   PRINT_IMG 变量     -> 0
        // 只有 `PRINT_IMG "名字"` 是对的。现在：引号字面量直接用，其余先按字符串
        // 表达式求值，求不出来再退回原文（C# 这种情况报「标识符未定义」，我们选择
        // 按字面量当资源名——和 HTML_PRINT 的 <img src='裸名'> 行为一致，且可从
        // 日志看出到底找了哪个名字）。
        ExpressionEvaluator& ev = getEvaluator();
        const execution::Argument& operand = args.first();
        QString resName;
        if (operand.isString) {
            resName = operand.raw;
        } else if (operand.value) {
            if (!ev.evaluateStr(*operand.value, m_storage, resName, m_activeScope)) resName = operand.raw;
        } else {
            reportError(QCoreApplication::translate("ExecutionWarnings", "PRINT_IMG 的字符串参数缺少装载期 AST"));
            return true;
        }
        emit consolePrintImage(resName, 0, 0, 0);
        return true;
    }
    if (token.keyword == Key::PrintButton) {
        // PRINTBUTTON <文本>, <整数|字符串>：打印文本并把它变成按钮（对齐 C# PRINTBUTTON）
        // PRINTBUTTONC / PRINTBUTTONLC：先把文本按 PRINTC 定宽补齐再做成按钮
        // （对齐 C# PrintButtonC -> CreateTypeCString：C=右对齐补左侧、LC=左对齐补右侧）
        // 注意：line.arguments 里逗号也是一个操作数，需要过滤掉
        if (m_skipDisp) return true;
        QList<const execution::Argument*> ops;
        if (line.argument.kind == ArgKind::Button && line.argument.params.size() >= 2) {
            for (const execution::Argument& a : line.argument.params) ops.append(&a);
        } else {
            for (const execution::Argument& a : args) {
                if (a.isString || a.raw != QLatin1String(",")) ops.append(&a);
            }
        }
        if (ops.size() >= 2) {
            ExpressionEvaluator& ev = getEvaluator();
            // AstBuilder 已把带引号的字面量标记为 isString 并去掉外层引号；
            // 再按 raw 解析会把 "123" 错当整数、把 "A" 错当变量。
            const auto evaluateOperand = [&](const execution::Argument& operand) -> QVariant {
                if (operand.isString) return toVariant(flatString(QVariant(operand.raw)));
                if (operand.value) return ev.evaluate(*operand.value, m_storage, m_gameBaseData, m_activeScope);
                throw std::runtime_error("Button operand has no load-time AST");
            };
            const QVariant textValue = evaluateOperand(*ops[0]);
            QString text = stringText(textValue);
            // C# EmueraConsole.Print.cs PrintButton: 空文字は**何も出力しない**。
            // 以前这里把空值替换成参数原文，`PRINTBUTTON strText, …`（实参为空）
            // 会在画面上打出变量名 "strText"（FL3.8 画像尺寸按钮）。
            // ボタン処理に絡んで表示がおかしくなるため、PRINTBUTTONでの改行コードはオミット
            text.remove(QLatin1Char('\n'));
            if (text.isEmpty()) return true;
            const auto alignment = token.alignment();
            int columns = 0;
            qsizetype padding = 0;
            if (alignment != InstructionAlignment::Default) {
                columns = printCLength();
                text = padPrintC(text, alignment == InstructionAlignment::Right, &padding);
            }
            const QVariant value = evaluateOperand(*ops[1]);
            const bool valueIsString = ops[1]->isString
                                       || (ops[1]->value && ops[1]->value->valueType() == OperandType::Str);
            emit consolePrintButton(text, value.toLongLong(), stringText(value), valueIsString, columns, padding);
        }
        return true;
    }
    if (name == "CLEARLINE") {
        // 参数是**表达式**（如 `CLEARLINE LINECOUNT - FIRSTLINE`），不能按字面量解析
        int n = 1;
        if (!args.isEmpty() && !args.first().raw.trimmed().isEmpty()) {
            ExpressionEvaluator& ev = getEvaluator();
            n = static_cast<int>(evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong());
        }
        if (n > 0) {
            emit consoleClearLines(n);
        }
        return true;
    }
    if (name == "REDRAW") {
        emit consoleRedraw(args.isEmpty() ? 1 : evaluateOperand(getEvaluator(), args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong());
        return true;
    }
    // 后缀自增/自减语句：`I++` / `BAG:COUNT--`
    if (name == "++" || name == "--") {
        if (args.isEmpty()) return true;
        const auto one = QSharedPointer<execution::Literal>::create(qint64{1});
        return handleCompoundAssignment(args.first().value.data(), name == "++" ? "+=" : "-=", {}, one);
    }

    if (name == "RANDOMIZE") {
        // 对齐 C# RANDOMIZE_Instruction：Randomize(seed) —— 之后随机序列可复现
        qint64 seed = 0;
        if (!args.isEmpty() && m_expressionEvaluator) {
            seed = evaluateOperand(*m_expressionEvaluator, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong();
        }
        if (m_expressionEvaluator) m_expressionEvaluator->setRandomSeed(static_cast<quint32>(seed));
        qDebug() << "[var] RANDOMIZE 固定种子" << seed;
        return true;
    }

    const bool foreground = token.keyword == Key::Color && token.mode<ColorKind>() == ColorKind::Foreground;
    if (foreground && token.prefix == Prefix::Reset) {
        m_colorUsesDefault = true;
        m_colorValue = 0xFF000000LL | (defaultColorValue() & 0xFFFFFF);   // C#：还原到 Config.ForeColor
        emit consoleResetColor();
        return true;
    }
    // ---- SETCOLORBYNAME <色名>（对齐 C# SETCOLORBYNAME_Instruction）----
    // C#：`Color.FromName(func.Argument.ConstStr)`，无效色名/透明 -> CodeEE。
    // 实参是**字符串**（STR 型），所以去掉引号后按颜色名解析；解析不出来就报错
    // （不静默忽略，否则「拼错色名」会变成随机颜色）。
    if (foreground && token.has(Suffix::ByName)) {
        if (m_skipDisp) return true;
        QString nm = args.isEmpty() ? QString() : args.first().raw.trimmed();
        if (nm.size() >= 2 && nm.startsWith(QLatin1Char('"')) && nm.endsWith(QLatin1Char('"'))) {
            nm = nm.mid(1, nm.size() - 2);
        }
        const QColor c(nm);
        if (!c.isValid() || c.alpha() == 0) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "SETCOLORBYNAME: 无效的颜色名 \"%1\"（行 %2）")
                                   .arg(nm, line.position.toString()));
            return true;
        }
        m_colorUsesDefault = false;
        m_colorValue = static_cast<qint64>(c.rgb());
        emit consoleColor(nm);
        return true;
    }

    // ---- BAR / BARL <值>, <最大值>, <长度>（对齐 C# BAR_Instruction）----
    // C#：`exm.Console.Print(exm.CreateBar(var, max, length))`，BARL 再换行。
    // 三个实参都是**表达式**（`BAR 体力, MAXBASE:0, 10`），必须求值。
    if (name == QLatin1String("BAR") || name == QLatin1String("BARL")) {
        if (m_skipDisp) return true;
        const QList<execution::Argument>& ops = line.argument.params;
        qint64 v[3] = {0, 0, 0};
        ExpressionEvaluator& ev = getEvaluator();
        for (int i = 0; i < 3 && i < ops.size(); ++i) {
            v[i] = evaluateOperand(ev, ops.at(i), m_storage, m_gameBaseData, m_activeScope).toLongLong();
        }
        emit consolePrint(ev.createBar(v[0], v[1], v[2]), name == QLatin1String("BARL"));
        return true;
    }

    if (foreground) {
        // Emuera/GameProc/Process.ScriptProc.cs：单值拆 RGB，三分量逐一求值并检查范围。
        const auto& parts = line.argument.params;
        if (!line.argument.typeOk || (parts.size() != 1 && parts.size() != 3)) {
            reportError(QCoreApplication::translate("ExecutionWarnings", "SETCOLOR 需要 1 个 RGB 参数或 3 个颜色分量（%1）")
                                   .arg(line.position.toString()));
            return true;
        }
        ExpressionEvaluator& ev = getEvaluator();
        if (parts.size() == 3) {
            qint64 rgb[3];
            for (int i = 0; i < 3; ++i)
                rgb[i] = evaluateOperand(ev, parts.at(i), m_storage, m_gameBaseData, m_activeScope).toLongLong();
            for (const qint64 component : rgb) {
                if (component < 0 || component > 255) {
                    reportError(QCoreApplication::translate("ExecutionWarnings", "SETCOLOR 的颜色分量必须在 0～255 范围内（%1）")
                                           .arg(line.position.toString()));
                    return true;
                }
            }
            m_colorUsesDefault = false;
            m_colorValue = 0xFF000000LL | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
            emit consoleColor(QStringLiteral("0x%1").arg(m_colorValue & 0xFFFFFF, 6, 16, QLatin1Char('0')));
        } else {
            const QVariant value = evaluateOperand(ev, parts.first(), m_storage, m_gameBaseData, m_activeScope);
            m_colorUsesDefault = false;
            if (isStringValue(value)) {
                // 颜色名（含 C_* 等常量与 @"..." 形式）
                const QString name = stringText(value).trimmed();
                m_colorValue = 0xFF000000LL | (colorValueOf(name) & 0xFFFFFF);
                emit consoleColor(name);
            } else {
                // 整数：0xRRGGBB（GETCOLOR 的返回值走这条路）
                m_colorValue = 0xFF000000LL | (value.toLongLong() & 0xFFFFFF);
                emit consoleColor(QStringLiteral("0x%1").arg(m_colorValue & 0xFFFFFF, 6, 16, QLatin1Char('0')));
            }
        }
        return true;
    }

    // ---- SETBGCOLOR / SETBGCOLORBYNAME（C# SETBGCOLOR_Instruction，SP_COLOR/STR）----
    //   SETBGCOLOR R, G, B      （eraTW TUTORIAL.ERB:11 `SETBGCOLOR 0, 0, 102`）
    //   SETBGCOLOR 0xRRGGBB / SETBGCOLOR <颜色名>
    //   SETBGCOLORBYNAME <颜色名>
    // 此前落到 reportUnfinished 被忽略。
    if (token.keyword == Key::Color && token.prefix == Prefix::Set) {
        // BYNAME 是原始颜色名，不是同名变量（BLUE 求值为 0 会误设成黑色）。
        if (token.has(Suffix::ByName)) {
            QString colorName = args.isEmpty() ? QString() : args.first().raw.trimmed();
            if (colorName.startsWith(QLatin1Char('"')) && colorName.endsWith(QLatin1Char('"')))
                colorName = colorName.mid(1, colorName.size() - 2);
            const QColor color(colorName);
            m_bgColorValue = color.isValid() ? static_cast<qint64>(color.rgb())
                : 0xFF000000LL | (colorValueOf(colorName) & 0xFFFFFF);
            emit consoleBgColor(QStringLiteral("0x%1").arg(m_bgColorValue & 0xFFFFFF, 6, 16, QLatin1Char('0')));
            return true;
        }
        ExpressionEvaluator& ev = getEvaluator();
        const auto evalOperand = [&](const execution::Argument& a) -> QVariant {
            if (a.value) return ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope);
            const QString raw = a.raw.trimmed();
            if (raw.isEmpty()) return QVariant();
            return evaluateOperand(ev, a, m_storage, m_gameBaseData, m_activeScope);
        };
        QList<execution::Argument> parts;
        for (const execution::Argument& a : args) {
            const QString t = a.raw.trimmed();
            if (!t.isEmpty() && t != QLatin1String(",")) parts.append(a);
        }
        if (parts.size() >= 3) {
            const qint64 r = evalOperand(parts.at(0)).toLongLong() & 0xFF;
            const qint64 g = evalOperand(parts.at(1)).toLongLong() & 0xFF;
            const qint64 b = evalOperand(parts.at(2)).toLongLong() & 0xFF;
            m_bgColorValue = 0xFF000000LL | (r << 16) | (g << 8) | b;
            emit consoleBgColor(
                QStringLiteral("0x%1").arg(m_bgColorValue & 0xFFFFFF, 6, 16, QLatin1Char('0')));
        } else if (parts.size() == 1) {
            const QVariant v = evalOperand(parts.first());
            if (isStringValue(v)) {
                const QString nm = stringText(v).trimmed();
                m_bgColorValue = 0xFF000000LL | (colorValueOf(nm) & 0xFFFFFF);
                emit consoleBgColor(nm);
            } else {
                m_bgColorValue = 0xFF000000LL | (v.toLongLong() & 0xFFFFFF);
                emit consoleBgColor(
                    QStringLiteral("0x%1").arg(m_bgColorValue & 0xFFFFFF, 6, 16, QLatin1Char('0')));
            }
        }
        return true;
    }

    // ---- 字体样式（FONTBOLD/FONTITALIC/FONTUNDERLINE/FONTSTRIKE/FONTREGULAR/FONTSTYLE）----
    // GETSTYLE/FONTSTYLE 成对使用（eraTW 的 COLORMESSAGE 保存并还原样式）。
    const auto fontMode = token.mode<FontKind>();
    if (token.keyword == Key::Font && fontMode != FontKind::Name) {
        if (fontMode == FontKind::Regular) {
            m_styleBits = 0;
        } else if (fontMode == FontKind::Style) {
            // FONTSTYLE <位掩码>：整体替换
            if (!args.isEmpty() && !args.first().raw.trimmed().isEmpty()) {
                ExpressionEvaluator& ev = getEvaluator();
                m_styleBits = evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong();
            }
        } else {
            const qint64 bit = static_cast<qint64>(fontMode);
            // 无参数 = 置位；有参数且求值为 0 = 清除
            bool on = true;
            if (!args.isEmpty() && !args.first().raw.trimmed().isEmpty()) {
                ExpressionEvaluator& ev = getEvaluator();
                on = evaluateOperand(ev, args.first(), m_storage, m_gameBaseData, m_activeScope).toLongLong() != 0;
            }
            m_styleBits = on ? (m_styleBits | bit) : (m_styleBits & ~bit);
        }
        emit consoleFontStyle(m_styleBits & 1, m_styleBits & 2, m_styleBits & 8, m_styleBits & 4);
        return true;
    }
    if (name == "ALIGNMENT") {
        const QString a = args.size() >= 1 ? args[0].raw.toUpper() : QStringLiteral("LEFT");
        m_currentAlign = (a == QLatin1String("CENTER")) ? 1 : (a == QLatin1String("RIGHT")) ? 2 : 0;
        emit consoleAlign(a);
        return true;
    }
    // C# SetFont: evaluate the string expression; omitted/empty means Config.FontName.
    if (token.keyword == Key::Font && fontMode == FontKind::Name) {
        if (args.isEmpty()) {
            m_fontName.clear();
        } else {
            const execution::Argument& font = args.first();
            if (font.isString) m_fontName = font.raw;
            else if (font.value)
                m_fontName = stringText(getEvaluator().evaluate(
                    *font.value, m_storage, m_gameBaseData, m_activeScope));
            else
                reportError(QCoreApplication::translate("ExecutionWarnings", "SETFONT 的字符串参数缺少装载期 AST"));
        }
        emit consoleFontName(m_fontName);
        return true;
    }
    if (token.keyword == Key::DrawLine) {
        // 对齐 C# Process.ScriptProc：DRAWLINE = PrintBar()（用 Config.DrawLineString
        // 循环拼到 DrawableWidth 再裁回）+ NewLine()；
        //   CUSTOMDRAWLINE = printCustomBar(<字面文字>) —— 参数是**字面**文字而非表达式
        //     （eraTW 写 `CUSTOMDRAWLINE ━`；按表达式求值会得到 0，
        //      表现为整条分隔线变成 "0000…"，正是标题画面的那串 0）
        //   DRAWLINEFORM   = 格式串（文本 + %…%/{…}）
        QString barStr = m_drawLineString;               // 默认 "-"（半角）
        if (token.prefix == Prefix::Custom || token.has(Suffix::Form)) {
            if (args.isEmpty()) return true;
            if (token.prefix == Prefix::Custom) {
                barStr = args.first().raw;
            } else {
                // DRAWLINEFORM 参数是 FORM 串（文本 + %…%/{…}）：裸文本
                // （eraTW OPTION.ERB 的 `DRAWLINEFORM =` / `DRAWLINEFORM －`）
                // 必须按**字面量**处理 —— 此前按表达式求值，`－` 被当负号求成 0、
                // `=` 解析失败，分隔线成了 "0000…" 或空行。
                const auto& ast = args.first().value;
                if (!ast) {
                    reportError(QCoreApplication::translate("ExecutionWarnings", "DRAWLINEFORM 缺少装载期字符串 AST"));
                    return true;
                }
                barStr = stringText(getEvaluator().evaluate(*ast, m_storage, m_gameBaseData, m_activeScope));
            }
            if (barStr.isEmpty()) {
                reportError(QCoreApplication::translate("ExecutionWarnings", "对空字符串执行了 DRAWLINE"));
                return true;
            }
        }
        emit consolePrint(m_drawLineFormatter ? m_drawLineFormatter(barStr, m_maxLineUnits) : makeLineString(barStr), true);
        return true;
    }

    // ---- 赋值 ----
    if (!line.argument.typeOk && !line.assignOperator.isEmpty()) {
        reportError(line.argument.typeError);
        return false;
    }
    if (name == "=") {
        if (args.size() >= 2) {
            // 目的变量是字符串 -> 字符串赋值（此前只有整数路径）。
            // 目的类型优先读取已定型左值节点。
            // Type lookup must not evaluate indexed LHS expressions (e.g. A:I++).
            const OperandType destType =
                args[0].value ? args[0].value->valueType() : OperandType::Unknown;
            if (destType == OperandType::Str) {
                return handleStringAssignment(args[0].value.data(), args[1].raw, args[1].value,
                                              line.scopeKey);
            }
            return handleAssignment(args[0].value.data(), args[1].raw, args[1].value,
                                    line.assignmentValues, line.scopeKey, ir, ir ? ir->expression(pc) : -1);
        }
        return true;
    }
    // ---- VARSET 族（对齐 C# FunctionCode.VARSET / CVARSET）----
    //   VARSET 名[, 值[, 初値[, 終値]]]：把变量的元素区间整体赋值
    //   CVARSET 角色变量, 下标[, 值[, 初値[, 終値]]]：逐角色设置同一元素
    // 以前 ArgKind::VarSet 只在 argument_parser 里登记、执行期没有任何分支，
    // 于是 `PRINT_STATE.ERB:336 VARSET TLNT_CNT` 之类的清空被**静默跳过**，
    // 计数器不清零 -> 素質/性的特徴 列表越叠越长。
    // ---- SPLIT（核心函数，对齐 C# FunctionCode.SPLIT / SpSplitArgument）----
    //   装载期第3引数（裸数组变量，如 STR_ARRAY）不做表达式归约，
    //   整行**不是**函数调用形态（SPLIT 不在 kBuiltinFunctions 表），
    //   因此走不到 executeFunctionCall 的专用分支 —— 必须在指令分发处处理。
    //   此前落到「其它指令」被静默忽略 -> STR_ARRAY 永不填充 ->
    //   eraTW 的 @TEXTR（COMMON.ERB:229）返回空串，随机抽选全链失效。
    if (name == QLatin1String("SPLIT")) {
        if (handleSplit(line)) return true;
        reportUnfinished(QStringLiteral("SPLIT（参数不足）"), name, line);
        return true;
    }
    if (name == QLatin1String("VARSET") || name == QLatin1String("SETS")
        || name == QLatin1String("VAR_SET") || name == QLatin1String("SET")) {
        return handleVarSet(line, false);
    }
    if (name == QLatin1String("CVARSET")) {
        return handleVarSet(line, true);
    }

    // `'=` —— **字符串专用**赋值运算符（C# OperatorCode.AssignmentStr「単一代入」）。
    // 左值必须是字符串变量；右值按**普通表达式**求值（不做 %..%/{..} 的格式化展开，
    // 与 `=` 的字符串分支不同，见 EraParseTable::applyStringAssignments）。
    // 以前这里没有分支：`X '= Y` 会落到「未知指令静默跳过」，于是
    //   * eraTW 的改名（NAME:ARG '= RESULTS / CALLNAME:ARG '= RESULTS）点了不生效；
    //   * 函数内静态字符串（#DIMS html）不再被重置，重绘时越接越长。
    if (name == QLatin1String("'=")) {
        if (args.size() >= 2) {
            const OperandType destType =
                args[0].value ? args[0].value->valueType() : OperandType::Unknown;
            if (isNumeric(destType)) {
                reportError(QCoreApplication::translate("ExecutionWarnings", "数值型变量不能使用 '= 赋值"));
                return false;
            }
            const auto nodes = line.assignmentValues.isEmpty()
                ? QList<QSharedPointer<execution::Expr>>{args[1].value} : line.assignmentValues;
            // Like C# SP_SET, check all RHS types before evaluating any item.
            for (const auto& node : nodes) {
                if (!node) return false;
                if (node->isInteger())
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "不能把数值赋给字符串变量").toStdString());
            }
            QList<QVariant> values;
            for (const auto& node : nodes) {
                const auto value = getEvaluator().evaluate(*node, m_storage, m_gameBaseData, m_activeScope);
                if (!value.isValid()) return false;
                if (!isStringValue(value))
                    throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "不能把数值赋给字符串变量").toStdString());
                values.append(value);
            }
            if (values.size() == 1) {
                if (!args[0].value || !getEvaluator().assignNodeValue(*args[0].value, m_storage,
                        m_gameBaseData, values.first(), m_activeScope))
                    throw std::runtime_error("Cannot write string variable");
                return true;
            }
            return writeAssignmentValues(args[0].value.data(), line.scopeKey,
                                         {values.constData(), size_t(values.size())});
        }
        return true;
    }
    if ((name == "+=" || name == "*=") && args.size() >= 2
        && args[0].value && args[0].value->valueType() == OperandType::Str) {
        if (!args[1].value || args[0].value->kind() != NodeKind::Variable || !m_storage) return false;
        const auto& target = static_cast<const execution::Variable&>(*args[0].value);
        if (target.readOnly) return false;
        auto& evaluator = getEvaluator();
        auto indices = evaluator.resolveIndices(target, m_storage, m_gameBaseData, m_activeScope);
        if (target.characterData || m_storage->hasReference(target.name())) {
            const QString key = m_storage->resolvedStorageName(target.name(), m_activeScope);
            if (m_storage->isCharaDataString(key)) {
                const int dimension = m_storage->charaDataDimension(key);
                if (indices.size() <= dimension) {
                    indices.resize(dimension);
                    indices.prepend(qMax(0, int(m_storage->getSystemVariable(QStringLiteral("TARGET"), 0))));
                }
            }
        }
        const auto resolve = [&] { return m_storage->resolveCell(target, indices, m_activeScope, OperandType::Str); };
        // Keep an owned value across the RHS. Nested calls may reallocate the slot buffer.
        const QVariant current = m_storage->readValue(resolve());
        const QVariant rhs = evaluator.evaluate(*args[1].value, m_storage, m_gameBaseData, m_activeScope);
        if (!current.isValid() || !rhs.isValid()) return false;
        if (name == "+=") {
            if (!isStringValue(rhs)) return false;
            const QVariant result = concatenateStrings(current, rhs);
            if (!m_storage->writeValue(resolve(), result)) throw std::runtime_error("Cannot write string variable");
            return true;
        }
        if (isStringValue(rhs)) return false;
        auto left = QSharedPointer<execution::Literal>::create(stringText(current));
        auto right = QSharedPointer<execution::Literal>::create(rhs.toLongLong());
        execution::Binary operation(left, ExpressionToken(TokenType::MULTIPLY, "*"), right);
        const QVariant result = evaluator.evaluate(operation, m_storage, m_gameBaseData, m_activeScope);
        if (!result.isValid()) return false;
        if (!m_storage->writeValue(resolve(), result)) throw std::runtime_error("Cannot write string variable");
        return true;
    }
    if (name == "+=" || name == "-=" || name == "*=" || name == "/=" || name == "%="
        || name == "&=" || name == "|=" || name == "^=" || name == "<<=" || name == ">>=") {
        if (args.size() >= 2) {
            return handleCompoundAssignment(args[0].value.data(), name, args[1].raw, args[1].value);
        }
        return true;
    }
    if (name == "+" || name == "-" || name == "*" || name == "/" || name == "%") {
        // A + 1 等价 A = A + 1
        if (args.size() >= 2) {
            const auto* lhs = args[0].value.data();
            return handleCompoundAssignment(lhs, name + "=", args[1].raw, args[1].value);
        }
        return true;
    }

    // C# Process.ScriptProc GETTIME writes both results from the same local time.
    if (name == QLatin1String("GETTIME")) {
        const QDateTime now = QDateTime::currentDateTime();
        m_storage->setSystemVariable("RESULT", 0, ScriptTime::number(now));
        m_storage->setGlobalStr1DInCurrentFrame("RESULTS", 0, ScriptTime::text(now));
        return true;
    }

    // ---- 语句形式的内部函数（对齐 C# METHOD_Instruction）----
    //   GETMILLISECOND / GETTIME / GETCOLOR / CURRENTREDRAW / GETBIT …
    //   REPLACE LOCALS, "a", "b" / TWAIT 2500, 0 / SUBSTRING RESULTS:0, 0, 3 …
    // 整行是一次函数调用，返回值为整型时写 RESULT、为字符串时写 RESULTS:0。
    if (line.isFunctionCall) {
        return executeFunctionCall(line);
    }

    // 其它指令：由显示/子系统各自处理。
    // 「未完成」——尚未实现的指令在这里明确留痕（同一名字只报一次），
    // 这样跑 eraTW 时从 stderr 就能看出还有哪些接口没接线。
    // DEBUGPRINT 族：仅在调试模式输出（C# DEBUGPRINT_Instruction 检查
    // debugMode），非调试运行期静默忽略，不算未实现。
    // ---- DEBUGPRINT 族（对齐 C# FunctionCode.DEBUGPRINT*：写到调试输出）----
    // eraTW 实测 65+ 处使用（DEBUGPRINTFORML 65 / 宽松 116）；此前全部静默
    // 跳过，调试信息完全丢失。对齐 C#：输出到调试端（不进游戏控制台），
    // 这里映射到 eraTrace 调试日志（EMUERA_QDBUG_TRACE=1 可见）。
    // 后缀语义与 PRINT 族一致：V/S=变量求值、FORM=格式串、L/W=换行。
    if (printInfo.debugPrefix) {
        ExpressionEvaluator& ev = getEvaluator();
        QString text;
        for (const execution::Argument& operand : args) {
            if (operand.value) text += stringText(ev.evaluate(*operand.value, m_storage, m_gameBaseData, m_activeScope));
            else if (operand.isString) text += operand.raw;
        }
        if (!printInfo.newline)
            text += QLatin1Char('\n');
        qCDebug(eraTrace).noquote() << "[debugprint]" << text;
        return true;
    }
    // ---- PRINTDATA/STRDATA 段的成员行 ----
    // DATA / DATAFORM / DATALIST / ENDLIST / ENDDATA 正常由宿主（PRINTDATA 系 /
    // STRDATA）一次跳过整段（见 ScriptRunner 的 isPrintDataName 分支），不会单独
    // 执行；只有「宿主没被识别」时才会落到这里。此时按 C# 的段语义**静默跳过** ——
    // 它们是段的组成部分而不是独立指令，此前会误报 [未完成]（02_PRINT 的
    // `DATA 随机串1` / `ENDDATA` 就是这么冒出来的）。
    if (name == QLatin1String("DATA") || name == QLatin1String("DATAFORM")
        || name == QLatin1String("DATALIST") || name == QLatin1String("ENDLIST")
        || name == QLatin1String("ENDDATA")) {
        return true;
    }

    // ---- CLEARTEXTBOX（对齐 C# CLEARTEXTBOX：清空最下方输入栏）----
    // 输入栏在 QML 侧（Console.inputField），C++ 只负责发出清空请求，
    // 由 ConsoleBackend 转发给 QML（不要在这里假装清空）。
    if (name == QLatin1String("CLEARTEXTBOX")) {
        emit clearTextBox();
        return true;
    }

    // ---- 存档系（普通语句形态：LOADDATA 等不经过 executeFunctionCall）----
    if (token.keyword == Key::Data) {
        if (token.prefix == Prefix::Save) { handleSaveData(line); return true; }
        if (token.prefix == Prefix::Load) { handleLoadData(line); return true; }
    }
    if (token.keyword == Key::Var && (token.prefix == Prefix::Save || token.prefix == Prefix::Load))
        return handleSaveVarCommand(line);
    if (name == QLatin1String("DELDATA"))   { handleDelData(line); return true; }
    if (name == QLatin1String("CHKDATA"))   { handleChkData(line); return true; }

    // ---- 状态打印 / 角色整理 / 变量存档族（此前未实现、运行期被忽略）----
    // UPCHECK / PRINT_ABL / PRINT_TALENT / PRINT_MARK / PRINT_EXP / PRINT_PALAM /
    // PRINT_ITEM / PRINT_SHOPITEM / HTML_TAGSPLIT / SORTCHARA / SAVEVAR / LOADVAR
    if (name == QLatin1String("UPCHECK")
        || token.keyword == Key::PrintStatus
        || (token.keyword == Key::Html && token.mode<HtmlKind>() == HtmlKind::TagSplit)
        || (token.keyword == Key::Chara && token.prefix == Prefix::Sort)) {
        return handleStatusCommand(line);
    }

    // ---- VARI / VARS：作用域变量声明（EM/emuera.net 系）----
    // 声明本身（类型 + 维度 + 归属函数）在装载预扫描中登记，所以
    // 这里只剩「初值」这一件运行期动作：对齐 C# VARI_/VARS_Instruction ——
    // ScopeIn 重建数组之后，**只有长度恰为 1 的变量**才把初值写进元素 0
    //（数组声明不赋初值，与 VARSET 不同）。
    // 操作数由 EraParseTable::applyScopedVariableLine 接好：
    //   [0] = VariableNode（目标变量）；无 [1] 表示「无初值」。
    if (name == QLatin1String("VARI") || name == QLatin1String("VARS")) {
        if (args.size() < 2 || !args.at(1).value) return true;
        const execution::Expr* target = args.at(0).value.data();
        if (!target || target->kind() != NodeKind::Variable) return true;
        return name == QLatin1String("VARS")
            ? handleStringAssignment(target, args.at(1).raw, args.at(1).value, line.scopeKey)
            : handleAssignment(target, args.at(1).raw, args.at(1).value, {}, line.scopeKey);
    }

    // ---- 扩展分派器（普通语句形态：扩展语句在这里分发）----
    // 语句形态的扩展函数（如 CHKVARDATA）不经过 executeFunctionCall ——
    // 在「其它指令」之前查分派器，命中即执行（桩 = 留痕一次 + 跳过，
    // 由分派器承担，对齐 EE 的容错语义）；未命中继续走「其它指令」。
    if (m_extensionDispatcher.runStatement(name, line)) {
        return true;
    }

    // [qdbug]（保留的调试桩）：落到「其它指令」的**每一次**执行都留痕 ——
    // reportUnfinished 同名只报一次，会漏掉后续出现的同型行；
    // EMUERA_QDBUG_TRACE=1 时逐次输出，便于定位「指令被静默跳过」的完整现场
    //（如 SPLIT 此前被静默跳过、COLOREDMAP 的 TRY 失败等）。
    if (m_qdbugTrace) {
        qCDebug(eraTrace) << "[qdbug] other-instruction" << name
                          << "行" << line.position.toString()
                          << "|" << line.raw.trimmed().left(60);
    }
    reportUnfinished(QStringLiteral("指令"), name, line);
    return true;
}

// ---------------------------------------------------------------------------
// SPLIT（**核心函数**，对齐 C# FunctionCode.SPLIT / SpSplitArgument）
//
// 设计规则：C# 原型（Process.ScriptProc.cs）已有的函数一律走核心引擎分支，
// 不进语句函数注册表；注册表只收「C# 原型没有的扩展函数」（EmueraEE 系）。
//
//   SPLIT <字符串>, <分隔串>, <数组变量>[, <个数变量>]
//   * 第3引数必须是**数组变量**；第4引数可省略，省略时个数写 RESULT:0
//   * 分割后全部元素从数组下标 0 依次写入（超出数组长度时截断，C# 同款）
//   * 元素个数写入第4变量（或 RESULT:0）
// 此前没有执行分支：`SPLIT ARGS, "/", STR_ARRAY` 被静默跳过，
// STR_ARRAY 永不填充 -> eraTW 的 @TEXTR（COMMON.ERB:229）返回空串，
// 特典/能力文本/処女喪失履歴 等随机抽选全链失效。
// ---------------------------------------------------------------------------
bool ExecutionEngine::handleSplit(const execution::Instruction& line)
{
    ExpressionEvaluator& ev = getEvaluator();
    const auto evalStr = [&](const execution::Argument& op) -> QString {
        if (op.isString) return op.raw; // 已由共享字面量解码器在装载期解码
        return op.value ? stringText(ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope))
                      : throw std::runtime_error("String operand has no load-time AST");
    };
    // 顶层逗号切分（逗号可能是独立 Operand，也可能是表达式的一部分）
    QList<execution::Argument> parts;
    for (const execution::Argument& op : line.arguments) {
        // 只跳过「标点逗号」——引号字面量 ","（分隔符实参）的 raw 也是 ","，
        // 但 isString 为真，必须保留（否则 SPLIT "a,b", ",", ARR 的分隔符丢失）。
        if (!op.isString && op.raw == QLatin1String(",")) continue;
        parts.append(op);
    }
    if (parts.size() < 3) return false;   // 参数不足：交给通用路径留痕

    const QString target = evalStr(parts[0]);
    const QString delimiter = evalStr(parts[1]);
    LhsRef array = resolveLhsRef(parts[2].value.data());
    if (!array.valid) return false;
    const QStringList elements = delimiter.isEmpty()
        ? QStringList{ target }
        : target.split(delimiter, Qt::KeepEmptyParts);

    // 全部元素从下标 0 依次写入（复用字符串赋值路径：
    // 参数/ARGS/LOCALS/角色变量/全局变量 的解析逻辑保持一致）
    for (int i = 0; i < elements.size(); ++i) {
        array.indices = {i};
        writeStringValue(array, elements.at(i));
    }

    // 个数：第4变量（可省略）-> 否则 RESULT:0
    if (parts.size() >= 4 && !parts[3].raw.trimmed().isEmpty()) {
        const auto count = resolveLhsRef(parts[3].value.data());
        if (!count.valid) return false;
        writeLhs(count, elements.size());
    } else {
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, elements.size());
    }
    qCDebug(eraTrace) << "[funcstmt] SPLIT ->" << elements.size() << "个元素 行"
             << line.position.toString();
    return true;
}

// ---------------------------------------------------------------------------
// 扩展分发优先级（固定，由结构决定，不由注册顺序决定）：
//   ① 核心专用分支（executeInstruction / executeFunctionCall 内联）——「0-127 核心段」
//   ② 扩展分派器查表（ExtensionDispatcher::runStatement）——「128-255 扩展段」
//   ③ 通用路径（表达式求值 → kBuiltinFunctions 表）
//
// 注册 API 在 ExtensionRegistry（复杂度由注册类承担：fail-fast / first-wins /
// 留痕桩 / 插入 AST）；EE 扩展 = ee_extension.h 单独一个头文件，只在注册类里
// 被实现（其他位置不得放置 EE 头文件），注册类构造时一次登记，默认全启用。
// ---------------------------------------------------------------------------
// 语句形式的内部函数（对齐 C# METHOD_Instruction.DoInstruction）
//   if (term.GetOperandType() == typeof(Int64)) RESULT = term.GetIntValue();
//   else                                         RESULTS = term.GetStrValue();
// ---------------------------------------------------------------------------
bool ExecutionEngine::executeFunctionCall(const execution::Instruction& line)
{
    if (!m_storage) return true;
    const QString& name = line.functionName;
    const QString upper = name.toUpper();

    // ---- C# 原版全量补全（BuiltInFunctionCode.cs 枚举内、此前未实现的分支）----
    // ASSERT <expr>：运行期断言（C# FunctionCode.ASSERT）—— 为假则报错
    if (name == QLatin1String("ASSERT")) {
        ExpressionEvaluator& ev = getEvaluator();
        qint64 v = 0;
        if (!line.arguments.isEmpty()) {
            const execution::Argument& op = line.arguments.first();
            v = op.value ? ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                       : evaluateOperand(ev, op, m_storage, m_gameBaseData, m_activeScope).toLongLong();
        }
        if (!v) {
            m_state.setErrorState();
            reportError(QCoreApplication::translate("ExecutionWarnings", "ASSERT 断言失败：%1").arg(line.raw.trimmed()));
        }
        return true;
    }
    // （SETBGCOLORBYNAME 已在上面的 SETBGCOLOR 分支统一处理）
    // ---- PUTFORM（C# FunctionCode.PUTFORM：StrForm 实参 -> SAVEDATA_TEXT 累加）----
    //   对齐 C# Process.ScriptProc.cs:291-293：SAVEDATA_TEXT 非空则 +=、否则 =；
    //   @SAVEINFO 内可多次调用逐段拼接。实参是 StrForm（文本 + {…}/%…%），
    //   装载期已按 StrForm 解析（见 AstBuilder 内建分支）；未能归约时按原文兜底
    //   （概要信息不应丢）。
    if (line.instructionToken.keyword == InstructionKeyword::Put) {
        QString text;
        if (!line.arguments.isEmpty() && line.arguments.first().value) {
            ExpressionEvaluator& ev = getEvaluator();
            text = stringText(ev.evaluate(*line.arguments.first().value, m_storage, m_gameBaseData, m_activeScope));
        } else if (!line.arguments.isEmpty()) {
            text = line.arguments.first().raw;
        }
        if (m_storage) {
            const QString prev = m_storage->getSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0);
            m_storage->setSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0, prev + text);
        }
        return true;
    }
    // ---- SPLIT：核心函数专用分支（对齐 C# FunctionCode.SPLIT）----
    // 实参形态特殊（裸数组变量/个数变量），不能当普通表达式整行求值。
    if (upper == QLatin1String("SPLIT")) {
        return handleSplit(line);
    }

    // ---- None-op 内建：显示/配置类（对齐 C# FunctionCode.RESETBGCOLOR 等）----
    //   此前注册于 kBuiltinFunctions 但 BuiltinOp::None 无求值分支，
    //   运行期报「内置函数尚未实现求值（返回 0）」。
    if (upper == QLatin1String("RESETBGCOLOR")) {
        // 清除显式背景色，GETBGCOLOR() 恢复读取配置默认值。
        m_bgColorValue = -1;
        emit consoleResetBgColor();
        qCDebug(eraTrace) << "[display] RESETBGCOLOR" << "行" << line.position.toString();
        return true;
    }
    if (upper == QLatin1String("INITRAND")) {
        getEvaluator().initRandData(m_storage);
        return true;
    }
    if (upper == QLatin1String("DUMPRAND")) {
        getEvaluator().dumpRandData(m_storage);
        return true;
    }
    if (upper == QLatin1String("DEBUGCLEAR")) {
        qCDebug(eraTrace) << "[debugprint] DEBUGCLEAR" << "行" << line.position.toString();
        return true;
    }
    // ---- 存档系（核心：C# 原版全量，BuiltInFunctionCode.cs 枚举内）----
    //   SAVEDATA/LOADDATA/DELDATA/CHKDATA：函数调用形态与普通语句形态都
    //   可能出现，统一委托私有方法（实现见 handleSaveData 等）。
    if (line.instructionToken.keyword == InstructionKeyword::Data) {
        if (line.instructionToken.prefix == InstructionPrefix::Save) { handleSaveData(line); return true; }
        if (line.instructionToken.prefix == InstructionPrefix::Load) { handleLoadData(line); return true; }
    }
    if (upper == QLatin1String("DELDATA"))   { handleDelData(line); return true; }
    if (upper == QLatin1String("CHKDATA"))   { handleChkData(line); return true; }

    // ---- 扩展注册类（扩展函数专用：C# 原型没有的函数）----
    // 注册类命中即执行（桩的「留痕 + 跳过」由注册类承担），
    // 未命中返回 false 落到下面的通用路径。
    if (m_extensionDispatcher.runStatement(upper, line)) {
        return true;
    }

    // ---- STRLENFORM / STRLENFORMU（C# STRLEN_Instruction(argisform=true)）----
    //   实参是 FORM_STR：先展开 {…}/%…% 再取长度
    //     STRLENFORM  -> 语言编码的**字节数**
    //     STRLENFORMU -> UTF-16 **码元数**
    //   eraTW `STRLENFORM %ForagePlaceName(SpotID)%`（MAP_MANAGE.ERB:466）以语句
    //   形式出现，此前整行被「函数语句（实参无法归约）」跳过。
    if (line.instructionToken.keyword == InstructionKeyword::StrLen
        && line.instructionToken.has(InstructionSuffix::Form)) {
        ExpressionEvaluator& ev = getEvaluator();
        QString text;
        if (!line.arguments.isEmpty()) {
            const execution::Argument& a = line.arguments.first();
            if (a.value) text = stringText(ev.evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope));
            else text = a.raw;
        }
        const qint64 len = line.instructionToken.has(InstructionSuffix::Unicode)
                               ? static_cast<qint64>(text.size())
                               : static_cast<qint64>(ev.langByteCount(text));
        if (m_storage) m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, len);
        return true;
    }

    const bool unfinished = !line.arguments.isEmpty() && !line.arguments.first().value;

    QVariant value;
    if (unfinished) {
        // 表达式没归约出来（语法不认识 / 参数形态特殊）：明确留痕并跳过。
        reportUnfinished(QStringLiteral("函数语句（实参无法归约）"), name, line);
        return true;
    }
    ExpressionEvaluator& ev = getEvaluator();
    value = ev.evaluate(*line.arguments.first().value, m_storage, m_gameBaseData, m_activeScope);

    // 返回类型决定写哪个寄存器（对齐 C#：Int64 -> RESULT，string -> RESULTS）
    const BuiltinFunctionSpec* functionSpec = findFunctionSpec(upper.toStdString());
    const OperandType ret = functionSpec ? functionSpec->ret : OperandType::Unknown;
    const bool returnsStr = (ret == OperandType::Str)
                            || (ret == OperandType::Unknown && isStringValue(value));
    if (returnsStr) {
        // [qdbug] 修复：RESULTS 全局（C# VariableData.cs:202，跨函数共享）
        m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0, stringText(value), eravar::kGlobalScope);
    } else if (ret == OperandType::Float || value.typeId() == QMetaType::Double) {
        m_storage->writeFloatByName(QStringLiteral("RESULTF"), {0}, value.toDouble(), eravar::kGlobalScope);
    } else {
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, value.toLongLong());
    }
    qCDebug(eraTrace) << "[funcstmt]" << upper << "->" << (returnsStr ? "RESULTS" : "RESULT")
             << value << "行" << line.position.toString();
    return true;
}

// ---------------------------------------------------------------------------
// PRINTDATA 段辅助（C# PRINT_DATA_Instruction / ErbLoader 的 dataList）
// ---------------------------------------------------------------------------
// 打印一条 DATAFORM/DATA 行：按 StrForm 求值后送入 console（不换行）。
// 段内多行的换行、段后的换行（…L/…W）、以及 …W 的等键均由 ScriptRunner 驱动。
void ExecutionEngine::printDataFormLine(const execution::Instruction& line, bool defaultColor, bool kana) {
    if (m_skipDisp) return;
    // PRINTDATAD 系（C# `UseSetColorStyle = !IsPrintDFunction()`）：忽略 SETCOLOR。
    const QString text = convertPrintKana(printDataFormText(line), kana);
    if (defaultColor) emit consolePrintDefaultColor(text, false);
    else emit consolePrint(text, false);
}

// 只求值不显示：STRDATA 用（C# STRDATA 把所选段的字符串写进变量）
QString ExecutionEngine::printDataFormText(const execution::Instruction& line) {
    if (line.arguments.isEmpty()) return QString();
    const execution::Argument& a = line.arguments.first();
    if (a.value) return stringText(getEvaluator().evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope));
    return a.raw;
}

void ExecutionEngine::printDataNewline() {
    if (m_skipDisp) return;
    emit consolePrint(QString(), true);
}

void ExecutionEngine::requestPrintDataWaitKey() {
    if (m_skipDisp) return;
    emit requestAnyKey();
    m_printWaitKey = true;
}

void ExecutionEngine::assignPrintDataIndex(const execution::Argument& lhs, qint64 value,
                                          eravar::ScopeId scope) {
    // 走「变量节点 -> 存储」的**唯一写路径**（ExpressionEvaluator::assignVariable）：
    // 它按节点自带的 accessKey / accessKind 分派，函数私有变量（`#DIM IDX`、
    // LOCAL、ARG）都能正确落位。旧实现用 resolveLhsRef + writeLhs，那条链把
    // 「名字 + 作用域」重新解析成存储键，而 ExecutionEngine 的 m_activeScope
    // 恒为全局 —— 私有变量被写进同名的广域槽，读回来还是旧值
    // （组23 `PRINTDATA IDX` 的 IDX 永远是 -1）。
    if (!lhs.value) return;
    getEvaluator().assignNodeValue(*lhs.value, m_storage, m_gameBaseData,
                                   QVariant::fromValue<qint64>(value), scope);
}

// STRDATA <字符串变量>：把被选中段的文本写进变量（不显示）
void ExecutionEngine::assignPrintDataString(const execution::Argument& lhs, const QString& value,
                                           eravar::ScopeId scope) {
    // 值已经是**求值后的字符串**，不能再当表达式文本走 handleStringAssignment
    // （裸文本会被解析成变量名 -> 0）。与 assignPrintDataIndex 一样走
    // 「变量节点 -> 存储」的唯一写路径（按节点的 accessKey/accessKind 落位，
    // 函数私有 #DIMS 变量也正确）。
    if (!lhs.value) return;
    getEvaluator().assignNodeValue(*lhs.value, m_storage, m_gameBaseData,
                                   QVariant::fromValue<QString>(value), scope);
}

// 未实现接口的运行期留痕（同名只报一次，避免刷屏）
void ExecutionEngine::reportRuntimeError(const QString& message)
{
    // 扩展语句出错时保留当前指令，供控制台和诊断执行定位。
    m_state.setErrorState();
    reportError(message);
}

void ExecutionEngine::reportUnfinished(const QString& what, const QString& name,
                                       const execution::Instruction& line)
{
    emit unsupportedInstruction(what + QStringLiteral("尚未实现: ") + name);
    if (m_reportedUnfinished.contains(name)) return;
    m_reportedUnfinished.insert(name);
    qWarning() << QCoreApplication::translate("ExecutionWarnings", "[未完成]") << what << name
               << QCoreApplication::translate("ExecutionWarnings", "在运行期被忽略。行:") << line.position.toString()
               << QCoreApplication::translate("ExecutionWarnings", "原文:") << line.raw.left(100);
}

bool ExecutionEngine::handleStringAssignment(const execution::Expr* lhs, const QString& rhs,
                                             const QSharedPointer<execution::Expr>& ast,
                                             const QString& scopeKey) {
    if (!lhs || lhs->kind() != NodeKind::Variable) {
        (void)resolveLhsRef(lhs);
        return false;
    }
    ExpressionEvaluator& evaluator = getEvaluator();
    Q_UNUSED(rhs);
    if (!ast) { reportError(QCoreApplication::translate("ExecutionWarnings", "字符串赋值缺少装载期 AST")); return false; }
    Q_UNUSED(scopeKey);
    const eravar::ScopeId scope = m_activeScope;
    const QVariant result = evaluator.evaluate(*ast, m_storage, m_gameBaseData, scope);
    if (!result.isValid() || !isStringValue(result)) return false;
    // Keep the typed LHS intact: rebuilding a LhsRef loses the AST's private
    // storage key and REF alias.
    if (!evaluator.assignNodeValue(*lhs, m_storage, m_gameBaseData, result, scope))
        throw std::runtime_error("Cannot write string variable");
    return true;
}

// 把**已求值**的字符串写入左值（从 handleStringAssignment 抽出，供 SPLIT 等
// 「值不是表达式文本」的调用方复用 —— SPLIT 的分割结果若再当表达式求值，
// 裸文本 "x" 会被解析成变量 x -> 0）。
bool ExecutionEngine::writeStructuredValue(const LhsRef& ref, const QVariant& value, const QString& scopeKey) {
    Q_UNUSED(scopeKey);
    if (ref.name.isEmpty() || !ref.valid) return false;
    if (m_storage->hasParameter(ref.name)) { m_storage->setParameter(ref.name, value); return true; }
    return m_storage->setStringSlot(ref.name, ref.indices, flatString(value), m_activeScope);
}

bool ExecutionEngine::writeStringValue(const execution::Expr* lhs, const QString& value,
                                      const QString& scopeKey) {
    return writeStringValue(resolveLhsRef(lhs), value, scopeKey);
}

bool ExecutionEngine::writeStringValue(const LhsRef& ref, const QString& value,
                                      const QString& scopeKey) {
    return writeStructuredValue(ref, QVariant(value), scopeKey);
}

bool ExecutionEngine::handleAssignment(const execution::Expr* lhs, const QString& rhs, const QSharedPointer<execution::Expr>& ast,
                                       const QList<QSharedPointer<execution::Expr>>& nodes,
                                       const QString& scopeKey, const execution::SsaIr* ir, int expression) {
    Q_UNUSED(rhs);
    ExpressionEvaluator& evaluator = getEvaluator();
    const auto expressions = nodes.isEmpty() ? QList<QSharedPointer<execution::Expr>>{ast} : nodes;
    QList<QVariant> values;
    for (const auto& node : expressions) {
        const QVariant value = expression >= 0
            ? ir->evaluate(expression, *node, evaluator, m_storage, m_gameBaseData, m_activeScope)
            : node ? evaluator.evaluate(*node, m_storage, m_gameBaseData, m_activeScope) : QVariant();
        if (!value.isValid() || isStringValue(value)) return false;
        values.append(value);
    }
    return writeAssignmentValues(lhs, scopeKey, {values.constData(), size_t(values.size())});
}

void ExecutionEngine::executePredicatedAssignment(const execution::Instruction& line, qint64 value,
                                                    eravar::ScopeId scope) {
    QScopedValueRollback<const execution::Instruction*> context(m_activeInstruction, &line);
    QScopedValueRollback<eravar::ScopeId> scopeContext(m_activeScope, scope);
    ++m_totalInstructionsExecuted;
    ++m_executionPosition;
    const auto number = QVariant::fromValue(value);
    writeAssignmentValues(line.arguments.first().value.data(), line.scopeKey, {&number, 1});
}

bool ExecutionEngine::writeAssignmentValues(const execution::Expr* lhs, const QString& scopeKey,
                                             std::span<const QVariant> values) {
    if (!m_storage) return false;
    if (lhs && lhs->kind() == NodeKind::Variable && lhs->isString()) {
        const auto& target = static_cast<const execution::Variable&>(*lhs);
        auto indices = getEvaluator().resolveIndices(target, m_storage, m_gameBaseData, m_activeScope);
        if (indices.isEmpty()) indices.append(0);
        const int start = indices.last();
        const auto shape = m_storage->resolveSlot(target, indices, m_activeScope, OperandType::Str).shape;
        const int length = shape.lengths.value(shape.lengths.size() - 1);
        if (shape.isEmpty() || shape.elementCount <= 0 || start < 0 || start > length
            || values.size() > size_t(length - start))
            throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "连续数组赋值越界").toStdString());
        if (target.readOnly) throw std::runtime_error("Cannot write const string variable");
        for (const auto& value : values) {
            const auto slot = m_storage->resolveCell(target, indices, m_activeScope, OperandType::Str);
            if (!m_storage->writeValue(slot, value)) throw std::runtime_error("Cannot write string variable");
            ++indices.last();
        }
        return true;
    }
    LhsRef ref = resolveLhsRef(lhs);
    if (!ref.valid) return false;
    const auto& target = static_cast<const execution::Variable&>(*lhs);
    // 声明查询带作用域：函数内的同名私有变量优先于广域 CONST（否则 `#DIM SHADOW`
    // 会被广域的 `#DIM CONST SHADOW` 判成常量，赋值被丢弃且变量永远读不到写入）。
    const auto* decl = m_parseTable
        ? m_parseTable->variableTable().find(ref.name, scopeKey) : nullptr;
    const int start = ref.indices.isEmpty() ? 0 : ref.indices.last();
    // 界限优先取「声明长度」，但长度未知时必须问运行期，不能当成标量：
    //   · REF 形参的声明长度是 0（ReferenceToken 没有自己的数组，见
    //     UserDefinedVariableData::create），真正的长度来自调用方实参；
    //     storageName 会经 REF 别名解析到实参的槽，shapeOf 于是给出实参形状。
    //   · 维数表达式未定稿（`#DIM X, 某常数` 折叠失败）同样是 0。
    int size = decl && !decl->lengths.isEmpty() ? decl->lengths.last() : 0;
    if (size <= 0) {
        // 与声明一致地取**最后一维**：连续赋值沿最后一个下标铺开。
        const VariableStorage::ArrayShape shape =
            m_storage->shapeOf(ref.name, eravar::internName(scopeKey));
        if (!shape.isEmpty()) size = shape.lengths.last();
    }
    if (values.size() > 1 && size > 0 && (start < 0 || qint64(start) + qint64(values.size()) > size)) {
        reportError(QCoreApplication::translate("ExecutionWarnings", "连续数组赋值越界")); return false;
    }
    if (target.readOnly || (decl && decl->isConst)) { reportError(QCoreApplication::translate("ExecutionWarnings", "不能赋值const变量")); return false; }
    if (ref.indices.isEmpty()) ref.indices.append(0);
    const OperandType type = asNumeric(target.valueType());
    for (size_t i = 0; i < values.size(); ++i) {
        ref.indices.last() = start + int(i);
        const auto slot = m_storage->resolveCell(target, ref.indices, m_activeScope, type);
        if (!m_storage->writeValue(slot, values[i])) return false;
    }
    return true;
}

// PRINT 族统一实现（对齐 C# GameProc/Function/Instraction.Child.cs PRINT_Instruction）
//
//   mode == Literal        ：操作数就是「命令名之后到行尾的原文」（含尾随空白！）
//   mode == PrintV         ：多个值直接拼接（不补分隔符）
//   mode == StrExpression  ：求一个字符串表达式
//   mode == FormStr        ：求一个 StrForm（文本 + {…}/%…%），装载期已建好节点
//   forms  （FORMS 后缀）  ：将字符串表达式的求值结果再按 FORM 展开一次
//   clearPad（C/LC 后缀）  ：按 PRINTC 的定宽列布局补齐后打印
//   newline L/W            ：打印后换行（W 还要等一次按键）
bool ExecutionEngine::handlePrintInstruction(const execution::Instruction& line) {
    const QString& name = line.functionName;
    const QList<execution::Argument>& args = line.arguments;
    const AstBuilder::PrintArgInfo info = AstBuilder::printInfo(line.instructionToken);
    if (info.mode == AstBuilder::PrintArgMode::NotPrint) {
        return false;
    }
    // SKIPDISP 1：跳过显示（C# PRINT_Instruction.DoInstruction 的 skipPrint 早退，
    // 连 W 后缀的按键等待一并跳过）
    if (m_skipDisp) {
        return true;
    }

    const auto valueOf = [&](const execution::Argument& a) -> QString {
        if (a.value) {
            return stringText(getEvaluator().evaluate(*a.value, m_storage, m_gameBaseData, m_activeScope));
        }
        return a.raw;
    };

    QString text;
    if (info.forms) {
        if (args.isEmpty()) throw std::runtime_error("PRINTFORMS requires a string expression");
        ExpressionEvaluator& evaluator = getEvaluator();
        const QVariant value = evaluateOperand(evaluator, args.first(), m_storage, m_gameBaseData, m_activeScope);
        if (!isStringValue(value)) throw std::runtime_error("PRINTFORMS requires a string expression");

        QString error;
        ParseDiagnostics diagnostics;
        auto form = m_parseTable
            ? execution::ExpressionLowering{}.lower(m_parseTable->runtimeForm(printFormsSource(stringText(value)), diagnostics, &error))
            : nullptr;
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
            QString message = QStringLiteral("%1: FORM expansion failed").arg(name);
            if (!error.isEmpty()) message += QStringLiteral(": ") + error;
            throw std::runtime_error(message.toStdString());
        }
        const QVariant expanded = evaluator.evaluate(*form, m_storage, m_gameBaseData, m_activeScope);
        if (!expanded.isValid()) throw std::runtime_error("PRINTFORMS FORM evaluation failed");
        text = stringText(expanded);
    } else if (line.printTemplate && !line.printTemplate->parts.isEmpty()) {
        const auto& parts = line.printTemplate->parts;
        const auto partText = [&](const execution::MarkupFragment& part) -> QString {
            if (part.kind == PrintTemplatePart::Kind::Text) return part.text;
            if (part.kind == PrintTemplatePart::Kind::Expression && part.expression)
                return stringText(getEvaluator().evaluate(*part.expression, m_storage, m_gameBaseData, m_activeScope));
            return {};
        };
        if (parts.size() == 1) text = partText(parts.first());
        else for (const auto& part : parts) text += partText(part);
    } else switch (info.mode) {
    case AstBuilder::PrintArgMode::PrintV:
        for (const execution::Argument& a : args) text += valueOf(a);
        break;
    case AstBuilder::PrintArgMode::Literal:
        if (!args.isEmpty()) text = args.first().raw;
        break;
    default:   // StrExpression / FormStr
        if (!args.isEmpty()) text = valueOf(args.first());
        break;
    }

    text = convertPrintKana(text, info.kana);

    // PRINTD 系（D 后缀）：**忽略 SETCOLOR** —— 颜色取 Config.ForeColor，
    // 其余（字体样式/字体名/定宽布局）照旧。C# PRINT_Instruction.DoInstruction
    // 里 `UseSetColorStyle = !func.Function.IsPrintDFunction()`。
    // eraTW/eraMegaten 里 PRINTFORMDL/DW 用了两万多次，这条不接就会让那些行
    // 吃上前面 SETCOLOR 设的颜色。
    const auto printText = [&](const QString& body, bool newline) {
        if (info.debug) emit consolePrintDefaultColor(body, newline);
        else emit consolePrint(body, newline);
    };
    if (info.plain) {
        emit consolePrintPlain(text);
    } else if (info.clearPad) {
        if (!text.isEmpty()) printFormattedCell(text, info.padLeft, info.debug);
    } else if (info.single) {
        // PRINTSINGLE 系：C# EmueraConsole.PrintSingleLine —— 作为**一行**输出，
        // 隐式换行；且不吃 L/W 的等键语义（OutputToConsole 的 SINGLE 分支直接
        // 早退）。此前按普通 PRINT 处理（不换行），eraTW 的
        // `PRINTSINGLEFORMS "== %MAPNAME% " + …` 信息行会与下一行粘连，
        // PANIMATION 的滚动文本也会挤在同一行。
        if (!text.isEmpty()) emit consolePrintSingleLine(text, info.debug);
    } else if (info.continueLine) {
        emit consolePrintContinuing(text);
    } else {
        printText(text, info.newline);
    }
    // N and W publish the prompt before entering the same wait as WAIT.
    if (info.waitInput && !info.single) {
        emit requestAnyKey();
        m_printWaitKey = true;   // runner 在指令执行后消费并挂起（C# ReadAnyKey 阻塞）
    }
    return true;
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
    qsizetype padding = 0;
    const QString padded = padPrintC(text, padLeft, &padding);
    emit consolePrintC(padded, defaultColor, printCLength(), padding);
}

QString ExecutionEngine::makeLineString(const QString& pattern) const {
    if (pattern.isEmpty()) return {};
    const int patternWidth = ConsoleText::columns(pattern);
    QString line = pattern.repeated(m_maxLineUnits / patternWidth);
    const int remaining = m_maxLineUnits % patternWidth;
    if (remaining == 0) return line;

    QTextBoundaryFinder boundary(QTextBoundaryFinder::Grapheme, pattern);
    int used = 0;
    qsizetype start = 0;
    for (qsizetype end; (end = boundary.toNextBoundary()) >= 0; start = end) {
        used += ConsoleText::glyphColumns(QStringView(pattern).sliced(start, end - start));
        if (used > remaining) break;
    }
    line += QStringView(pattern).left(start);
    return line;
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

void ExecutionEngine::closeSqlConnections() {
    m_sqlProvider.closeAll();
}

void ExecutionEngine::clearForReload() {
    m_sqlProvider.closeAll();   // 换目录 = C# 的重启路径（GlobalStatic.Reset → CloseAll）
    m_markupProblemsReported.clear();
    m_fontName.clear();
    emit consoleFontName(m_fontName);
    m_bgColorValue = -1;
    emit consoleResetBgColor();
    m_saveSnapshots.clear(); m_invalidSavePayloads.clear();
    m_globalSnapshot = {};
    m_globalSnapshotValid = false;
    m_globalSnapshotExists = false;
    m_variableSnapshots.clear();
    m_currentScript.clear();
    m_currentLine = 0;
    m_executionPosition = 0;
    m_running = false;
    m_totalInstructionsExecuted = 0;
    m_skipDisp = false;
    m_forceKana = 0;
    m_mesSkip = false;
    m_printWaitKey = false;
}

bool ExecutionEngine::handleResetData() {
    // 与 C# VariableEvaluator.ResetData 对齐：这里**只**重置变量与角色。
    // 曾经在这里 closeAll()，导致 eraTW 的 TR_DB（TITLE.ERB:28 的 QOL_DB_INIT 在标题期
    // SQL_CONNECT 建立）在开局 RESETDATA 时被关掉，随后 CSV.ERB:9 的
    // SQL_EXECUTE_SCALAR_STRING("TR_DB", …) 抛「SQL connection is not open」——
    // 而 C# 侧不会：SqlManager.CloseAll 只挂在 GlobalStatic.Reset()（Program.cs:359，
    // 重启 / 换游戏），RESETDATA 指令只调 VEvaluator.ResetData() + Console.ResetStyle()。
    // 进程级收尾（卸载游戏/换目录）请显式调 closeSqlConnections()。
    if (auto* pool = m_extensionContext.audio.pool) {
        pool->stopBgm();
        pool->stopSounds();
        pool->resetSkAudio();
    }
    if (m_extensionContext.rendering.clearImageLayers)
        m_extensionContext.rendering.clearImageLayers(std::nullopt);
    // 对齐 C# VariableEvaluator.ResetData：
    //   SetDefaultValue(全部变量回默认) / SetDefaultLocalValue / CharacterList.Clear()
    // 角色列表必须清空 —— 否则 RESETDATA 之后残留旧角色（eraTW 新开游戏时
    // 会出现「继承上一周目角色」的现象）。此前只清了角色列表，内建整型数组
    // （FLAG/DAY/…）、用户广域变量、角色运行时数据全部残留。
    if (m_storage) {
        m_storage->resetForNewGame();
        GraphicsStore::clearAll();
    }
    qDebug() << "[RESETDATA] 变量与角色列表已重置";
    return true;
}

// 颜色名 -> 0xRRGGBB。覆盖 Emuera 的 C_* 内置常量与常见日/英颜色名，
// 以及 "0xRRGGBB" / 十进制字面量；未知名字回落到白色。
qint64 ExecutionEngine::colorValueOf(const QString& rawName) {
    QString name = rawName.trimmed();
    if (name.isEmpty()) return kDefaultColor;
    // 字面量：0xRRGGBB / #RRGGBB / 十进制
    {
        QString hex = name;
        if (hex.startsWith(QLatin1Char('#'))) hex.remove(0, 1);
        bool ok = false;
        const uint v = hex.toUInt(&ok, 0);
        if (ok) return static_cast<qint64>(v & 0xFFFFFF);
    }
    name = name.toUpper();
    if (name.startsWith(QLatin1String("C_"))) name.remove(0, 2);
    static const QHash<QString, qint64> kColors = {
        {QStringLiteral("BLACK"),      0x000000}, {QStringLiteral("WHITE"),      0xFFFFFF},
        {QStringLiteral("RED"),        0xFF0000}, {QStringLiteral("GREEN"),      0x00FF00},
        {QStringLiteral("BLUE"),       0x0000FF}, {QStringLiteral("YELLOW"),     0xFFFF00},
        {QStringLiteral("CYAN"),       0x00FFFF}, {QStringLiteral("AQUA"),       0x00FFFF},
        {QStringLiteral("MAGENTA"),    0xFF00FF}, {QStringLiteral("PURPLE"),     0xFF00FF},
        {QStringLiteral("GRAY"),       0x808080}, {QStringLiteral("GREY"),       0x808080},
        {QStringLiteral("SILVER"),     0xC0C0C0}, {QStringLiteral("LIME"),       0x00FF00},
        {QStringLiteral("MAROON"),     0x800000}, {QStringLiteral("NAVY"),       0x000080},
        {QStringLiteral("OLIVE"),      0x808000}, {QStringLiteral("TEAL"),       0x008080},
        {QStringLiteral("PINK"),       0xFFC0CB}, {QStringLiteral("ORANGE"),     0xFFA500},
        {QStringLiteral("GOLD"),       0xFFD700}, {QStringLiteral("BROWN"),      0xA52A2A},
        {QStringLiteral("LIGHTGRAY"),  0xD3D3D3}, {QStringLiteral("DARKGRAY"),   0xA9A9A9},
        // 日文颜色名（Emuera 的内置名）
        {QStringLiteral("白"),          0xFFFFFF}, {QStringLiteral("黒"),          0x000000},
        {QStringLiteral("赤"),          0xFF0000}, {QStringLiteral("緑"),          0x00FF00},
        {QStringLiteral("青"),          0x0000FF}, {QStringLiteral("黄"),          0xFFFF00},
        {QStringLiteral("紫"),          0xFF00FF}, {QStringLiteral("茶"),          0xA52A2A},
    };
    return kColors.value(name, kDefaultColor);
}
bool ExecutionEngine::decodeVariableSnapshot(const QByteArray& data, VariableSnapshot& snapshot) {
    return EraBinaryData::decode(data,snapshot) && snapshot.type==EraBinaryData::FileType::Var;
}

void ExecutionEngine::decodeGlobalSnapshot(const QByteArray& data) {
    EraBinaryData::Document schema; schema.type=EraBinaryData::FileType::Global;
    m_globalSnapshotValid = (EraBinaryData::decode(data,m_globalSnapshot) || EraBinaryData::decodeText(data,schema,m_globalSnapshot))
        && m_globalSnapshot.type==EraBinaryData::FileType::Global;
}

QString ExecutionEngine::resolveSavePath(const QString& path) const {
    if (m_fileSystem) return m_fileSystem->resolvePath(path);
    if (path.isEmpty()) return {};
    const QString actual = FileSystem::resolvePathCase(GamePaths::normalize(path));
    return QFileInfo::exists(actual) ? actual : QString();
}

QString ExecutionEngine::savePathForWrite(const QString& path) const {
    return m_fileSystem ? m_fileSystem->pathForWrite(path)
                        : FileSystem::resolvePathCase(GamePaths::normalize(path));
}

void ExecutionEngine::reloadSaveSnapshots() {
    m_saveSnapshots.clear(); m_invalidSavePayloads.clear(); m_globalSnapshot = {}; m_globalSnapshotValid=false; m_globalSnapshotExists=false; m_variableSnapshots.clear();
    if (m_gameDataDir.isEmpty()) return;
    const QString directory = resolveSavePath(GamePaths::join(m_gameDataDir, QStringLiteral("sav")));
    if (directory.isEmpty()) return;
    // The shared game tree is authoritative. Only external storage (including
    // SAF's local storageRoot) and standalone engines need a directory scan.
    DirNode externalTree;
    const DirNode* tree = m_fileSystem ? m_fileSystem->treeDirectory(directory) : nullptr;
    if (!tree) {
        externalTree = FileSystem::collectTree(directory);
        tree = &externalTree;
    }
    for (const DirEntry& entry : tree->files) {
        const QString& name = entry.name;
        if (!name.startsWith(QLatin1String("save"), Qt::CaseInsensitive)
            || !name.endsWith(QLatin1String(".sav"), Qt::CaseInsensitive)) continue;
        bool ok = false;
        const qint64 index = name.mid(4, name.size() - 8).toLongLong(&ok);
        if (!ok || index < 0) continue;
        QFile file(entry.path);
        EraBinaryData::Document snapshot;
        bool accepted = false;
        if (file.open(QIODevice::ReadOnly)) {
            const auto bytes = file.readAll();
            accepted = EraBinaryData::decodeNormalHeader(bytes, snapshot);
            if (accepted) {
                EraBinaryData::Document schema;
                if (!EraBinaryData::decode(bytes, snapshot) && !EraBinaryData::decodeText(bytes, schema, snapshot))
                    m_invalidSavePayloads.insert(index);
            }
        }
        if (accepted)
            m_saveSnapshots.insert(index, std::move(snapshot));
        else qWarning().noquote() << QCoreApplication::translate("ExecutionWarnings", "[save] 无法读取或不支持的存档，视为无数据，可覆盖：") << file.fileName();
    }
    // Keep logical keys independently of provider paths: SAF document IDs are
    // opaque, and child URIs cannot be reconstructed from their display names.
    std::function<void(const DirNode&, const QString&)> loadVariables =
        [&](const DirNode& dir, const QString& relative) {
            for (const DirEntry& entry : dir.files) {
                const QString& name = entry.name;
                const QString key = relative.isEmpty() ? name
                    : relative + QLatin1Char('/') + name;
                if (name.startsWith(QLatin1String("save"), Qt::CaseInsensitive)
                    && name.endsWith(QLatin1String(".sav"), Qt::CaseInsensitive)) continue;
                if (name.compare(QLatin1String("global.sav"), Qt::CaseInsensitive) == 0) continue;
                QFile file(entry.path);
                VariableSnapshot snapshot;
                if (file.open(QIODevice::ReadOnly) && decodeVariableSnapshot(file.readAll(), snapshot))
                    m_variableSnapshots.insert(QDir::cleanPath(key), std::move(snapshot));
                else if (QFileInfo(name).suffix().isEmpty())
                    qWarning().noquote() << QCoreApplication::translate("ExecutionWarnings", "[save] 无法读取或不支持的变量存档，视为无数据，可覆盖：") << entry.path;
            }
            for (const DirNode& child : dir.subdirs) {
                const QString childKey = relative.isEmpty() ? child.name
                    : relative + QLatin1Char('/') + child.name;
                loadVariables(child, childKey);
            }
        };
    loadVariables(*tree, {});
    const QString globalPath = resolveSavePath(GamePaths::join(directory, QStringLiteral("global.sav")));
    if (globalPath.isEmpty()) return;
    QFile global(globalPath);
    m_globalSnapshotExists = global.exists();
    if (global.open(QIODevice::ReadOnly)) {
        decodeGlobalSnapshot(global.readAll());
        if (!m_globalSnapshotValid) {
            m_globalSnapshot = {};
            qWarning().noquote() << QCoreApplication::translate("ExecutionWarnings", "[save] 无法读取或不支持的存档，视为无数据，可覆盖：") << global.fileName();
        }
    }
}

int ExecutionEngine::checkSaveSnapshot(qint64 index) const {
    const auto it=m_saveSnapshots.constFind(index);
    if(it==m_saveSnapshots.constEnd()) return 1;
    if(m_gameBaseData && it->uniqueCode!=0 && it->uniqueCode!=m_gameBaseData->scriptUniqueCode()) return 2;
    if(m_gameBaseData && !m_gameBaseData->acceptsSave(it->uniqueCode,it->scriptVersion)) return 3;
    return 0;
}

int ExecutionEngine::chkData(qint64 index) {
    const int state = checkSaveSnapshot(index);
    if (m_storage) {
        m_storage->setSystemVariable(QStringLiteral("RESULT"), 0, state);
        m_storage->setGlobalStr1D(QStringLiteral("RESULTS"), 0,
            state == 0 ? QStringLiteral("ＯＫ") : QStringLiteral("ファイルが存在しません"), eravar::kGlobalScope);
    }
    return state;
}

bool ExecutionEngine::loadSaveSnapshot(qint64 index) {
    if(!m_storage || checkSaveSnapshot(index)!=0) return false;
    const auto& snapshot=m_saveSnapshots.value(index);
    // Private Process.ScriptProc.cs:819-823 checks type/game/version before
    // LoadFrom; only an accepted header reaches VariableEvaluator.cs:2448
    // RemoveEMSaveData. Clear before payload validation, even if XML/DT fails.
    // resetForNewGame will clear SAVE again on success; restoring belongs after it.
    ExtensionSaveAdapter::clear(*m_storage, m_storage->variableConfig(), ExtensionSaveAdapter::ResetGroup::Save);
    if (m_invalidSavePayloads.contains(index) || !ExtensionSaveAdapter::validate(snapshot.extensions)) return false;
    m_storage->applyBinarySave(snapshot);
    (void)ExtensionSaveAdapter::restore(*m_storage, snapshot.extensions);
    m_storage->setSystemVariable(QStringLiteral("LASTLOAD_NO"),0,index);
    m_storage->setSystemVariable(QStringLiteral("LASTLOAD_VERSION"),0,snapshot.scriptVersion);
    m_storage->setGlobalStr1D(QStringLiteral("LASTLOAD_TEXT"),0,snapshot.description, eravar::kGlobalScope);
    emit gameStateLoaded();
    return true;
}

bool ExecutionEngine::writeSaveSnapshot(qint64 index,const QString& description) {
    if(!m_storage || m_gameDataDir.isEmpty() || index<0 || index>INT_MAX || description.contains('\n') || description.contains('\r')) return false;
    // 前置条件显式化：装载已完成 + 声明可建表。不 Ready 时按旧行为继续
    // （安全回落；存档字节不变），但 qWarning 到 stderr —— 不再静默丢用户变量。
    (void)m_storage->checkSaveReadiness("SAVE");
    auto snapshot=m_storage->captureBinarySave(EraBinaryData::FileType::Normal);
    snapshot.description=description; snapshot.uniqueCode=globalUniqueCode();
    snapshot.scriptVersion=m_gameBaseData ? m_gameBaseData->scriptVersion() : 0;
    const auto format=m_saveFormatProvider ? m_saveFormatProvider() : QPair<bool,bool>{true,false};
    QByteArray bytes; QString error;
    const bool encoded=format.first ? EraBinaryData::encode(snapshot,bytes,&error,format.second) : EraBinaryData::encodeText(snapshot,bytes,&error);
    if(!encoded) { reportError(error); return false; }
    const QString path = savePathForWrite(GamePaths::join(m_gameDataDir,
        QStringLiteral("sav/save%1.sav").arg(index,2,10,QLatin1Char('0'))));
    if (path.isEmpty() || !QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()) return false;
    if (m_fileSystem) m_fileSystem->recordFile(path);
    m_saveSnapshots.insert(index,std::move(snapshot)); m_invalidSavePayloads.remove(index); return true;
}

bool ExecutionEngine::handleLoadGlobal() {
    // Private VariableEvaluator.cs:2287-2296: File.Exists first, then
    // RemoveEMGlobalData BEFORE reading type/game/version (:2304-2311).
    // A present but invalid file still clears GLOBAL; missing files and STATIC
    // objects survive. Preserve the existing cache refresh boundary for file I/O.
    if (m_storage && m_globalSnapshotExists)
        ExtensionSaveAdapter::clear(*m_storage, m_storage->variableConfig(), ExtensionSaveAdapter::ResetGroup::Global);
    const bool ok=m_storage && m_globalSnapshotValid && (!m_gameBaseData || m_gameBaseData->acceptsSave(m_globalSnapshot.uniqueCode,m_globalSnapshot.scriptVersion));
    const bool restored = ok && ExtensionSaveAdapter::validate(m_globalSnapshot.extensions);
    if (restored) {
        m_storage->applyBinarySave(m_globalSnapshot);
        (void)ExtensionSaveAdapter::restore(*m_storage, m_globalSnapshot.extensions);
    }
    if(m_storage) m_storage->setSystemVariable(QStringLiteral("RESULT"),0,restored ? 1 : 0);
    return true;
}

bool ExecutionEngine::handleSaveGlobal() {
    if(!m_storage || m_gameDataDir.isEmpty()) return true;
    (void)m_storage->checkSaveReadiness("SAVEGLOBAL");
    auto captured=m_storage->captureBinarySave(EraBinaryData::FileType::Global);
    captured.uniqueCode=globalUniqueCode(); captured.scriptVersion=m_gameBaseData ? m_gameBaseData->scriptVersion() : 0;
    QByteArray bytes;
    const QString path = savePathForWrite(GamePaths::join(m_gameDataDir,QStringLiteral("sav/global.sav")));
    const bool directoryReady = !path.isEmpty() && QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const auto format=m_saveFormatProvider ? m_saveFormatProvider() : QPair<bool,bool>{true,false};
    const bool encoded=format.first ? EraBinaryData::encode(captured,bytes,nullptr,format.second) : EraBinaryData::encodeText(captured,bytes);
    const bool ok=encoded && directoryReady && file.open(QIODevice::WriteOnly) && file.write(bytes)==bytes.size() && file.commit();
    if (ok) {
        if (m_fileSystem) m_fileSystem->recordFile(path);
        m_globalSnapshot=std::move(captured); m_globalSnapshotValid=true; m_globalSnapshotExists=true;
    } else reportError(QCoreApplication::translate("ExecutionWarnings", "SAVEGLOBAL 写入失败"));
    return true;
}

qint64 ExecutionEngine::globalUniqueCode() const { return m_gameBaseData ? m_gameBaseData->scriptUniqueCode() : 0; }

void ExecutionEngine::reportError(const QString& message) {
    reportDiagnostic(makeRuntimeDiagnostic(DiagSeverity::Error, DiagCode::kExecution, message, m_activeInstruction ? &m_activeInstruction->position : nullptr,
        m_activeInstruction ? m_activeInstruction->raw : QString{}));
}

void ExecutionEngine::reportDiagnostic(const ScriptDiagnostic& diagnostic) {
    emit diagnosticReported(diagnostic);
    if (diagnostic.severity == DiagSeverity::Error) emit errorOccurred(diagnostic.toDisplayString());
}

void ExecutionEngine::setError(const QString& message) {
    qDebug() << "Execution error:" << message;
    m_running = false;
    reportError(message);
}

// Receive instruction from ParseTable
// Handle jump request from ParseTable
// Handle memory space change from ParseTable

// ---------------------------------------------------------------------------
// 存档系私有方法（SAVEDATA/LOADDATA/DELDATA/CHKDATA 的实现）
// 对齐 C# FunctionCode.SAVEDATA/LOADDATA/DELDATA + SpSaveDataArgument +
// VariableEvaluator.SaveTo/LoadFrom：文件名 save{##}.sav（C# 1746）；
// 存档采用C#1808协议；格式配置由宿主注入。
// ---------------------------------------------------------------------------
void ExecutionEngine::handleSaveData(const execution::Instruction& line)
{
    QList<execution::Argument> parts;
    for (const execution::Argument& op : saveCommandOperands(line)) {
        // 只跳过「标点逗号」——引号字面量 ","（分隔符实参）的 raw 也是 ","，
        // 但 isString 为真，必须保留（否则 SPLIT "a,b", ",", ARR 的分隔符丢失）。
        if (!op.isString && op.raw == QLatin1String(",")) continue;
        parts.append(op);
    }
    if (parts.size() < 2) return;
    ExpressionEvaluator& ev = getEvaluator();
    const auto evalOp = [&](const execution::Argument& op) -> QVariant {
        // 整段引号字面量（如 SAVEDATA 40, "标题"）：raw 与 AST
        // 均为装载期解码后的值；不可再把 raw 当表达式源码。
        if (op.isString) return QVariant(op.raw);
        return op.value ? ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope)
                      : throw std::runtime_error("Operand has no load-time AST");
    };
    const qint64 idx = evalOp(parts[0]).toLongLong();
    const QString saveText = stringText(evalOp(parts[1]));
    if (idx < 0) {
        m_state.setErrorState();
        reportError(QCoreApplication::translate("ExecutionWarnings", "SAVEDATA 的参数指定了负值(%1)").arg(idx));
        return;
    }
    if (saveText.contains(QLatin1Char('\n')))
        throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "SAVEDATA 的存档文本中包含换行符（换行符会破坏存档，不能使用）").toStdString());
    if (writeSaveSnapshot(idx, saveText)) {
        m_storage->setSystemStr(QStringLiteral("SAVEDATA_TEXT"), 0, saveText);
    } else {
        setError(QStringLiteral("SAVEDATA 写入失败"));
    }
}

void ExecutionEngine::handleLoadData(const execution::Instruction& line)
{
    const QList<execution::Argument> operands = saveCommandOperands(line);
    if (operands.isEmpty()) return;
    ExpressionEvaluator& ev = getEvaluator();
    const execution::Argument& op = operands.first();
    const qint64 idx = op.value ? ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                              : evaluateOperand(ev, op, m_storage, m_gameBaseData, m_activeScope).toLongLong();
    if (idx < 0 || idx > INT_MAX || !loadSaveSnapshot(idx)) {
        m_state.setErrorState();
        setError(QStringLiteral("LOADDATA 无效或无法加载的存档 %1").arg(idx));
    }
}

void ExecutionEngine::handleDelData(const execution::Instruction& line)
{
    const QList<execution::Argument> operands = saveCommandOperands(line);
    if (operands.isEmpty()) return;
    ExpressionEvaluator& ev = getEvaluator();
    const execution::Argument& op = operands.first();
    const qint64 idx = op.value ? ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                              : evaluateOperand(ev, op, m_storage, m_gameBaseData, m_activeScope).toLongLong();
    if (idx < 0 || idx > INT_MAX) { setError(QStringLiteral("DELDATA 无效编号")); return; }
    const QString path = m_gameDataDir.isEmpty() ? QString() : resolveSavePath(
        GamePaths::join(m_gameDataDir, QStringLiteral("sav/save%1.sav").arg(idx, 2, 10, QLatin1Char('0'))));
    if (!path.isEmpty()) {
        if (QFile::exists(path) && !QFile::remove(path)) { setError(QStringLiteral("DELDATA 删除失败")); return; }
        if (m_fileSystem) m_fileSystem->removeRecordedPath(path);
    }
    m_saveSnapshots.remove(idx);
    m_invalidSavePayloads.remove(idx);
}

// 存档系私有方法（SAVEDATA/LOADDATA/DELDATA/CHKDATA 的实现）
// ---------------------------------------------------------------------------
// `CHKDATA L_I` / `SAVEDATA L_IDX, "标题"` 有两种行形态：
//   · 语句形态：line.arguments 就是实参（Operand 列表，含 raw / isString）；
//   · 调用形态：整行被归约为 Function(NAME, 实参…)（「语句形式的内部函数」，
//     见 executeFunctionCall），line.arguments 只有一个「整条调用」。
// 这里把调用形态拆回 Operand 列表（AST 取自 FunctionNode::arguments）。
// 此前各 handle* 直接读 line.arguments：调用形态下会把「整条调用」当实参求值 ——
// CHKDATA 变成 CHKDATA(CHKDATA(L_I))，实参恒为「0/1 的存在判定」，eraH 的读档
// 界面因此把每个槽位都报成「存在」（[N] ＯＫ），选中空档位去 LOADDATA 才失败。
QList<execution::Argument> ExecutionEngine::saveCommandOperands(const execution::Instruction& line) const
{
    if (line.arguments.size() != 1) return line.arguments;
    const execution::Argument& first = line.arguments.first();
    if (!first.value || first.value->kind() != NodeKind::Function) return line.arguments;
    const auto& call = static_cast<const execution::Call&>(*first.value);
    if (call.name().compare(line.functionName, Qt::CaseInsensitive) != 0) return line.arguments;
    QList<execution::Argument> out;
    for (const QSharedPointer<execution::Expr>& arg : call.arguments()) {
        execution::Argument op;
        op.value = arg;                    // raw 留空：求值一律走 AST
        out.append(op);
    }
    return out;
}

void ExecutionEngine::handleChkData(const execution::Instruction& line)
{
    ExpressionEvaluator& ev = getEvaluator();
    const QList<execution::Argument> operands = saveCommandOperands(line);
    const execution::Argument& op = operands.isEmpty() ? execution::Argument() : operands.first();
    const qint64 idx = op.value ? ev.evaluate(*op.value, m_storage, m_gameBaseData, m_activeScope).toLongLong()
                              : evaluateOperand(ev, op, m_storage, m_gameBaseData, m_activeScope).toLongLong();
    const bool exists = chkData(idx) == 0;
    qDebug() << "[save] CHKDATA" << idx << (exists ? "存在" : "不存在")
             << "行" << line.position.toString();
}

// ---------------------------------------------------------------------------
// 状态打印 / 角色整理 / 变量存档族（此前未实现、运行期被忽略的指令集合）
//
//   UPCHECK / PRINT_ABL / PRINT_TALENT / PRINT_MARK / PRINT_EXP / PRINT_PALAM /
//   PRINT_ITEM / PRINT_SHOPITEM / HTML_TAGSPLIT / SORTCHARA / SAVEVAR / LOADVAR
//
// 语义对齐 C# Process.ScriptProc.cs:174-262（PRINT_* / UPCHECK）、
// VariableEvaluator（UpdateInUpcheck / GetCharacterDataString /
// GetCharacterParamString / GetHavingItemsString）、Instraction.Child.cs
// （HTML_TAGSPLIT / SORTCHARA）。
// ---------------------------------------------------------------------------
namespace {

// 操作数整理：剔除「标点逗号」（引号字面量 "," 的 raw 同为逗号但 isString 为真）
QList<const execution::Argument*> statusOperands(const execution::Instruction& line) {
    QList<const execution::Argument*> ops;
    ops.reserve(line.arguments.size());
    for (const execution::Argument& a : line.arguments) {
        if (a.isString || a.raw != QLatin1String(",")) ops.append(&a);
    }
    return ops;
}

} // namespace

bool ExecutionEngine::handleStatusCommand(const execution::Instruction& line)
{
    if (!m_storage) return true;
    const QString& name = line.functionName;
    ExpressionEvaluator& ev = getEvaluator();
    const QList<const execution::Argument*> ops = statusOperands(line);
    const auto evalOp = [&](const execution::Argument* op) -> QVariant {
        if (!op) return {};
        if (op->isString) return QVariant(op->raw);
        return op->value ? ev.evaluate(*op->value, m_storage, m_gameBaseData, m_activeScope)
                       : throw std::runtime_error("Operand has no load-time AST");
    };
    // C# PRINT_PALAM / PRINT_SHOPITEM 的每行列数（Config.PrintCPerLine）
    const int perLine = ev.printCLayout().second;

    // ---- UPCHECK：全局 UP/DOWN -> TARGET 的 PALAM（C# UpdateInUpcheck）----
    if (name == QLatin1String("UPCHECK")) {
        const qint64 target = m_storage->getTarget(0);
        const int length = std::min({variableLength1D("PALAM", QString()),
                                     variableLength1D("UP", QString()),
                                     variableLength1D("DOWN", QString())});
        if (target >= 0 && target < m_storage->charaNum()) {
            for (int i = 0; i < length; ++i) {
                const qint64 up = m_storage->getUp(i);
                const qint64 down = m_storage->getDown(i);
                if (up <= 0 && down <= 0) continue;
                const qint64 param = m_storage->getCharaInt("PALAM", static_cast<int>(target), i);
                QString text;
                if (!m_skipDisp) {
                    text = m_storage->getGlobalStr1D("PALAMNAME", i, eravar::kGlobalScope) + QLatin1Char(' ')
                           + QString::number(param);
                    if (up > 0) text += QLatin1Char('+') + QString::number(up);
                    if (down > 0) text += QLatin1Char('-') + QString::number(down);
                }
                const qint64 updated = param + up - down;   // C# unchecked：负值同样参与
                m_storage->setCharaInt("PALAM", static_cast<int>(target), i, updated);
                if (!m_skipDisp) {
                    emit consolePrint(text + QLatin1Char('=') + QString::number(updated), true);
                }
            }
        }
        for (int i = 0; i < length; ++i) {
            m_storage->setUp(i, 0);
            m_storage->setDown(i, 0);
        }
        return true;
    }

    // ---- PRINT_ABL / PRINT_TALENT / PRINT_MARK / PRINT_EXP <角色编号> ----
    //   （C# GetCharacterDataString：非 0 项按 CSV 名表拼串）
    if (name == QLatin1String("PRINT_ABL") || name == QLatin1String("PRINT_TALENT")
        || name == QLatin1String("PRINT_MARK") || name == QLatin1String("PRINT_EXP")) {
        if (ops.isEmpty()) return true;   // 无实参（冒烟脚本）：静默
        const qint64 target = evalOp(ops.first()).toLongLong();
        if (target < 0 || target >= m_storage->charaNum()) {
            m_state.setErrorState();
            reportError(QCoreApplication::translate("ExecutionWarnings", "尝试引用不存在的已注册角色（%1 %2）")
                                   .arg(name).arg(target));
            return true;
        }
        const bool isTalent = name == QLatin1String("PRINT_TALENT");
        const bool withLv = name != QLatin1String("PRINT_EXP");
        const QString varName = name.mid(6);              // ABL / TALENT / MARK / EXP
        const QString nameVar = varName + QLatin1String("NAME");
        const int count = std::min(variableLength1D(varName, QString()),
                                   m_storage->arraySize(nameVar, eravar::kGlobalScope));
        QString text;
        for (int i = 0; i < count; ++i) {
            const qint64 v = m_storage->getCharaInt(varName, static_cast<int>(target), i);
            const QString n = m_storage->getGlobalStr1D(nameVar, i, eravar::kGlobalScope);
            if (v == 0 || n.isEmpty()) continue;
            if (isTalent) text += QLatin1Char('[') + n + QLatin1Char(']');
            else text += n + (withLv ? QLatin1String("LV") : QString())
                       + QString::number(v) + QLatin1Char(' ');
        }
        if (!m_skipDisp) emit consolePrint(text, true);
        return true;
    }

    // ---- PRINT_PALAM <角色编号>（C# GetCharacterParamString：PALAMLV 条形图）----
    if (name == QLatin1String("PRINT_PALAM")) {
        if (ops.isEmpty()) return true;
        const qint64 target = evalOp(ops.first()).toLongLong();
        if (target < 0 || target >= m_storage->charaNum()) {
            m_state.setErrorState();
            reportError(QCoreApplication::translate("ExecutionWarnings", "尝试引用不存在的已注册角色（%1 %2）")
                                   .arg(name).arg(target));
            return true;
        }
        // 100 以降は否定の珠とかなので表示しない（C# 注释原样）
        const int count = std::min(100, m_storage->arraySize("PALAMNAME", eravar::kGlobalScope));
        int printed = 0;
        for (int i = 0; i < count; ++i) {
            const qint64 param = m_storage->getCharaInt("PALAM", static_cast<int>(target), i);
            const QString pname = m_storage->getGlobalStr1D("PALAMNAME", i, eravar::kGlobalScope);
            if (param == 0 && pname.isEmpty()) continue;
            qint64 border = m_storage->getPalamlv(1);
            QChar c = QLatin1Char('-');
            if (param >= border) { c = QLatin1Char('='); border = m_storage->getPalamlv(2); }
            if (param >= border) { c = QLatin1Char('>'); border = m_storage->getPalamlv(3); }
            if (param >= border) { c = QLatin1Char('*'); border = m_storage->getPalamlv(4); }
            QString bar;
            if (border <= 0 || param >= border) bar.fill(c, 10);
            else if (param <= 0) bar.fill(QLatin1Char('.'), 10);
            else {
                const int fill = static_cast<int>(param * 10 / border);
                bar = QString(fill, c) + QString(10 - fill, QLatin1Char('.'));
            }
            const QString printStr = pname + QLatin1Char('[') + bar + QLatin1Char(']')
                                   + QString::number(param).rightJustified(6);
            if (!m_skipDisp) {
                printFormattedCell(printStr, true, false);
                ++printed;
                if (perLine > 0 && printed % perLine == 0) emit consolePrint(QString(), true);
            }
        }
        return true;
    }

    // ---- PRINT_ITEM（C# GetHavingItemsString：ITEM × ITEMNAME）----
    if (name == QLatin1String("PRINT_ITEM")) {
        const int count = std::min(variableLength1D("ITEM", QString()),
                                   m_storage->arraySize("ITEMNAME", eravar::kGlobalScope));
        QString text = QStringLiteral("所持アイテム：");
        int owned = 0;
        for (int i = 0; i < count; ++i) {
            const qint64 v = m_storage->getItem(i);
            if (v == 0) continue;
            ++owned;
            const QString n = m_storage->getGlobalStr1D("ITEMNAME", i, eravar::kGlobalScope);
            if (!n.isEmpty()) text += n;
            text += QLatin1Char('(') + QString::number(v) + QLatin1String(") ");
        }
        if (owned == 0) text += QStringLiteral("なし");
        if (!m_skipDisp) emit consolePrint(text, true);
        return true;
    }

    // ---- PRINT_SHOPITEM（C# ScriptProc：ITEMSALES × ITEMNAME/ITEMPRICE）----
    if (name == QLatin1String("PRINT_SHOPITEM")) {
        const int count = std::min({variableLength1D("ITEMSALES", QString()),
                                    variableLength1D("ITEMNAME", QString()),
                                    variableLength1D("ITEMPRICE", QString())});
        const QString label = ev.moneyLabel();
        const bool moneyFirst = ev.moneyFirst();
        int printed = 0;
        for (int i = 0; i < count; ++i) {
            if (m_storage->getItemsales(i) == 0) continue;
            const QString n = m_storage->getGlobalStr1D("ITEMNAME", i, eravar::kGlobalScope);
            // ITEMPRICE 是常量容器（不在 m_globalInt1D 里）：走系统变量通道
            const QString price = QString::number(m_storage->getSystemVariable(QStringLiteral("ITEMPRICE"), i));
            // 1.52a改変部分：MoneyFirst 对应金额单位前置 / 后置
            const QString printStr = moneyFirst
                ? QStringLiteral("[%1] %2(%3%4)").arg(i).arg(n, label, price)
                : QStringLiteral("[%1] %2(%3%4)").arg(i).arg(n, price, label);
            if (!m_skipDisp) {
                printFormattedCell(printStr, false, false);
                ++printed;
                if (perLine > 0 && printed % perLine == 0) emit consolePrint(QString(), true);
            }
        }
        return true;
    }

    // ---- HTML_TAGSPLIT <字符串>[, <数组变量>, <个数变量>] ----
    //   （C# HtmlManager.HtmlTagSplit：按标签切成 [文本, <tag>, …]；
    //     未闭合 '<' -> 个数变量写 -1）
    if (name == QLatin1String("HTML_TAGSPLIT")) {
        if (ops.isEmpty()) return true;
        const execution::Argument* first = ops.first();
        // 实参可以是引号字面量 / 表达式；裸 HTML 文本（<b>～</b>）不是合法
        // 表达式 —— 求值失败时按原文取用（对齐 ecd/docs 的示例写法）
        QString str;
        if (first->isString) str = first->raw;
        else if (first->value) str = stringText(ev.evaluate(*first->value, m_storage, m_gameBaseData, m_activeScope));
        else {
            reportError(QCoreApplication::translate("ExecutionWarnings", "HTML_TAGSPLIT 的字符串参数缺少装载期 AST"));
            return true;
        }
        QStringList parts;
        bool ok = true;
        int pos = 0;
        while (pos < str.size()) {
            const int lt = str.indexOf(QLatin1Char('<'), pos);
            if (lt < 0) { parts.append(str.mid(pos)); break; }
            if (lt > pos) { parts.append(str.mid(pos, lt - pos)); pos = lt; }
            const int gt = str.indexOf(QLatin1Char('>'), pos);
            if (gt < 0) { ok = false; break; }
            parts.append(str.mid(pos, gt + 1 - pos));
            pos = gt + 1;
        }
        // C# defaults are RESULT (count) and RESULTS (parts).  The source
        // operand order is string, destination array, optional count.
        LhsRef count;
        count.name = QStringLiteral("RESULT");
        count.valid = true;
        LhsRef target;
        target.name = QStringLiteral("RESULTS");
        target.valid = true;
        if (ops.size() >= 2 && !ops.at(1)->raw.trimmed().isEmpty()) {
            const auto* ast = ops.at(1)->value.data();
            if (!ast || ast->kind() != NodeKind::Variable) {
                (void)resolveLhsRef(ast); // emit the standard missing-LHS diagnostic
                return false;
            }
            // C# retains only VariableToken: destination indices are ignored.
            target.name = static_cast<const execution::Variable&>(*ast).name();
        }
        if (ops.size() >= 3 && !ops.at(2)->raw.trimmed().isEmpty()) {
            count = resolveLhsRef(ops.at(2)->value.data());
            if (!count.valid) return false;
        }
        if (!ok) {
            writeLhs(count, -1);
            return true;
        }

        // C# Array.Copy starts at zero, regardless of the destination's
        // supplied subscript, and leaves unused destination elements intact.
        const auto* destinationDecl = m_parseTable
            ? m_parseTable->variableTable().find(target.name, line.scopeKey) : nullptr;
        const int configured = m_storage->variableConfig().getSize1D(target.name.toUpper());
        const int capacity = destinationDecl && !destinationDecl->lengths.isEmpty()
            ? destinationDecl->lengths.first()
            : qMax(configured, m_storage->arraySize(target.name, eravar::internName(line.scopeKey)));
        const bool localArray = target.name == QLatin1String("LOCALS") || target.name == QLatin1String("ARGS");
        const int writable = capacity > 0 && !localArray
            ? qMin(static_cast<int>(parts.size()), capacity)
            : static_cast<int>(parts.size());
        writeLhs(count, static_cast<qint64>(parts.size()));
        for (int k = 0; k < writable; ++k) {
            target.indices = {k};
            if (!writeStringValue(target, parts.at(k))) return false;
        }
        return true;
    }

    // ---- SORTCHARA [<角色变量>[, FORWARD|BACK]] ----
    //   （C# SP_SORTCHARA_ArgumentBuilder + VariableEvaluator.SortChara：
    //     默认按 NO:0 升序；FORWARD=升序 / BACK=降序；MASTER 位置固定，
    //     排序后重映射 TARGET / ASSI）
    if (name == QLatin1String("SORTCHARA")) {
        const int n = m_storage->charaNum();
        if (n <= 1) return true;
        QString keyName = QStringLiteral("NO");
        QList<int> keyIdx;
        bool ascending = true;
        QList<const execution::Argument*> rest = ops;
        for (const execution::Argument* op : ops) {
            const QString raw = op->raw.trimmed().toUpper();
            if (raw == QLatin1String("FORWARD") || raw == QLatin1String("BACK")) {
                ascending = raw == QLatin1String("FORWARD");
                rest.removeOne(op);
            }
        }
        if (!rest.isEmpty() && !rest.first()->raw.trimmed().isEmpty()) {
            const LhsRef ref = resolveLhsRef(rest.first()->value.data());
            if (!ref.name.isEmpty()) {
                keyName = ref.name;
                keyIdx = ref.indices;
            }
        }
        if (!m_storage->isCharaDataVariable(keyName)) {
            m_state.setErrorState();
            reportError(QCoreApplication::translate("ExecutionWarnings", "SORTCHARA 的第 1 参数必须是角色变量：%1").arg(keyName));
            return true;
        }
        const bool keyIsStr = m_storage->isCharaDataString(keyName);
        const qint64 oldTarget = m_storage->getTarget(0);
        const qint64 oldAssi = m_storage->getAssi(0);
        // MASTER 不参与排序（C# SortChara fixMaster=true）
        const qint64 master = m_storage->getMaster(0);
        const int masterPos = (master >= 0 && master < n) ? static_cast<int>(master) : -1;
        QList<int> ordered;   // 注意：Qt 把 slots 定义为宏，变量名不能用 slots
        ordered.reserve(n);
        for (int i = 0; i < n; ++i) {
            if (i != masterPos) ordered.append(i);
        }
        const int e0 = keyIdx.value(0, 0);
        const auto keyValue = [&](int slot) -> QPair<QString, qint64> {
            if (keyIsStr) return {m_storage->getCharaStr(keyName, slot, e0), 0};
            if (keyIdx.size() >= 2)
                return {QString(), m_storage->getCharaInt3D(keyName, slot, e0, keyIdx.at(1))};
            return {QString(), m_storage->getCharaInt(keyName, slot, e0)};
        };
        std::stable_sort(ordered.begin(), ordered.end(), [&](int a, int b) {
            const auto ka = keyValue(a);
            const auto kb = keyValue(b);
            int ret;
            if (keyIsStr) ret = ka.first.compare(kb.first);
            else ret = ka.second < kb.second ? -1 : (ka.second > kb.second ? 1 : 0);
            if (!ascending) ret = -ret;
            return ret < 0;   // 同值保持原顺序（C# 以 temp_CurrentOrder 决胜）
        });
        // 应用置换（desired[位置] = 应落位的原槽位；selection-swap，MASTER 不动）
        QList<int> desired(n);
        {
            int p = 0;
            for (int i = 0; i < n; ++i) desired[i] = (i == masterPos) ? i : ordered.at(p++);
        }
        QList<int> current(n);
        QList<int> positionOf(n);   // positionOf[原槽位] = 当前所在位置（current 的反向索引）
        for (int i = 0; i < n; ++i) current[i] = positionOf[i] = i;
        for (int pos = 0; pos < n; ++pos) {
            if (current.at(pos) == desired.at(pos)) continue;
            const int j = positionOf.at(desired.at(pos));
            m_storage->swapChara(pos, j);
            std::swap(current[pos], current[j]);
            positionOf[current.at(pos)] = pos;
            positionOf[current.at(j)] = j;
        }
        // 重映射 TARGET / ASSI（C# fixMaster=true 时 MASTER 不变）
        if (oldTarget >= 0 && oldTarget < n)
            m_storage->setTarget(0, positionOf.at(static_cast<int>(oldTarget)));
        if (oldAssi >= 0 && oldAssi < n)
            m_storage->setAssi(0, positionOf.at(static_cast<int>(oldAssi)));
        return true;
    }

    return true;
}

// ---------------------------------------------------------------------------
// SAVEVAR / LOADVAR（EmueraEE 扩展；C# 原版注册了但运行期抛 NotImpl）
//
//   EE 顺序：SAVEVAR <变量>…, <文件名>（末尾字符串字面量为文件名）
//   C# 原型：SAVEVAR <文件名>, <保存文字列>, <变量>…（首参为字符串字面量时）
//   LOADVAR <文件名>
//
// 格式：C#1808 Var 二进制（命令约定为本移植扩展）（sav/ 目录）。只存全局、非角色变量（对齐 C# 参数构建期的
// 限制：角色/局部/私有/常量/引用变量不可存）。
// ---------------------------------------------------------------------------
bool ExecutionEngine::handleSaveVarCommand(const execution::Instruction& line)
{
    if (!m_storage) return true;
    ExpressionEvaluator& ev = getEvaluator();
    const QList<const execution::Argument*> ops = statusOperands(line);
    const auto evalString = [&](const execution::Argument* op) -> QString {
        if (!op) return QString();
        if (op->isString) return op->raw;
        if (op->value) return stringText(ev.evaluate(*op->value, m_storage, m_gameBaseData, m_activeScope));
        throw std::runtime_error("String operand has no load-time AST");
    };

    // ---- LOADVAR <文件名>：读回并按记录的变量名/类型/尺寸恢复 ----
    if (line.instructionToken.prefix == InstructionPrefix::Load) {
        if (ops.isEmpty()) return true;
        const QString fileName = evalString(ops.first());
        if (fileName.isEmpty()) return true;
        const QString key = QDir::cleanPath(QString(fileName).replace(u'\\', u'/'));
        auto found = m_variableSnapshots.constFind(key);
        if (found == m_variableSnapshots.constEnd()) {
            // Component lookup, including exact-case preference, belongs to the
            // shared resolver. Compare resolved paths rather than hash order.
            const QString path = resolveSavePath(GamePaths::join(
                m_gameDataDir, QStringLiteral("sav/") + key));
            if (!path.isEmpty()) {
                for (auto it = m_variableSnapshots.constBegin(); it != m_variableSnapshots.constEnd(); ++it) {
                    if (resolveSavePath(GamePaths::join(m_gameDataDir, QStringLiteral("sav/") + it.key())) == path) {
                        found = it;
                        break;
                    }
                }
            }
        }
        if (found == m_variableSnapshots.constEnd()) return true;
        if(!m_gameBaseData || m_gameBaseData->acceptsSave(found->uniqueCode,found->scriptVersion))
            m_storage->applyBinarySave(found.value());
        return true;
    }

    // ---- SAVEVAR：拆出 文件名 / 保存文字列 / 变量名表 ----
    QString fileName;
    QString message;
    QList<const execution::Argument*> varOps;
    if (!ops.isEmpty() && ops.first()->isString) {
        // C# 原型：<文件名>, <保存文字列>, <变量>…
        if (ops.size() >= 2) {
            fileName = evalString(ops.at(0));
            message = evalString(ops.at(1));
            for (int i = 2; i < ops.size(); ++i) varOps.append(ops.at(i));
        }
    } else {
        // EE 顺序：<变量>…, <文件名>（末尾的字符串字面量）
        for (int i = 0; i < ops.size(); ++i) {
            if (ops.at(i)->isString && i == ops.size() - 1) fileName = ops.at(i)->raw;
            else varOps.append(ops.at(i));
        }
    }
    if (fileName.isEmpty()) {
        if (!varOps.isEmpty()) fileName = evalString(varOps.takeLast());
        if (fileName.isEmpty()) {
            qWarning() << QCoreApplication::translate("ExecutionWarnings", "[save] SAVEVAR 缺少文件名，忽略。行:") << line.position.toString();
            return true;
        }
    }

    (void)m_storage->checkSaveReadiness("SAVEVAR");
    VariableSnapshot snapshot=m_storage->captureBinarySave(EraBinaryData::FileType::Var);
    // SAVEVAR permits explicitly selected GLOBAL entries as an EE extension.
    const auto global=m_storage->captureBinarySave(EraBinaryData::FileType::Global);
    snapshot.variables.append(global.variables);
    QSet<QString> selected;
    for(const execution::Argument* op:varOps) selected.insert(op->raw.trimmed().toUpper());
    for(auto it=snapshot.variables.begin();it!=snapshot.variables.end();) {
        if(!selected.contains(it->name)) it=snapshot.variables.erase(it); else ++it;
    }
    snapshot.description=message; snapshot.uniqueCode=globalUniqueCode();
    snapshot.scriptVersion=m_gameBaseData ? m_gameBaseData->scriptVersion() : 0;
    if (m_gameDataDir.isEmpty()) return true;
    const QString directory = GamePaths::join(m_gameDataDir, QStringLiteral("sav"));
    const QString key = QDir::cleanPath(QString(fileName).replace(u'\\', u'/'));
    const QString path = savePathForWrite(GamePaths::join(directory, key));
    if (path.isEmpty()) return true;
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        reportError(QCoreApplication::translate("ExecutionWarnings", "SAVEVAR 写入失败 %1").arg(path));
        return true;
    }
    QSaveFile file(path);
    QByteArray bytes;
    const auto format=m_saveFormatProvider ? m_saveFormatProvider() : QPair<bool,bool>{true,false};
    if(!EraBinaryData::encode(snapshot,bytes,nullptr,format.first && format.second)) return true;
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        reportError(QCoreApplication::translate("ExecutionWarnings", "SAVEVAR 写入失败 %1").arg(path));
        return true;
    }
    if (m_fileSystem) m_fileSystem->recordFile(path);
    // Drop cached aliases for this same resolved file after a differently cased
    // overwrite; otherwise a later exact-key LOADVAR could restore stale data.
    for (auto it = m_variableSnapshots.begin(); it != m_variableSnapshots.end();) {
        if (resolveSavePath(GamePaths::join(directory, it.key())) == path)
            it = m_variableSnapshots.erase(it);
        else ++it;
    }
    m_variableSnapshots.insert(key, std::move(snapshot));
    return true;
}
