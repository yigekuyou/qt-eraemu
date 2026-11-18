# GETDISPLAYLINE

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：EE 扩展命令（本仓库中实现为式中函数）
- **签名**：
  - `GETDISPLAYLINE <行号>`
- **文档来源**：`eraTW/README集/EmueraEE Readme/EmueraEE_readme.txt`「・GETDISPLAYLINE」。ecd 套件与 zh 套件均未收录本命令。

## 语义

获取已显示行的字符串表示。C# 按显示缓冲中从 0 开始的物理行下标取值，包含自动折行产生的续行；`LINECOUNT` 则累计逻辑行。发生折行或历史裁剪时，不能用 `LINECOUNT` 当作显示缓冲的长度。

Qt 移植目前保留原有的逻辑行索引，只回读首个物理行，不返回续行。要回读支持 HTML 标签和布局的结果，应使用 [`HTML_GETPRINTEDSTR`](../functions/HTML_GETPRINTEDSTR.md)，不要将本函数当作原始 HTML 的回读接口。

行号越界（小于 0 或不小于已保存行数）时返回空字符串，不报错。

## 用法

### `GETDISPLAYLINE(<行号>)`
```erb
PRINTL 第一行
PRINTL 第二行
PRINTL 第三行
FOR LCNT, 0, LINECOUNT
    PRINTVL LCNT
    PRINTSL GETDISPLAYLINE(LCNT)
NEXT
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:332`（`["GETDISPLAYLINE"] = new GetDisplayLineMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:7381`（`GetDisplayLineMethod`，`#region EE_GETDISPLAYLINE`；`GetStrValue` 在 7393 行）

```text
构造: ReturnType = string
      argumentTypeArrayEx = [ [int] ]
      CanRestructure = false

GetStrValue(exm, arguments):
    num = arguments[0].GetIntValue(exm)
    # 注：源码中把「num 减去 Console.DeletedLines（已被 CLEARLINE 等删除的行数）」
    #     的修正尝试撤销了（注释「修正に失敗したので差し戻す」），num 即原始下标
    if num < 0 或 num >= Console.DisplayLineList.Count:
        return ""
    else:
        return Console.DisplayLineList[(int)num].ToString()   # 整行的字符串表示
```

## 备注

- ecd 与 zh 两套文档均未收录；折行与索引行为以本仓库 C# 源码为准。
- readme 称 `GETDISPLAYLINE(LINECOUNT)` 恒为空，但源码的越界保护比较的是 `DisplayLineList.Count`。只有两套计数一致时，才能按该示例用 `LINECOUNT` 枚举。
- 源码注释表明曾经实现过「把参数当作从当前画面顶部起的行号（自动扣除已删除行数）」的语义，后因修正失败回退为直接对 `DisplayLineList` 下标取值；引用本函数的脚本应按「显示缓冲数组的绝对下标」理解。
- 返回值由 `ConsoleDisplayLine.ToString()` 拼接各显示部件；样式和按钮标签不保证原样保留，图形部件可带替代文本。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：名录无此条目。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:332`、`Runtime/Script/Statements/Function/Creator.Method.cs:7381`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
