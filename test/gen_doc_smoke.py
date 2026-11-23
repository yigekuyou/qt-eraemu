#!/usr/bin/env python3
# ---------------------------------------------------------------------------
# gen_doc_smoke.py —— 用 test/data 下的**语义文档**生成 example 里的类冒烟测试
#
# 思路：文档（test/data/commands/*.md、functions/*.md）已记载每条命令/函数的
#      签名、用法示例、可用上下文与副作用，据此可以合成「带正确参数的调用」，
#      比只写裸命令名有意义得多，且不需要读 C# 源码。
#
# 产出：
#   test/data/doc_smoke.draft.tsv    从文档重建的机械草稿，不覆盖复核清单
#   test/example/ERB/21_DOC_SMOKE.ERB/.ERH  文档语义冒烟组及广域声明（分组 35）
# 输入：test/data/doc_smoke.tsv 是人工复核源；生成器读取它生成 ERB/ERH。
#
# 模式（mode 列）：
#   call       直接调用（参数取自文档，纯计算或可安全重复）
#   setup      需要前置状态，snippet 里已含前置语句（多行用 \n 连接）
#   skip       不宜自动执行（交互输入 / 结束程序 / 写盘 / 依赖音频·GUI 等），
#              在 ERB 里以注释行保留，注明原因
#
# 用法：
#   python3 test/gen_doc_smoke.py            # 重建 draft，并从复核源生成 ERB/ERH
#   python3 test/gen_doc_smoke.py --check    # 只打印统计
# ---------------------------------------------------------------------------
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DATA = ROOT / "test/data"
DOC_DIRS = {"func": DATA / "functions", "cmd": DATA / "commands", "language": DATA / "language"}
OUT_TSV = DATA / "doc_smoke.draft.tsv"   # 机械草稿（勿与复核清单混淆）
REVIEWED_TSV = DATA / "doc_smoke.tsv"    # 复核后的清单：ERB 以此为唯一输入
OUT_ERB = ROOT / "test/example/ERB/21_DOC_SMOKE.ERB"
OUT_ERH = ROOT / "test/example/ERB/21_DOC_SMOKE.ERH"

ZERO_WIDTH = dict.fromkeys(map(ord, "\u200b\u200c\u200d\ufeff"), None)


def decode_tsv_snippet(value: str) -> str:
    return re.sub(r"\\\\|\\n", lambda match: "\\" if match.group(0) == "\\\\" else "\n", value)

# 类型占位符 → 示例实参（尽量挑在 example 游戏环境里一定合法的东西）
ARG_OF = {
    "数值表达式": "1", "数值": "1", "整数": "1",
    "字符串表达式": '"a"', "字符串": '"a"',
    "FORM格式文本": '"a"', "FORM格式字符串": '"a"', "FORM格式字符串表达式": '"a"',
    "变量名": "SMOKE_FLAG", "变量": "CVTMP",
    "数值型变量": "CVTMP", "字符串型变量": "CVTMP_S",
    "数值变量": "CVTMP", "字符串变量": "CVTMP_S",
    "目标变量": "CVTMP", "数组变量": "CVTMP", "一维数组": "CVTMP",
    "角色变量": "CFLAG", "目标角色": "TARGET",
    "文本": '"a"', "行数": "1", "式": "1", "关键字": "TITLE", "时间": "1",
}
# 函数参数类型 → 示例实参
FUNC_ARG_OF = {"int": "1", "str": '"a"', "long": "1", "float": "1"}

# 文档里出现这些词 → 判定为不宜自动执行（附原因）
SKIP_PATTERNS = [
    (r"等待输入|等待按键|输入等待|挂起等待|会等待|需按键|等待点击", "需要交互输入"),
    (r"结束程序|退出程序|强制退出|重启|重新启动", "会结束/重启程序"),
    (r"删除存档|写盘|写入文件|保存存档|覆盖存档|删除文件", "会写盘或改存档"),
    (r"需要音频|需要声音|依赖音频|播放声音|播放 BGM|停止 BGM|音频后端", "依赖音频后端"),
    (r"需要鼠标|鼠标按钮|需鼠标", "需要鼠标输入"),
    (r"需要文本框控件|需要 GUI|图形界面|工具提示需", "依赖 GUI 控件"),
    (r"需要网络", "需要网络"),
    (r"本仓库无实现|未注册|已禁用|未实现该命令|NotImpl", "本仓库无实现"),
    (r"无限循环", "可能陷入无限循环"),
]


def read(p: pathlib.Path) -> str:
    return p.read_text(encoding="utf-8", errors="replace").translate(ZERO_WIDTH)


def section(text: str, title: str) -> str:
    """取 `## <title>` 一节的内容（到下一个 `## ` 为止）。"""
    m = re.search(rf"^##\s*{re.escape(title)}\s*$(.*?)(?=^##\s|\Z)", text, re.S | re.M)
    return m.group(1) if m else ""


def signatures(text: str) -> list[str]:
    body = section(text, "签名")
    out = []
    for line in body.splitlines():
        line = re.sub(r"^[-*\s]+", "", line).strip().strip("`").strip()
        if line:
            out.append(line)
    return out


def first_example(text: str) -> str | None:
    """`## 用法` 里第一个 erb 代码块的第一条语句（跳过注释/空行）。"""
    for block in re.findall(r"```erb\n(.*?)```", section(text, "用法"), re.S):
        for line in block.splitlines():
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            return s
    return None


def func_call(name: str, text: str) -> str | None:
    m = re.search(rf"\b(int|str|long|float)\s+{re.escape(name)}\s*\(([^)]*)\)", text)
    if not m:
        return None
    args = []
    for raw in m.group(2).split(","):
        p = raw.strip()
        if not p:
            continue
        if p.endswith("..."):          # 可变参数：补两个示例实参
            parts = p[:-3].split()
            base = parts[-1] if parts else "int"
            args += [FUNC_ARG_OF.get(base, "1")] * 2
            continue
        p = p.split("=")[0].strip()
        typ = p.split()[0] if p.split() else "int"
        args.append(FUNC_ARG_OF.get(typ, "1"))
    target = "CVTMP_S '=" if m.group(1) == "str" else "CVTMP ="
    return f"{target} {name}({', '.join(args)})"


def cmd_call(name: str, text: str) -> str | None:
    """优先用文档示例首句；否则按签名的必填占位符合成。"""
    ex = first_example(text)
    if ex:
        head = re.split(r"[\s,]", ex, maxsplit=1)[0]
        if head == name:
            return ex.split(";")[0].rstrip()
    ss = signatures(text)
    if not ss:
        return None
    sig = ss[0]
    if "<" not in sig:                 # 无参命令
        return name
    # 只取第一组必填占位符（{} 内为可选，先不要）
    mand = re.split(r"\{", sig)[0]
    args = []
    for ph in re.findall(r"<([^>]+)>", mand):
        key = ph.strip()
        args.append(ARG_OF.get(key, "1"))
    if not args:
        return name
    return f"{name} {', '.join(args)}"


def skip_reason(text: str) -> str | None:
    body = section(text, "语义") + section(text, "备注")
    for pat, why in SKIP_PATTERNS:
        if re.search(pat, body):
            return why
    return None


