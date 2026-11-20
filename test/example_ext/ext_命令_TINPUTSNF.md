# TINPUTSNF

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：基线外·来源未定（类 B：四棵 C# 参考树都没有，作者未声称新增）
- **签名**：
  - `TINPUTSNF <限制时间ms>, <默认串>, <显示剩余时间>, <超时串>[, <鼠标标志>]`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=10 first_site=ERB/魔改内容/qol/qol_MAP.ERB:54 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 带超时的**字符串**输入，参数形状与 `TINPUTS` 一致（时间, 默认串, 是否显示剩余, 超时串,
  第 5 参鼠标标志）。
- 本地只有一行依据：`更新内容 4.956~汉化.erb:265`「新增INPUT系NF后缀指令族：
  TINPUTNF / TINPUTSNF / TONEINPUTNF / TONEINPUTSNF」。**NF 的确切含义没有任何说明**
  （候选：默认值/超时串按字面量、不做 FORM 展开）——实现前必须先定语义。
- 调用点的用途是「帧间隔超时」：超时后 `RESULTS` 得到 `"UPDATE"`，再查 `MOUSEB()`
  决定推进动画还是暂停（HOVER_PAUSE）。

## 用法

真实调用点（本移植装载期报未识别，**不能直接跑**）：

```erb
TINPUTSNF 2000, "UPDATE", 0, ""
IF RESULTS == "UPDATE"
	; 超时分支：查 MOUSEB() 决定下一帧
ENDIF
```

- 出处：ERB/魔改内容/qol/qol_MAP.ERB:54,56；带第 5 参见同文件 :711（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w TINPUTSNF` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- `ANIMATERECOLOREDMAPS` 直接当时间用（帧间隔由 ERB 侧算），说明实参是普通整数表达式。
- 超时精度受 genericTimer 限制，`地图重构开发/*.md` 记了「帧同步漂移」。
