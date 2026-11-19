# SETTEXTBOX

> 来源范围：本文的“本仓库”“当前实现”在描述语义、注册或源码行为时，指 C# 参考树 `emuera.em/Emuera/`；其他 C# 版本另按文中路径标注。资料收录范围仍指仓库内的参考材料。

- **类别**：EE 扩展命令
- **签名**：
  - `SETTEXTBOX <字符串表达式>`（语句）
  - `SETTEXTBOX(<字符串表达式>)`（表达式）
- **文档来源**：`eraTW/README集/EmueraEE Readme/EmueraEE_readme.txt`「概要」节（・SETTEXTBOX：テキストボックスを任意の文字列に置き換える；EmueraEE_changelog.txt:114「GETTEXTBOX,SETTEXTBOX追加」）。ecd 文档未收录；zh 套件未收录。

## 语义

把输入框（文本框）当前内容整体替换为指定的任意字符串。常与 `GETTEXTBOX`（读取输入框当前内容）配对使用，例如在输入等待前预填默认文字。不影响显示行（PRINT 输出），只作用于下方的输入框。

## 用法

### `SETTEXTBOX <字符串>`
- `<字符串>`：字符串表达式（字面量或含展开的字符串均可）。替换后输入框内容即为目标字符串，玩家可以继续编辑。
```erb
;把输入框预填为名字的第一个字
SETTEXTBOX GETTEXTBOX()
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:328`（`["SETTEXTBOX"] = new ChangeTextBoxMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:7331`（`ChangeTextBoxMethod`）；最终落到 `UI/Framework/Forms/MainWindow.cs:215`（`ChangeTextBox`，`#region EE_textbox拡張`）

```text
ChangeTextBoxMethod:
    构造:
        ReturnType = long
        argumentTypeArray = [string]        # 恰好 1 个字符串参数
        CanRestructure = false
    GetIntValue(exm, arguments):
        exm.Console.Window.ChangeTextBox(arguments[0].GetStrValue(exm))
        返回 1                              # 恒返回 1

MainWindow.ChangeTextBox(str):
    richTextBox1.Text = str                 # 直接整体替换输入框文本
```

## 备注

- C# 把 `methodList` 也导入 `funcDic`（`FunctionIdentifier.cs:452-459`）。独立语句 `SETTEXTBOX <字符串式>` 更新输入框并将 `1` 写入 `RESULT:0`。`SETTEXTBOX 0` 在参数类型检查时被拒绝。见 `Instraction.Child.cs:586-593` 和 `ArgumentBuilder.cs:1232-1241`。
- 源码恒返回 1，没有失败分支；参数个数/类型不符会在解析期报错。
- 同类命令 `GETTEXTBOX`（读取输入框内容）也在 `Runtime/Script/Statements/Function/Creator.cs:328` 注册为式中函数。

## 结果输出

<!-- AUTO:BEGIN ret -->
- RESULT:0：源码未显式写 RESULT；间接调用的行为未解析。
- RESULTS:0：源码未显式写 RESULTS；间接调用的行为未解析。
- RESULT:1：未定位到明确写入；间接调用未知。
- RESULTS:1：未定位到明确写入；间接调用未知。
- 角色/全局状态：未发现 SetValue 调用；其他赋值及间接调用的影响未解析。
- 权威源码：名录无此条目。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:328`、`Runtime/Script/Statements/Function/Creator.Method.cs:7331`、`UI/Framework/Forms/MainWindow.cs:215`、`FunctionIdentifier.cs:452-459`、`Instraction.Child.cs:586-593`、`ArgumentBuilder.cs:1232-1241`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
