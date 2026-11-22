# AUDIO_PLAY

> 语义参考 `emuera.sk.doc` 的 Audio v1 Reference。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `AUDIO_PLAY MediaFile, Bus, Volume, Loop, FadeMs(, Priority, MaxInstances, Flags, CrossfadeFrom, CrossfadeMs, PreservePitch, Rate)`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/AUDIO_PLAY.md`（蛇版私有（IconSK））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=func hits=0 first_site=doc:Reference/AUDIO_PLAY.md in_scene=0 status=ok
- **回归**：`suite_audio` 和 `test_qml_console`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/AUDIO_PLAY.md`（蛇版私有（IconSK））
- **文档签名**：`AUDIO_PLAY MediaFile, Bus, Volume, Loop, FadeMs(, Priority, MaxInstances, Flags, CrossfadeFrom, CrossfadeMs, PreservePitch, Rate)`
- **文档参数**：`string, string, int, int, int(, int, int, int, int, int, int, real)` → 返回 `int`

### 文档示例（sk_examples）

- `test/扩展/sk_examples/AUDIO_PLAY.erb`：**没有** —— 文档页 `docs/Reference/AUDIO_PLAY.md` 没有 `!!! example` 块（`extract_sk_docs.py` 提取不到示例），这一篇只剩签名与参数表，示例不编造。

## 用法

调用签名和原样示例见下文。

**没有可引的写法。** 该文档页没有 `!!! example` 块，eratw 真实目录也零调用 —— 硬编一段「示例」就是编造。要补证据时：先把一行调用写进 `test/扩展/ext_calls.tsv`，重跑 `gen_ext_scene.py`，本篇的「用法」就会多出「最小调用（场景里的那一行）」一节。

## 源码实现

- `fork_sk_audio.h` → `AudioPipelinePool` → `AudioPlayers.qml`。设备延迟返回 `-1`，由 Qt Multimedia 后端反馈保调能力。

## 备注
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
