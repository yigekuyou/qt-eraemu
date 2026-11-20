# Chat

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：插件方法名（不是引擎命令；缺的是 `CALLSHARP` 的方法调用语法）
- **签名**：
  - `CALLSHARP Chat(<返回信息>, <返回对话>)`
  - `CALLSHARP Chat(<返回信息>, <对话次数>, <返回对话>, <选择支1..3>, <评分1..3>)`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=1 first_site=ERB/DLC/AI对话补丁/对话调用.erb:36 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— CALLSHARP 方法调用语法未实现，同上。只在本表登记，结算时打 `[SKIP]`。

## 语义
- 同样是 `ChatCallSharp.dll` 的插件方法，不是引擎名。
- 两参形态：拿一段对话返回信息，写回对话串；9 参形态（`:53`）额外带对话次数、
  三个选择支与三个评分，用于多轮/带选项的对话（参数含义推定自实参名）。
- 本移植的报错与 `ModelSet` 相同：缺 `CALLSHARP` 方法调用语法，不是缺名字。

## 用法

真实调用点（写进场景会中断脚本，**不能直接跑**）：

```erb
CALLSHARP Chat(AI对话返回信息,返回对话)
CALLSHARP Chat(AI对话返回信息,对话次数,返回对话,选择支:0,选择支:1,选择支:2,评分管理:0,评分管理:1,评分管理:2)
```

- 出处：ERB/DLC/AI对话补丁/对话调用.erb:36,53（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w Chat` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 调用需要联网，首次运行可能弹安全警告；把它写进自动化场景会带来外部依赖 —— 所以 `in_scene=0`，只登记。
