#!/usr/bin/env python3
"""运行 example_ext 的可执行扩展场景。

六道闸门：

1. 清单一致性（静态，`--check-groups` 只跑这一道）：`example_ext_groups.tsv` 是
   唯一事实来源 —— 编号 ERB 文件集合、MAIN.ERB 菜单行、直接分派、每个场景
   恰好一个同号入口，四项都要与注册表逐项对上（口径同 test_unified 对
   `test/example` 的 `--check-groups`）。
2. 场景：`--script 0` 顺序跑完注册表里的全部场景，要求每个场景都打出
   「★ 全部断言通过」；场景 6 由 `test/扩展/ext_calls.tsv` 生成，
   `ext_commands.tsv` 只作资料。
3. 装载诊断一对一复现：`load_diagnostics.tsv` 逐条钉住本目录装载期报出的
   每一条 `[parse error]` / `[parse warn]` / `[parse info]`（夹具都在场景 15 的 ERB 里，按源码或 Qt 兼容提示分类）。少一条=修复（删行并同步
   test/data/扩展/场景缺口_15_LOAD_DIAGNOSTICS.tsv），
   多一条=回归，改字句=漂移。`--bless-load-diagnostics` 按实跑重写本表（新行记 UNREVIEWED）。
4. 文档示例一对一复现：`test/扩展/run_sk_examples.py --check` —— sk_examples 的
   195 段原样装载，每条 parse error / parse warn / parse info / era.error 都要与基线逐条对上
   （少一条是修复、多一条是回归、改了字句是漂移）。`--no-doc-gate` 只跳过此步骤。
5. 运行期错误一对一复现：`runtime_errors.tsv` 逐条现建一次性最小游戏目录，
   实跑「执行到该行才发生」的 `[era.error]`（如未连接的 `SQL_EXECUTE_*`）——
   断言探针跑到了、结束行没跑到（= 中止当前脚本）、消息与基线逐字对上。
   这类语句在独立进程中运行。
6. 隔离契约：场景 12 的输入与控制流、场景 13 的角色数据、场景 15 的 ERB/ERH 声明处置。

用法：
    python3 test/example_ext/check_ext_commands.py \
        --cli build/src/eraengine/test_cli [--game test/example_ext] \
        [--check-groups] [--check-load-diagnostics] [--bless-load-diagnostics] \
        [--check-runtime-errors] [--no-doc-gate]
"""
import argparse
import collections
import os
import re
import shutil
import subprocess
import sys
import tempfile


GROUPS = "example_ext_groups.tsv"


def load_registry(here):
    """读 example_ext_groups.tsv：编号必须 1..N 连续。"""
    path = os.path.join(here, GROUPS)
    if not os.path.exists(path):
        return None, "缺少 %s" % GROUPS
    scenes = []
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            cols = line.split("\t")
            if len(cols) != 3:
                return None, "注册表行格式应为 编号\\t名称\\t文件：%s" % line
            scenes.append((int(cols[0]), cols[1], cols[2]))
    if not scenes:
        return None, "注册表为空"
    for index, (number, _, _) in enumerate(scenes, 1):
        if number != index:
            return None, "场景编号必须是 1..N 连续：%s" % number
    return scenes, None


