# CALLSHARP

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令
- **形态**：命令
- **归属**：第三方贡献（类 A'：文档图标 `Iconetc`，既不是蛇版也不是 dotnet）
- **签名**：
  - `CALLSHARP 方法名`
  - `CALLSHARP 方法名([实参, …])`
  - `CALLSHARP 方法名, 实参[, …]`
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/CALLSHARP.md`（第三方贡献（Iconetc））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/CALLSHARP.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（CALLSHARP.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/CALLSHARP.md`（第三方贡献（Iconetc））
- **文档签名**：`CALLSHARP funcName`
- **文档参数**：`functionName` → 返回 `void¹`
- **文档形态**：仅命令

### 文档示例（sk_examples）

- `test/扩展/sk_examples/CALLSHARP.erb`：**没有** —— 文档页 `docs/Reference/CALLSHARP.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

可信 C++ 宿主在脚本执行前可通过 `registerCallSharpMethod` 向当前引擎实例注册回调。方法名查找不区分大小写。查找不到方法时，执行到该行会报告含源码位置的运行期错误。本移植不会发现或加载托管 DLL。

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
CALLSHARP MyCoolMethod1()
```

- 出处：`emuera.sk.doc` → `docs/Reference/CALLSHARP.md` 的插件说明

## 源码实现

- 本移植（`src/eraengine`）：可信 C++ 宿主在脚本执行前可通过 `registerCallSharpMethod` 向当前引擎实例注册回调。方法名查找不区分大小写。查找不到方法时，执行到该行会报告含源码位置的运行期错误。本移植不会发现或加载托管 DLL。

```text
状态：已实现（ok）
```

## 备注
- Reference 页的 C# 插件安装和 `PluginManager` API 适用于上游。`ModelSet`、`Chat` 需要宿主另行提供方法。
- 文档图标 `Iconetc`：**不是蛇版私有**，别按「作者自己加的」处理。
