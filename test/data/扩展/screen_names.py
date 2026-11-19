#!/usr/bin/env python3
"""用 test_cli 筛查 eraTW 蛇版命令：解析期「未识别的指令」+ 运行期表现。

用法: python3 screen_names.py --cli ./build/src/eraengine/test_cli --example test/example
输出 TSV: 名字 形态 结论 证据
"""
import argparse
import pathlib
import re
import shutil
import subprocess
import sys

NAMES = {
    # 蛇版自述新增（A）
    "HTML_PRINTC": "cmd", "HTML_PRINTLC": "cmd", "SQL_ESCAPE": "cmd",
    "SQL_P_EXECUTE_NONQUERY": "cmd", "SQL_P_EXECUTE_SCALAR_LONG": "expr",
    "SQL_P_EXECUTE_SCALAR_STRING": "expr", "SQL_P_EXECUTE_READER": "expr",
    "MAP_VALUES": "expr", "MAP_MERGE": "expr", "MAP_REMOVEIF": "expr",
    "MAP_FINDKEY": "expr", "MAP_TOSTRING": "expr", "MAP_FROMSTRING": "expr",
    "SET_TEXT_DRAWING_MODE": "cmd", "GET_TEXT_DRAWING_MODE": "expr",
    "SET_SKIA_QUALITY": "cmd", "GET_SKIA_QUALITY": "expr",
    "STRICT_FONT_FALLBACK": "cmd", "SETIMAGELAYER": "cmd", "SETIMAGELAYERL": "cmd",
    # 基线外·来源未定（B）
    "SQL_EXECUTE_NONQUERY": "cmd", "SQL_CONNECT": "cmd", "SQL_READER_CLOSE": "cmd",
    "SQL_EXECUTE_SCALAR_LONG": "expr", "SQL_EXECUTE_SCALAR_STRING": "expr",
    "SQL_EXECUTE_READER": "expr", "SQL_READER_GET_LONG": "expr",
    "SQL_READER_GET_STRING": "expr", "SQL_READER_READ": "expr",
    "SQL_READER_ISNULL": "expr", "TINPUTSNF": "cmd", "TRYCALLSTR": "cmd",
    "GETSOUNDORBGMINFO": "expr", "GETANIMETIMER": "expr", "ROUND": "expr",
    "UNCHECKED_ADD": "expr", "UNCHECKED_MUL": "expr", "GETPLATFORM": "expr",
    # 设计稿、未实装（D）
    "TYPING_PRINT": "cmd", "FADE_PRINT": "cmd", "LAYER_FADE": "cmd",
    "LAYER_BLINDS": "cmd", "SCREEN_FLASH": "cmd", "SCREEN_QUAKE": "cmd",
    "BGCOLOR_FADE": "cmd",
    # 对照：基线里确实存在的名字，验证筛查方法本身
    "PRINTL": "cmd", "MAP_GET": "expr", "DT_CELL_GET": "expr",
}

LINE_CMD = "{n} 0, 0"
LINE_EXPR = "L_PROBE = {n}(0, 0)"


def run_one(cli, workdir, name, kind):
    erb = workdir / "ERB" / "MAIN.ERB"
    body = LINE_CMD if kind == "cmd" else LINE_EXPR
    erb.write_text(
        '@SYSTEM_TITLE\n'
        '#DIM L_PROBE\n'
        'PRINTL "PROBE:BEGIN"\n'
        f'{body.format(n=name)}\n'
        'PRINTL "PROBE:OK"\n'
        'QUIT\n', encoding="utf-8")
    env = {"QT_QPA_PLATFORM": "offscreen", "PATH": "/usr/bin:/bin"}
    p = subprocess.run([cli, str(workdir), "--frames", "0", "--no-stderr-debug"],
                       capture_output=True, text=True, env={**env}, timeout=60)
    out = p.stdout + p.stderr
    if re.search(rf"未识别的指令: {re.escape(name)}\b", out):
        return "未识别", first(out, rf"未识别的指令: {re.escape(name)}.*")
    if re.search(rf"未定义的函数 {re.escape(name)}\b", out):
        return "未识别", first(out, rf"未定义的函数 {re.escape(name)}\b")
    if re.search(rf'"\[未完成\]" "指令" "{re.escape(name)}"', out):
        return "已登记·运行期忽略", first(out, rf'"\[未完成\]".*{re.escape(name)}.*')
    if "PROBE:OK" in out:
        return "执行通过", ""
    if "PROBE:BEGIN" in out:
        return "识别·运行期报错", first(out, r"(错误|エラー|error|未实现|忽略).*")
    return "识别·未执行", ""


def first(text, pat):
    for line in text.splitlines():
        if re.search(pat, line):
            return line.strip()[:160]
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default="./build/src/eraengine/test_cli")
    ap.add_argument("--example", default="test/example")
    ap.add_argument("--work", default="/tmp/name_probe")
    args = ap.parse_args()

    work = pathlib.Path(args.work)
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    shutil.copytree(pathlib.Path(args.example) / "CSV", work / "CSV")
    (work / "ERB").mkdir()
    cli = str(pathlib.Path(args.cli).resolve())

    print("名字\t形态\t结论\t证据")
    for name, kind in NAMES.items():
        verdict, why = run_one(cli, work, name, kind)
        print(f"{name}\t{kind}\t{verdict}\t{why}")


if __name__ == "__main__":
    sys.exit(main())