def load_reviewed():
    """复核清单；第 7 列 expected，第 8 列 xfail。"""
    if not REVIEWED_TSV.exists():
        return None
    rows = []
    for line_no, line in enumerate(REVIEWED_TSV.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        c = line.split("\t")
        if not 5 <= len(c) <= 8:
            raise ValueError(f"{REVIEWED_TSV}:{line_no}: expected 5 to 8 columns, got {len(c)}")
        c[3] = decode_tsv_snippet(c[3])
        c += [""] * (8 - len(c))
        if c[1] == "error":
            if not c[6].startswith("err:") or not c[6][4:].strip():
                raise ValueError(f"{REVIEWED_TSV}:{line_no}: error expected must be err:<message substring>")
        elif c[1] == "warning":
            if not c[6].startswith("warn:") or not c[6][5:].strip():
                raise ValueError(f"{REVIEWED_TSV}:{line_no}: warning expected must be warn:<message substring>")
        elif c[6] and not c[6].startswith(("int:", "str:", "same:")):
            raise ValueError(f"{REVIEWED_TSV}:{line_no}: invalid expected value {c[6]!r}")
        if c[7] and not c[7].startswith("xfail: "):
            raise ValueError(f"{REVIEWED_TSV}:{line_no}: xfail must be empty or start with 'xfail: '")
        rows.append(tuple(c))          # name kind mode snippet note input expected xfail
    return rows



# ---- 变量矩阵（赋值与获取）----------------------------------------------
# 由「声明 → 逐条赋值/读回」自动生成，声明写在 21_DOC_SMOKE.ERH 里：
# #DIM/#DIMS 写在 .ERH 才是广域变量（写在 .ERB 顶层会被忽略）。
VAR_DECLS = [
    "#DIM VMTX_I",              # 整数标量
    "#DIMS VMTX_S",             # 字符串标量
    "#DIM VMTX_I1, 8",          # 1 维整数
    "#DIMS VMTX_S1, 8",         # 1 维字符串
    "#DIM VMTX_I2, 4, 5",       # 2 维整数
    "#DIMS VMTX_S2, 4, 5",      # 2 维字符串
    "#DIM VMTX_I3, 3, 4, 5",    # 3 维整数
    "#DIMS VMTX_S3, 3, 4, 5",   # 3 维字符串
    "#DIM GLOBAL SAVEDATA VMTX_GI",      # GLOBAL 整数（跨存档共享）
    "#DIMS GLOBAL SAVEDATA VMTX_GS",     # GLOBAL 字符串
    "#DIM CONST VMTX_CI = 77",              # 常量标量
    "#DIM CONST VMTX_CI1 = 11, 22, 33",     # 常量 1 维
    '#DIMS CONST VMTX_CS = "甲", "乙"',      # 常量字符串 1 维
    "#DIM VMTX_SNAP_I",                     # 快照：整数（读→写→读→还原→再读）
    "#DIMS VMTX_SNAP_S",                    # 快照：字符串
    "#DIM DYNAMIC VMTX_DYN, 16",            # DYNAMIC 整数数组
    "#DIMS DYNAMIC VMTX_DYNS, 16",          # DYNAMIC 字符串数组
    "#DIM VMTX_COPY, 8",
    "#DIMS VMTX_ARRAY_NAME",
    "#DIM VMTX_I1_COPY, 8",
    "#DIM VMTX_I2_COPY, 4, 5",
    "#DIM VMTX_CHARCOUNT",
    "#DIM VMTX_OLD_TARGET",
    "#DIM VMTX_CHARID",
    "#DIM VMTX_SELECTOR",
    # 公共 B3/B4 行独享夹具；逐元素快照/恢复，避免修改 SMOKE_FLAG/SMOKE_STR 和变量矩阵。
    "#DIM DOC_STATE_I, 4",
    "#DIM DOC_STATE_J, 4",
    "#DIMS DOC_STATE_S, 4",
    "#DIM DOC_STATE_OLD_I, 4",
    "#DIM DOC_STATE_OLD_J, 4",
    "#DIMS DOC_STATE_OLD_S, 4",
    "#DEFINE DOC_STATE_MACRO 731",
]

# (name, 赋值/读取语句, 期望, 说明)
VAR_CASES = [
    ("VAR_MATRIX_INT_SCALAR", ["VMTX_I = 4242", "CVTMP = VMTX_I"], "int:4242",
     "整数标量：赋值后读回"),
    ("VAR_MATRIX_REF_SCALAR_WRITEBACK", ["VMTX_I = 10", "CALL VMTX_REF_SCALAR, VMTX_I", "CVTMP = VMTX_I"], "int:15",
     "REF 整数标量形参写回调用者变量"),
    ("VAR_MATRIX_REF_ARRAY_WRITEBACK", ["VMTX_I1:2 = 10", "CALL VMTX_REF_ARRAY, VMTX_I1", "CVTMP = VMTX_I1:2"], "int:15",
     "REF 一维数组形参写回调用者元素"),
    ("VAR_MATRIX_REFBYNAME_WRITEBACK", ["VMTX_I = 10", 'CALL VMTX_REF_BYNAME, "VMTX_I"', "CVTMP = VMTX_I"], "int:15",
     "REFBYNAME 按字符串变量名绑定并写回调用者变量"),
    ("VAR_MATRIX_INT_SCALAR_NEGATIVE", ["VMTX_I = -7", "CVTMP = VMTX_I"], "int:-7",
     "整数标量：负值不被当成无符号"),
    ("VAR_MATRIX_INT_SCALAR_ARITH", ["VMTX_I = 3", "VMTX_I += 4", "VMTX_I *= 2",
                                     "CVTMP = VMTX_I"], "int:14",
     "整数标量：复合赋值序列"),
    ("VAR_MATRIX_STR_SCALAR", ['VMTX_S \'= "字符赋值获取"', "CVTMP_S = VMTX_S"],
     "str:字符赋值获取", "字符串标量：赋值后读回（'= 才是字符串赋值）"),
    ("VAR_MATRIX_STR_SCALAR_CONCAT", ['VMTX_S \'= "甲"', 'VMTX_S += "乙"',
                                      "CVTMP_S = VMTX_S"], "str:甲乙",
     "字符串标量：+= 拼接"),
    ("VAR_MATRIX_INT_1D", ["VMTX_I1:3 = 4242", "CVTMP = VMTX_I1:3"], "int:4242",
     "1 维整数：按下标读写"),
    ("VAR_MATRIX_INT_1D_NEIGHBOR", ["VMTX_I1:3 = 4242", "CVTMP = VMTX_I1:4"], "int:0",
     "1 维整数：相邻下标不被污染"),
    ("VAR_MATRIX_STR_1D", ['VMTX_S1:3 \'= "一维"', "CVTMP_S = VMTX_S1:3"], "str:一维",
     "1 维字符串：按下标读写"),
    ("VAR_MATRIX_INT_2D", ["VMTX_I2:1:2 = 4242", "CVTMP = VMTX_I2:1:2"], "int:4242",
     "2 维整数：按行列读写"),
    ("VAR_MATRIX_INT_2D_TRANSPOSE", ["VMTX_I2:1:2 = 4242", "CVTMP = VMTX_I2:2:1"], "int:0",
     "2 维整数：行列不得互换（(1,2) 写入不应出现在 (2,1)）"),
    ("VAR_MATRIX_STR_2D", ['VMTX_S2:3:4 \'= "二维"', "CVTMP_S = VMTX_S2:3:4"], "str:二维",
     "2 维字符串：按行列读写"),
    ("VAR_MATRIX_INT_3D", ["VMTX_I3:1:2:3 = 4242", "CVTMP = VMTX_I3:1:2:3"], "int:4242",
     "3 维整数：按三维下标读写"),
    ("VAR_MATRIX_INT_3D_NEIGHBOR", ["VMTX_I3:1:2:3 = 4242", "CVTMP = VMTX_I3:1:3:2"],
     "int:0", "3 维整数：维度顺序不得错位"),
    ("VAR_MATRIX_STR_3D", ['VMTX_S3:1:2:3 \'= "三维"', "CVTMP_S = VMTX_S3:1:2:3"],
     "str:三维", "3 维字符串：按三维下标读写"),
    ("VAR_MATRIX_GLOBAL_INT", ["VMTX_GI = 4242", "CVTMP = VMTX_GI"], "int:4242",
     "GLOBAL 整数：赋值后读回"),
    ("VAR_MATRIX_GLOBAL_STR", ['VMTX_GS \'= "全局"', "CVTMP_S = VMTX_GS"], "str:全局",
     "GLOBAL 字符串：赋值后读回"),
    ("VAR_MATRIX_SAVEGLOBAL_ROUNDTRIP", [
        "VMTX_GI = 731", "VMTX_I = 41", "SAVEGLOBAL", "VMTX_GI = 0", "VMTX_I = 99", "LOADGLOBAL",
        "CVTMP = (VMTX_GI == 731 && VMTX_I == 99)"
    ], "int:1", "SAVEGLOBAL/LOADGLOBAL 恢复 GLOBAL，不恢复普通广域变量"),
    ("DYN_SCOPE", ["CVTMP = VMTX_DYNAMIC_SCOPE_SMOKE()", "CVTMP += VMTX_DYNAMIC_SCOPE_SMOKE()"], "int:2",
     "C# DYNAMIC 局部变量每次调用初始化为 0；返回值为 1 的两次调用累加为 2"),
    ("VAR_MATRIX_CONST_SCALAR_READ", ["CVTMP = VMTX_CI"], "int:77",
     "常量标量：读回声明值"),
    ("VAR_MATRIX_CONST_1D_READ", ["CVTMP = VMTX_CI1:2"], "int:33",
     "常量 1 维：逐元素读回（:2 = 第三个字面量）"),
    ("VAR_MATRIX_CONST_STR_READ", ["CVTMP_S = VMTX_CS:1"], "str:乙",
     "常量字符串 1 维：逐元素读回"),
    ("VAR_MATRIX_VARSIZE_1D", ['CVTMP = VARSIZE("VMTX_I1")'], "int:8",
     "VARSIZE：字面量名字取尺寸"),
    ("VAR_MATRIX_VARSIZE_2D", ['CVTMP = VARSIZE("VMTX_I2", 0)'], "int:4",
     "VARSIZE：二维数组按轴取尺寸"),
    ("VAR_MATRIX_UNWRITTEN_READ", ["CVTMP = VMTX_I1:7"], "int:0",
     "未被写过的下标读回 0（不是脏值）"),
    ("VAR_MATRIX_CASE_INSENSITIVE", ["vmtx_i = 4242", "CVTMP = VMTX_I"], "int:4242",
     "标识符大小写不敏感：小写写入、大写读回"),
    ("VAR_MATRIX_DYNAMIC_INT", ["VMTX_DYN:5 = 4242", "CVTMP = VMTX_DYN:5"], "int:4242",
     "DYNAMIC 整数数组：赋值后读回"),
    ("VAR_MATRIX_DYNAMIC_STR", ['VMTX_DYNS:5 \'= "动态"', "CVTMP_S = VMTX_DYNS:5"],
     "str:动态", "DYNAMIC 字符串数组：赋值后读回"),
    ("VAR_MATRIX_DYNAMIC_VARSIZE", ['CVTMP = VARSIZE("VMTX_DYN")'], "int:16",
     "DYNAMIC 数组：VARSIZE 反映声明尺寸"),
    ("VAR_MATRIX_DYNAMIC_SCOPE_RESET", [
        "CVTMP = VMTX_DYNAMIC_SCOPE_SMOKE()", "CVTMP += VMTX_DYNAMIC_SCOPE_SMOKE()",
        'CVTMP += (VARSIZE("VMTX_DYN") == 16)'
    ], "int:3", "C# VariableToken ScopeIn/ScopeOut：DYNAMIC 函数局部数组每次进入重新初始化；声明尺寸固定，沒有 VARRESET/运行期缩放指令"),
    ("VAR_MATRIX_DYNAMIC_VARSET_RANGE", [ 
        "VMTX_DYN:5 = 4242", "VARSET VMTX_DYN, 7, 0, 4", 'CVTMP = (VARSIZE("VMTX_DYN") == 16 && VMTX_DYN:5 == 4242 && VMTX_DYN:2 == 7)'
    ], "int:1", "C# VARSET 只填充指定半开区间，不改变 DYNAMIC 数组长度，区间外旧值保留"),
    ("VAR_MATRIX_DYNAMIC_VARSET_ALL", [
        "VMTX_DYN:5 = 4242", "VARSET VMTX_DYN, 0", 'CVTMP = (VARSIZE("VMTX_DYN") == 16 && VMTX_DYN:5 == 0)'
    ], "int:1", "C# VARSET 全范围置零，不会调整 DYNAMIC 数组尺寸；VARRESET 未在 C# FunctionIdentifier 注册，DYNAMIC 声明尺寸固定，不能运行期缩容或扩容"),
    ("VAR_MATRIX_DYNAMIC_FIXED_SIZE_READ", [
        "VMTX_DYN:5 = 4242", "VARSET VMTX_DYN, 7, 0, 4",
        'CVTMP = (VARSIZE("VMTX_DYN") == 16 && VMTX_DYN:5 == 4242 && VMTX_DYN:2 == 7)'
    ], "int:1", "C# UserDefinedVariableToken 尺寸来自声明 Lengths；VARSET 改值但不改尺寸，旧元素保留可读；没有 VARRESET 指令或运行期缩容操作"),
    ("VAR_MATRIX_VARSIZE_EXPR_NAME",  ['CVTMP = VARSIZE(VMTX_I1)'], "int:8",
     "VARSIZE 以变量表达式作为名字实参"),
    ("VAR_MATRIX_FORMATTED_NAME", ['VMTX_SELECTOR = 2', 'VMTX_I2:2:4 = 919', 'CVTMP = VARSIZE(@"VMTX_I%VMTX_SELECTOR%") + (VMTX_I2:2:4 == 919)'], "int:5",
     "C# FormatPercent 用变量值替换 %VMTX_SELECTOR%，VARSIZE 查询 VMTX_I2 首维为 4，再加元素比较值 1"),
    ("VAR_MATRIX_VARSIZE_STRING_NAME", ['CVTMP = VARSIZE("VMTX_I1")'], "int:8",
     "VARSIZE 以字符串字面量作为名字实参"),
    ("VAR_MATRIX_ARRAYCOPY_VAR_NAME", [
        'VMTX_I1:3 = 731', 'VMTX_ARRAY_NAME \'= "VMTX_I1"',
        'ARRAYCOPY VMTX_ARRAY_NAME, "VMTX_I1_COPY"', 'CVTMP = VMTX_I1_COPY:3'
    ], "int:731", "C# ARRAYCOPY 接受字符串变量名表达式；变量实参动态解析源和目标数组名"),
    ("VAR_MATRIX_ARRAYCOPY_EXPR_NAME", [
        'VMTX_I1:3 = 732', 'ARRAYCOPY "VMTX_" + "I1", "VMTX_" + "I1_COPY"',
        'CVTMP = VMTX_I1_COPY:3'
    ], "int:732", "C# ARRAYCOPY 对字符串表达式求值并按结果查找源与目标数组名"),
    ("VAR_MATRIX_ARRAYCOPY_FORMAT_NAME", [
        'VMTX_SELECTOR = 2', 'VMTX_I2:2:4 = 733', 'ARRAYCOPY @"VMTX_I%VMTX_SELECTOR%", @"VMTX_I%VMTX_SELECTOR%_COPY"',
        'CVTMP = VMTX_I2_COPY:2:4'
    ], "int:733", "C# ARRAYCOPY 对格式化字符串执行 %VMTX_SELECTOR% 替换后查找源与目标数组名"),
    ("VAR_MATRIX_UNDERSCORE_DIGITS", ['VMTX_I2:2:4 = 918', 'CVTMP = VMTX_I2:2:4'], "int:918",
     "标识符下划线与数字组合及二维边界内访问"),
    ("VAR_MATRIX_VARSET_RANGE", ['VMTX_I1:2 = 91', 'VARSET VMTX_I1, 0, 0, 8', 'CVTMP = VMTX_I1:2'], "int:0",
     "VARSET 指定全数组填零"),
    ("VAR_MATRIX_CHARACTER_FAMILY", [
        "VMTX_CHARCOUNT = CHARANUM",
        "ADDCHARA 0",
        "VMTX_CHARID = CHARANUM - 1",
        "TARGET = VMTX_CHARID",
        "BASE = 101", "MAXBASE = 102", "ABL = 103", "TALENT = 104",
        "EXP = 105", "MARK = 106", "PALAM = 107", "CFLAG:1 = 108",
        'CSTR:1 \'= "角色字符串"', 'NAME \'= "角色名"', 'CALLNAME \'= "呼び名"',
        "CDFLAG:VMTX_CHARID:0:0 = 109",
        "CVTMP = (BASE == 101 && MAXBASE == 102 && ABL == 103 && TALENT == 104 && EXP == 105 && MARK == 106 && PALAM == 107 && CFLAG:1 == 108 && CDFLAG:VMTX_CHARID:0:0 == 109 && CSTR:1 == \"角色字符串\" && NAME == \"角色名\" && CALLNAME == \"呼び名\")",
        "DELCHARA VMTX_CHARID",
        "CVTMP += (CHARANUM == VMTX_CHARCOUNT)"
    ], "int:2", "角色变量全族与 CDFLAG 第二维；临时 ADDCHARA/DELCHARA 前后 CHARANUM 恢复；单下标使用 TARGET"),
]

# 变量矩阵用到的辅助函数（形参/REF 只能写在函数体内，故单独成函数）
VAR_HELPERS = [
    '',
    '@DOC_UPCHECK_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_TARGET',
    '#DIM DYNAMIC DOC_UP, 1000',
    '#DIM DYNAMIC DOC_DOWN, 1000',
    '#DIM DYNAMIC DOC_IDX',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'DOC_TARGET = TARGET',
    'FOR DOC_IDX, 0, VARSIZE("UP")',
    'DOC_UP:DOC_IDX = UP:DOC_IDX',
    'UP:DOC_IDX = 0',
    'NEXT',
    'FOR DOC_IDX, 0, VARSIZE("DOWN")',
    'DOC_DOWN:DOC_IDX = DOWN:DOC_IDX',
    'DOWN:DOC_IDX = 0',
    'NEXT',
    'ADDCHARA 0',
    'TARGET = DOC_N',
    'PALAM:DOC_N:0 = 100',
    'UP:0 = 30',
    'DOWN:0 = 10',
    'UPCHECK',
    'DOC_OK = PALAM:DOC_N:0 == 100 + 30 - 10 && UP:0 == 0 && DOWN:0 == 0',
    'UPCHECK',
    'DOC_OK = DOC_OK && PALAM:DOC_N:0 == 100 + 30 - 10',
    'DELCHARA DOC_N',
    'TARGET = DOC_TARGET',
    'FOR DOC_IDX, 0, VARSIZE("UP")',
    'UP:DOC_IDX = DOC_UP:DOC_IDX',
    'DOC_OK = DOC_OK && UP:DOC_IDX == DOC_UP:DOC_IDX',
    'NEXT',
    'FOR DOC_IDX, 0, VARSIZE("DOWN")',
    'DOWN:DOC_IDX = DOC_DOWN:DOC_IDX',
    'DOC_OK = DOC_OK && DOWN:DOC_IDX == DOC_DOWN:DOC_IDX',
    'NEXT',
    'RETURN DOC_OK && CHARANUM == DOC_N && TARGET == DOC_TARGET',
    '',
    '@DOC_RANDOMIZE_CONTRACT',
    '#DIM DYNAMIC DOC_SEQUENCE, 8',
    '#DIM DYNAMIC DOC_IDX',
    '#DIM DYNAMIC DOC_SEED',
    '#DIM DYNAMIC DOC_VALUE',
    '#DIM DYNAMIC DOC_OK',
    'DOC_OK = 1',
    'FOR DOC_SEED, 731, 733',
    'RANDOMIZE DOC_SEED',
    'FOR DOC_IDX, 0, 8',
    'DOC_SEQUENCE:DOC_IDX = RAND:1000000',
    'NEXT',
    'RANDOMIZE DOC_SEED',
    'FOR DOC_IDX, 0, 8',
    'DOC_VALUE = RAND:1000000',
    'DOC_OK = DOC_OK && DOC_VALUE == DOC_SEQUENCE:DOC_IDX',
    'NEXT',
    'NEXT',
    'RETURN DOC_OK',
    '',
    '@DOC_RANDOM_CONTRACT(DOC_MODE)',
    '#DIM DYNAMIC DOC_MODE',
    '#DIM DYNAMIC DOC_OLD, 625',
    '#DIM DYNAMIC DOC_STATE, 625',
    '#DIM DYNAMIC DOC_SEQUENCE, 8',
    '#DIM DYNAMIC DOC_IDX',
    '#DIM DYNAMIC DOC_OK',
    '#DIM DYNAMIC DOC_VALUE',
    'FOR DOC_IDX, 0, 625',
    'DOC_OLD:DOC_IDX = RANDDATA:DOC_IDX',
    'NEXT',
    'DUMPRAND',
    'FOR DOC_IDX, 0, 625',
    'DOC_STATE:DOC_IDX = RANDDATA:DOC_IDX',
    'NEXT',
    'IF DOC_MODE == 1',
    'RANDOMIZE 731',
    'ENDIF',
    'DUMPRAND',
    'FOR DOC_IDX, 0, 8',
    'DOC_SEQUENCE:DOC_IDX = RAND:1000000',
    'NEXT',
    'IF DOC_MODE == 1',
    'RANDOMIZE 731',
    'ENDIF',
    'IF DOC_MODE == 0',
    'INITRAND',
    'ENDIF',
    'DOC_OK = 1',
    'FOR DOC_IDX, 0, 8',
    'DOC_VALUE = RAND:1000000',
    'DOC_OK = DOC_OK && DOC_VALUE == DOC_SEQUENCE:DOC_IDX',
    'NEXT',
    'FOR DOC_IDX, 0, 625',
    'VARSET RANDDATA, DOC_STATE:DOC_IDX, DOC_IDX, DOC_IDX + 1',
    'NEXT',
    'INITRAND',
    'DUMPRAND',
    'FOR DOC_IDX, 0, 625',
    'DOC_OK = DOC_OK && RANDDATA:DOC_IDX == DOC_STATE:DOC_IDX',
    'VARSET RANDDATA, DOC_OLD:DOC_IDX, DOC_IDX, DOC_IDX + 1',
    'NEXT',
    'RETURN DOC_OK',
    '',
    '@DOC_COPYCHARA_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'ADDCHARA 0',
    'ADDCHARA 0',
    'CFLAG:DOC_N:0 = 731',
    'CFLAG:(DOC_N + 1):0 = 942',
    'COPYCHARA DOC_N, DOC_N + 1',
    'DOC_OK = CFLAG:DOC_N:0 == 731 && CFLAG:(DOC_N + 1):0 == 731',
    'CFLAG:(DOC_N + 1):0 = 113',
    'DOC_OK = DOC_OK && CFLAG:DOC_N:0 == 731',
    'DELCHARA DOC_N',
    'DELCHARA DOC_N',
    'RETURN DOC_OK && CHARANUM == DOC_N',
    '',
    '@DOC_SWAPCHARA_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'ADDCHARA 0',
    'ADDCHARA 0',
    'CFLAG:DOC_N:0 = 731',
    'CFLAG:(DOC_N + 1):0 = 942',
    'SWAPCHARA DOC_N, DOC_N + 1',
    'DOC_OK = CFLAG:DOC_N:0 == 942 && CFLAG:(DOC_N + 1):0 == 731',
    'SWAPCHARA DOC_N, DOC_N + 1',
    'DOC_OK = DOC_OK && CFLAG:DOC_N:0 == 731 && CFLAG:(DOC_N + 1):0 == 942',
    'DELCHARA DOC_N',
    'DELCHARA DOC_N',
    'RETURN DOC_OK && CHARANUM == DOC_N',
    '',
    '@DOC_CVARSET_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'ADDCHARA 0',
    'ADDCHARA 0',
    'ADDCHARA 0',
    'CFLAG:DOC_N:0 = 731',
    'CFLAG:(DOC_N + 1):0 = 942',
    'CFLAG:(DOC_N + 2):0 = 113',
    'CVARSET CFLAG, 0, 123, DOC_N, DOC_N + 2',
    'DOC_OK = CFLAG:DOC_N:0 == 123 && CFLAG:(DOC_N + 1):0 == 123 && CFLAG:(DOC_N + 2):0 == 113',
    'DELCHARA DOC_N',
    'DELCHARA DOC_N',
    'DELCHARA DOC_N',
    'RETURN DOC_OK && CHARANUM == DOC_N',
    '',
    '@DOC_CUPCHECK_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'ADDCHARA 0',
    'PALAM:DOC_N:0 = 100',
    'CUP:DOC_N:0 = 30',
    'CDOWN:DOC_N:0 = 10',
    'CUPCHECK DOC_N',
    'DOC_OK = PALAM:DOC_N:0 == 100 + 30 - 10 && CUP:DOC_N:0 == 0 && CDOWN:DOC_N:0 == 0',
    'CUPCHECK DOC_N',
    'DOC_OK = DOC_OK && PALAM:DOC_N:0 == 100 + 30 - 10',
    'DELCHARA DOC_N',
    'RETURN DOC_OK && CHARANUM == DOC_N',
    '',
    '@DOC_RESET_STAIN_CONTRACT',
    '#DIM DYNAMIC DOC_N',
    '#DIM DYNAMIC DOC_OK',
    'DOC_N = CHARANUM',
    'ADDCHARA 0',
    'STAIN:DOC_N:0 = 731',
    'STAIN:DOC_N:2 = 942',
    'RESET_STAIN DOC_N',
    'DOC_OK = STAIN:DOC_N:0 == 0 && STAIN:DOC_N:2 == 2',
    'STAIN:DOC_N:2 = 113',
    'RESET_STAIN DOC_N',
    'DOC_OK = DOC_OK && STAIN:DOC_N:2 == 2',
    'DELCHARA DOC_N',
    'RETURN DOC_OK && CHARANUM == DOC_N',
    "",
    "@DOC_ARRAYMSORTEX_CONTRACT",
    "#FUNCTION",
    "#DIM DYNAMIC DOC_SORT_KEY, 3",
    "#DIM DYNAMIC DOC_SORT_VALUE, 3",
    "#DIMS DYNAMIC DOC_SORT_NAMES, 2",
    "#DIM DYNAMIC DOC_SORT_OK",
    "DOC_SORT_KEY:0 = 30",
    "DOC_SORT_KEY:1 = 10",
    "DOC_SORT_KEY:2 = 20",
    "DOC_SORT_VALUE:0 = 300",
    "DOC_SORT_VALUE:1 = 100",
    "DOC_SORT_VALUE:2 = 200",
    'DOC_SORT_NAMES:0 \'= "DOC_SORT_KEY"',
    'DOC_SORT_NAMES:1 \'= "DOC_SORT_VALUE"',
    'DOC_SORT_OK = ARRAYMSORTEX("DOC_SORT_KEY", DOC_SORT_NAMES, 1, 3)',
    "RETURNF DOC_SORT_OK == 1 && DOC_SORT_KEY:0 == 10 && DOC_SORT_KEY:1 == 20 && DOC_SORT_KEY:2 == 30 && DOC_SORT_VALUE:0 == 100 && DOC_SORT_VALUE:1 == 200 && DOC_SORT_VALUE:2 == 300",
    "",
    "@DOC_STATE_NUMBER",
    "#FUNCTION",
    "RETURNF 731",
    "",
    "@DOC_STATE_TEXT",
    "#FUNCTIONS",
    'RETURNF "甲乙"',
    "",
    "@VMTX_DYNAMIC_SCOPE_SMOKE",
    "#FUNCTION",
    "#DIM DYNAMIC VMTX_LOCAL",
    "VMTX_LOCAL += 1",
    "RETURNF VMTX_LOCAL",
    "",
    "@VMTX_REF_SCALAR(VMTX_REF_VALUE)",
    "#DIM REF VMTX_REF_VALUE",
    "VMTX_REF_VALUE += 5",
    "RETURN",
    "",
    "@VMTX_REF_BYNAME(VMTX_REF_VALUE)",
    "#DIM REFBYNAME VMTX_REF_VALUE",
    "VMTX_REF_VALUE += 5",
    "RETURN",
    "",
    "@VMTX_REF_ARRAY(VMTX_REF_VALUE)",
    "#DIM REF VMTX_REF_VALUE, 0",
    "VMTX_REF_VALUE:2 += 5",
    "RETURN",
]


# ---------------------------------------------------------------- 容器存储矩阵
# 与变量同构的三段式：建 → 写 → 读 → 还原（释放/写回） → 再读。
# 期望一律按 C# 参考实现（Creator.Method.cs），引擎不一致就 xfail，不改期望迁就引擎。
STORE_CASES = [
    # (名字, 建+写+读 语句, 读回期望, 说明, 还原+再读 语句, 再读期望)
    ("VAR_STORE_DT_CREATE", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_EXIST("VMTX_DT")',
    ], "int:1", "数据表：创建后可查询到存在",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VAR_STORE_DT_CREATE_AGAIN", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_CREATE("VMTX_DT")',
    ], "int:0", "数据表：重复创建返回 0（幂等）",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VAR_STORE_DT_ROW", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_ROW_LENGTH("VMTX_DT")',
    ], "int:1", "数据表：加一行后行数为 1",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_CLEAR", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "c0", 17)',
        'CVTMP = DT_CLEAR("VMTX_DT")',
        'CVTMP = DT_ROW_LENGTH("VMTX_DT")',
    ], "int:0", "数据表：清空后行数为 0",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_DT_COLUMN_LENGTH", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_COLUMN_LENGTH("VMTX_DT")',
    ], "int:2", "数据表：内置 id 列加自定义列共 2 列",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_DT_COLUMN_NAMES", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_COLUMN_NAMES("VMTX_DT", SMOKE_STR)',
        "CVTMP_S '= SMOKE_STR:0",
    ], "str:id", "数据表：列名 REF 数组首项为 id",
     ['CVTMP = DT_COLUMN_NAMES("VMTX_DT", SMOKE_STR)',
      "CVTMP_S '= SMOKE_STR:0",
      'CVTMP = DT_RELEASE("VMTX_DT")'], "str:id"),

    ("VST_DT_NOCASE", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "Name", "string")',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "Name", "Name1")',
        'CVTMP = DT_NOCASE("VMTX_DT", 1)',
        'CVTMP = DT_SELECT("VMTX_DT", "Name LIKE \'n%\'")',
    ], "int:1", "数据表：NOCASE 开启后 LIKE 忽略大小写",
     ['CVTMP = DT_NOCASE("VMTX_DT", 0)',
      'CVTMP = DT_SELECT("VMTX_DT", "Name LIKE \'n%\'")',
      'CVTMP = CVTMP == 0 && DT_RELEASE("VMTX_DT") == 1'], "int:1"),

    ("VST_ROW_SET", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'SMOKE_FLAG:0 = DT_ROW_ADD("VMTX_DT", "c0", 17)',
        'CVTMP = DT_ROW_SET("VMTX_DT", SMOKE_FLAG:0, "c0", 29)',
        'CVTMP = DT_CELL_GET("VMTX_DT", 0, "c0")',
    ], "int:29", "数据表：按行 id 更新单元格后读回新值",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_ROW_REMOVE", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "c0", 17)',
        'CVTMP = DT_ROW_REMOVE("VMTX_DT", CVTMP)',
        'CVTMP = DT_ROW_LENGTH("VMTX_DT")',
    ], "int:0", "数据表：按行 id 删除后行数为 0",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_DT_CELL_GETS", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "string")',
        'SMOKE_FLAG:0 = DT_ROW_ADD("VMTX_DT", "c0", "hello")',
        'CVTMP_S \'= DT_CELL_GETS("VMTX_DT", SMOKE_FLAG:0, "c0", 1)',
    ], "str:hello", "数据表：按行 id 读取字符串单元格",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_ISNULL", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "string")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_ISNULL("VMTX_DT", 0, "c0")',
    ], "int:1", "数据表：未写入单元格为 null",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_SELECT", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "c0", 17)',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "c0", 29)',
        'CVTMP = DT_SELECT("VMTX_DT", "c0 = 29", , LOCAL)',
    ], "int:1", "数据表：筛选返回匹配行数",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_COLUMN_OPTIONS", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'DT_COLUMN_OPTIONS "VMTX_DT", "c0", DEFAULT, 23',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_GET("VMTX_DT", 0, "c0")',
    ], "int:23", "数据表：列默认值用于新行",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_COLUMN", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_COLUMN_EXIST("VMTX_DT", "c0")',
    ], "int:5", "数据表：省略类型时列默认为 string，C# TypeToInt 返回 5",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VAR_STORE_DT_COLUMN_REMOVE", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_COLUMN_REMOVE("VMTX_DT", "c0")',
        'CVTMP = DT_COLUMN_EXIST("VMTX_DT", "c0")',
    ], "int:0", "数据表：删列后不存在",
     ['CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_DT_CELL_SET", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 4242)',
    ], "int:1", "数据表：写单元格成功返回 1",
     ['CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 0)',
      'CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_GET", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 4242)',
        'CVTMP = DT_CELL_GET("VMTX_DT", 0, "c0")',
    ], "int:4242", "数据表：写后读回同一单元格",
     ['CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 0)',
      'CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_SET_ID", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", CVTMP, "c0", 4242, 1)',
    ], "int:1", "数据表：按行 id 写单元格",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_GET_ID", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'SMOKE_FLAG:0 = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", SMOKE_FLAG:0, "c0", 4242, 1)',
        'CVTMP = DT_CELL_GET("VMTX_DT", SMOKE_FLAG:0, "c0", 1)',
    ], "int:4242", "数据表：按行 id 读单元格",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_SET_BAD_COLUMN", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "missing", 4242)',
    ], "int:-3", "数据表：写入不存在的列返回 -3",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_SET_BAD_ROW", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 9, "c0", 4242)',
    ], "int:-3", "数据表：写入不存在的行返回 -3",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_SET_ID_COLUMN", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "id", 4242)',
    ], "int:0", "数据表：id 列不可写，返回 0",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VST_DT_CELL_SET_TYPE_MISMATCH", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", "wrong")',
    ], "int:-2", "数据表：值类型错误返回 -2",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VAR_STORE_DT_CELL_RESTORE", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0")',
        'CVTMP = DT_ROW_ADD("VMTX_DT")',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 4242)',
        'CVTMP = DT_CELL_SET("VMTX_DT", 0, "c0", 0)',
        'CVTMP = DT_CELL_GET("VMTX_DT", 0, "c0")',
    ], "int:0", "数据表：写回原值后读回 0（可还原）",
     ['CVTMP = DT_RELEASE("VMTX_DT")'], "int:1"),

    ("VAR_STORE_XML_DOCUMENT", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>v0</a></root>")',
        'CVTMP = XML_EXIST("VMTX_XML")',
    ], "int:1", "XML：加载文档后可查询到存在",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_GET", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>v0</a></root>")',
        "CVTMP_S '= \"\"",
        'CVTMP = XML_GET(0, "/root/a", CVTMP_S, 1)',
    ], "str:v0", "XML：按路径读回原文本",
     ['CVTMP = XML_RELEASE(0)'], "int:1"),

    ("VST_XML_SET", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>v0</a></root>")',
        'CVTMP = XML_SET(0, "/root/a", "v1")',
    ], "int:1", "XML：写节点成功返回 1",
     ['CVTMP = XML_RELEASE(0)'], "int:1"),

    ("VST_XML_RT", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>v0</a></root>")',
        'CVTMP = XML_SET(0, "/root/a", "v1")',
        'CVTMP = XML_GET(0, "/root/a", 1, 1)',
        "CVTMP_S '= RESULTS:0",
    ], "str:v1", "XML：写后读回新文本",
     ['CVTMP = XML_RELEASE(0)'], "int:1"),

    ("VST_XML_RESTORE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>v0</a></root>")',
        'CVTMP = XML_SET(0, "/root/a", "v1")',
        'CVTMP = XML_SET(0, "/root/a", "v0")',
        'CVTMP = XML_GET(0, "/root/a", 1, 1)',
        "CVTMP_S '= RESULTS:0",
    ], "str:v0", "XML：写回原文本后读回原值（可还原）",
     ['CVTMP = XML_RELEASE(0)'], "int:1"),

    ("VST_DT_XML_ROUNDTRIP", [
        'CVTMP = DT_CREATE("VMTX_DT")',
        'CVTMP = DT_COLUMN_ADD("VMTX_DT", "c0", "int32")',
        'CVTMP = DT_ROW_ADD("VMTX_DT", "c0", 37)',
        'CVTMP_S \'= DT_TOXML("VMTX_DT", SMOKE_STR:0)',
        'CVTMP = DT_CLEAR("VMTX_DT")',
        'CVTMP = DT_FROMXML("VMTX_DT", SMOKE_STR:0, CVTMP_S)',
        'CVTMP = DT_CELL_GET("VMTX_DT", 0, "c0")',
    ], "int:37", "数据表：导出 XML、清空并导入后读回单元格",
     ['CVTMP = DT_CLEAR("VMTX_DT")', 'CVTMP = DT_ROW_LENGTH("VMTX_DT")',
      'CVTMP = DT_RELEASE("VMTX_DT")', 'CVTMP = DT_EXIST("VMTX_DT")'], "int:0"),

    ("VST_XML_ADDNODE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>old</a></root>")',
        'CVTMP = XML_ADDNODE(0, "/root/a", "<b>new</b>")',
        'CVTMP = XML_GET(0, "/root/a/b", CVTMP_S, 1)',
    ], "str:new", "XML：在目标节点后添加节点",
     ['CVTMP = XML_RELEASE(0)', 'CVTMP = XML_EXIST(0)'], "int:0"),

    ("VST_XML_ADDNODE_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>old</a></root>")',
        'CVTMP = XML_ADDNODE_BYNAME("VMTX_XML", "/root/a", "<b>new</b>")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a/b", CVTMP_S, 1)',
    ], "str:new", "XML：按文档名添加节点",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_ADDATTRIBUTE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>old</a></root>")',
        'CVTMP = XML_ADDATTRIBUTE(0, "//a", "key", "value")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_ADDATTRIBUTE_RETURN")',
        'CVTMP = XML_GET(0, "/root/a/@key", CVTMP_S, 0)',
    ], "str:value", "XML：添加属性",
     ['CVTMP = XML_RELEASE(0)', 'CVTMP = XML_EXIST(0)'], "int:0"),

    ("VST_XML_ADDATTRIBUTE_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>old</a></root>")',
        'CVTMP = XML_ADDATTRIBUTE_BYNAME("VMTX_XML", "//a", "key", "value")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_ADDATTRIBUTE_BYNAME_RETURN")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a/@key", CVTMP_S, 0)',
    ], "str:value", "XML：按文档名添加属性",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_GET_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>named</a></root>")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a", CVTMP_S, 1)',
    ], "str:named", "XML：按文档名读取节点文本",
     ['CVTMP = XML_RELEASE("VMTX_XML")'], "int:1"),

    ("VST_XML_SET_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>old</a></root>")',
        'CVTMP = XML_SET_BYNAME("VMTX_XML", "/root/a", "new")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a", CVTMP_S, 1)',
    ], "str:new", "XML：按文档名写节点文本",
     ['CVTMP = XML_SET_BYNAME("VMTX_XML", "/root/a", "old")',
      'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a", CVTMP_S, 1)', 'CVTMP = XML_RELEASE("VMTX_XML")'], "str:old"),

    ("VST_XML_REMOVENODE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>old</a></root>")',
        'CVTMP = XML_REMOVENODE(0, "//a")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_REMOVENODE_RETURN")',
        'CVTMP = XML_GET(0, "/root/a")',
    ], "int:0", "XML：移除节点",
     ['CVTMP = XML_RELEASE(0)', 'CVTMP = XML_EXIST(0)'], "int:0"),

    ("VST_XML_REMOVENODE_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>old</a></root>")',
        'CVTMP = XML_REMOVENODE_BYNAME("VMTX_XML", "//a")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_REMOVENODE_BYNAME_RETURN")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a")',
    ], "int:0", "XML：按文档名移除节点",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_REMOVEATTRIBUTE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a key=\'value\'>old</a></root>")',
        'CVTMP = XML_REMOVEATTRIBUTE(0, "//a/@key")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_REMOVEATTRIBUTE_RETURN")',
        'CVTMP = XML_GET(0, "/root/a/@key")',
    ], "int:0", "XML：移除属性",
     ['CVTMP = XML_RELEASE(0)', 'CVTMP = XML_EXIST(0)'], "int:0"),

    ("VST_XML_REMOVEATTRIBUTE_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a key=\'value\'>old</a></root>")',
        'CVTMP = XML_REMOVEATTRIBUTE_BYNAME("VMTX_XML", "//a/@key")',
        'CALL ASSERT_EQ(CVTMP, 1, "XML_REMOVEATTRIBUTE_BYNAME_RETURN")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/a/@key")',
    ], "int:0", "XML：按文档名移除属性",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_REPLACE", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>old</a></root>")',
        'CVTMP = XML_REPLACE(0, "/root/a", "<b>new</b>")',
        'CVTMP = XML_GET(0, "/root/b", CVTMP_S, 1)',
    ], "str:new", "XML：替换目标节点",
     ['CVTMP = XML_RELEASE(0)', 'CVTMP = XML_EXIST(0)'], "int:0"),

    ("VST_XML_REPLACE_BYNAME", [
        'CVTMP = XML_DOCUMENT("VMTX_XML", "<root><a>old</a></root>")',
        'CVTMP = XML_REPLACE_BYNAME("VMTX_XML", "/root/a", "<b>new</b>")',
        'CVTMP = XML_GET_BYNAME("VMTX_XML", "/root/b", CVTMP_S, 1)',
    ], "str:new", "XML：按文档名替换目标节点",
     ['CVTMP = XML_RELEASE("VMTX_XML")', 'CVTMP = XML_EXIST("VMTX_XML")'], "int:0"),

    ("VST_XML_TOSTR", [
        'CVTMP = XML_DOCUMENT(0, "<root><a>marker</a></root>")',
        'CVTMP_S \'= XML_TOSTR(0)',
    ], "str:<root><a>marker</a></root>", "XML：整棵树序列化精确值",
     ['CVTMP = XML_RELEASE(0)'], "int:1"),
]


