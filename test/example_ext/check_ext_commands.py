#!/usr/bin/env python3
"""跑 test/example_ext 一局，按 ext_commands.tsv 结算 xfail，并核对逐名文档。

口径：
  · tsv 里 status=`ok` 的名字 —— 引擎必须认得（装载期不许再报）；
  · status=`xfail: …` 且 in_scene=1 —— 本局装载期必须报出这个名字（[XFAIL]）；
    报不出来说明已经实现了（[XPASS]）→ 请把 tsv 的 status 改成 ok；
  · status=`xfail: …` 且 in_scene=0 —— 脚本里调不到，只打 [SKIP]；
  · 装载期冒出来的名字不在表里 → 失败（跑 collect_commands.py 重新收集）。

除 xfail 结算外，还要要求这一局自身成立：退出码 0、渲染自检无嫌疑、
打到「★ 全部断言通过」、终态是脚本结束（Halt）。

资料（表、逐名文档、两个生成器）都在 `test/扩展/`，本目录只放**能跑的东西**：
`ERB/06_ERATW_COMMANDS.ERB` 由 `test/扩展/gen_ext_scene.py` 生成，名字与状态的唯一
事实源是 `test/扩展/ext_commands.tsv`。

逐名文档（`ext_命令_<NAME>.md` / `ext_式中函数_<NAME>.md`，在 `test/扩展/`）同时在这里当夹具核对：
  · 每行 tsv 都要有对应形态的文档（cmd+func 两篇），不许有孤儿文档；
  · `# <NAME>` 与 `- **登记**：kind=… hits=… first_site=… in_scene=… status=…`
    必须与 tsv 逐字段一致（文档由 gen_ext_docs.py 从 tsv 渲染）；
  · 四个必需章节（语义/用法/源码实现/备注）都在；
  · in_scene=1 的名字必须在场景 6 的非注释行里出现，in_scene=0 的不许出现
    （让「只登记、不调用」这个理由可执行地成立）。

用法：
    python3 test/example_ext/check_ext_commands.py \
        --cli build/src/eraengine/test_cli [--game test/example_ext]
"""
import argparse
import io
import os
import re
import subprocess
import sys

# 逐名文档由同目录的 gen_ext_docs.py 渲染；导入时别在仓库里留下 __pycache__。
sys.dont_write_bytecode = True

# 装载期三类诊断都指向「这个名字引擎不认」
RE_REPORTED = re.compile(
    r"\[parse (?:warn|error)\] \S+?:(\d+):\d+: "
    r"(?:未识别的指令: |未定义的函数 |无法解析的行: )([A-Za-z0-9_]+)")
RE_SITE = re.compile(r"\[parse (?:warn|error)\] (\S+?):(\d+):\d+: ")

# 逐名文档：文件名形态 <- tsv 的 kind；cmd+func 两种形态各一篇
DOC_FORMS = {"cmd": ["命令"], "func": ["式中函数"], "bare": ["命令"],
             "cmd+func": ["命令", "式中函数"]}
RE_DOC_FILE = re.compile(r"^ext_(命令|式中函数)_([A-Za-z0-9_]+)\.md$")
RE_DOC_REG = re.compile(
    r"^- \*\*登记\*\*：kind=(\S+) hits=(\d+) first_site=(\S+) "
    r"in_scene=([01]) status=(xfail|ok)$", re.M)
DOC_SECTIONS = ("## 语义", "## 用法", "## 源码实现", "## 备注")
SCENE_FILE = os.path.join("ERB", "06_ERATW_COMMANDS.ERB")
# 资料目录（表、逐名文档、生成器）相对本目录
DATA_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "扩展")
DATA_DIR = os.path.normpath(DATA_DIR)


def read_table(path):
    rows = []
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            if line.startswith("#") or not line.strip():
                continue
            cols = line.rstrip("\n").split("\t")
            if len(cols) < 6:
                continue
            rows.append({
                "name": cols[0],
                "kind": cols[1],
                "hits": cols[2],
                "first_site": cols[3],
                "in_scene": cols[4].strip() != "0",
                "status": cols[5],
                "note": cols[6] if len(cols) > 6 else "",
            })
    return rows


def scene_calls(path):
    """场景文件里**非注释行**出现的标识符。ERB 的 `;` 起为注释（行内同理）。"""
    names = set()
    with io.open(path, encoding="utf-8") as fh:
        for line in fh:
            code = line.split(";", 1)[0]
            names.update(re.findall(r"[A-Za-z_][A-Za-z0-9_]*", code))
    return names


