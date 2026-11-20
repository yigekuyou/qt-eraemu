# GETPLATFORM

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：式中函数
- **形态**：式中函数
- **归属**：基线外·来源未定（类 B；`test/data/扩展/test_cli筛查.md` §9 另归为「EM 基线但本移植缺」）
- **签名**：
  - `GETPLATFORM()` → 整数
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=func hits=1 first_site=ERB/TITLE.ERB:86 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 返回运行平台编号。唯一调用点用它二选一：`==0` 走 `TINPUTNF`，否则走 `INPUT`
  （推定：0 = 该分支针对的平台，具体映射表本地无依据）。
- 名字在四棵 C# 参考树里都 `rg -w` 不到，语义只能从调用点推定。

## 用法

真实调用点摘录（本移植还不能执行这些名字，**不能直接跑**；实现后按同样的形态写断言）：

### 最小调用

调用点的最短形态；参数形状即上文签名（多行可能摘自不同调用点，见出处）。

```erb
check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
```

- 出处：ERB/TITLE.ERB:86

### 按平台选择输入指令

唯一的调用点：平台 0 才用 `TINPUTNF`，其他平台退回普通 `INPUT`（推定：0 = 该分支针对的平台）。

```erb
check_platform = GETPLATFORM()
IF check_platform == 0
	TINPUTNF 20000,2,0,"开始播放DEMO"
ELSE
	INPUT
ENDIF
```

- 出处：ERB/TITLE.ERB:86-90

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w GETPLATFORM` 为空；装载期报「未定义的函数」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 平台编号是「0=Windows / 1=Android」这类约定还是位标志，无依据；实现前按 Emuera 文档补。
