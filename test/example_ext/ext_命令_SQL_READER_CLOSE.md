# SQL_READER_CLOSE

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口与真实调用点。这些名字在四棵 C# 参考树里都没有实现，语义只能取自 `test/data/扩展/` 的登记、作者 changelog 与调用点；没有依据的地方明确标「推定」。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - `SQL_READER_CLOSE <游标句柄>`
- **文档来源**：`test/data/commands/`、`functions/` 未收录本篇名字（`emuera.em` 参考树亦无对应实现）；依据 `test/data/扩展/空位.md`、`变化的命令与表达式.md`、`test_cli筛查.md` 与 `/tmp/logs/eratw-sub-modding` 的真实调用点。
- **登记**：kind=cmd hits=29 first_site=ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:309 in_scene=1 status=xfail
- **测试**：`test/example_ext/ERB/06_ERATW_COMMANDS.ERB` 里调用一次；装载期诊断由 `check_ext_commands.py` 按本行结算（`[XFAIL]` / `[XPASS]`）。

## 语义
- 关闭游标、释放句柄。语句形态，无返回值使用。
- 调用点都在 `WEND` 之后，与 `SQL_EXECUTE_READER`/`SQL_P_EXECUTE_READER` 成对。

## 用法

真实调用点（本移植装载期报未识别，**不能直接跑**）：

```erb
SQL_READER_CLOSE L_READER
```

- 出处：ERB/DLC/实用设置补丁/CharaImg_GroupIndex.ERB:309；同形见 ERB/魔改内容/qol/qol_PHARMACY.ERB:1071（非注释行）

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w SQL_READER_CLOSE` 为空；装载期报「未识别的指令」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中），无注册处与实现可引。

```text
状态：未实现（xfail）
实现顺序：先定语义（补 test/data/扩展 或 language/ 篇）→ 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- 重复关闭、关闭已越界游标的行为无依据。
