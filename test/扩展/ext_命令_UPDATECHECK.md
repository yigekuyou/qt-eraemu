# UPDATECHECK

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：命令
- **形态**：命令
- **归属**：EE 版（`IconEE`：Enter's Edition）
- **签名**：
  - `UPDATECHECK`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/UPDATECHECK.md`（EE 版（IconEE））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/UPDATECHECK.md in_scene=0 status=ok
- **测试**：场景 12 覆盖缺少更新 URL 时 `RESULT = 3`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/UPDATECHECK.md`（EE 版（IconEE））
- **文档签名**：`UPDATECHECK`
- **文档参数**：`void` → 返回 `int`
- **文档形态**：仅命令

### 文档示例（sk_examples）

- `test/扩展/sk_examples/UPDATECHECK.erb`：**有**（2 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

裸写的零参命令，将状态写入 `RESULT`。配置禁止时返回 `4`。缺少更新 URL 或没有可用的版本检查时返回 `3`。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
UPDATECHECK
```

- 出处：`emuera.sk.doc` → `docs/Reference/UPDATECHECK.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：裸写的零参命令，将状态写入 `RESULT`。配置禁止时返回 `4`。缺少更新 URL 或没有可用的版本检查时返回 `3`。

```text
状态：已实现（ok）
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档图标 `IconEE`：**不是蛇版私有**，别按「作者自己加的」处理。
