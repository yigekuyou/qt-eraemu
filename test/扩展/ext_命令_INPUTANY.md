# INPUTANY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令
- **形态**：命令
- **归属**：EE 版（`IconEE`：Enter's Edition）
- **签名**：
  - `INPUTANY`（文档签名，返回 `int / string`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/INPUTANY.md`（EE 版（IconEE））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/INPUTANY.md in_scene=0 status=ok
- **测试**：**不在场景里调用** —— 文档记载（INPUTANY.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/INPUTANY.md`（EE 版（IconEE））
- **文档签名**：`INPUTANY`
- **文档参数**：`無し` → 返回 `int / string`
- **文档形态**：仅命令（hint 原话：「命令なので式中関数としては使用できません」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/INPUTANY.erb`：**有**（10 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

裸写的零参命令。整数输入写入 `RESULT`，字符串输入写入 `RESULTS`。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE

PRINTL [0] 0です
PRINTL [1] 1です
PRINTBUTTON "[A] Aです", "A"
PRINTL 

INPUTANY

PRINTFORMW \@ RESULTS != "" ? %RESULTS% # {RESULT} \@が入力されました
```

- 出处：`emuera.sk.doc` → `docs/Reference/INPUTANY.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：裸写的零参命令。整数输入写入 `RESULT`，字符串输入写入 `RESULTS`。

```text
状态：已实现（ok）
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `IconEE`：**不是蛇版私有**，别按「作者自己加的」处理。
