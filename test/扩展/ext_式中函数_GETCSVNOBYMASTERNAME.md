# GETCSVNOBYMASTERNAME

> 语义参考 `emuera.sk` 源码与 `emuera.sk.doc` Reference。

- **类别**：命令
- **形态**：式中函数
- **归属**：dotnet 版新增（类 A'：`emuera.sk.doc` 标 Icondotnet，蛇版之外的另一条来源）
- **签名**：
  - `GETCSVNOBYMASTERNAME mastername`（文档签名，返回 `int`）
- **文档来源**：`emuera.sk.doc` 有专页 `docs/Reference/GETCSVNOBY.md`（dotnet 版（Icondotnet））—— 签名/参数/返回/形态以它为准。
- **登记**：kind=cmd+func hits=0 first_site=doc:Reference/GETCSVNOBY.md in_scene=0 status=ok
- **回归**：`suite_csv`。

## 语义

### 文档记载（emuera.sk.doc）

- **出处**：`emuera.sk.doc` → `docs/Reference/GETCSVNOBY.md`（dotnet 版（Icondotnet））
- **文档签名**：`GETCSVNOBYMASTERNAME mastername`
- **文档参数**：`string` → 返回 `int`
- **文档形态**：命令 + 式中函数（hint 原话：「命令構文（`GETCSVNOBYNAME "絵夢 江良"`）と式構文（`LOCAL = GETCSVNOBYNAME("絵夢 江良")`）の両方に対応しています。命令として呼び出した場合、結果は `RESULT` に格納されます。検索は O(1) の計算量です。」）

### 文档示例（sk_examples）

- `test/扩展/sk_examples/GETCSVNOBYMASTERNAME.erb`：**有**（3 行，`emuera.sk.doc` 该页 `!!! example` 块的原样落盘）—— 全文见下面「用法 → 文档示例」。

## 用法

调用签名和原样示例见下文。

### 文档示例（emuera.sk.doc）

文档页 `!!! example` 块原样搬过来：完整的初始化 + 使用 + 收尾，比最短调用更能说明这个 API 的用法。

```erb
@SYSTEM_TITLE
    LOCAL = GETCSVNOBYNAME("絵夢 江良")
    PRINTFORMW 番号={LOCAL} 呼び名番号={GETCSVNOBYCALLNAME("江良")}
```

- 出处：`emuera.sk.doc` → `docs/Reference/GETCSVNOBY.md` 的 example 块

## 源码实现

- `fork_sk_csv.h` → `ConstantTable` 的 CSV 模板反查索引。同字段重名时按 `emuera.sk` 源码取最小 CSV NO。

## 备注
- 文档图标 `Icondotnet`：**不是蛇版私有**，别按「作者自己加的」处理。
- 文档没写的部分（错误码、越界、重复调用）在本篇里明确标「文档没写」，不是漏抄 —— 实现前若要定这些，得自己立规矩并写进 `test/data/`。
