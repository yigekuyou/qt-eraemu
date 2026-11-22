# CLEARIMAGELAYER_ALL

> 语义参考 `emuera.sk` 源码与 `emuera.sk.doc` Reference。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `CLEARIMAGELAYER_ALL`（文档签名，返回 `なし`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/CLEARIMAGELAYER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd hits=0 first_site=doc:Reference/CLEARIMAGELAYER.md in_scene=0 status=ok
- **回归**：`test_qml_console`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/CLEARIMAGELAYER.md`（蛇版私有（IconSK））
- **文档签名**：`CLEARIMAGELAYER_ALL`
- **文档参数**：`なし` → 返回 `なし`
- **文档形态**：仅命令（hint 原话：「命令構文のみ対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/CLEARIMAGELAYER_ALL.erb`：**有**（13 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

调用签名和原样示例见下文。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SETIMAGELAYER "pet_1", 1
    SETIMAGELAYER "pet_2", 2

    ; 指定レイヤーをクリア
    CLEARIMAGELAYER 1

    ; クリアされたか確認
    PRINTVL EXISTSIMAGELAYER(1)
    PRINTVL EXISTSIMAGELAYER(2)

    ; 全レイヤーをクリア
    CLEARIMAGELAYER_ALL
```

- 出处：`emuera.sk.doc` → `docs/Reference/CLEARIMAGELAYER.md` 的 example 块

## 源码实现

- `fork_sk.cpp` → `ConsoleBackend` → `Console.qml`。图层以控制台像素定位，并通过共享图片提供器加载精灵。

## 备注
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
