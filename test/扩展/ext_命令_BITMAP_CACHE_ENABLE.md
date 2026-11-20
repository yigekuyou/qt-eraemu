# BITMAP_CACHE_ENABLE

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `BITMAP_CACHE_ENABLE <0|1>`（语句形态，返回值忽略）
  - `BITMAP_CACHE_ENABLE(<0|1>)` → 整数（式中函数形态，恒返 0）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=8 first_site=ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:36 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 位图缓存开关：非 0 打开、0 关闭。**语义与源码在 `test/data` 已有完整一篇** ——
  见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)
  （`emuera.em` 独有；设置写在 `bitmapCacheEnabledForNextLine`，而该字段从不清零，
  所以实际是「此后所有行」）。
- 真实目录只作**语句**用（前后配对 `1` / `0` 包住一段绘制）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
BITMAP_CACHE_ENABLE 1
; …一段地图绘制…
BITMAP_CACHE_ENABLE 0
```

- 出处：ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:36,156；同形见 ERB/fromEN/NEW_UPDATE/MISC/●KOJO_COLOR.ERB:148,157

### 包住一段地图绘制（开 → 绘制 → 关）

前后配对，作用范围就是中间那段绘制；位图缓存只影响重绘性能，不改游戏状态。

```erb
VARSET MAP, "NULL"
VARSET COLOR, "0"
BITMAP_CACHE_ENABLE 1
; …地图绘制…
BITMAP_CACHE_ENABLE 0
```

- 出处：ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:34-37,156

## 源码实现

- 本移植（`src/eraengine`）：名字只出现在 `GameData/ast/csharp_identifier_names.h`（标识符白名单），**函数表没有注册**（`GameData/ast/function_types.h` 无此行），装载期报「未识别的指令」；渲染层也没有位图缓存的消费点。
- C# 参考树：注册 `emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:347`，实现 `Runtime/Script/Statements/Function/Creator.Method.cs:7568`；语义、返回值与消费点见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)。

```text
状态：未实现（xfail）
实现顺序：照 C# 实现补 `GetIntValue`（设置 `bitmapCacheEnabledForNextLine`，恒返 0）→ 在 `function_types.h` 注册 → status 改 ok → 场景 6 换成返回值断言
```

## 备注
- 本移植缺的是**注册**：C# 侧 `Creator.cs:347` 有 `["BITMAP_CACHE_ENABLE"]`，`src/eraengine/GameData/ast/function_types.h` 没有这一行 —— 补一行注册即可，不需要新语义。