# 容器存储期望按 C# 语义固定；已修复项不再登记 xfail。
STORE_XFAIL = {}


def store_rows():
    """容器（DT / XML）矩阵：建 → 写 → 读 → 还原 → 再读，还原段单独成行。"""
    rows = []
    for name, lines_, expected, note, restore, restore_expected in STORE_CASES:
        for index, line in enumerate(lines_):
            if line.startswith('CALL ASSERT_EQ(CVTMP, 1, '):
                rows.append((f"{name}_RETURN", "var", "call", "\\n".join(lines_[:index]),
                             f"自动生成：{note}（返回值）", "", "int:1"))
                lines_ = lines_[index + 1:]
                break
        rows.append((name, "var", "call", "\\n".join(lines_),
                     f"自动生成：{note}", "", expected,
                     f"xfail: {STORE_XFAIL[name]}" if name in STORE_XFAIL else ""))
        rows.append((f"{name}_RELEASED", "var", "call", "\\n".join(restore),
                     f"自动生成：{note}（释放后状态还原）", "", restore_expected))
    return rows


def var_rows():
    """变量矩阵行：kind=var，snippet 为「赋值 + 读回」，expected 断言读回值。"""
    rows = []
    for name, lines_, expected, note in VAR_CASES:
        # 字符串左值必须用 '=：裸 `X = Y` 在 ERB 里是「原样文本赋值」，
        # 会把右值当字面量文本写进去（不是读变量）。
        lines_ = [re.sub(r"^CVTMP_S = ", "CVTMP_S '= ", line) for line in lines_]
        snap = snapshot_of(name, lines_)
        if snap:
            # 三段式：先用快照读一次，再写、再读、再还原、再读。
            # 还原段单独成行，断言目标 == 快照变量（不依赖初始值的绝对值）。
            lines_ = [snap[0]] + lines_
        snippet = "\\n".join(lines_)
        rows.append((name, "var", "call", snippet, f"自动生成：{note}", "", expected))
        if snap:
            rows.append((f"{name}_RESTORED", "var", "call", "\\n".join(snap[1]),
                         f"自动生成：{note}（还原后读回原值）", "", f"same:{snap[2]}"))
    return rows


