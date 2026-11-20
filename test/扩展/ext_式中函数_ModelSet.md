# ModelSet

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：插件方法名（不是引擎命令；缺的是 `CALLSHARP` 的方法调用语法）
- **签名**：
  - `CALLSHARP ModelSet(<模型API>, <模型Key>, <模型名称>)`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=1 first_site=ERB/DLC/AI对话补丁/对话调用.erb:35 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— CALLSHARP 方法调用语法未实现，写进场景会运行期抛「未定义的函数」。只在本表登记，结算时打 `[SKIP]`。

## 语义
- **不是引擎命令**，是 `plugins/ChatCallSharp.dll` 的插件方法名（`空位.md` 2.3 的导出表：
  类 `ChatCallSharp` 的 `Chat` / `ModelSet` / `JsonGet` / `RegexGet` / `SplitGet` / `Between`）。
- 作用（推定）：设置 AI 对话要用的模型 API 地址、Key 与模型名；需要联网。
- 本移植报的是「未定义的函数 ModelSet」：`CALLSHARP` 语句本身有桩，缺的是
  **方法调用语法**（`CALLSHARP 名字(...)`）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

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

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w ModelSet` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 修法不是补 `ModelSet` 这个名字，而是补 `CALLSHARP` 的方法调用解析/查表（`test/data/commands/CALLSHARP.md` 有语句语义与源码位置）。
- 插件还能被 `PluginManager.ExecuteLine` 反向执行 ERB —— 那部分语义也不在引擎里。
