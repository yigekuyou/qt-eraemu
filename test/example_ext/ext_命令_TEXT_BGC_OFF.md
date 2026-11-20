# TEXT_BGC_OFF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `TEXT_BGC_OFF`（裸写，无实参）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=bare hits=1 first_site=ERB/魔改内容/QOL_IMAGE.ERB:2539 in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 裸写无实参 -> 装载期「无法解析的行」，写进场景会中断脚本。只在本表登记，结算时打 `[SKIP]`。

## 语义
- 关闭文本背景色（`TEXT_BGC_ON` 的反操作）；**无参数**。
- 真实目录里就是裸写一行；本移植装载期报「无法解析的行: TEXT_BGC_OFF」，
  而且这行在首屏路径上（`QOL_IMAGE.ERB:2539`）——`test_cli筛查.md` 称它「首屏杀手」。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TEXT_BGC_OFF
```

- 出处：ERB/魔改内容/QOL_IMAGE.ERB:2539

### 每次重绘前先关掉（首屏这一行就是断点）

背景图函数开头先 `TEXT_BGC_OFF` 清掉上一次的颜色，需要时再按开关重新 `ON`。

```erb
CBGCLEAR
GDISPOSE LAST_BGI_GID
TEXT_BGC_OFF
; …重建背景图…
SIF 高亮背景图开关
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
```

- 出处：ERB/魔改内容/QOL_IMAGE.ERB:2537-2539,2566-2568

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TEXT_BGC_OFF` 为空；装载期报「无法解析的行」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 裸写被报「无法解析的行」而不是「未识别的指令」，说明解析器连语句头都没认出来；实现时要同时处理指令表与无参语句形态。
