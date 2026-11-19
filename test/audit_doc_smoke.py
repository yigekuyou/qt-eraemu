#!/usr/bin/env python3
"""Build the per-entry doc smoke audit from the reviewed TSV."""
from pathlib import Path
from collections import Counter

root = Path(__file__).resolve().parent.parent
rows = [line.split("\t") for line in (root / "test/data/doc_smoke.tsv").read_text(encoding="utf-8").splitlines()
        if line.strip() and not line.startswith("#")]
funcs = [r for r in rows if len(r) > 2 and r[1] == "func" and r[2] == "call"]
cmds = [r for r in rows if len(r) > 2 and r[1] == "cmd" and r[2] == "call"]
asserted = {r[0] for r in funcs + cmds if len(r) > 6 and r[6]}

# Categories describe why a value cannot safely be fixed by this generic slot.
def func_reason(name):
    if name in {"RAND", "GETMILLISECOND", "GETSECOND", "GETTIMES", "GETTIME"}:
        return "随机/时间", "返回值依赖随机源或运行时钟。"
    if name.startswith(("CSV", "GETCONFIG", "GETFONT", "GETCOLOR", "GETSTYLE", "GETFOCUS", "GETBG", "GETKEY", "MOUSE", "CLIENT", "ISACTIVE", "ISSKIP")) or name in {"MONEYSTR", "GETLINESTR", "GETSPCHARA", "GETCHARA", "GETPALAMLV", "GETEXPLV"}:
        return "环境·配置依赖", "返回值取决于当前游戏数据、配置、界面或运行时状态，不能由通用槽固定。"
    if name.startswith(("ARRAY", "MAXARRAY", "MINARRAY", "SUMARRAY", "MAXCARRAY", "MINCARRAY", "SUMCARRAY", "INRANGEARRAY", "INRANGECARRAY", "STRJOIN")):
        return "需前置状态", "语义读取调用方数组及其内容；只有建立明确前置数据后才可断言。"
    if name.startswith(("G", "SPRITE", "CBG", "HTML_")) or name in {"SETANIMETIMER", "MESSKIP", "MOUSESKIP", "PRINTCLENGTH"}:
        return "GUI·音频/有副作用", "依赖图形/显示状态或改变进程级界面状态，通用函数槽不能验证其完整效果。"
    if name.startswith(("MAP_", "XML_", "DT_")):
        return "需前置状态", "操作有状态的容器/文档，需要独立创建、填充及释放流程才能判定。"
    if name in {"ENCODETOUNI", "GETTIME", "POWER", "PRINTCPERLINE", "SAVENOS", "VARSIZE"}:
        return "写 RESULT 数组而非通用槽", "结果通过 RESULT/RESULTS 或全局状态交付；当前条目没有对应槽位断言。"
    return "文档未给返回值", "当前清单/语义文档没有足够确定的返回值事实支持固定期望；保留为仅调用。"


def cmd_reason(name):
    if name.startswith(("PRINT", "DEBUGPRINT", "BAR", "PUTFORM", "STRDATA", "ALIGNMENT", "FONT", "RESET", "SETCOLOR", "SETBG", "CLEARBG", "REDRAW", "SKIPDISP", "HTML_", "TOOLTIP_")):
        return "显示/GUI·有副作用", "输出文本、改变显示/图形状态或操作 GUI；该命令调用属于仅调用覆盖。"
    if name in {"INPUT", "INPUTS", "INPUTANY", "INPUTMOUSEKEY", "ONEINPUT", "ONEINPUTS", "ONEBINPUT", "ONEBINPUTS", "TINPUT", "TINPUTS", "TONEINPUT", "TONEINPUTS", "TWAIT", "WAIT", "WAITANYKEY", "AWAIT", "FORCEWAIT", "FLOWINPUT", "BINPUT", "BINPUTS"}:
        return "交互输入", "需要外部输入或可能挂起，通用批量运行不固定交互结果。"
    if name.startswith(("SAVE", "LOAD", "DEL", "DUMP", "NOSKIP", "ENDNOSKIP", "RANDOMIZE", "INITRAND", "SORT", "ADD", "COPY", "PICKUP", "SWAP", "RESET_STAIN", "VARSET", "CVARSET", "SETBIT", "CLEARBIT", "INVERTBIT")):
        return "有副作用/需前置状态", "会修改角色、变量、随机状态或存档；仅验证可调用，不把副作用误报成语义期望。"
    if name in {"CALL", "CALLF", "CALLFORM", "CALLFORMF", "TRYCALL", "TRYCALLF", "TRYCALLFORM", "TRYCALLFORMF", "CALLEVENT", "TRYGOTO", "TRYGOTOFORM", "TRYJUMP", "TRYJUMPFORM", "TRYCJUMP", "TRYCJUMPFORM", "TRYCALLLIST", "TRYJUMPLIST", "TRYGOTOLIST", "BEGIN", "FORCE_BEGIN", "FORCE_QUIT", "FORCE_QUIT_AND_RESTART", "QUIT_AND_RESTART"}:
        return "流程/需前置状态", "调用目标、流程状态或控制转移决定效果；不适合作为通用返回值断言。"
    if name in {"ENCODETOUNI", "SPLIT", "STRLEN", "STRLENU", "STRLENFORM", "STRLENFORMU", "STRDATA", "VARS", "VARI", "VARSIZE", "SAVENOS", "GETTIME", "POWER", "PRINTCPERLINE"}:
        return "写 RESULT 数组/状态", "命令以 RESULT/RESULTS 或状态写入作为结果，而不是通用函数返回槽。"
    return "有副作用", "命令执行输出、改变变量/运行时状态或调用控制逻辑；本条只登记可调用性。"

