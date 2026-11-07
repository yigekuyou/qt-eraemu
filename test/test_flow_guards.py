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
    guards, cases = g.flow_guards(lines, 0, len(lines) - 1)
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
