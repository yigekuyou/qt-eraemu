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
#include "ast/syntax/strform_parser.h"
#include <QRegularExpression>
#include <stdexcept>
#include <QCoreApplication>

namespace {

// Keep the last field even when empty so the declaration can distinguish
// a trailing separator from an omitted value in the middle.
QStringList splitTopLevel(const QString& text, QChar separator) {
		QStringList parts;
		int start = 0;
		while (true) {
				const int end = StrFormParser::findTopLevel(text, separator, start, -1);
				if (end < 0) break;
				parts.append(text.mid(start, end - start));
				start = end + 1;
		}
		parts.append(text.mid(start));
		return parts;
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
				const int eq = StrFormParser::findTopLevel(stream, '=', 0, -1);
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
		// C# UserDefinedVariableData.Create 在填 Lengths 之前就对 REF 早退
		// （`ret.Lengths = new int[sizeNum.Count]; if (ret.Reference) return ret;`），
		// 于是参照型的 Lengths 全是 0 —— 语义是「REF 没有自己的数组」：
		// ReferenceToken.GetLength() 返回的是**参照对象**的长度，长度只来自实参。
		// 若这里留 1（「长度省略就是标量」的普通变量规则），装载期几何的读者
		// 会把形参当成 1 元素数组：`#DIM REF X` 后 `X = a, b` 的连续赋值被误判
		// 越界（eraMegaten SET_MASTER_DATA.ERB:1718 的 PERSONA_ALI）。
		if (data.reference) data.lengths.fill(0);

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