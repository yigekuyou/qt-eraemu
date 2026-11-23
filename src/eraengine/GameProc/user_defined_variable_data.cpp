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
#include "user_defined_variable_data.h"
#include <QRegularExpression>
#include <stdexcept>
#include <QCoreApplication>

namespace {

// 顶层切分（尊重引号与 ()/[]/{} 嵌套）—— 维数表达式里会出现
// VARSIZE("X", 1) 这种带逗号的调用，不能简单 split(',')
QStringList splitTopLevel(const QString& text, QChar separator) {
		QStringList out;
		QString current;
		int depth = 0;
		QChar quote;
		for (int i = 0; i < text.length(); ++i) {
				const QChar c = text.at(i);
				if (!quote.isNull()) {
						current += c;
						if (c == QLatin1Char('\\') && i + 1 < text.size()) {
								current += text.at(++i);
								continue;
						}
						if (c == quote) quote = QChar();
						continue;
				}
				if (c == QLatin1Char('"') || c == QLatin1Char('\'')) { quote = c; current += c; continue; }
				if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) { ++depth; current += c; continue; }
				if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) { if (depth > 0) --depth; current += c; continue; }
				if (depth == 0 && c == separator) { out.append(current); current.clear(); continue; }
				current += c;
		}
		out.append(current);
		return out;
}

// 第一个顶层 '=' 的位置（找不到返回 -1）
int findTopLevelEquals(const QString& text) {
		int depth = 0;
		QChar quote;
		for (int i = 0; i < text.length(); ++i) {
				const QChar c = text.at(i);
				if (!quote.isNull()) {
						if (c == QLatin1Char('\\') && i + 1 < text.size()) { ++i; continue; }
						if (c == quote) quote = QChar();
						continue;
				}
				if (c == QLatin1Char('"') || c == QLatin1Char('\'')) { quote = c; continue; }
				if (c == QLatin1Char('(') || c == QLatin1Char('[') || c == QLatin1Char('{')) { ++depth; continue; }
				if (c == QLatin1Char(')') || c == QLatin1Char(']') || c == QLatin1Char('}')) { if (depth > 0) --depth; continue; }
				if (depth == 0 && c == QLatin1Char('=')) return i;
		}
		return -1;
}

} // namespace

UserDefinedVariableData UserDefinedVariableData::create(QString streamContent, bool isDims, bool isPrivate) {
		UserDefinedVariableData data;
		data.typeIsStr = isDims;
		data.isPrivate = isPrivate;

		QString stream = streamContent.trimmed();

		// 1. 提取修饰关键字 (DYNAMIC, CONST, REF 等)
		QRegularExpression tokenRe("^([^\\s,=()]+)");   // 允许非 ASCII 变量名（CJK/全角）
		while (true) {
				QRegularExpressionMatch match = tokenRe.match(stream);
				if (!match.hasMatch()) break;

				QString keyword = match.captured(1).toUpper();

				if (keyword == "CONST") {
						if (data.reference || !data.isStatic) throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "CONST与REF/DYNAMIC冲突").toStdString());
						data.isConst = true;
				} else if (keyword == "REF" || keyword == "REFBYNAME") {
						data.reference = true;
						data.referenceByName = keyword == "REFBYNAME";
						data.isStatic = false;
				} else if (keyword == "DYNAMIC") {
						if (!isPrivate) throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "全局变量不能指定 DYNAMIC").toStdString());
						// C# UserDefinedVariableData：DYNAMIC 与 STATIC 互斥，
						// 且 IsStatic=false —— 进入函数时重新分配（ScopeIn）。
						data.isStatic = false;
						data.isDynamic = true;
				} else if (keyword == "STATIC") {
						data.isStatic = true;
						data.isDynamic = false;
				} else if (keyword == "CHARADATA") {
						data.charaData = true;
				} else if (keyword == "SAVEDATA") {
						data.save = true;
				} else if (keyword == "GLOBAL") {
						data.global = true;
				} else {
						// 非修饰关键字，即为变量名
						data.name = match.captured(1);
						stream.remove(0, match.capturedLength(1));
						break;
				}

				stream.remove(0, match.capturedLength(1));
				stream = stream.trimmed();
		}

		if (data.name.isEmpty()) {
				throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "无效的变量名").toStdString());
		}

		// 2. 解析维数与长度指定 (如: , 10, 20)
		stream = stream.trimmed();
		QList<int> sizeNum;
		bool dimsGiven = false;

		if (stream.startsWith(',')) {
				dimsGiven = true;
				stream.remove(0, 1);

				// 分割维度与初始值部分（顶层 '='，避免 VARSIZE("X=Y",1) 之类误切）
				const int eq = findTopLevelEquals(stream);
				QString dimPart = (eq >= 0) ? stream.left(eq) : stream;

				const QStringList dims = splitTopLevel(dimPart, QLatin1Char(','));
				for (const QString& d : dims) {
						const QString trimmedD = d.trimmed();
						data.lengthExprs.append(trimmedD);
						if (trimmedD.isEmpty()) {
								sizeNum.append(0);
						} else {
								bool ok = false;
								int val = trimmedD.toInt(&ok);
								if (!ok || val <= 0) {
										// 维数可为常数表达式（C# 用 ReduceIntegerTerm 折叠）；此处尚不能求值，
										// 记为 0（未知尺寸）而不视为错误。
										sizeNum.append(0);
								} else {
										sizeNum.append(val);
								}
						}
				}

				// 如果包含 '='，将剩余部分作为初始值留给后续解包
				if (eq >= 0) {
						stream = stream.mid(eq);
				} else {
						stream.clear();
				}
		}

		// 3. 切分初值字段。声明登记在知道所属作用域后归约表达式。
		stream = stream.trimmed();
		if (stream.startsWith('=')) {
				if (data.reference || data.charaData || sizeNum.size() > 1) {
						throw std::runtime_error(QCoreApplication::translate("ParseDiagnostics",
								"REF、CHARADATA 或多维数组不能指定内联初值").toStdString());
				}
				data.initializers = splitTopLevel(stream.mid(1), QLatin1Char(','));
				// ReduceArguments consumes a final separator before seeing EOL.
				if (data.initializers.size() > 1 && data.initializers.last().trimmed().isEmpty())
						data.initializers.removeLast();
				for (QString& value : data.initializers) {
						value = value.trimmed();
						if (value.isEmpty()) {
								throw std::runtime_error(QCoreApplication::translate("ParseDiagnostics",
										"数组初值不能省略").toStdString());
						}
				}
		} else if (data.isConst) {
				throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "CONST 变量必须赋予初始值").toStdString());
		}

		if (!dimsGiven && !data.initializers.isEmpty()) sizeNum.append(data.initializers.size());
		if (sizeNum.isEmpty()) sizeNum.append(1);

		data.dimension = sizeNum.size();
		data.lengths = sizeNum;

		if (data.isConst && (data.reference || data.isDynamic)) {
				throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "CONST与REF/DYNAMIC冲突").toStdString());
		}
		if (!stream.isEmpty() && !stream.startsWith('=')) {
				throw std::runtime_error(QCoreApplication::translate("ParseDiagnostics", "变量声明格式错误").toStdString());
		}
		if (data.dimension > 3) {
				throw std::runtime_error(QCoreApplication::translate("ExecutionWarnings", "不支持 4 维以上的数组").toStdString());
		}

		return data;
}