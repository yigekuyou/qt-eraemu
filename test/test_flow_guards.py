#!/usr/bin/env python3
"""Regression tests for the control-flow guard scanner in gen_doc_sections.py.

Each case is a small C# snippet shaped like the real sources that produced
wrong conditions: brace-less if/else, loops inside branches, lambda bodies,
and conditions mixing || with &&.
"""
from __future__ import annotations

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import gen_doc_sections as g  # noqa: E402

CASES = []


def case(name):
    def register(function):
        CASES.append((name, function))
        return function
    return register


def guards_for(lines: list[str]):
    guards, cases, _switch_reports, _if_reports = g.flow_guards(lines, 0, len(lines) - 1)
    returns = {number + 1: guards.get(number) for number, line in enumerate(lines) if "return " in line}
    return returns, cases


@case("无花括号 if/else 各自保留条件")
def brace_less_if_else():
    lines = ["if (len >= 0)", "    return 1;", "else", "    return -1;", "return 0;"]
    returns, _ = guards_for(lines)
    assert returns[2] == "len >= 0", returns
    assert returns[4] == "!(len >= 0)", returns
    assert returns[5] is None, returns


@case("分支内的循环不会弹出外层 if，else 仍取否定")
def loop_inside_branch():
    lines = ["if (x)", "{", "    for (int i = 0; i < n; i++)", "    {", "        y += i;", "    }",
             "    return 1;", "}", "else", "{", "    return 2;", "}", "return 0;"]
    returns, _ = guards_for(lines)
    assert returns[7] == "x", returns
    assert returns[11] == "!(x)", returns
    assert returns[13] is None, returns


@case("单行 lambda 的 return 不算本函数返回")
def lambda_body():
    lines = ["if (flag)", "{", "    list.Sort((a, b) => { return a.Key; });", "    return 1;", "}",
             "return 0;"]
    returns, _ = guards_for(lines)
    assert returns[3] == "lambda", returns
    assert returns[4] == "flag", returns
    assert returns[6] is None, returns


@case("|| 与 && 组合时加括号")
def grouping():
    lines = ["if (a || b)", "{", "    if (c)", "        return 1;", "}"]
    returns, _ = guards_for(lines)
    assert returns[4] == "(a || b) && c", returns


@case("switch 的 case 生成本注册分支条件")
def switch_cases():
    lines = ["switch (Name)", "{", '    case "WIDTH":', "        return 1;",
             '    case "HEIGHT":', "        return 2;", "}", "return 0;"]
    returns, cases = guards_for(lines)
    assert cases == ["WIDTH", "HEIGHT"], cases
    assert returns[4] == 'switch(Name) == "WIDTH"', returns
    assert returns[6] == 'switch(Name) == "HEIGHT"', returns
    assert returns[8] is None, returns


@case("嵌套 if 的 else 只否定紧邻 if")
def nested_else():
    lines = ["if (outer)", "{", "    if (inner)", "        return 1;", "    else", "        return 2;",
             "}", "return 0;"]
    returns, _ = guards_for(lines)
    assert returns[4] == "outer && inner", returns
    assert returns[6] == "outer && !(inner)", returns
    assert returns[8] is None, returns


@case("多行 lambda 体内的 return 不属本函数")
def multiline_lambda():
    lines = ["if (flag)", "{", "    return items.Select(x =>", "    {",
             "        return x + 1;", "    });", "}", "return 0;"]
    returns, _ = guards_for(lines)
    assert returns[5] == "lambda", returns
    assert returns[8] is None, returns
    outer = g.return_expression(lines, 2, len(lines) - 1)
    assert outer == "items.Select(x => { … })", outer


@case("无括号 if 后的 break 不污染后续条件")
def break_ends_branch():
    lines = ["if (stop)", "    break;", "if (bad)", "    return 0;", "return 1;"]
    returns, _ = guards_for(lines)
    assert returns[4] == "bad", returns
    assert returns[5] is None, returns


@case("单行 case 分支带自己的标签条件")
def inline_case_label():
    lines = ["switch (op)", "{", "    case Operation.Case:", "        return -1;",
             "    case Operation.Check: { return contains ? 1 : 0; }",
             "    default:", "        return 0;", "}"]
    returns, _ = guards_for(lines)
    assert returns[4] == 'switch(op) == "Operation.Case"', returns
    assert returns[5] == 'switch(op) == "Operation.Check"', returns
    assert returns[7] == 'switch(op) default', returns


@case("return 语句在同一行块内遇到分号即结束")
def return_stops_at_semicolon():
    lines = ["catch { return \"\"; }", "return ret.Replace(\"\\r\", \"\");"]
    first = g.return_expression(lines, 0, len(lines) - 1)
    assert first == '""', first
    second = g.return_expression(lines, 1, len(lines) - 1)
    assert second == 'ret.Replace("\\r", "")', second


@case("同行 if/return 与 else 保留各自条件")
def inline_if_return():
    lines = ["if (dir == null || !Directory.Exists(dir)) return -1;", "return ret;",
             "if (bad) { return 0; }", "else { return 1; }"]
    guards, _cases, _switches, _ifs = g.flow_guards(lines, 0, len(lines) - 1)
    assert guards[0] == "dir == null || !Directory.Exists(dir)", guards
    assert guards[1] is None, guards
    assert guards[2] == "bad", guards
    assert guards[3] == "!(bad)", guards
    # 同一行的块在 return 后不能被后续语句拼进来
    assert g.return_expression(lines, 0, len(lines) - 1) == "-1"


