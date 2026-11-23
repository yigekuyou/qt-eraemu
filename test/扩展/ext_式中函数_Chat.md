# Chat

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：宿主方法
- **形态**：`CALLSHARP` 命令内的方法名
- **归属**：`CALLSHARP` 的宿主方法名（待宿主提供实现）
- **签名**：
  - `CALLSHARP Chat(<返回信息>, <返回对话>)`
  - `CALLSHARP Chat(<返回信息>, <对话次数>, <返回对话>, <选择支1..3>, <评分1..3>)`
- **文档来源**：`test/data/{commands,functions}/` 与 `emuera.sk.doc` **都没有**这篇名字（`emuera.em` 等四棵 C# 树亦无实现）；依据只剩 `test/data/扩展/` 的登记与 `sk_examples/`。
- **登记**：kind=func hits=1 first_site=ERB/DLC/AI对话补丁/对话调用.erb:36 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 缺少通过 registerCallSharpMethod 注册的可信宿主方法。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

**emuera.sk.doc 没有这一页。** 下面的语义没有文档可引，只剩 `test/data/扩展/` 的登记（这就是早先标「推定」的原因）。

- 无（文档未收录这个名字）。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/Chat.erb`：**没有** —— `emuera.sk.doc` 没有这一页（名单表有名字、没有专页），自然也没有示例。

## 用法

以下是 eratw 的调用点。若宿主未提供方法，执行到该行时会报告含源码位置的运行期错误。

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
CALLSHARP Chat(AI对话返回信息,返回对话)
CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:36,53

### 两参形态：拿一段对话

第二个实参是**输出参数**（插件的引用回写），调用后 `返回对话` 才有值。

```erb
CALLSHARP Chat(AI对话返回信息,返回对话)
PRINTFORML %返回对话%
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:36-38

### 9 参形态：多轮 + 选项 + 评分

在循环里反复调用；`返回对话`/`选择支`/`评分管理` 都是被回写的变量。

```erb
WHILE 选择支:0 != ""
	PRINTFORML [%选择支:0%]
	INPUTS
	CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)
WEND
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:50-55

## 源码实现

- 本移植（`src/eraengine`）：`CALLSHARP` 已解析此语句。运行需有可信宿主通过 `registerCallSharpMethod` 提供此方法。

```text
状态：缺少宿主方法（xfail）
```

## 备注
- 原始 DLL 的联网与对话行为由插件提供。该方法在本移植中缺少宿主实现。
