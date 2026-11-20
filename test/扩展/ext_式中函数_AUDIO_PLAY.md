# AUDIO_PLAY

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `AUDIO_PLAY MediaFile, Bus, Volume, Loop, FadeMs(, Priority, MaxInstances, Flags, CrossfadeFrom, CrossfadeMs, PreservePitch, Rate)`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/AUDIO_PLAY.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=func hits=0 first_site=doc:Reference/AUDIO_PLAY.md in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 文档记载（AUDIO_PLAY.md）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/AUDIO_PLAY.md`（蛇版私有（IconSK））
- **文档签名**：`AUDIO_PLAY MediaFile, Bus, Volume, Loop, FadeMs(, Priority, MaxInstances, Flags, CrossfadeFrom, CrossfadeMs, PreservePitch, Rate)`
- **文档参数**：`string, string, int, int, int(, int, int, int, int, int, int, real)` → 返回 `int`

### 文档示例（sk_examples）

- `test/扩展/sk_examples/AUDIO_PLAY.erb`：**没有** —— 文档页 `docs/Reference/AUDIO_PLAY.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

**没有可引的写法。** 该文档页没有 `!!! example` 块，eratw 真实目录也零调用 —— 硬编一段「示例」就是编造。要补证据时：先把一行调用写进 `test/扩展/ext_calls.tsv`，重跑 `gen_ext_scene.py`，本篇的「用法」就会多出「最小调用（场景里的那一行）」一节。

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w AUDIO_PLAY` 为空；装载期报「未识别的指令（场景里裸写）/ 未定义的函数（写进表达式时）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。
- 文档（`emuera.sk.doc`）：有专页，**规格是齐的** —— 缺的不是语义而是实现。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
