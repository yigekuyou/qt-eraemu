# UNCHECKED_MUL

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `UNCHECKED_MUL(<a>, <b>)` → 整数（32 位回绕）
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=3 first_site=ERB/COMMON.ERB:3116 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 32 位有符号回绕乘法，与 `UNCHECKED_ADD` 同族。
- 调用点 `RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000`：结果按**有符号** 32 位
  解释后参与除法（否则 `/ 0x80000000` 恒为 0）。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000
```

- 出处：ERB/COMMON.ERB:3117；嵌套形态见 :3116

### 回绕乘后按有符号 32 位归一

`/ 0x80000000` 要求乘法结果按有符号 32 位解释，否则归一化会恒为 0。

```erb
RETURNF UNCHECKED_MUL(L_VAL, L_SCALE) / 0x80000000
```

- 出处：ERB/COMMON.ERB:3117

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w UNCHECKED_MUL` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 返回值是 32 位有符号还是无符号，调用点的 `& 0x7fffffff` 与 `/ 0x80000000` 组合推定前者。
