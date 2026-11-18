# ENCODETOUNI

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：命令（另有同名式中函数，签名不同，见备注）
- **签名**：`ENCODETOUNI <对象字符串(FORM格式字符串)>`
- **文档来源**：`ecd/docs/translation/Command.md`（「字符串操作·引用」节 `### ENCODETOUNI`）；`Era-Chinese-Documentation` 未收录。

## 语义

参数是 FORM 格式字符串。命令先展开文本，再逐个 UTF-16 下标取 Unicode 码点，依次写入 `RESULT` 数组。`RESULT:0` 为 UTF-16 长度，`RESULT:1` 起为取到的码点。展开后的 UTF-16 长度超过 `RESULT` 数组长度减 1 时抛出 CodeEE「ENCODETOUNIの引数が長すぎます」。C# 的 `RESULT` 默认有 1000 个元素，Qt 默认有 1500 个。两者均可通过 `VariableSize.csv` 调整。索引处在 `METHOD_SAFE | EXTENDED` 上下文，注册处注明「式中函数版追加。处理完全不同」——命令版与函数版行为完全不同。

## 用法

### `ENCODETOUNI <对象字符串>`

- `<对象字符串>`：FORM 格式字符串，要编码的文本。外层双引号是字面文本，不会被剥除；例如 `ENCODETOUNI "あA"` 会连同两个双引号一起编码，`RESULT:0` 为 4。示例依赖 FORM 文本展开规则，不作独立断言。

```erb
ENCODETOUNI あA
;RESULT:0 = 2（字符数）
;RESULT:1 = 12354（'あ' 的码点 0x3042）
;RESULT:2 = 65（'A' 的码点）
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/FunctionIdentifier.cs:404` → `argb[FunctionArgType.FORM_STR_NULLABLE], METHOD_SAFE | EXTENDED`
- 实现：`Runtime/Script/Process.ScriptProc.cs:727`（`case FunctionCode.ENCODETOUNI`）；结果写入在 `Runtime/Script/Statements/Variable/VariableEvaluator.cs:1738`（`SetEncodingResult`）

```text
命令执行:
    term = 本行参数（FORM 字符串表达式）
    target = term.GetStrValue(exm)          ;先展开 FORM 文本

    length = RESULT_ARRAY 的长度
    若 target.Length > length - 1:
        抛 CodeEE（tooLongEncodetouniArg：
                  字符串长度 X 超过可用长度 length-1）
        （RESULT:0 要占一个位置，所以可用空间是 length-1）

    ary = 长度为 target.Length 的 int 数组
    对 i = 0 .. target.Length-1:
        ary[i] = char.ConvertToUtf32(target, i)  ;按 UTF-16 下标取码点
    vEvaluator.SetEncodingResult(ary):
        RESULT:0 = ary.Length        ;UTF-16 长度
        RESULT:1..N = ary[0..N-1]    ;各字符码点
```

## 备注

- 循环不会跳过代理对的低代理项。遇到补充平面字符时，下一次 `char.ConvertToUtf32` 会因下标落在低代理项上而抛出异常。命令在转换全部成功后才写入 `RESULT`。
- **文档与源码表述差异**：ecd 文档写「各**字节**的数值」，但实现存的是 `char.ConvertToUtf32` 得到的 Unicode **码点**（UTF-32 字符值，非 UTF-8/16 字节），且实现中被注释掉的代码正是早期按「字节」处理的 UTF32 编码版本。应以源码为准：存码点。
- 本仓库另有**式中函数**版 `ENCODETOUNI(字符串[, 位置])`：按 UTF-16 下标取码点（位置省略为 0，空串直接返回 -1，非空字符串的位置越界时抛错），注册在 `Runtime/Script/Statements/Function/Creator.cs:133`，实现在 `Runtime/Script/Statements/Function/Creator.Method.cs:4809`（`EncodeToUniMethod`），二者同名不同义。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：未找到任务指定 Creator/Method 文件内的注册/实现；行为未知。
- 文档源码引用：`Runtime/Script/Statements/FunctionIdentifier.cs:404`、`Runtime/Script/Process.ScriptProc.cs:727`、`Runtime/Script/Statements/Variable/VariableEvaluator.cs:1738`、`Runtime/Script/Statements/Function/Creator.cs:133`、`Runtime/Script/Statements/Function/Creator.Method.cs:4809`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
