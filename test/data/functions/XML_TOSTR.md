# XML_TOSTR

- **类别**：式中函数（EM 扩展 / XML 文档表）
- **签名**：`str XML_TOSTR(<ID>)`
- **文档来源**：`ecd/`、`zh/` 两套中文文档与 EE readme 未收录；本分支 readme `emuera.em/Readme/Emuera.EM_readme.txt:172-174` 有记载（「◆ str XML_TOSTR int 第一引数で指定したXmlDocumentを文字列に変換して返す。保存したXmlDocumentが存在しない場合，空文字列を返す」），`Emuera.EM_changelog.txt:13`（v5 描述追加）、`:29`（v2 追加）。语义以源码为准。

## 语义

把文档表中指定 ID 的 XML 文档重新序列化成字符串（`XmlDocument.OuterXml`）返回，即「取回当前内容」。经过 `XML_SET`/`XML_ADDNODE`/`XML_REPLACE` 等改写后，本函数返回的是改写后的最新形态。

- 文档存在 → 返回其 `OuterXml`。
- 文档不存在 → 返回空串 `""`（不报错、不返回 -1）。

ID 可以是整数也可以是字符串（参数类型 `Any`，内部统一转成字符串键）。序列化结果由 .NET 的 `XmlDocument.OuterXml` 决定（属性顺序按文档顺序、空元素写作 `<a />`），与 `XML_DOCUMENT` 时传入的原始文本**不一定逐字相同**（例如自闭合写法、属性引号、实体转义会被规范化）。

## 变量与调用方式

参数只按值形成字典键，传字符串变量不会把它当 XML 文本或输出目标；`XML_TOSTR(DOC)` 查找键为 DOC 当前字符串值的文档。返回字符串不会自动保存回作为键的变量（`Creator.Method.cs:875-891`）。

表达式调用只把返回值交给外层表达式；裸写 `函数名 参数...` 则在函数求值完成后，把整数返回值写入 `RESULT:0`、字符串返回值写入 `RESULTS:0`（`Runtime/Script/Statements/Instraction.Child.cs:579-598`）。函数本体的输出数组写入仍会发生。详见 [XML/DT 与变量](../language/xml_dt_variables.md)。

例如 `TEXT '= XML_TOSTR(7)` 保存到 TEXT；`PRINTSL XML_TOSTR(7)` 只打印表达式返回值；裸写 `XML_TOSTR 7` 则把返回文本放入 `RESULTS:0`。

## 用法

### str XML_TOSTR(ID)
- ID：整数或字符串表达式。
- 返回值：文档的 XML 文本；不存在时为空串。
```erb
XML_DOCUMENT(0, "<root><a>x</a></root>")
PRINTL XML_TOSTR(0)              ; <root><a>x</a></root>
PRINTL XML_TOSTR("nope")         ; （空行）

; 改写后再取回
XML_SET 0, "//a", "y", 1, 1
PRINTL XML_TOSTR(0)              ; <root><a>y</a></root>
```

```erb
; 把改好的文档存回普通字符串变量，便于 SAVETEXT 落盘
#DIMS TEXT
TEXT '= XML_TOSTR(0)
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:253`（`["XML_TOSTR"] = new XmlToStrMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:875`（`XmlToStrMethod`）
- 数据容器：`Runtime/Script/Statements/Variable/VariableData.cs:19`（`DataXmlDocument`）

```text
XmlToStrMethod:
    构造:
        ReturnType = string
        argumentTypeArrayEx = [ { ArgTypes = { Any } } ]     # 恰好 1 个参数（整数或字符串）
        CanRestructure = false
    GetStrValue(exm, arguments):
        idx = (arguments[0] 是整数) ? arguments[0].ToString() : arguments[0] 的字符串值
        xmlDict = exm.VEvaluator.VariableData.DataXmlDocument
        若 !xmlDict.ContainsKey(idx): 返回 string.Empty      # 文档不存在 → 空串
        返回 xmlDict[idx].OuterXml                           # 含根元素的完整 XML 文本
```

## 备注

- 语义据源码；EM readme 的「转换为字符串返回、不存在时空字符串」与源码一致，readme 把 ID 写作 `int`，源码参数类型是 `Any`（字符串 ID 同样可用），本文按源码记录。
- 返回的是 `OuterXml`（含根元素），不是 `InnerXml`；`XML_GET` 的 style=3 也能取到同样的内容，但那是针对 XPath 选中的节点。
- 源码直接返回整个 `XmlDocument.OuterXml`，没有另行删除 XML 声明或文档类型节点；不应把它描述为只返回根元素或必然丢弃声明。具体文本格式由该文档的序列化决定。
- 与 `MAP_TOXML` 无关：本函数只读 XML 文档表；map 的 XML 化用 `MAP_TOXML`。
- 参数个数固定为 1。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`string`（按注册实参推导）。
- 求值实现：GetStrValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:885-891`）。
- 正常返回：当 `!xmlDict.ContainsKey(idx)` 时 `string.Empty`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:889`）；`xmlDict[idx].OuterXml`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:890`）。
- 边界/异常：GetStrValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:253`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:875`。
- 文档源码引用：`Creator.Method.cs:875-891`、`Runtime/Script/Statements/Instraction.Child.cs:579-598`、`Runtime/Script/Statements/Function/Creator.cs:253`、`Runtime/Script/Statements/Function/Creator.Method.cs:875`、`Runtime/Script/Statements/Variable/VariableData.cs:19`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