def check_docs(docs_dir, here, rows, problems):
    """逐名文档当夹具核对：存在性、命名形态、登记字段、章节、场景调用与否。

    `docs_dir` 是文档所在地（test/扩展），`here` 是场景所在地（test/example_ext）。
    """
    expected = {}
    for row in rows:
        if row["kind"] not in DOC_FORMS:
            problems.append("tsv 的 kind=%s（%s）没有文档形态约定" % (row["kind"], row["name"]))
            continue
        for form in DOC_FORMS[row["kind"]]:
            expected["ext_%s_%s.md" % (form, row["name"])] = (row, form)

    actual = sorted(n for n in os.listdir(docs_dir) if RE_DOC_FILE.match(n))
    for name in sorted(set(expected) - set(actual)):
        problems.append("缺文档 %s（%s）" % (name, expected[name][0]["name"]))
    for name in actual:
        if name not in expected:
            m = RE_DOC_FILE.match(name)
            problems.append("孤儿文档 %s：tsv 里没有 %s 的 %s 形态"
                            % (name, m.group(2), m.group(1)))

    for name, (row, form) in sorted(expected.items()):
        path = os.path.join(docs_dir, name)
        if not os.path.exists(path):
            continue
        with io.open(path, encoding="utf-8") as fh:
            text = fh.read()
        first = text.splitlines()[0].strip() if text.splitlines() else ""
        if first != "# " + row["name"]:
            problems.append("%s：首行不是 `# %s`" % (name, row["name"]))
        for section in DOC_SECTIONS:
            if section not in text:
                problems.append("%s：缺章节 %s" % (name, section))
        m = RE_DOC_REG.search(text)
        if not m:
            problems.append("%s：缺 `- **登记**：kind=… hits=… first_site=… "
                            "in_scene=… status=…` 行" % name)
            continue
        want = (row["kind"], row["hits"], row["first_site"],
                1 if row["in_scene"] else 0,
                "ok" if not row["status"].startswith("xfail") else "xfail")
        got = (m.group(1), m.group(2), m.group(3),
               int(m.group(4)), m.group(5))
        if got != want:
            problems.append("%s：登记行与 tsv 不一致（文档 %r / tsv %r）"
                            % (name, got, want))

    scene = scene_calls(os.path.join(here, SCENE_FILE))
    for row in rows:
        if row["in_scene"] and row["name"] not in scene:
            problems.append("in_scene=1 的 %s 没在 %s 的非注释行里调用"
                            % (row["name"], SCENE_FILE))
        if not row["in_scene"] and row["name"] in scene:
            problems.append("in_scene=0 的 %s 不该出现在 %s（写进场景会中断脚本）"
                            % (row["name"], SCENE_FILE))
    return len(expected)


def check_generated(docs_dir, tsv, problems):
    """文档是生成物：正文必须等于 gen_ext_docs.py 从 tsv 渲染的结果。

    `check_docs` 只核对登记字段与结构，改了语义正文却不重跑生成器它看不出来；
    这一步把「文档 = 生成器的输出」也钉住（与 gen_doc_sections.py --check 同口径）。
    """
    sys.path.insert(0, docs_dir)
    try:
        import gen_ext_docs
    except Exception as exc:                      # 生成器本身坏了也要报，不是跳过
        problems.append("无法导入 gen_ext_docs.py：%s" % exc)
        return 0
    try:
        docs = gen_ext_docs.build(tsv)
    except SystemExit as exc:
        problems.append("gen_ext_docs.py 拒绝生成：%s" % exc)
        return 0
    finally:
        sys.path.pop(0)
    stale = 0
    for name, text in sorted(docs.items()):
        path = os.path.join(docs_dir, name)
        if not os.path.exists(path):
            continue                              # 缺文件由 check_docs 报
        with io.open(path, encoding="utf-8") as fh:
            if fh.read() != text:
                stale += 1
                problems.append("%s：与 gen_ext_docs.py 的渲染结果不一致"
                                "（改正文请改生成器，改完重跑）" % name)
    return stale