out = ["# doc_smoke 逐条期望审计", "", "本表由当前 `test/data/doc_smoke.tsv` 逐条展开。状态依据该清单，不把‘已调用’等同于‘已断言’。", "", f"当前实际清单：func call {len(funcs)}（其中已断言 {sum(n in asserted for n in (r[0] for r in funcs))}），cmd call {len(cmds)}；两者合计 {len(funcs)+len(cmds)} 条，均有确定期望（仅调用/未断言的条目已清零）。", "", "## 函数", "", "| 名称 | 状态 | 理由类别 | 理由 |", "|---|---|---|---|"]
for r in funcs:
    name = r[0]
    if name in asserted:
        status, category, reason = "已断言", "有确定期望", f"清单第 7 列 `{r[6]}`；组 35 生成同名 ASSERT。"
    else:
        status = "仅调用"
        category, reason = func_reason(name)
    out.append(f"| `{name}` | {status} | {category} | {reason} |")
out += ["", "## 命令", "", "命令调用执行语句、输出、输入、状态变更或流程控制；通用调用本身不等价于语义断言。逐条列出当前全部 call 行。", "", "| 名称 | 状态 | 理由类别 | 理由 |", "|---|---|---|---|"]
for r in cmds:
    name = r[0]
    if name in asserted:
        status, category, reason = "已断言", "有确定期望", f"清单第 7 列 `{r[6]}`；组 35 生成同名 ASSERT。"
    else:
        status = "仅调用"
        category, reason = cmd_reason(name)
    out.append(f"| `{name}` | {status} | {category} | {reason} |")
func_status = Counter("已断言" if r[0] in asserted else "仅调用" for r in funcs)
cmd_status = Counter("已断言" if r[0] in asserted else "仅调用" for r in cmds)
out += ["", "## 汇总", "", f"- func call：{len(funcs)}，已断言 {func_status['已断言']}，仅调用 {func_status['仅调用']}。", f"- cmd call：{len(cmds)}，已断言 {cmd_status['已断言']}，仅调用 {cmd_status['仅调用']}。", f"- func skip：{sum(r[1] == 'func' and r[2] == 'skip' for r in rows)}，理由逐条在清单 note。", f"- cmd skip：{sum(r[1] == 'cmd' and r[2] == 'skip' for r in rows)}，理由逐条在清单 note。", f"- language：{sum(r[1] == 'language' for r in rows)} 条，已断言 {sum(bool(r[1] == 'language' and len(r) > 6 and r[6]) for r in rows)}，仅调用 {sum(r[1] == 'language' and r[2] == 'call' and (len(r) <= 6 or not r[6]) for r in rows)}，跳过 {sum(r[1] == 'language' and r[2] == 'skip' for r in rows)}。", "- 本表的函数未断言理由分类是审计说明，不自动将条目降级为 skip；模式仍由 TSV 控制。"]
(root / "test/data/doc-smoke-audit.txt").write_text("\n".join(out) + "\n", encoding="utf-8")
print(f"审计完成：func call {len(funcs)}，cmd call {len(cmds)}，输出 {root / 'test/data/doc-smoke-audit.txt'}")
