# TEXT_BGC_ON

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `TEXT_BGC_ON <颜色>, <不透明度>`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=3 first_site=ERB/DLC/背景图补丁/地点转换.ERB:55 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 打开**文本背景色**：第一参数颜色（ARGB 整数，调用点用 `GET_MAP_WEATHER_BGCOLOR()`），
  第二参数不透明度。
- 不透明度范围从调用点 `LIMIT(衬底透明度 * 10 + 1, 1, 100)` 推定为 **1..100**；
  0 是否等价于关闭无依据。
- 与 `TEXT_BGC_OFF` 成对；本地没有任何文档或 C# 源码可对照（类 B）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
```

- 出处：ERB/DLC/背景图补丁/地点转换.ERB:55、ERB/魔改内容/QOL_IMAGE.ERB:2567

### 按天气色和衬底透明度打开

颜色来自 `GET_MAP_WEATHER_BGCOLOR()`，不透明度由设置项换算后 `LIMIT` 到 1..100。

```erb
IF 背景展示开关 && 高亮背景图开关
	CALL 背景展示
	TEXT_BGC_ON GET_MAP_WEATHER_BGCOLOR(), LIMIT(衬底透明度 * 10 + 1, 1, 100)
ELSE
	CALL 背景展示
ENDIF
```

- 出处：ERB/DLC/背景图补丁/地点转换.ERB:53-58

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TEXT_BGC_ON` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 颜色是 ARGB 还是 0xRRGGBB 无依据；`GET_MAP_WEATHER_BGCOLOR()` 的返回值范围也没文档。