def check_groups(here, scenes):
    """静态一致性：文件集合 / MAIN 菜单 / 直接分派 / 唯一入口。

    与 test_unified 对 test/example 的 --check-groups 同口径。返回问题列表。
    """
    erb = os.path.join(here, "ERB")
    problems = []

    # 1. 编号 ERB 文件集合 == 注册表
    actual = sorted(name for name in os.listdir(erb)
                    if name.endswith(".ERB") and re.match(r"^\d+_", name))
    expected = sorted(scene[2] for scene in scenes)
    if actual != expected:
        problems.append("编号 ERB 文件必须恰好是注册表的 %d 个场景文件（多=%s 少=%s）"
                        % (len(scenes),
                           [n for n in actual if n not in expected],
                           [n for n in expected if n not in actual]))

    main_path = os.path.join(erb, "MAIN.ERB")
    if not os.path.exists(main_path):
        problems.append("无法读取 ERB/MAIN.ERB")
        return problems
    with open(main_path, encoding="utf-8") as handle:
        main = handle.read().lstrip("\ufeff")

    # 2. 菜单行与注册表一致
    menu = [(int(number), name)
            for number, name in re.findall(r"^PRINTL  \[(\d+)\] (.+)$", main, re.M)
            if int(number)]
    if len(menu) != len(scenes):
        problems.append("MAIN 菜单条目数 %d 与注册表 %d 不一致" % (len(menu), len(scenes)))
    for index, scene in enumerate(scenes):
        if index >= len(menu):
            break
        if menu[index] != (scene[0], scene[1]):
            problems.append("MAIN 菜单与注册表不一致：第 %d 项（%r != %r）"
                            % (index + 1, menu[index], (scene[0], scene[1])))

    # 3. 直接分派：\tCASE n\n\t\tCALL EXAMPLE_EXT_SCENE_nn
    dispatch = re.findall(r"^\tCASE (\d+)\n\t\tCALL (EXAMPLE_EXT_SCENE_\d+)$", main, re.M)
    numbers = []
    for number, call in dispatch:
        want = "EXAMPLE_EXT_SCENE_%02d" % int(number)
        if call != want:
            problems.append("CASE %s 必须直接 CALL %s" % (number, want))
        numbers.append(int(number))
    if numbers != [scene[0] for scene in scenes]:
        problems.append("MAIN 分派与注册表不一致：%s" % numbers)

    # 4. 每个场景文件恰好一个同号入口，且文件名前缀同号
    entries = []
    for number, _, filename in scenes:
        if not filename.startswith("%02d_" % number):
            problems.append("场景 %d 的文件名编号不匹配：%s" % (number, filename))
        path = os.path.join(erb, filename)
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as handle:
            text = handle.read().lstrip("\ufeff")
        entries.extend(re.findall(r"^@(EXAMPLE_EXT_SCENE_\d+)$", text, re.M))
    want_entries = sorted("EXAMPLE_EXT_SCENE_%02d" % scene[0] for scene in scenes)
    if sorted(entries) != want_entries:
        problems.append("每个场景必须恰好有一个同号入口函数")
    return problems


def doc_gate(here, cli):
    """sk_examples 的诊断一对一复现闸门（含 parse warn）。"""
    script = os.path.join(here, os.pardir, "扩展", "run_sk_examples.py")
    if not os.path.exists(script):
        return None
    root = os.path.dirname(os.path.dirname(here))
    return subprocess.run(
        [sys.executable, script, "--check", "--repeat", "1", "--cli", os.path.abspath(cli)],
        capture_output=True, text=True, cwd=root,
    )


def run(cli, game):
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    with tempfile.TemporaryDirectory(prefix="emuera-example-ext-") as directory:
        fixture = os.path.join(directory, "game")
        shutil.copytree(game, fixture, ignore=shutil.ignore_patterns("__pycache__"))
        return subprocess.run(
            [os.path.abspath(cli), fixture, "--script", "0", "--frames", "0",
             "--no-stderr-debug", "--check"],
            capture_output=True, text=True, env=env, timeout=120,
        )


# ---------------------------------------------------------------------------
# 装载诊断闸门：[parse error] / [parse warn] / [parse info] 一对一复现
#
# 场景 15（ERB/15_LOAD_DIAGNOSTICS.ERB）按 emuera.sk.doc 的规定复刻了真实游戏目录
# （/tmp/logs/eratw-sub-modding 409 条装载告警）里出现的每一类诊断，`load_diagnostics.tsv`
# 把「该报哪几条、什么级别、原文是什么」逐条钉住，并给每行标 kind：
#   doc-required    文档规定必须报 —— 消失了就是改坏或文档口径变了
#   severity        文档规定要报，但本移植级别更低（C# 是 CodeEE，这里只 warn）
#   false-positive  文档/蛇版源码规定不该报，本移植多报 —— 消失了说明按源码修好了，
#                   删行即可（ERB/SKIP_BRACES.ERB 这类复现有意不登记，见 SKIP_BRACES.md）
#   undetermined    文档与蛇版源码都没规定的形态 —— 只记录现状，既不当 bug 也不当该报
# 口径同 test/扩展/run_sk_examples.py：少一条=修复、多一条=回归、改字句=漂移。
# ---------------------------------------------------------------------------
LOAD_DIAGS = "load_diagnostics.tsv"
# 只认顶格行：test_cli 还会用两格缩进回显同一批诊断（带原文），那份不算
RE_PARSE_DIAG = re.compile(r"^\[parse (error|warn|info)\] (\S+?):(\d+)(?::(\d+))?: (.*)$")


