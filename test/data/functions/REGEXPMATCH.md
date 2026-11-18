# REGEXPMATCH

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：式中函数（EM 扩展 / 正则表达式）
- **签名**：
  - `int REGEXPMATCH(str 目标, str 模式{, int 输出到 RESULTS})`
  - `int REGEXPMATCH(str 目标, str 模式, int 分组数变量, str 结果数组变量)`
- **文档来源**：`ecd/`、`zh/` 两套中文文档与 EE readme 未收录；本分支 readme `emuera.em/Readme/Emuera.EM_readme.txt:134-138`（「◆ <1> int REGEXPMATCH str, pattern(, output) ／ <2> int REGEXPMATCH str, pattern, groupCount, matches」）有记载；changelog `emuera.em/Readme/Emuera.EM_changelog.txt:3`「REGEXPMATCH機能拡張」（v7）。语义以源码为准。

## 语义

用 .NET 正则表达式在目标字符串中做匹配，返回**匹配成功的个数**（`MatchCollection.Count`），没有匹配时返回 `0`。模式字符串非法（`ArgumentException`）时抛 `CodeEE`（`"REGEXPMATCH関数: 第2引数が正規表現として不正です: …"`）。

结果的取出方式有两种：

- **形式 1**：第 3 参数为非 `0` 的整数时，把**分组个数**写入 `RESULT:1`，把各匹配的各分组内容写入 `RESULTS`。写入顺序是「对每个匹配、按 `Regex.GetGroupNames()` 的顺序」依次追加，总量为 `分组数 × 匹配数`（`RESULTS` 数组放不下时截断）。第 3 参数为 `0` 或省略时只返回个数，不写任何结果。
- **形式 2**：第 3 参数必须是**整数变量**，接收分组个数；第 4 参数必须是**字符串数组变量**，接收各匹配的各分组内容（同样是 `分组数 × 匹配数` 个，按数组长度截断）。

未参与匹配的分组取空字符串（`match.Groups[name].Value` 对未参与分组返回 `""`）。

## 用法

### int REGEXPMATCH(目标, 模式{, 输出到 RESULTS})
- 目标：被搜索的字符串。
- 模式：.NET 正则表达式（`RegexFactory.GetRegex` 缓存编译结果）。
- 输出到 RESULTS：`0`/省略 → 只返回个数；非 `0` → 同时写 `RESULT:1`（分组数）与 `RESULTS`（分组内容）。
- 返回值：匹配个数。
```erb
; 形式 1：只数个数
PRINTVL REGEXPMATCH("a1 b2 c3", "[a-z][0-9]")        ; 3

; 形式 1：取出分组
REGEXPMATCH "2026-10-07", "([0-9]{4})-([0-9]{2})-([0-9]{2})", 1
PRINTL RESULT:1        ; 分组个数
PRINTL RESULTS:0        ; 整个匹配 "2026-10-07"
PRINTL RESULTS:1        ; 第 1 个分组
```

```erb
; 形式 2：写入自己的变量
#DIM GRP
#DIMS M, 32
REGEXPMATCH "a=1, b=22, c=333", "(\\w+)=(\\d+)", GRP, M
PRINTFORML 匹配数={RESULT} 分组数={GRP}             ; 语句调用将返回值写入 RESULT:0
FOR LOCAL, 0, GRP * RESULT
    PRINTFORML M:{LOCAL} = {M:LOCAL}
NEXT
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:244`（`["REGEXPMATCH"] = new RegexpMatchMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:689`（`RegexpMatchMethod`，辅助 `Output` 在 `:701`）；正则缓存见 `RegexFactory.GetRegex`

```text
RegexpMatchMethod:
    构造:
        ReturnType = long
        argumentTypeArrayEx = [
            { ArgTypes = { String, String, Int }, OmitStart = 2 },              # 2~3 个参数（形式 1）
            { ArgTypes = { String, String, RefInt, RefString1D } }              # 恰好 4 个参数（形式 2）
        ]
        CanRestructure = false

    Output(matches, reg, values):                        # :701
        idx = 0
        遍历 match ∈ matches:
            遍历 name ∈ reg.GetGroupNames():
                若 idx >= values.Length: 返回            # 数组放满即停
                values[idx] = match.Groups[name].Value
                idx++

    GetIntValue(exm, arguments):
        baseString = arguments[0]
        尝试 reg = RegexFactory.GetRegex(arguments[1])
        失败(ArgumentException) → 抛 CodeEE(InvalidRegexArg, Name, 2, e.Message)
        matches = reg.Matches(baseString)
        ret = matches.Count
        若 参数个数 == 3 且 arguments[2] 的值 != 0:
            exm.VEvaluator.RESULT_ARRAY[1] = reg.GetGroupNumbers().Length     # RESULT:1 = 分组个数
            若 ret > 0: Output(matches, reg, exm.VEvaluator.RESULTS_ARRAY)     # RESULTS:0 起
        若 参数个数 == 4:
            (arguments[2] as VariableTerm).SetValue(reg.GetGroupNumbers().Length, exm)   # 整数变量 ← 分组个数
            若 ret > 0: Output(matches, reg, (arguments[3] as VariableTerm).Identifier.GetArray() as string[])
        返回 ret
```

## 备注

- 语义据源码；readme 的形式 1、形式 2 描述与源码一致（形式 1 写 `RESULT:1` 与 `RESULTS`；形式 2 写整数变量的「分组数」与字符串数组变量的结果）。
- **分组顺序**：整个匹配（第 0 组）在前。对于普通捕获组和唯一的非数字命名组，先按出现顺序列出无名组，再按出现顺序列出命名组。例如 `(?<letter>a)(b)` 匹配 `ab` 时，输出为 `"ab", "b", "a"`。
- 形式 2 的第 3 参数用 `VariableTerm.SetValue` 写入所选整数元素。第 4 参数用 `Identifier.GetArray()` 取得整个数组，下标不求值，输出从索引 `0` 开始。没有匹配时仍写分组数，保留原数组内容。输出后未覆盖的数组元素也保留原值。
- 形式 2 的第 3 参数必须是可写整数变量，第 4 参数必须是可写的一维字符串数组变量。解析期拒绝字面量、常量、计算变量及类型或维数不符的实参。
- 式中调用只返回匹配个数。语句调用还将该返回值写入 `RESULT:0`。形式 1 的输出开关另写 `RESULT:1`（`RESULT` 的第 2 个元素）。C# 源码未检查 `VariableSize.CSV` 将 `RESULT` 缩到 1 个元素的情况。
- `RegexFactory.GetRegex` 会缓存已编译的正则，反复用同一模式不会重复编译。
- 形式 1 的输出上限是 `RESULTS` 数组长度（可在 `VariableSize.CSV` 调整）；超出部分被静默丢弃，返回值 `ret` 仍是完整匹配数。

## Qt 移植

Qt 使用 `QRegularExpression`（PCRE2）。对两种引擎都支持的普通捕获组和唯一的非数字命名组，移植按上述顺序输出。显式数字组名、重复组名和数字反向引用的解释仍由各引擎决定。

四参数形式在装载期校验引用。模式的合法性在运行期检查。形式 2 的角色字符串数组虽能通过类型和维数检查，但有匹配时无法用 `GetArray()` 获取独立数组，运行期报错。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（按注册实参推导）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:712-737`）。
- 正常返回：`ret`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:736`）。
- 边界/异常：捕获 `ArgumentException e` 时抛 CodeEE（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:722`）。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:244`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:689`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:244`、`Runtime/Script/Statements/Function/Creator.Method.cs:689`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
