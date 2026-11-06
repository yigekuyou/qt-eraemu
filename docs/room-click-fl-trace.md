# 「点角色 II 右侧那个洞窟」的实机采证与 FL 对照

本文记录一次**在真实运行的应用**（Qt Creator 跑起来的 `appemuera` + FL3.8）上，
对「点地图上的相邻房间 → 移动 → 入室事件」这条链的观测，以及它与
`test/example/ERB/FLOW/ENTER/`（组 61）的对应关系。

采证手段是应用自带的 D-Bus 调试接口（`io.yigekuyou.emuera` / `/debug`），
不是 `test_cli`——`test_cli` 只覆盖引擎侧调用，覆盖不到 QML 与渲染。

- 采证时间：2026-11-06 17:3x
- 游戏：`FL3.8`（只读外部工件，不入库）
- 起点：读档后的调教画面（`TRAIN/USERCOM_INPUT.ERB:9`），地图模块未展开

---

## 一、点击前的状态

| 量 | 值 | 说明 |
|---|---|---|
| `HO_MASTER現在地` | 7 | 主角所在房间 |
| `FLAG:調教モード` | 10 | `調教_任务` |
| `FLAG:任务モード` | 1 | |
| `HO_TIME` | 15 | 显示 `0:15` |
| `CHARANUM` | 20 | |
| `QST_NOWEV` | 6 | 上一次跑的事件 ID |

按钮布局（`listButtons`）：切到地图模块（`HO_モジュールボタンID = 151000`，屏幕坐标 `[51,1]`）之后，
房间按钮才出现：

```
[2,8]=150002  [2,25]=150007  [2,30]=150008  [2,44]=150012  [2,61]=150017  [2,78]=150022
```

也就是 `HO_マップボタンID + 房间号`。主角在 7，右侧的洞窟是 **8**，按钮 `150008`。

房间连通表（`HO_GET_MAPDATA(…, "ROOM_PATH")` 读出）：

```
2 → "7,"    7 → "2,8,12,"    8 → "7,"
12 → "7,17,"   17 → "12,22,"   22 → "17,"
```

## 二、点下去之后（10 秒内）

| 量 | 点击前 | 点击后 |
|---|---|---|
| `HO_MASTER現在地` | 7 | **8** |
| `HO_TIME` | 15 | **20**（+1 个单位时间 = 5 分） |
| `FLAG:調教モード` | 10 | 10（事件还没跑完） |
| `QST_NOWEV` | 6 | **1** |

调用栈（`stack`，自底向上，12 帧）——这条链**与 FL 完全对应**：

```
#0  EVENTBUY_LIFE            (SHOP/SHOP.ERB:125)
#1  SHOP_LIFE_EVENTBUY_SUB14 (SHOP/SHOP_LIFE.ERB:97)
#2  QST_SELECT_QUEST         (SHOP/SHOP_LIFE/SHOP_LIFE14_居住区.ERB:93)
#3  QST_DRAW_MENU_WINDOW     (QUEST/QUEST_MAIN.ERB:13)
#4  QUEST_MODE_START         (QUEST/QUEST_MENU.ERB:62)
#5  START_TRAIN_COMMON       (QUEST/QUEST_MAIN.ERB:80)
#6  FL_TRAIN                 (SHOP/SHOP_LIFE.ERB:235)
#7  FL_USERCOM               (SYSTEM/FLOW/FL_SYSTEM_FLOW.ERB:24)
#8  HOUSING_TRAIN_INPUT      (TRAIN/USERCOM_INPUT.ERB:269)
#9  HO_MOVE_MASTER           (HOUSING/HOUSING_INPUT.ERB:67)
#10 QST_EXEC_ENTER_EVENT     (HOUSING/CHARA_ACT/HOUSING_CHARA_MOVE.ERB:174)
#11 QST_QUEST_0_EVENT_1      (QUEST/QUEST_FUNC.ERB:212)
current  QUEST/任务数据/QUEST_0_ゴブリンの洞窟.ERB:204
```

`#8 → #9 → #10 → #11` 就是 FL 的三段转交：
`HOUSING_TRAIN_INPUT`（地图按钮分支）→ `HO_MOVE_MASTER`（移动 + 任务模式才调事件）→
`QST_EXEC_ENTER_EVENT`（事件表过滤 + `TRYCCALLFORM`）→ 事件函数本体。

停住的位置 `:204` 是事件函数里的 `DEBUGPRINTFORML {EVENT_FLAG}`，属于等待输入。

## 三、事件跑完（连按 4 次 ANYKEY）

回到 `TRAIN/USERCOM_INPUT.ERB:9`（调教画面），此时：

| 量 | 值 | 含义 |
|---|---|---|
| `FLAG:調教モード` | **7** | `調教_慰安` —— 走了 `CASE 0`（初回）分支 |
| `TFLAG:調教ターン数` | 8 | 初回分支设的回合数 |
| `CHARANUM` | **27** | 20 + 3 替身 + 4 受害者 |
| `HO_MASTER現在地` | 8 | |
| `HO_TIME` | 20 | |

也就是说事件本体（`QUEST_0_ゴブリンの洞窟.ERB:193-231`）**确实整段跑了一遍**：
加人、改档位、定回合数、入队后续事件。

## 四、和 FL 逻辑的差异点（只记录，不作 bug 判定）

### 1. 「每次都重跑初回」是 FL 数据的必然，不是分支写错

事件 1 用 `QST_GET_EVENT_FLAG(派生イベントID = 2)` 判断初回/二回目：