def collect_load_diagnostics(output):
    """从 test_cli 输出里取出装载诊断，返回 [(文件, 行, 列, 级别, 消息)]。"""
    rows = []
    for line in output.splitlines():
        match = RE_PARSE_DIAG.match(line)
        if not match:
            continue
        level, path, number, column, message = match.groups()
        rows.append((os.path.basename(path), int(number),
                     int(column) if column else 0, level, message))
    return rows


def read_load_baseline(path):
    """读基线表：返回（Counter(诊断五元组), {(五元组): (kind, expect)}）。"""
    if not os.path.exists(path):
        return None, None
    want = collections.Counter()
    note = {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.rstrip("\n")
            if not line or line.startswith("#") or line.startswith("file\t"):
                continue
            cols = line.split("\t")
            if len(cols) < 5:
                continue
            row = (cols[0], int(cols[1]), int(cols[2]), cols[3], cols[4])
            want[row] += 1
            kind = cols[5] if len(cols) > 5 else ""
            expect = cols[6] if len(cols) > 6 else ""
            note.setdefault(row, (kind, expect))
    return want, note


def check_load_diagnostics(here, emitted):
    """逐条核对装载诊断与基线；返回问题列表（空=一致）。"""
    path = os.path.join(here, LOAD_DIAGS)
    want, note = read_load_baseline(path)
    if want is None:
        return ["缺少基线表 %s（用 --bless-load-diagnostics 生成）" % LOAD_DIAGS]
    got = collections.Counter(emitted)
    problems = []
    for row, count in sorted(want.items()):
        missing = count - got.get(row, 0)
        if missing <= 0:
            continue
        kind, expect = note.get(row, ("", ""))
        problems.append("少 %d 条装载诊断 %s:%d:%d [%s] %s（kind=%s；依据：%s）"
                        " —— 报不出来说明行为变了：按源码修好了就删基线行并同步场景断言"
                        % (missing, row[0], row[1], row[2], row[3], row[4], kind, expect))
    for row, count in sorted(got.items()):
        extra = count - want.get(row, 0)
        if extra <= 0:
            continue
        problems.append("多 %d 条装载诊断 %s:%d:%d [%s] %s —— 回归或漏登基线"
                        "（新种类先查 emuera.sk.doc 是否允许，再决定改引擎还是补基线）"
                        % (extra, row[0], row[1], row[2], row[3], row[4]))
    if not problems and sum(want.values()) != sum(got.values()):
        problems.append("装载诊断条数不等：基线 %d，实得 %d"
                        % (sum(want.values()), sum(got.values())))
    return problems


def bless_load_diagnostics(here, emitted):
    """按实跑结果重写基线表，能对上原行的 kind/expect 原样保留。"""
    path = os.path.join(here, LOAD_DIAGS)
    _, note = read_load_baseline(path)
    note = note or {}
    head = []
    if os.path.exists(path):
        with open(path, encoding="utf-8") as handle:
            head = [line.rstrip("\n") for line in handle
                    if line.startswith("#") or not line.strip()]
    else:
        head = ["# example_ext 的装载诊断基线（check_ext_commands.py 逐条核对，不要手改数值列）",
                "#   python3 test/example_ext/check_ext_commands.py --cli build/src/eraengine/test_cli"
                " --bless-load-diagnostics   # 重跑并写本表",
                "# 列：file / line / col / level / message / kind / expect"]
    counts = collections.Counter(emitted)
    rows = []
    for row in sorted(counts):
        kind, expect = note.get(row, ("UNREVIEWED", "新条目：补文档/蛇版源码出处后再定 kind"))
        for _ in range(counts[row]):
            rows.append("\t".join([row[0], str(row[1]), str(row[2]), row[3], row[4], kind, expect]))
    with open(path, "w", encoding="utf-8") as handle:
        for line in head:
            handle.write(line + "\n")
        handle.write("file\tline\tcol\tlevel\tmessage\tkind\texpect\n")
        handle.write("\n".join(rows) + "\n")
    return len(rows)


# ---------------------------------------------------------------------------
# 运行期错误闸门：[era.error] 一对一复现
#
# 与装载诊断闸门的区别是**发生时机**：这里钉的是「执行到该行才抛 CodeEE」的语句。
# 它们一被执行就中止当前脚本，写进任何会跑完的场景都会让后续断言失效，所以每条夹具
# 现建一个一次性最小游戏目录（CSV 取本目录的，ERB 只有 DATA.ERB），在 SYSTEM_TITLE 里
# 跑一遍探针：先打 NEG_BEGIN，再跑夹具语句，最后打 NEG_REACHED_END。
# 断言 = 探针跑了 + 结束行没跑（中止）+ 消息含基线里的子串 + 进程退出码 0（CodeEE 不是崩溃）。
# ---------------------------------------------------------------------------
RUNTIME_ERRORS = "runtime_errors.tsv"
RE_RUNTIME_ERROR = re.compile(r"^\[era\.error\] \S+?:(\d+):(\d+): (.*)$")
PROBE_BEGIN = "NEG_BEGIN"
PROBE_END = "NEG_REACHED_END"


def read_runtime_baseline(path):
    """读运行期错误基线：[(name, [body 行], expect, note)]。"""
    rows = []
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            line = line.rstrip("\n")
            if not line or line.startswith("#") or line.startswith("name\t"):
                continue
            cols = line.split("\t")
            if len(cols) < 3:
                continue
            name, body, expect = cols[0], cols[1], cols[2]
            note = cols[3] if len(cols) > 3 else ""
            rows.append((name, [part for part in body.split(" | ") if part], expect, note))
    return rows


def run_runtime_probe(cli, here, body):
    """在一次性最小游戏目录里跑一条探针，返回 (退出码, stdout+stderr)。"""
    with tempfile.TemporaryDirectory(prefix="emuera-example-ext-neg-") as directory:
        game = os.path.join(directory, "game")
        os.makedirs(os.path.join(game, "ERB"))
        shutil.copytree(os.path.join(here, "CSV"), os.path.join(game, "CSV"))
        # `#DIM` 必须紧跟 @标签（file-types.md:128），所以声明先行，探针行再起。
        declarations = [line for line in body if line.lstrip().startswith("#")]
        statements = [line for line in body if not line.lstrip().startswith("#")]
        text = "\n".join(["@SYSTEM_TITLE"] + declarations
                         + ["PRINTL " + PROBE_BEGIN] + statements
                         + ["PRINTL " + PROBE_END, "QUIT", ""])
        with open(os.path.join(game, "ERB", "DATA.ERB"), "w", encoding="utf-8") as handle:
            handle.write(text)
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
        result = subprocess.run(
            [os.path.abspath(cli), game, "--script", "0", "--frames", "1",
             "--no-stderr-debug"],
            capture_output=True, text=True, env=env, timeout=120,
        )
        return result.returncode, result.stdout + result.stderr


def check_runtime_errors(here, cli):
    """逐条实跑运行期错误夹具；返回问题列表（空=全部对上）。"""
    path = os.path.join(here, RUNTIME_ERRORS)
    if not os.path.exists(path):
        return ["缺少运行期错误基线 %s" % RUNTIME_ERRORS]
    problems = []
    rows = read_runtime_baseline(path)
    if not rows:
        return ["运行期错误基线 %s 为空" % RUNTIME_ERRORS]
    for name, body, expect, note in rows:
        try:
            status, output = run_runtime_probe(cli, here, body)
        except (OSError, subprocess.TimeoutExpired) as exc:
            problems.append("%s: 夹具无法执行（%s）" % (name, exc))
            continue
        lines = [line for line in output.splitlines()]
        messages = [match.group(3) for match in
                    (RE_RUNTIME_ERROR.match(line) for line in lines) if match]
        if PROBE_BEGIN not in output:
            problems.append("%s: 探针没跑到（stdout 无 %s）—— SYSTEM_TITLE 没能执行夹具主体"
                            % (name, PROBE_BEGIN))
            continue
        if PROBE_END in output:
            problems.append("%s: 夹具语句没有中止脚本（stdout 有 %s）—— 该形态应当抛 CodeEE"
                            "（依据：%s）" % (name, PROBE_END, note))
            continue
        if not any(expect in message for message in messages):
            problems.append("%s: [era.error] 里没有 «%s»（实得 %s；依据：%s）"
                            % (name, expect,
                               " ／ ".join(messages) if messages else "无诊断", note))
            continue
        if status != 0:
            problems.append("%s: CLI 退出码 %d —— 这是崩溃而不是可捕获的脚本错误"
                            % (name, status))
            continue
        print("[PASS] %s: %s" % (name, messages[0]))
    return problems


def check_isolated_contracts(here, cli):
    cli = os.path.abspath(cli)
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    meta = subprocess.run(
        [sys.executable, os.path.join(here, "run_meta_contracts.py"), cli],
        env=env, timeout=140,
    )
    if meta.returncode:
        return False

    def run_fixture(fixture):
        result = subprocess.run(
            [cli, fixture, "--frames", "0", "--no-stderr-debug"],
            env=env, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=15,
        )
        return result.returncode, result.stdout

    with tempfile.TemporaryDirectory(prefix="emuera-sk13-") as directory:
        fixture = os.path.join(directory, "game")
        shutil.copytree(os.path.join(here, os.pardir, "fixtures", "sk13_cvarset"), fixture)
        status, output = run_fixture(fixture)
        if status or output.splitlines().count("[SK13_CVARSET] ALL PASS") != 1 or re.search(
            r"\[parse (?:error|warn)\]|\[era\.error\]|\[FAIL\]", output
        ):
            print("[FAIL] CVARSET 角色夹具\n" + output)
            return False
    print("[PASS] CVARSET 角色夹具")

    for extension in ("ERB", "ERH"):
        with tempfile.TemporaryDirectory(prefix="emuera-sk15-") as fixture:
            erb = os.path.join(fixture, "ERB")
            os.makedirs(erb)
            os.makedirs(os.path.join(fixture, "CSV"))
            header = extension == "ERH"
            declaration = "#DIM CONST SK15_UNINITIALIZED\n"
            if header:
                with open(os.path.join(erb, "BAD.ERH"), "w", encoding="utf-8") as handle:
                    handle.write(declaration)
            with open(os.path.join(erb, "MAIN.ERB"), "w", encoding="utf-8") as handle:
                handle.write("@SYSTEM_TITLE\n" + ("" if header else declaration)
                             + "PRINTL SK15_TITLE_OK\nQUIT\n")
            status, output = run_fixture(fixture)
        diagnostics = collect_load_diagnostics(output)
        expected = [("BAD.ERH" if header else "MAIN.ERB", 1 if header else 2, 1, "warn",
                     "#DIM 声明错误：CONST 变量必须赋予初始值 (CONST SK15_UNINITIALIZED)")]
        if (diagnostics != expected or status != (2 if header else 0)
                or ("SK15_TITLE_OK" in output.splitlines()) == header
                or ("装载失败" in output) != header):
            print(f"[FAIL] {extension} 声明处置\n" + output)
            return False
        print(f"[PASS] {extension} 声明处置")
    return True


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    parser = argparse.ArgumentParser()
    parser.add_argument("--cli", default=os.environ.get("ERA_TEST_CLI", ""))
    parser.add_argument("--game", default=here)
    parser.add_argument("--check-groups", action="store_true",
                        help="只做清单/菜单/分派一致性（静态，不跑引擎）")
    parser.add_argument("--no-doc-gate", action="store_true",
                        help="跳过 sk_examples 一对一复现")
    parser.add_argument("--check-load-diagnostics", action="store_true",
                        help="只核对装载诊断基线（仍需跑一局引擎）")
    parser.add_argument("--bless-load-diagnostics", action="store_true",
                        help="按实跑结果重写 load_diagnostics.tsv（新增条目记 UNREVIEWED）")
    parser.add_argument("--check-runtime-errors", action="store_true",
                        help="只跑运行期错误基线（runtime_errors.tsv，逐条现建一次性游戏目录）")
    args = parser.parse_args()

    if not args.cli and not args.check_groups:
        parser.error("缺少 --cli（或用 ERA_TEST_CLI 指定 test_cli）")

    scenes, error = load_registry(here)
    if error:
        print("[FAIL] " + error)
        return 1

    problems = check_groups(here, scenes)
    if args.check_groups:
        if problems:
            print("清单一致性失败：")
            for problem in problems:
                print("  - " + problem)
            return 1
        print("[PASS] %s 与 MAIN.ERB 一致（%d 个场景）" % (GROUPS, len(scenes)))
        return 0

    if not os.path.exists(args.cli):
        parser.error("test_cli 不存在：%s" % args.cli)

    if problems:
        print("清单一致性失败：")
        for problem in problems:
            print("  - " + problem)
        return 1

    process = run(args.cli, args.game)
    output = process.stdout + process.stderr
    if output:
        print(output, end="")

    problems = []
    if process.returncode != 0:
        problems.append("test_cli 退出码 %d" % process.returncode)
    if "★ 全部断言通过" not in output:
        problems.append("没打到「★ 全部断言通过」")
    problems.extend(line for line in output.splitlines() if line.startswith("[FAIL]"))
    # 场景数守卫：少跑一个场景，「全部断言通过」也会照样打出来
    want = len(scenes) + 1
    got = output.count("★ 全部断言通过")
    if got < want:
        problems.append("只打出 %d 次「★ 全部断言通过」，应有 %d 次（%d 个场景 + 汇总）"
                        % (got, want, len(scenes)))

    if problems:
        print("\n扩展场景失败：")
        for problem in problems:
            print("  - " + problem)
        return 1

    emitted = collect_load_diagnostics(output)
    if args.check_load_diagnostics:
        problems = check_load_diagnostics(here, emitted)
        if problems:
            print("\n装载诊断没有一对一复现：")
            for problem in problems:
                print("  - " + problem)
            return 1
        print("[PASS] 装载诊断 %d 条与 %s 逐条一致" % (len(emitted), LOAD_DIAGS))
        return 0
    if args.bless_load_diagnostics:
        written = bless_load_diagnostics(here, emitted)
        print("[BLESS] %s 写入 %d 条装载诊断" % (LOAD_DIAGS, written))
        return 0
    if args.check_runtime_errors:
        problems = check_runtime_errors(here, args.cli)
        if problems:
            print("\n运行期错误没有一对一复现：")
            for problem in problems:
                print("  - " + problem)
            return 1
        print("[PASS] 运行期错误 %d 条与 %s 逐条一致"
              % (len(read_runtime_baseline(os.path.join(here, RUNTIME_ERRORS))), RUNTIME_ERRORS))
        return 0
    problems = check_load_diagnostics(here, emitted)
    if problems:
        print("\n装载诊断没有一对一复现：")
        for problem in problems:
            print("  - " + problem)
        return 1

    print()
    problems = check_runtime_errors(here, args.cli)
    if problems:
        print("\n运行期错误没有一对一复现：")
        for problem in problems:
            print("  - " + problem)
        return 1

    try:
        if not check_isolated_contracts(here, args.cli):
            return 1
    except (OSError, subprocess.TimeoutExpired) as exc:
        print(f"[FAIL] 隔离契约无法执行（{exc}）")
        return 1

    if not args.no_doc_gate:
        gate = doc_gate(here, args.cli)
        if gate is not None and gate.returncode != 0:
            print(gate.stdout[-4000:], end="")
            print("\n文档示例没有一对一复现（见上）。")
            return 1

    detail = "；sk_examples 诊断逐条复现" if not args.no_doc_gate else ""
    print("[PASS] example_ext 场景通过（%d 个场景）%s" % (len(scenes), detail))
    return 0


if __name__ == "__main__":
    sys.exit(main())