READ_ONLY_PREFIX = ("VAR_MATRIX_CONST", "VAR_MATRIX_VARSIZE", "VAR_MATRIX_UNWRITTEN_READ")


def _string_vars() -> set:
    """从 VAR_DECLS 抽出字符串变量名（#DIMS = 字符串，#DIM = 整数）。

    只按赋值语句的字面量猜类型不可靠：`i = 2` 里的 i 可能是 #DIMS 声明的字符串，
    此时 `VMTX_SNAP_I = i` 就是「拿字符串赋给整数」，必须按声明判定。
    """
    names = set()
    for decl in VAR_DECLS:
        match = re.match(r"^#DIMS\s+(?:(?:GLOBAL|SAVEDATA|CONST|REF|REFBYNAME|DYNAMIC)\s+)*([A-Za-z_]\w*)", decl)
        if match:
            names.add(match.group(1))
    return names


STRING_VARS = _string_vars()
CONST_TARGETS = ("VMTX_CI", "VMTX_CS")


def snapshot_of(name, lines_):
    """可写用例返回 (快照语句, [还原语句, 读回语句], 快照变量)；只读用例返回 None。

    这是「可修改、可还原」的确定性变量夹具：任何用例结束后变量回到进入时的值，
    因此组35 连续跑两次结果一致，也不会给后续组留下脏值。
    """
    if name.startswith(READ_ONLY_PREFIX) or not lines_:
        return None
    first = lines_[0]
    match = re.match(r"^([A-Za-z_][\w:]*)\s*'?=", first)
    if not match:
        return None
    target = match.group(1)
    if target.startswith(CONST_TARGETS):
        return None
    base = target.split(":", 1)[0]
    is_str = "'=" in first or base in STRING_VARS
    snap = "VMTX_SNAP_S" if is_str else "VMTX_SNAP_I"
    if is_str:
        return (f"{snap} '= {target}",
                [f"{target} '= {snap}", f"CVTMP_S '= {target}"],
                snap)
    return (f"{snap} = {target}",
            [f"{target} = {snap}", f"CVTMP = {target}"],
            snap)

