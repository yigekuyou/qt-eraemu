# EXISTSIMAGELAYER

> 语义参考 `emuera.sk` 源码与 `emuera.sk.doc` Reference。

- **类别**：命令
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `int EXISTSIMAGELAYER(depth)`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/EXISTSIMAGELAYER.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/EXISTSIMAGELAYER.md in_scene=0 status=ok
- **回归**：`test_qml_console`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/EXISTSIMAGELAYER.md`（蛇版私有（IconSK））
- **文档签名**：`int EXISTSIMAGELAYER(depth)`
- **文档参数**：`int` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/EXISTSIMAGELAYER.erb`：**有**（14 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

调用签名和原样示例见下文。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    SETIMAGELAYER "pet_1", 1

    IF EXISTSIMAGELAYER(1)
        PRINTL depth=1のレイヤーが存在します
    ELSE
        PRINTL depth=1のレイヤーは存在しません
    ENDIF

    ; 式中関数として使用
    #DIM L_COUNT
    FOR L_COUNT, 1, 5
        PRINTVL EXISTSIMAGELAYER(L_COUNT)
    NEXT
```

- 出处：`emuera.sk.doc` → `docs/Reference/EXISTSIMAGELAYER.md` 的 example 块

## 源码实现

- `fork_sk.cpp` → `ConsoleBackend` → `Console.qml`。图层以控制台像素定位，并通过共享图片提供器加载精灵。

## 备注
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
