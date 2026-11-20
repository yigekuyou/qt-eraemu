# ModelSet

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：插件方法名（不是引擎命令；缺的是 `CALLSHARP` 的方法调用语法）
- **签名**：
  - `CALLSHARP ModelSet(<模型API>, <模型Key>, <模型名称>)`
- **文档来源**：`test/data/{commands,functions}/` 与 `emuera.sk.doc` **都没有**这篇名字（`emuera.em` 等四棵 C# 树亦无实现）；依据只剩 `test/data/扩展/` 的登记与 `sk_examples/`。
- **登记**：kind=func hits=1 first_site=ERB/DLC/AI对话补丁/对话调用.erb:35 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— CALLSHARP 方法调用语法未实现，写进场景会运行期抛「未定义的函数」。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

**emuera.sk.doc 没有这一页。** 下面的语义没有文档可引，只剩 `test/data/扩展/` 的登记（这就是早先标「推定」的原因）。

- 无（文档未收录这个名字）。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/ModelSet.erb`：**没有** —— `emuera.sk.doc` 没有这一页（名单表有名字、没有专页），自然也没有示例。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
CALLSHARP ModelSet(模型API, 模型Key, 模型名称)
CALLSHARP Chat(AI对话返回信息,返回对话)
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:35-36

### 先检查三项配置，再设置模型

模型 API/Key/名称任一为空只打提示，随后仍然调用；插件方法自己承担参数校验。

```erb
SIF 模型API == "" || 模型Key == "" || 模型名称 == ""
	PRINTFORML 模型API, 模型Key, 模型名称不能为空, 你必须先行设置
CALLSHARP ModelSet(模型API, 模型Key, 模型名称)
CALLSHARP Chat(AI对话返回信息,返回对话)
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:32-36

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w ModelSet` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 修法不是补 `ModelSet` 这个名字，而是补 `CALLSHARP` 的方法调用解析/查表（`test/data/commands/CALLSHARP.md` 有语句语义与源码位置）。
- 插件还能被 `PluginManager.ExecuteLine` 反向执行 ERB —— 那部分语义也不在引擎里。
