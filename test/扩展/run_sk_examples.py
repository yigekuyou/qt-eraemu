#!/usr/bin/env python3
"""逐段原样执行 sk_examples 的文档示例，把「跑不了」变成结构化缺口表。

和 gen_ext_examples.py（已撤销的那版）的做法相反：这里**不动示例一个字节**。
每段 sk_examples/*.erb 原样作为一次性游戏里唯一的 ERB 装载，跑一遍，记录引擎
真实反应：

    OK             跑完无错
    NO_TERMINATOR  身体跑通，只是原文没写 QUIT/RETURN，掉出脚本（原文是片段）
    HALT           跑到 HALT 结束
    WAIT           停在等待输入（INPUT / WAIT 类）
    LOAD_ERROR     装载期就废了（parse error），运行期没机会跑
    RUNTIME_ERROR  跑起来后在某个文件:行:列 出错
    TIMEOUT        30 秒没结束（重启循环 / 死等）

产物两份：

  test/data/扩展/sk_examples_status.tsv       一段一行：状态 / 首个出错位置 / 分类 / 缺的名字
  test/data/扩展/sk_examples_diagnostics.tsv  一条诊断一行：级别 / 行 / 列 / 原文

第二份是「诊断一对一复现」的基线：每条 parse error、parse warn、parse info、era.error
都在表里占一行，重跑时按 (级别, 行, 列, 原文) 逐条比对 —— 少一条是修复，多一条是
回归，改了字句也是回归。缺口在表里，不在注释里。

    python3 test/扩展/run_sk_examples.py            # 重跑并写表
    python3 test/扩展/run_sk_examples.py --check    # 重跑并与表比对，行为变了就红
    python3 test/扩展/run_sk_examples.py --filter MAP   # 只跑名字含 MAP 的段
    python3 test/扩展/run_sk_examples.py -v         # 附上每段的诊断原文

没有 --cli 时依次找 build-debug/src/eraengine/test_cli、
build/src/eraengine/test_cli、build-debug/gcc-release/src/eraengine/test_cli。
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
EXAMPLES = HERE / "sk_examples"
DOCS_TSV = HERE / "sk_docs.tsv"
REPORT = ROOT / "test/data/扩展/sk_examples_status.tsv"
INVENTORY = ROOT / "test/data/扩展/sk_examples_diagnostics.tsv"
UNSTABLE_TSV = ROOT / "test/data/扩展/sk_examples_unstable.tsv"
CSV_SRC = ROOT / "test/example_ext/CSV"

CLI_CANDIDATES = (
    "build-debug/src/eraengine/test_cli",
    "build/src/eraengine/test_cli",
    "build-debug/gcc-release/src/eraengine/test_cli",
)

COLUMNS = ("example", "doc", "lines", "status", "file_line", "cause", "missing", "warns", "detail")
DIAG_COLUMNS = ("example", "seq", "level", "line", "col", "message")

RE_DIAG = re.compile(r"^\[(parse error|parse warn|parse info|era\.error)\]\s+(.+):(\d+):(\d+):\s*(.*)$")
RE_ENGINE_ERROR = re.compile(r"^\[EraEngine\]\s*执行错误:\s*(.*)$")
RE_STATE_ERROR = re.compile(r"^\[状态机错误\]\s*(.*)$")
RE_MISSING = (
    re.compile(r'无法解析的标识符"([^"]+)"'),
    re.compile(r'未识别的(?:命令|标识符|函数|指令)[「"]?([A-Za-z_][A-Za-z0-9_]*)'),
    re.compile(r"变量\s*([^\s的]+)\s*未声明"),
)


def find_cli(explicit: str | None) -> Path:
    if explicit:
        path = Path(explicit)
        if not path.is_file():
            sys.exit(f"[FAIL] 找不到 test_cli：{path}")
        return path
    for candidate in CLI_CANDIDATES:
        path = ROOT / candidate
        if path.is_file():
            return path
    sys.exit("[FAIL] 找不到 test_cli；用 --cli 指定，或先 cmake --build build-debug")


def load_docs() -> dict[str, str]:
    """example 文件名 -> 文档页（sk_docs.tsv 的 page 列）。"""
    pages: dict[str, str] = {}
    for line in DOCS_TSV.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        cells = line.split("\t")
        if len(cells) < 8:
            continue
        example = cells[7]
        if example:
            pages[Path(example).name] = cells[1]
    return pages


def classify(message: str) -> str:
    """把诊断消息归到补引擎时可操作的类别。"""
    if "意外的脚本终结点" in message:
        return "示例未自终止"
    if "无法解析的标识符" in message:
        return "未识别标识符"
    if "未定义的函数" in message:
        return "未实现的函数"
    if "找不到函数" in message:
        return "系统事件缺函数"
    if "未声明的变量名" in message:
        return "缺全局变量"
    if "实参" in message:
        return "实参语义"
    if "已被用作" in message:
        return "保留字冲突"
    if "需要" in message and "选项" in message:
        return "参数选项"
    if "找不到与" in message:
        return "块不配对"
    if "SIF" in message:
        return "SIF 次行"
    if "声明被忽略" in message or "# 行" in message:
        return "# 声明位置"
    if "Cannot read" in message or "读取" in message:
        return "缺输入文件"
    if "未识别" in message:
        return "未识别名字"
    return "其他"


def missing_names(messages: list[str]) -> list[str]:
    names: list[str] = []
    for message in messages:
        for pattern in RE_MISSING:
            for name in pattern.findall(message):
                if name not in names:
                    names.append(name)
    return names


def run_one(cli: Path, source: Path, game: Path, timeout: float) -> dict[str, object]:
    erb = game / "ERB"
    erb.mkdir(parents=True, exist_ok=True)
    shutil.copytree(CSV_SRC, game / "CSV", dirs_exist_ok=True)
    target = erb / f"{source.stem}.ERB"
    shutil.copyfile(source, target)  # 原样，不做任何改写
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    try:
        proc = subprocess.run(
            [str(cli), str(game), "--script", "0"],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, timeout=timeout, env=env,
        )
        output, timed_out = proc.stdout, False
    except subprocess.TimeoutExpired as expired:
        output = (expired.stdout or "").decode("utf-8", "replace") if isinstance(expired.stdout, bytes) else (expired.stdout or "")
        timed_out = True

    diags: list[tuple[str, int, int, str]] = []   # 级别 / 行 / 列 / 原文（含 parse warn）
    runtime: list[str] = []
    warnings = 0
    output = output.replace(str(game) + os.sep, "")   # 临时目录不定，抹掉才可比对
    output = output.replace(str(game), ".")
    for line in output.splitlines():
        text = line.strip()
        match = RE_DIAG.match(text)
        if match:
            level, _path, row, col, message = match.groups()
            if level == "parse warn":
                warnings += 1
            diags.append((level, int(row), int(col), message))
            continue
        match = RE_ENGINE_ERROR.match(text) or RE_STATE_ERROR.match(text)
        if match and match.group(1) not in runtime:
            runtime.append(match.group(1))

    errors = [d for d in diags if d[0] in ("parse error", "era.error")]
    failed = "执行出错" in output
    terminator = "意外的脚本终结点"
    hard = [message for message in runtime if terminator not in message]
    first = errors[0] if errors else None
    if timed_out:
        status = "TIMEOUT"
    elif first or hard:
        # 有定位诊断或明确的运行期错误；「执行出错」区分「跑到那一行才错」与「装载期就废」
        status = "RUNTIME_ERROR" if (failed or hard) else "LOAD_ERROR"
    elif any(terminator in message for message in runtime):
        status = "NO_TERMINATOR"   # 身体跑通了，只是原文没写 QUIT，掉出了脚本
    elif failed:
        status = "RUNTIME_ERROR"   # 有错但引擎没给消息（渲染/状态机层）
    elif "脚本结束（Halt）" in output:
        status = "HALT"
    elif "等待输入" in output:
        status = "WAIT"
    else:
        status = "OK"

    message = first[3] if first else (hard[0] if hard else "")
    note = f"（装载告警 {warnings} 行被丢弃）" if warnings else ""
    return {
        "status": status,
        "file_line": f"{first[1]}:{first[2]}" if first else "",
        "cause": "示例未自终止" if status == "NO_TERMINATOR" else (classify(message) if message else ""),
        "missing": ",".join(missing_names([e[3] for e in errors] + runtime)),
        "detail": (message + note) if message else note.strip(),
        "warnings": warnings,
        "errors": len(errors),
        "diagnostics": diags,
    }


def load_unstable() -> dict[str, str]:
    """引擎自身不确定的段：诊断随运行变化，无法纳入一对一清单，单独登记。"""
    if not UNSTABLE_TSV.is_file():
        return {}
    out: dict[str, str] = {}
    for line in UNSTABLE_TSV.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        cells = line.split("\t")
        if len(cells) >= 2:
            out[cells[0]] = cells[1]
    return out


def build_report(cli: Path, timeout: float, filt: str | None, repeat: int):
    """逐段跑 repeat 次；同一段两次结果不同 = 引擎自身不确定，单独标 UNSTABLE。"""
    pages = load_docs()
    known_unstable = load_unstable()
    sources = sorted(EXAMPLES.glob("*.erb"))
    if filt:
        sources = [s for s in sources if filt.lower() in s.stem.lower()]
    rows: list[dict[str, str]] = []
    diags: list[dict[str, str]] = []
    unstable: list[str] = []
    for index, source in enumerate(sources, 1):
        if source.stem in known_unstable:
            rows.append({
                "example": source.stem, "doc": pages.get(source.name, ""),
                "lines": str(len(source.read_text(encoding="utf-8").splitlines())),
                "status": "UNSTABLE", "file_line": "", "cause": "引擎不确定",
                "missing": "", "warns": "", "detail": known_unstable[source.stem],
            })
            print(f"[{index:3}/{len(sources)}] {source.stem:<28} UNSTABLE      （登记：{known_unstable[source.stem]}）", flush=True)
            continue
        runs = []
        for _ in range(repeat):
            with tempfile.TemporaryDirectory(prefix="emuera-sk-") as tmp:
                runs.append(run_one(cli, source, Path(tmp), timeout))
        signatures = {(str(r["status"]), tuple(r["diagnostics"])) for r in runs}
        result = runs[0]
        lines = len(source.read_text(encoding="utf-8").splitlines())
        if len(signatures) > 1:
            status = "UNSTABLE"
            variants = sorted({f"{r['status']}" for r in runs})
            detail = f"{repeat} 次运行 {len(signatures)} 种反应：{'/'.join(variants)}"
            cause = "引擎不确定"
            file_line = ""
            missing = ""
            warns = str(max(int(r["warnings"]) for r in runs))
            unstable.append(source.stem)
        else:
            status = str(result["status"])
            detail = str(result["detail"])
            cause = str(result["cause"])
            file_line = str(result["file_line"])
            missing = str(result["missing"])
            warns = str(result["warnings"])
            for seq, (level, row_no, col, message) in enumerate(result["diagnostics"], 1):
                diags.append({
                    "example": source.stem, "seq": str(seq), "level": level,
                    "line": str(row_no), "col": str(col), "message": message.replace("\t", " "),
                })
        row = {
            "example": source.stem,
            "doc": pages.get(source.name, ""),
            "lines": str(lines),
            "status": status,
            "file_line": file_line,
            "cause": cause,
            "missing": missing,
            "warns": warns,
            "detail": detail,
        }
        rows.append(row)
        print(f"[{index:3}/{len(sources)}] {row['example']:<28} {row['status']:<13} "
              f"{row['file_line']:<9} {row['cause']:<12} {row['missing'][:40]}", flush=True)
    fresh = [name for name in unstable if name not in known_unstable]
    if fresh:
        print(f"\n[!] 新发现 {len(fresh)} 段多次运行结果不同（引擎不确定，未纳入一对一清单）：")
        print("    " + ", ".join(fresh))
        print(f"    确认后写进 {UNSTABLE_TSV.relative_to(ROOT)}（example<TAB>观察到的反应）")
    return rows, diags


def render_diagnostics(diags: list[dict[str, str]]) -> str:
    out = [
        "# 由 run_sk_examples.py 逐段原样执行 sk_examples 得到（不要手改）：",
        "#   python3 test/扩展/run_sk_examples.py --check   # 一条一条复现并核对",
        "# 列：example / seq / level / line / col / message",
        "#   level: parse error | parse warn | parse info | era.error",
        "#   行/列是示例文件里的原位置（示例原样复制，不改写，所以可直接对回原文）",
        "\t".join(DIAG_COLUMNS),
    ]
    for row in diags:
        out.append("\t".join(row[column] for column in DIAG_COLUMNS))
    return "\n".join(out) + "\n"


def render(rows: list[dict[str, str]]) -> str:
    out = [
        "# 由 run_sk_examples.py 逐段原样执行 sk_examples 得到（不要手改）：",
        "#   python3 test/扩展/run_sk_examples.py          # 重跑并写表",
        "#   python3 test/扩展/run_sk_examples.py --check  # 只核对",
        "# 列：example / doc / lines / status / file_line / cause / missing / detail",
        "#   status: OK | NO_TERMINATOR | HALT | WAIT | LOAD_ERROR | RUNTIME_ERROR | TIMEOUT",
        "#   NO_TERMINATOR = 示例身体跑通，只是原文没写 QUIT，掉出了脚本（语料属性，不是引擎缺口）",
        "#   warns = 装载告警行数（该行被引擎丢弃，语义静默丢失）",
        "\t".join(COLUMNS),
    ]
    for row in rows:
        out.append("\t".join(row[column].replace("\t", " ") for column in COLUMNS))
    return "\n".join(out) + "\n"


def summarize(rows: list[dict[str, str]]) -> None:
    total = len(rows)
    print()
    print(f"== 共 {total} 段 ==")
    by_status: dict[str, int] = {}
    for row in rows:
        by_status[row["status"]] = by_status.get(row["status"], 0) + 1
    for status, count in sorted(by_status.items(), key=lambda kv: -kv[1]):
        print(f"  {status:<13} {count:>3}")
    gaps: dict[str, int] = {}
    quiet = 0
    for row in rows:
        if row["status"] in ("OK", "HALT"):
            continue
        if row["status"] == "NO_TERMINATOR":
            quiet += 1
            continue
        gaps[row["cause"] or row["status"]] = gaps.get(row["cause"] or row["status"], 0) + 1
    if quiet:
        print(f"  （其中 {quiet} 段身体跑通、只是原文缺 QUIT —— 不算引擎缺口）")
    unstable = [row for row in rows if row["status"] == "UNSTABLE"]
    if unstable:
        print(f"== 引擎不确定（同段多次运行结果不同）：{len(unstable)} 段 ==")
        for row in unstable:
            print(f"  {row['example']:<26} {row['detail']}")
    if gaps:
        print("== 缺口分类（要补的）==")
        for cause, count in sorted(gaps.items(), key=lambda kv: -kv[1]):
            print(f"  {cause:<14} {count:>3}")
    noisy = [row for row in rows if row["warns"] not in ("", "0")]
    if noisy:
        print(f"== 有装载告警（静默丢行）的段：{len(noisy)} ==")
        for row in noisy[:12]:
            print(f"  {row['example']:<26} 丢 {row['warns']:>2} 行  {row['detail'][:52]}")
    names: dict[str, int] = {}
    for row in rows:
        for name in filter(None, row["missing"].split(",")):
            names[name] = names.get(name, 0) + 1
    if names:
        print("== 缺掉的名字（按出现段数）==")
        for name, count in sorted(names.items(), key=lambda kv: (-kv[1], kv[0]))[:40]:
            print(f"  {name:<26} {count:>3}")


def main() -> int:
    parser = argparse.ArgumentParser(description="逐段原样执行 sk_examples，产出缺口表")
    parser.add_argument("--check", action="store_true", help="与已入库的表比对，行为变了就红")
    parser.add_argument("--filter", help="只跑名字匹配的段（子串，不区分大小写）")
    parser.add_argument("--cli", help="test_cli 路径（默认自动查找）")
    parser.add_argument("--timeout", type=float, default=30.0, help="单段超时秒数（默认 30）")
    parser.add_argument("--repeat", type=int, default=3, help="每段跑几次来识别不确定行为（默认 3）")
    parser.add_argument("-v", "--verbose", action="store_true", help="逐段打印诊断原文")
    args = parser.parse_args()

    cli = find_cli(args.cli)
    rows, diags = build_report(cli, args.timeout, args.filter, args.repeat)

    if args.verbose:
        print()
        for row in diags:
            print(f"-- {row['example']} {row['line']}:{row['col']} [{row['level']}] {row['message']}")

    summarize(rows)

    text = render(rows)
    inventory = render_diagnostics(diags)
    if args.check:
        missing = [path for path in (REPORT, INVENTORY) if not path.is_file()]
        if missing:
            print(f"[FAIL] 缺少基线 {', '.join(str(p.relative_to(ROOT)) for p in missing)}；先跑一次不带 --check")
            return 1
        bad = False
        if REPORT.read_text(encoding="utf-8") != text:
            old = {line.split("\t")[0]: line for line in REPORT.read_text(encoding="utf-8").splitlines() if "\t" in line}
            new = {row["example"]: "\t".join(row[c] for c in COLUMNS) for row in rows}
            print("[FAIL] 状态表与实测不一致：")
            for name in sorted(set(old) | set(new)):
                if old.get(name) == new.get(name):
                    continue
                was = old.get(name, "(无)").split("\t")
                now = new.get(name, "(无)").split("\t")
                if len(was) >= 5 and len(now) >= 5:
                    print(f"  {name}: {was[3]} {was[4]} -> {now[3]} {now[4]}")
                else:
                    print(f"  {name}: 行增删")
            bad = True
        if INVENTORY.read_text(encoding="utf-8") != inventory:
            def group(text: str) -> dict[str, set[str]]:
                out: dict[str, set[str]] = {}
                for line in text.splitlines():
                    if "\t" not in line or line.startswith("#"):
                        continue
                    cells = line.split("\t")
                    out.setdefault(cells[0], set()).add("\t".join(cells[2:]))
                return out
            old_d, new_d = group(INVENTORY.read_text(encoding="utf-8")), group(inventory)
            print("[FAIL] 诊断没有一对一复现（少=修复，多=回归，字句变了=漂移）：")
            for name in sorted(set(old_d) | set(new_d)):
                if old_d.get(name) == new_d.get(name):
                    continue
                for line in sorted(old_d.get(name, set()) - new_d.get(name, set())):
                    print(f"  {name} 消失: {line}")
                for line in sorted(new_d.get(name, set()) - old_d.get(name, set())):
                    print(f"  {name} 新增: {line}")
            bad = True
        if bad:
            print("确认是有意改动就重跑一次不带 --check 更新基线。")
            return 1
        print(f"[PASS] {len(diags)} 条诊断逐条复现；{len(rows)} 段状态与基线一致")
        return 0

    REPORT.parent.mkdir(parents=True, exist_ok=True)
    REPORT.write_text(text, encoding="utf-8")
    INVENTORY.write_text(inventory, encoding="utf-8")
    print(f"\n已写入 {REPORT.relative_to(ROOT)}、{INVENTORY.relative_to(ROOT)}（{len(diags)} 条诊断）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
