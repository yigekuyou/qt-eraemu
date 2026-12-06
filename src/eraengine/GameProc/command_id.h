/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef ERAENGINE_GAMEPROC_COMMAND_ID_H
#define ERAENGINE_GAMEPROC_COMMAND_ID_H

#include <QString>

namespace execution {

// ---------------------------------------------------------------------------
// 语句命令 / 语句形运算符的分派 id。
//
// 为什么需要：ExecutionEngine 的每条指令分派里挂着 91 处
// `name == "ADDCHARA"`、`name == QLatin1String("REF")` 形式的顺序比较（一条普通
// 赋值要空跑二十几次 strlen + 逐字符比较才轮到自己的分支）。IR 在装载期已经把
// 整行定型过一次，名字是装载期事实，运行期没必要再比字符串。
//
// 判据与原比较**完全一致**：
//   * 大小写敏感（原来的 `QString == "字面量"` 就是大小写敏感的）；
//   * 只对下表列出的原文名字给 id，其余（用户函数、扩展命令、EM 命令）一律
//     `Other`，仍走原有的按名回退路径 —— 所以这张表少一项不会改变行为，
//     但那条命令的分派会变成永假的整数比较。因此**新增分派点必须同步进表**，
//     见 test_command_id 的逐字对照回归。
//
// 枚举值用命令原文的大写拼写（与 RunnerInstruction::CALLFORM 同一风格）；
// 运算符按语义取名。unsigned char 足够（< 256 项）。
// ---------------------------------------------------------------------------
enum class BareCommand : unsigned char {
    Other = 0,
    // 语句形运算符
    Assign,             // =
    FormAssign,         // '=
    PlusAssign, MinusAssign, MulAssign, DivAssign, ModAssign,
    BitAndAssign, BitOrAssign, BitXorAssign, ShlAssign, ShrAssign,
    Inc, Dec, Plus, Minus, Mul, Div, Mod,
    // 语句命令
    ADDCHARA, ADDSPCHARA, ADDVOIDCHARA, ADDDEFCHARA, DELCHARA, DELALLCHARA,
    ALIGNMENT, ARGS, ASSERT, BAR, BARL, CHKDATA, CLEARLINE, CLEARTEXTBOX,
    CUPCHECK, CVARSET, DATA, DATAFORM, DATALIST, DELDATA, ENCODETOUNI,
    ENDDATA, ENDLIST, ENDNOSKIP, FORCEKANA, GETTIME, HTML_TAGSPLIT, LOCALS,
    NOSKIP, OUTPUTLOG, POWER, PRINT_ABL, PRINT_EXP, PRINT_ITEM, PRINT_MARK,
    PRINT_PALAM, PRINT_SHOPITEM, PRINT_TALENT, PRINTCPERLINE, RANDOMIZE,
    REDRAW, REF, REFBYNAME, REUSELASTLINE, SAVENOS, SET, SETS, SKIPDISP,
    SORTCHARA, SPLIT, TIMES, UPCHECK, VARI, VARS, VARSET, VAR_SET,
    Count,   // 末尾哨兵：id 表按枚举序遍历（见 instruction_ir.cpp 的 bareCommandName）
};

// 装载期查一次（每条指令一次哈希）；运行期只读 Instruction::command。
// 反向表 bareCommandName 在 instruction_ir.cpp，-Wswitch 强制逐个覆盖。
BareCommand bareCommandOf(const QString& name);

// id -> 原文（Other 与哨兵 Count 返回 nullptr）。定义在 instruction_ir.cpp，
// 与分派表同源；test_command_id 用它双向核对两张表不会漂移。
const char* bareCommandName(BareCommand cmd);

}  // namespace execution

#endif  // ERAENGINE_GAMEPROC_COMMAND_ID_H
