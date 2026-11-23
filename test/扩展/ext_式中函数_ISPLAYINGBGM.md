# ISPLAYINGBGM

> 来源范围：本文说的是**本移植**（`src/eraengine`）的状态。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `int ISPLAYINGBGM`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=func hits=0 first_site=doc:Reference/SOUNDCONTROL.md in_scene=0 status=ok
- **测试**：场景 11 验证 FORM 裸调用及括号调用，固定为零参。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/SOUNDCONTROL.md`（蛇版私有（IconSK））
- **文档签名**：`int ISPLAYINGBGM`
- **文档参数**：`なし` → 返回 `int`
- **文档形态**：仅式中函数（hint 原话：「すべて式中関数として使用します。 変速機能は SoundTouch ライブラリを使用しています。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/ISPLAYINGBGM.erb`：**有**（17 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

零参函数，FORM 和其他表达式都可裸写 `ISPLAYINGBGM`。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
GETSOUNDORBGMINFO -1
PRINTFORML 総時間: {RESULT:0}ms  現在位置: {RESULT:1}ms

IF ISPLAYINGBGM
PRINTFORML BGM 再生中
BGMCONTROL 0
ENDIF

SOUNDCONTROL 0, 3, 200, 1

GETSOUNDORBGMINFO 0, 5
PRINTFORML 速度: {RESULT}%

LOCALS = ISPLAYINGSOUND()
PRINTFORML 再生中チャンネル: {LOCAL}
WAIT
```

- 出处：`emuera.sk.doc` → `docs/Reference/SOUNDCONTROL.md` 的 example 块

## 源码实现

- 本移植（`src/eraengine`）：零参函数，FORM 和其他表达式都可裸写 `ISPLAYINGBGM`。

```text
状态：已实现（ok）
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