def check_artifacts(docs_dir, here, problems):
    """两件生成物也钉住：场景 6（gen_ext_scene.py）与文档提取（extract_sk_docs.py）。

    「场景少调一条」「tsv 改了没重跑提取」都属于**资料漂移**，不是引擎行为，
    放在这里一起红，省得去猜。
    """
    sys.path.insert(0, docs_dir)
    try:
        import gen_ext_scene
    except Exception as exc:
        problems.append("无法导入 gen_ext_scene.py：%s" % exc)
        return
    try:
        text = gen_ext_scene.build()
    except SystemExit as exc:
        problems.append("gen_ext_scene.py 拒绝生成：%s" % exc)
        text = None
    finally:
        sys.path.pop(0)
    if text is not None:
        path = os.path.join(here, SCENE_FILE)
        old = None
        if os.path.exists(path):
            with io.open(path, encoding="utf-8") as fh:
                old = fh.read()
        if old != text:
            problems.append("%s 与 gen_ext_scene.py 的渲染结果不一致"
                            "（改调用形态请改 test/扩展/ext_calls.tsv，改完重跑）"
                            % SCENE_FILE)

    # 文档提取 / 文档补登记：源目录不在就跳过（这台机器没有 emuera.sk.doc 时不该红）
    env = dict(os.environ)
    for script, label in (("extract_sk_docs.py", "文档提取"),
                          ("sync_doc_rows.py", "文档补登记")):
        proc = subprocess.run([sys.executable, os.path.join(docs_dir, script),
                               "--check"], capture_output=True, text=True, env=env)
        out = (proc.stdout or "") + (proc.stderr or "")
        if proc.returncode != 0:
            problems.append("%s不一致：\n    " % label
                            + "\n    ".join(l for l in out.strip().splitlines() if l.strip()))
        elif "[SKIP]" in out:
            print("[SKIP] %s核对 —— %s" % (label, out.strip().splitlines()[-1]))


def run(cli, game):
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    proc = subprocess.run([cli, os.path.abspath(game), "--script", "0", "--frames", "0",
                           "--no-stderr-debug", "--check"],
                          capture_output=True, text=True, env=env)
    return proc.returncode, proc.stdout + proc.stderr


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser()
    ap.add_argument("--cli", default=os.environ.get("ERA_TEST_CLI", ""))
    ap.add_argument("--game", default=here)
    ap.add_argument("--docs", default=DATA_DIR)
    ap.add_argument("--table", default=os.path.join(DATA_DIR, "ext_commands.tsv"))
    args = ap.parse_args()
    if not args.cli:
        sys.exit("缺少 --cli（或用 ERA_TEST_CLI 指定 test_cli）")
    if not os.path.exists(args.cli):
        sys.exit("test_cli 不存在：%s" % args.cli)

    rows = read_table(args.table)
    if not rows:
        sys.exit("表是空的：%s" % args.table)

    problems = []
    doc_count = check_docs(args.docs, here, rows, problems)
    check_generated(args.docs, args.table, problems)
    check_artifacts(args.docs, here, problems)

    code, out = run(args.cli, args.game)
    if code != 0:
        problems.append("test_cli 退出码 %d（--check 渲染自检或装载失败）" % code)
    if "★ 全部断言通过" not in out:
        problems.append("没打到「★ 全部断言通过」")
    for line in out.splitlines():
        if line.startswith("[FAIL]"):
            problems.append("具名失败：%s" % line)

    reported = {}   # name -> 首次出现的 "文件:行"
    for line in out.splitlines():
        m = RE_REPORTED.search(line)
        if not m:
            continue
        name = m.group(2)
        if name in reported:
            continue
        site = RE_SITE.search(line)
        reported[name] = ("%s:%s" % (site.group(1), site.group(2))) if site else "?"

    known = set()
    xfails = 0
    for row in rows:
        known.add(row["name"])
        if not row["status"].startswith("xfail"):
            if row["name"] in reported:
                problems.append("%s 已登记为 ok，但装载期仍报不认识（%s）"
                                % (row["name"], reported[row["name"]]))
            continue
        if not row["in_scene"]:
            print("[SKIP] %s —— %s（首见 %s）"
                  % (row["name"], row["note"] or "脚本里调不到", row["first_site"]))
            continue
        if row["name"] in reported:
            xfails += 1
            print("[XFAIL] %s —— %s（首见 %s）"
                  % (row["name"], row["note"] or "未实现", row["first_site"]))
        else:
            print("[XPASS] %s —— 引擎已经不报了：把 ext_commands.tsv 的 status 改成 ok"
                  % row["name"])
            problems.append("%s：xfail 已过期（已实现）" % row["name"])

    for name, site in sorted(reported.items()):
        if name not in known:
            problems.append("未登记的扩展名 %s（%s）：跑一遍 collect_commands.py" % (name, site))

    print("[PASS] ext_commands %d 个名字：xfail %d、只登记 %d、实现（ok）%d；文档 %d 篇"
          % (len(rows), xfails,
             sum(1 for r in rows if not r["in_scene"]),
             sum(1 for r in rows if not r["status"].startswith("xfail")),
             doc_count))
    if problems:
        print("\n失败：")
        for p in problems:
            print("  - " + p)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())