@case("枚举注册只展示本操作自己的返回（真实源码）")
def enum_registration_isolation():
    def returns_of(name):
        block = g.generated("function", name, "")
        line = next(item for item in block.splitlines() if item.startswith("- 正常返回："))
        return line

    create = returns_of("DT_CREATE")
    assert "Operation." not in create, create          # Create 不在 switch 里，走 switch 之后的代码
    assert "`1`" in create, create

    exist = returns_of("DT_EXIST")
    assert 'switch(op) == "Operation.Check"' in exist, exist
    assert "Operation.Clear" not in exist and "Operation.Release" not in exist, exist

    clear = returns_of("DT_CLEAR")
    assert 'switch(op) == "Operation.Clear"' in clear, clear
    assert "Operation.Check" not in clear, clear

    names = returns_of("DT_COLUMN_NAMES")
    assert "dt.Columns.Count" in names, names
    assert "Operation.Remove" not in names and "contains" not in names, names


@case("同行 if 的抛错条件不再丢失（真实源码）")
def inline_throw_condition():
    lines = ["if (Config.TextDrawingMode == TextDrawingMode.WINAPI)",
             "    throw new CodeEE(\"x\");", "return 1;"]
    guards, _cases, _switches, _ifs = g.flow_guards(lines, 0, len(lines) - 1)
    assert guards[1] == "Config.TextDrawingMode == TextDrawingMode.WINAPI", guards


@case("同类共享实现按注册实参选定 ReturnType 与求值入口（真实源码）")
def registered_return_type_isolation():
    expectations = {
        "GETCONFIG": ("long", "GetIntValue", "GetStrValue"),
        "GETCONFIGS": ("string", "GetStrValue", "GetIntValue"),
        "DT_CELL_GET": ("long", "GetIntValue", "GetStrValue"),
        "DT_CELL_GETS": ("string", "GetStrValue", "GetIntValue"),
        "DT_CELL_ISNULL": ("long", "GetIntValue", "GetStrValue"),
    }
    for name, (expected_type, entry, sibling) in expectations.items():
        block = g.generated("function", name, "")
        lines = block.splitlines()
        type_line = next(item for item in lines if item.startswith("- 返回 C# 类型"))
        entry_line = next(item for item in lines if item.startswith("- 求值实现"))
        returns = next(item for item in lines if item.startswith("- 正常返回"))
        assert f"`{expected_type}`" in type_line, (name, type_line)
        assert entry in entry_line, (name, entry_line)
        assert sibling not in entry_line, (name, entry_line)
        assert "另有" not in returns, (name, returns)
    gets = g.generated("function", "DT_CELL_GETS", "")
    returns = next(item for item in gets.splitlines() if item.startswith("- 正常返回"))
    assert "Convert.ToInt64" not in returns and "(string)v" in returns, returns


@case("命令扫描覆盖 RESULT_ARRAY / RESULTS_ARRAY 显式下标（真实源码）")
def result_array_writes():
    input_block = g.generated("command", "INPUT", "")
    assert "- RESULT:1：发现显式写入" in input_block, input_block
    assert "RESULT_ARRAY[1] = arg.Def.GetIntValue(exm);" in input_block, input_block
    assert "Instraction.Child.cs:855" in input_block, input_block

    inputs_block = g.generated("command", "INPUTS", "")
    assert "- RESULTS:1：发现显式写入" in inputs_block, inputs_block
    assert "RESULTS_ARRAY[1] = arg.Def.GetStrValue(exm);" in inputs_block, inputs_block
    assert "Instraction.Child.cs:910" in inputs_block, inputs_block
    # 字符串写入不能算成整数 RESULT:1，反之亦然
    assert "- RESULT:1：未定位到明确写入" in inputs_block, inputs_block
    assert "- RESULTS:1：未定位到明确写入" in input_block, input_block


@case("下标0的结果写入按整数 RESULT 与字符串 RESULTS 分开（真实源码）")
def result_zero_split():
    inputs_block = g.generated("command", "INPUTS", "")
    assert "- RESULTS:0 类型：str" in inputs_block, inputs_block
    assert "RESULTS = arg.Def.GetStrValue(exm);" in inputs_block, inputs_block
    assert "- RESULT:0 类型" not in inputs_block, inputs_block   # 字符串写入不能算成整型 RESULT:0

    input_block = g.generated("command", "INPUT", "")
    assert "- RESULT:0 类型：int/long" in input_block, input_block
    assert "- RESULTS:0 类型" not in input_block, input_block


@case("无条件 throw 之后的写入标注为不可达（真实源码）")
def unreachable_after_throw():
    ref_block = g.generated("command", "REF", "")
    assert "执行入口" in ref_block and "Instraction.Child.cs:2048" in ref_block, ref_block
    assert "throw new NotImplCodeEE();" in ref_block, ref_block
    # 死代码不得并入当前结果契约
    assert "- RESULT:0：源码未显式写 RESULT" in ref_block, ref_block
    for line in ("2079", "2084", "2102", "2107"):
        assert f"不可达证据（历史实现" in ref_block, ref_block
        assert f"Instraction.Child.cs:{line}" in ref_block, ref_block

    # 条件分支里的 throw 不算无条件终止
    binput_block = g.generated("command", "BINPUT", "")
    assert "执行入口" not in binput_block, binput_block
    assert "- RESULT:0 类型：int/long" in binput_block, binput_block


def main() -> int:
    failed = 0
    for name, function in CASES:
        try:
            function()
            print(f"[PASS] {name}")
        except AssertionError as error:
            failed += 1
            print(f"[FAIL] {name}: {error}")
    print(f"{len(CASES) - failed}/{len(CASES)} 通过")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