```erb
@QST_GET_EVENT_FLAG(EVENT_ID)
FOR EVENT_LIST_IDX, 0, QST_MAX_EVENTNUM
    CALL QST_GET_EVENT_LIST(EVENT_LIST_IDX, "EVENT_ID")
    IF EVENT_ID == TARGET_EVENT_ID
        CALL QST_GET_EVENT_LIST(EVENT_LIST_IDX, "EVENT_FLAG")
        SIF RESULT == -1
            RESULT = 0
        RETURN RESULT
```

它去事件表里找 `EVENT_ID == 2` 的**行**。而实机事件表前三行是：

```
idx0 = {ROOM 2, ENTER_ROOM, ONCE, EVENT_ID 0}
idx1 = {ROOM 7, ENTER_ROOM, ONCE, EVENT_ID 6}
idx2 = {ROOM 8, ENTER_ROOM, ONCE, EVENT_ID 1}
idx3 = {ROOM 12, EVENT_SLOT, ONCE, EVENT_ID 4}
```

没有 `EVENT_ID == 2` 的行（那是 `TRAIN_EXIT` 触发时才入队的派生事件），
所以实机 `QST_GET_EVENT_FLAG(0/1/2)` 三个都是 0 —— 初回分支必然重跑。

### 2. `QST_SAVE_EXPLORED` 在任务 0 上是 0

`QST_GET_QST_SAVE_EXPLORED()` 用 `TRYCCALLFORM QST_QUEST_{ID}_SAVE_EXPLORED()` 查任务专属函数，
查不到就置 0。任务 0（哥布林的洞窟）没有这个函数，所以进房间**不会**把房间记进已探索列表。

### 3. 画面与数据的分叉

调教画面的「◇这个区域的角色◇」只剩艾露，参与者数据表是空行；
但 `CHARANUM = 27`、`TFLAG:調教ターン数 = 8`、`FLAG:調教モード = 7` 都对得上初回分支的结果。
数据层跑完了、渲染层没显示——这不属于本条 ERB 链，本文只记录现象。

## 五、组 61（`test/example/ERB/FLOW/ENTER/`）如何对应

夹具把上面每一步拆成可断言的点，函数名与 FL 一一对应：

| FL | 夹具 | 断言的场景 |
|---|---|---|
| `HOUSING_TRAIN_INPUT` 地图按钮分支 | `EN_INPUT` | S1–S4：按钮区间、点自己房间、模式门槛、夜深退出 |
| `HO_MOVE_MASTER` | `EN_MOVE_MASTER` | S5：路线距离、装备解除、同行者跟随、任务模式才调事件 |
| `HO_GET_ROUTE` / `HO_GET_PATH` | `EN_GET_ROUTE` / `EN_GET_PATH` | S5：BFS 与逆序还原 |
| `HOUSING_TIME_PROGRESS` | `EN_TIME_PROGRESS` | S13：每单位时间一轮回合钩子 |
| `QST_EXEC_ENTER_EVENT` | `EN_EXEC_ENTER_EVENT` | S7：ONCE+已执行跳过、`TRYCCALLFORM` 失败要 CATCH |
| `QST_GET_EVENT_FLAG` | `EN_GET_EVENT_FLAG` | S9：表里没有 `EVENT_ID==2` → 0（实机形态）；补上后读到 2 |
| `QST_SET/GET_EVENT_LIST` | `EN_SET_EVENT_LIST` / `EN_GET_EVENT_LIST` | S10：顶层写 / 函数内字面量写 / 函数内参数下标写，三者都要能读回 |
| `QST_CHECK_ARMOR_BREAK` | `EN_CHECK_ARMOR_BREAK` | S12：队伍 4 人 × 3 部位、破损写回本人 |
| `QST_IS_PARTY_KNOCKED_OUT` | `EN_IS_PARTY_KNOCKED_OUT` | S12：档位已改成慰安 → 跳过全灭判定 |
| `QST_ADD_LIST_EXPLORED_ROOM` | `EN_ADD_EXPLORED` | S14：不保存探索的任务不记、去重、`NOT_SAVE_EXPLORED`、`FORCED` |
| `QST_QUEST_0_EVENT_1` | `EN_EVENT_1` | S6/S11：初回分支改档位、定回合、加人、逐角色写 `CSTR`/`CFLAG` |
| `LIST_*` / `DIC_*`（`SYSTEM/LIBRARY/LIST`） | `LIB.ERB` | 逐行照抄，作为整链的地基 |

`LIB.ERB` 的 `LIST_ADD` / `LIST_COUNT` / `LIST_GET` / `LIST_INDEXOF` / `DIC_SET` / `DIC_GET` /
`DIC_CONTAINSKEY` 与 FL 原文逐行等价（`THROW` 的消息换成中文，行为不变）；
`EN_CLOCK` 与 `HO_OCLOCK` 的 `#FUNCTION` 公式一致。

## 六、怎么重跑这份采证

```bash
# 应用要带游戏目录启动（否则停在选择目录的界面）
./build-debug/appemuera FL3.8 &
D="gdbus call --session --dest io.yigekuyou.emuera --object-path /debug --method"
$D io.yigekuyou.emuera.Debug.state
$D io.yigekuyou.emuera.Debug.listButtons
$D io.yigekuyou.emuera.Debug.clickButton 51 1      # 切到地图模块
$D io.yigekuyou.emuera.Debug.clickButton 2 30      # 点 150008（房间 8）
$D io.yigekuyou.emuera.Debug.stack
$D io.yigekuyou.emuera.Debug.evalVar "FLAG:調教モード"
```

`clickButton` 的坐标口径与 `listButtons` 相同（`[行,段]`），
`sendAnyKey` 等价「点一下继续」。
