# UNCHECKED_ADD

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `UNCHECKED_ADD(<a>, <b>)` → 整数（32 位回绕）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=1 first_site=ERB/COMMON.ERB:3116 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 32 位**有符号回绕**加法（C# `unchecked` 语义）：溢出按 2³² 取模，再按 int 解释。
- 调用点只出现在一段哈希里：与 `UNCHECKED_MUL` 嵌套后 `& 0x7fffffff` 取非负。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff
```

- 出处：ERB/COMMON.ERB:3116

### 哈希：回绕乘加后取非负

`UNCHECKED_*` 只在这段哈希里出现；最后 `& 0x7fffffff` 把 32 位结果压成非负。

```erb
L_VAL = UNCHECKED_ADD(UNCHECKED_MUL(L_VAL, UNCHECKED_ADD(UNCHECKED_MUL(UNCHECKED_MUL(L_VAL, L_VAL), 60493), 19990303)), 1376312589) & 0x7fffffff
```

- 出处：ERB/COMMON.ERB:3116

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w UNCHECKED_ADD` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 参数先按 64 位求值再截到 32 位，还是逐次回绕，对嵌套表达式有影响 —— 调用点要求前者（否则中间值溢出行为不同，哈希结果会变），但无源码可证。
