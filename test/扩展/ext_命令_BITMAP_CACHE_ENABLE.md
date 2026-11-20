# BITMAP_CACHE_ENABLE

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义分两层写：
> **文档记载**（`emuera.sk.doc` 的 Reference 页，权威）与**调用点观察**（`/tmp/logs/eratw-sub-modding` 的真实 ERB，说的是这个游戏怎么用）。
> 两层冲突时以文档为准，冲突本身写进「备注」—— 四棵 C# 参考树里都没有实现，所以没有源码可对，只能这样摆事实。

- **类别**：命令
- **形态**：命令
- **归属**：第三方贡献（类 A'：文档图标 `Iconetc`，既不是蛇版也不是 dotnet）
- **签名**：
  - `BITMAP_CACHE_ENABLE <0|1>`（语句形态，返回值忽略）
  - `BITMAP_CACHE_ENABLE(<0|1>)` → 整数（式中函数形态，恒返 0）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/BITMAP_CACHE_ENABLE.md`（第三方贡献（Iconetc））—— 签名/参数/返回/形态以它为准。
  `test/data/{commands,functions}/` 未收录（`emuera.em` 等四棵 C# 树无实现，无源码可引）。
- **登记**：kind=cmd hits=8 first_site=ERB/COLOREDMAPS/DRAW_COLOREDMAP.ERB:36 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次（该文件由 `gen_ext_scene.py` 从 `ext_calls.tsv` 生成）；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/BITMAP_CACHE_ENABLE.md`（第三方贡献（Iconetc））
- **文档签名**：`BITMAP_CACHE_ENABLE bool`
- **文档参数**：`int` → 返回 `void`
- **文档形态**：命令 + 式中函数（hint 原话：「命令、式中関数両方対応しています。」）
- **Skia 变更（类 C）**：| 項目 | EM+EE | Skia版 | |:---|:---|:---| | `BITMAP_CACHE_ENABLE` | 式中関数（戻り値あり） | 命令（戻り値なし） | EM+EEでは式中関数として実装されていましたが、Skia版では命令に再実装されました。機能自体に変更はありません。

- 签名 `BITMAP_CACHE_ENABLE bool`（返回 void，作者 JukesBouver99，图标 `etc` —— 不是蛇版原创）：
  把频繁变色文本按位图绘制来提速；开启后对其后**所有行**生效。〔BITMAP_CACHE_ENABLE.md〕
- 用法就是一对开关：`BITMAP_CACHE_ENABLE 1` … 重的部分 … `BITMAP_CACHE_ENABLE 0`。
  〔BITMAP_CACHE_ENABLE.md〕
- 代价：文档明说「文本显示位置可能偏移」。〔BITMAP_CACHE_ENABLE.md〕
- **Skia 变更（类 C）**：EM+EE 里它是式中関数（有返回值），Skia 改成**命令**（返回なし）；
  功能没变，但 `RESULT = BITMAP_CACHE_ENABLE(1)` 这种老写法在 Skia 下编译不过。
  〔BITMAP_CACHE_ENABLE.md §Skia版の変更点〕

### 调用点观察（eratw 真实 ERB）

- 位图缓存开关：非 0 打开、0 关闭。**语义与源码在 `test/data` 已有完整一篇** ——
  见 [`../../data/functions/BITMAP_CACHE_ENABLE.md`](../../data/functions/BITMAP_CACHE_ENABLE.md)
  （`emuera.em` 独有；设置写在 `bitmapCacheEnabledForNextLine`，而该字段从不清零，
  所以实际是「此后所有行」）。
- 真实目录只作**语句**用（前后配对 `1` / `0` 包住一段绘制）。
- 文档（`BITMAP_CACHE_ENABLE.md`，作者 JukesBouver99，图标 `Iconetc`）补了两件本地没有的事：
  ① 副作用「文本显示位置可能偏移」；② **Skia 把它从式中関数改成了命令**（返回なし），
  所以 `RESULT = BITMAP_CACHE_ENABLE(1)` 这种 EM+EE 老写法在蛇版下编译不过。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

### 最小调用（场景里的那一行）

`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里就是这一行，形态取自文档签名。

```erb
BITMAP_CACHE_ENABLE 1
```

- 出处：`test/扩展/ext_calls.tsv`（BITMAP_CACHE_ENABLE）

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
- 文档图标 `Iconetc`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档形态是「命令 + 式中函数」，本篇按 tsv 的 `kind=cmd` 登记（场景里只调这一种形态；另一种等实现时补断言）。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