def build_draft():
    rows = []
    for kind, d in DOC_DIRS.items():
        for p in sorted(d.glob("*.md")):
            name = p.stem
            t = read(p)
            call = func_call(name, t) if kind == "func" else cmd_call(name, t)
            why = skip_reason(t)
            if why:
                mode = "skip"
            elif call is None:
                mode, why = "skip", "文档未给出可合成的调用"
            else:
                mode = "call"
            rows.append((name, kind, mode, call or "", why or "", ""))
    rows.extend(var_rows())
    rows.extend(store_rows())          # 变量矩阵（声明与用例同源，见 VAR_DECLS/VAR_CASES）
    return rows


def main() -> int:
    draft = build_draft()
    if "--check" not in sys.argv:
        OUT_TSV.write_text(
            "# name\tkind\tmode\tsnippet\tnote\tinput\texpected\txfail\n"
            + "\n".join("\t".join(r).rstrip() for r in draft) + "\n",
            encoding="utf-8")

    rows = load_reviewed()
    if rows is None:
        if "--check" in sys.argv:
            print("复核清单不存在，无法验证生成结果")
            return 1
        print(f"[!] 未见复核清单 {REVIEWED_TSV.name}，先按草稿生成（生成后应经复核再回写）")
        rows = [(*r, "") for r in draft]
        # 复核清单缺失时，草稿即当前清单
        REVIEWED_TSV.write_text(
            "# name\tkind\tmode\tsnippet\tnote\tinput\n"
            + "\n".join("\t".join(r) for r in rows) + "\n", encoding="utf-8")
    if "--check" in sys.argv:
        from collections import Counter
        print(dict(Counter((r[1], r[2]) for r in rows)))
        return 0

    funcs = [r for r in rows if r[1] == "func"]
    cmds = [r for r in rows if r[1] == "cmd"]
    languages = [r for r in rows if r[1] == "language"]
    variables = [r for r in rows if r[1] == "var"]
    errors = [r for r in rows if r[1] in ("error", "warning")]
    body = ['; 场景 21: 文档语义冒烟', '@EXAMPLE_SCENE_21', '#DIM SCENE_FAILURES', 'SCENE_FAILURES = 0', 'MEASURE_ON = 1', 'CALL TEST_DOC_SMOKE', 'SCENE_FAILURES += RESULT', 'CALL TEST_SUMMARY, SCENE_FAILURES', 'RETURN SCENE_FAILURES', ''] + [
        ";=============================================================",
        "; [35] 文档语义冒烟（由 test/gen_doc_smoke.py 从 test/data/*.md 生成，勿手改）",
        ";",
        "; 依据：test/data/commands/*.md、test/data/functions/*.md —— 每条命令/函数的",
        ";       签名、用法示例与副作用描述；参数取自文档，不再一律传 0 或写裸命令名。",
        ";       language kind 条目逐项引用 test/data/language 文档。",
        "; 生成：python3 test/gen_doc_smoke.py",
        "; 复核清单：test/data/doc_smoke.tsv（mode=skip 的条目注明原因）",
        "; language 场景按组63 A/C/D/E 迁移，逐条保留文档引用。",
        ";=============================================================",
        "; 语言清单助手：由生成器产出，供 D2/D3/E3/E4/E5 复核 #FUNCTION(S)；数组场景变量在测试函数内声明。",
        "@SMOKE_DEFAULTS(VALUE, EXTRA = 7)",
        "#FUNCTION",
        "#DIM VALUE",
        "#DIM EXTRA",
        "RETURNF VALUE + EXTRA",
        "",
        "@SMOKE_PICK(POOL, POS = 0)",
        "#FUNCTIONS",
        "#DIMS POOL",
        "#DIM POS",
        "#DIM SMOKE_POS",
        "#DIM SMOKE_NEXT",
        "#DIMS SMOKE_REST",
        "SMOKE_REST '= POOL",
        "SMOKE_POS = 0",
        "WHILE SMOKE_POS < POS",
        '    SMOKE_NEXT = STRFINDU(SMOKE_REST, "/")',
        "    SIF SMOKE_NEXT < 0",
        "        BREAK",
        "    SMOKE_REST '= SUBSTRINGU(SMOKE_REST, SMOKE_NEXT + 1, -1)",
        "    SMOKE_POS ++",
        "WEND",
        'SMOKE_NEXT = STRFINDU(SMOKE_REST, "/")',
        "SIF SMOKE_NEXT < 0",
        "    RETURNF SMOKE_REST",
        "RETURNF SUBSTRINGU(SMOKE_REST, 0, SMOKE_NEXT)",
        "",
        *VAR_HELPERS[1:],
        "",
        "@TEST_DOC_SMOKE",
        "#DIMS B2_NAMES, 4",
        "#DIM B2_IDS, 4",
        "#DIM NONG",
        "#DIM CVTMP",
        "#DIMS CVTMP_S",
        "#DIMS FIX_S",
        "#DIM SMOKE_FLAG, 4",
        "#DIMS SMOKE_STR, 4",
        "#DIM SMOKE_IDX = 1",
        "#DIMS SMOKE_S, 3, 3",
        "#DIM SMOKE_I",
        "",
        "PRINTL == 组35：文档语义冒烟（依据 test/data 的 md） ==",
        "",
        ";---- 35.1 式中函数 ----",
    ]
    fed = []                                        # 需要 runner 注入输入的条目

    def emit(name: str, mode: str, snip: str, note: str, inp: str = "", expected: str = "") -> None:
        if _kind in ("error", "warning"):
            label = "diagnostic" if _kind == "warning" else "error"
            body.append(f"; NEGATIVE {name}: expected {label} containing {expected.split(':', 1)[-1]}")
            body.append(f"; ISOLATED_FIXTURE {name} {expected}")
            body.extend(f";   {line}" for line in snip.splitlines())
        elif mode == "call":
            body.extend(snip.splitlines())              # TSV 字段中的真实换行表示多行 ERB
            if expected:
                typ, value = expected.split(":", 1)
                actual = "RESULT" if _kind == "cmd" else ("CVTMP_S" if expected.startswith("str:") else "CVTMP")
                if typ == "int":
                    body.append(f'CALL ASSERT_EQ({actual}, {value}, "{name}")')
                elif typ == "str":
                    # Expected values are data, not ERB source. Escape them once
                    # now that quoted statement operands share the C# decoder.
                    literal = value.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t')
                    body.append(f'CALL ASSERT_SEQ({actual}, "{literal}", "{name}")')
                elif typ == "same":
                    # 还原断言：读回值必须等于快照变量（不写死绝对值）
                    seq = "ASSERT_SEQ" if value.endswith("_S") else "ASSERT_EQ"
                    target = "CVTMP_S" if value.endswith("_S") else "CVTMP"
                    body.append(f'CALL {seq}({target}, {value}, "{name}")')
                body.append("NONG += RESULT")
            if inp.strip():
                body.append(f";   ↑ 需注入输入：{inp.strip()}")
                fed.append((name, inp.strip()))
        else:
            body.append(f"; SKIP {name} —— {note}".rstrip())

    for section_name, section_rows in (("35.1 式中函数", funcs), ("35.2 命令", cmds), ("35.3 语言特性", languages), ("35.4 变量赋值与获取", variables), ("35.5 负向诊断", errors)):
        if section_name != "35.1 式中函数":
            body += ["", f";---- {section_name} ----"]
        for row in section_rows:
            row = tuple(row) + ("",) * (7 - len(row))
            row = tuple(row) + ("",) * (8 - len(row))
            name, _kind, mode, snip, note, inp, expected, xfail = row[:8]
            marker = "DOC_EXAMPLE" if name.startswith("DOC_EXAMPLE_") else "DOC_SMOKE"
            xfail_marker = f" xfail={xfail[7:]}" if xfail else ""
            body.append(f"; {marker} {name} {_kind} {mode}{xfail_marker}")
            if marker == "DOC_EXAMPLE" and _kind == "cmd" and expected:
                body.append("; SOURCE " + note.split(" 示例 ", 1)[0])
            if _kind == "language":
                head = note.split("#", 1)[0].strip()
                # note 可能写成「test/data/language/xxx.md 示例 N；…」的整条路径
                if head.startswith("test/data/language/"):
                    head = head[len("test/data/language/"):].split(" ", 1)[0]
                m_doc = re.match(r"^([^\s#:]+?\.md)", note)
                if m_doc and (DOC_DIRS["language"] / m_doc.group(1)).is_file():
                    # note 以「文档.md：…」开头（skip 行常写成这样）
                    source = m_doc.group(1)
                elif (DOC_DIRS["language"] / head).is_file():
                    source = head
                elif name.startswith("A"):
                    source = "变量.md"
                elif name.startswith(("C1_", "C2_", "C3_", "C4_")) or name.startswith("D2_") or name.startswith("D3_"):
                    source = "运算符.md"
                elif name.startswith("D1_"):
                    source = "预处理与定义.md"
                else:
                    source = "表达式.md"
                # note 形如「文档.md#标题」时只保留标题，避免 SOURCE 里重复文档名
                if note.startswith(source + "#"):
                    heading = note.split("#", 1)[1].strip()
                elif note.startswith(source):
                    heading = note[len(source):].lstrip("：: ").strip()
                else:
                    heading = note
                body.append(f"; SOURCE test/data/language/{source}# {heading}")
            emit(name, mode, snip, note, inp, expected)
    if fed:
        body += ["", ";---- 35.3 需注入输入的条目（供 runner 组 script 用） ----"]
        body += [f";   {n}: {i}" for n, i in fed]
    body += [
        "",
        'CALL ASSERT_EQ, 1, 1, @"组35 文档语义冒烟执行完毕（无异常中断）"',
        "NONG += RESULT",
        "RETURN NONG",
    ] + [""]
    OUT_ERH.write_text("\n".join(
        ["; 组35 语言层广域声明（由 test/gen_doc_smoke.py 生成，勿手改）",
         "#DIM MEASURE_ON",
         "#DIM DOC_VAR_A",
         "#DIM DOC_ERD, 3",
         "#DIMS SMOKE_RESULT",
         ";---- 变量矩阵（组35.4 赋值与获取；声明与用例由 VAR_DECLS/VAR_CASES 同源生成）----"]
        + VAR_DECLS + [""]), encoding="utf-8")
    OUT_ERB.write_text("\n".join(body), encoding="utf-8")
    from collections import Counter
    c = Counter((r[1], r[2]) for r in rows)
    print(f"写出 {OUT_TSV.name} 与 {OUT_ERB.name}")
    print("函数:", {k: v for k, v in c.items() if k[0] == 'func'},
          " 命令:", {k: v for k, v in c.items() if k[0] == 'cmd'})
    return 0


if __name__ == "__main__":
    sys.exit(main())
