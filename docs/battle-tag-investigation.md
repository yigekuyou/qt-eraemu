# 战斗技能空按钮：根因与回归

本次以离线夹具验收，不需要重启 appemuera、读档或真机 D-Bus 验证。验证状态见末节。

## 成员窗口的红色复现

`test/example/ERB/BATTLE_TAG/SKILL_DRAW.ERB` 提取真实
CLOSE_COMBAT_DRAW_SKILL_BUTTON、LIST_GET、LIST_COUNT、GET_SKILL_NAME 和
GET_WPN_SKILL_NAME；只把资源/冷却判定依赖替换为可施放桩。
窗口通过 DT_SELECT 取真实行ID，调用绘制函数，将 RESULTS:0..2 复制到
COLUMN:3..5；每列严格断言三个按钮及三个完整技能名。

修复前 `/tmp/ralph8-member-red.log` 退出1：三列按钮数均为3，三列名称数均为0。
持久摘录见 `battle-member-red-evidence.txt`。这排除了该夹具中的按钮累加和
RESULTS 复制问题，把失败定位到真实技能名称读取路径。

GET_SKILL_NAME 和 GET_WPN_SKILL_NAME 查询
`//defname[@parentname='slash']/skillname`。旧 `fork_xml.cpp::parseXPath`
只接受数字谓词，拒绝属性等值谓词；XML_GET 返回0，名称为空。
修复补齐属性等值选择，保留节点顺序，区分属性名/值大小写，并识别
单双引号内的斜线及右方括号。空属性值只匹配实际存在且值为空的属性。
依据是 C# `Creator.Method.cs:85–135` 的 XmlGetMethod：直接调用
`XmlDocument.SelectNodes(path)`，输出风格1取 InnerText。

该红测证明技能名称丢失的缺陷，并不重现真机全部十个空标签及旧“目/口”残留。
没有据此声称已解释真机每一个中间状态；按任务要求以离线回归为验收依据。
完整 XPath 语法及现有非法 XPath 的容错策略不在此次修改范围内。

## 行动主体名为空

`CLOSE_COMBAT_SET_ORDER:384` 通过大写 ID 读取表的默认小写 id 列。
旧 DTable::columnIndex 受 DT_NOCASE 控制而拒绝列名匹配，得到错误主体编号，
后续主体名输出“の攻撃”。红测摘录见 `battle-order-red-evidence.txt`。
修复为精确列名优先、唯一忽略大小写匹配后备，歧义拒绝；与单元格值比较选项分离。
C# DataTableCellGetMethod:1595–1598 使用 Columns.Contains(name) 和 row[name]。
DT_COLUMN_ADD 的 C# 实现也先检查 Columns.Contains，故已有 id 时添加 ID 返回0。
回归覆盖两种 NOCASE 状态、字符串列、XML导入大小写不同列后的精确匹配及歧义。

## 标签、私有字符串和空按钮

TAG_PRINT_SHAPE 与 CONV_TAG2H 是游戏 ERB 用户函数，夹具原样提取其实现。
三项最小正向检查在旧引擎已通过，未伪造为红：显示宽度20且保留 @B:7@，
转换后为带完整技能文本的 `<button value='7'>`，私有 DYNAMIC 名称插值为
“勇者の攻撃”。HTML 阶段应检查转换后的 button，而非要求保留原始标记。

另外旧 flattenLine 仅导出 span，空标签按钮没有 span 导致模型丢失按钮。
新实现导出零布局宽度的身份条目，不制造文字或布局 span。
`test_console_backend` 直接断言模型恰好一个按钮、btnValue 等于7（绝非_）、
文本为空、无布局 span，并通过原几何检查。
C# HtmlManager 的按钮值独立于文字；旧版省略空 cssList 的行为与本任务
明确要求保留空按钮模型存在差异，已在此登记。

## 验收

本轮 -Werror 构建、组35、组0、CTest（76/76，含三个哨兵）及七项静态门全部通过。
日志 `/tmp/ralph8-final-*.log`。测试后恢复 dat，清理 test/__pycache__。
所有断言保持强度；没有修改 FL3.8。
