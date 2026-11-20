# PRINTFORMSN

> 来源范围：本文说的是**本移植**（`src/eraengine`）的缺口。语义只有一个事实源：
> **`emuera.sk.doc` 的 Reference 页**（权威）—— 签名/参数/返回/形态取自它；文档给了 `!!! example` 块的，示例原样落在 `sk_examples/`，用法里照抄。
> 四棵 C# 参考树里都没有实现，没有源码可对；文档与 eratw 写法真冲突的地方写在「备注」里。

- **类别**：命令
- **形态**：命令
- **归属**：蛇版新增（类 A：作者 changelog 明写新增，基线无此名）
- **签名**：
  - （文档无签名记录）
- **文档来源**：`test/data/{commands,functions}/` 与 `emuera.sk.doc` **都没有**这篇名字（`emuera.em` 等四棵 C# 树亦无实现）；依据只剩 `test/data/扩展/` 的登记与 `sk_examples/`。
- **登记**：kind=cmd hits=0 first_site=doc:- in_scene=0 status=xfail
- **测试**：**不在场景里调用** —— 文档未收录（名单表有、没有专页）；eratw 零调用。只在本表登记，结算时打 `[SKIP]`。

## 语义

### 文档记载（emuera.sk.doc）

**emuera.sk.doc 没有这一页。** 下面的语义没有文档可引，只剩 `test/data/扩展/` 的登记（这就是早先标「推定」的原因）。

- 无（文档未收录这个名字）。

### 文档示例（sk_examples）

- `test/扩展/sk_examples/PRINTFORMSN.erb`：**没有** —— `emuera.sk.doc` 没有这一页（名单表有名字、没有专页），自然也没有示例。

## 用法

文档给的写法（照 `emuera.sk.doc` 的示例/签名，**本移植还不能跑**：这些名字装载期就报「未识别」，照抄只会得到诊断；实现后按同样形态写断言）：

**没有可引的写法。** 文档里没有这一篇（名单表有名字、没有专页），eratw 真实目录也零调用 —— 硬编一段「示例」就是编造。要补证据时：先把一行调用写进 `test/扩展/ext_calls.tsv`，重跑 `gen_ext_scene.py`，本篇的「用法」就会多出「最小调用（场景里的那一行）」一节。

## 源码实现

- 本移植（`src/eraengine`）：**无实现** —— 全树 `rg -w PRINTFORMSN` 为空；装载期报「未识别的指令（语句形态）」。
- C# 参考树（`emuera.em/`、`Emuera/`）：**无此名**（`rg -w` 零命中）。

```text
状态：未实现（xfail）
实现顺序：照文档定语义 → 注册 → 把 ext_commands.tsv 的 status 改成 ok → 场景 6 换成真断言
```

## 备注
- eratw 真实目录**零调用** —— 它是 `emuera.sk.doc` 里与 eratw 在用名字同页、同族的成员，登记进表是为了让「SQL 族要么整族补、要么整族不补」这条判断可执行。
