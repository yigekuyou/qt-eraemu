# C# Emuera 文字排版机制（测宽 / 折行 / 对齐 / PRINTC）

> 本文记录 C# 参考实现里「打印出来的文字如何量宽、在哪里折行、如何左右居中」的语义。
> 依据树是 `emuera.em/Emuera/`（EMv18/EEv56），并与仓库根 `Emuera/`（1.824.x 经典树）逐项对照。
> 绘制/刷新流程见 [`CSharp绘制机制.md`](CSharp绘制机制.md)，配置项默认值见 [`CSharp默认配置.md`](CSharp默认配置.md)。
> 本文以 C# 源码和 Wine 实测为依据，附字符地图的 C++ 回归链接。移植取舍见 [`../../change/README.md`](../../change/README.md)。

## 一、量纲：排版单位是像素，不是字符格

C# 的内部排版**没有"第几列"这种单位**（"格"只出现在 `HTML_STRINGLEN` 的像素换算里，见 §七）。一条显示行由若干 `ConsoleButtonString` 组成，每个按钮由若干
显示节点（`ConsoleStyledString` 文字、`ConsoleImagePart` 图片、`ConsoleShapePart` 图形、`ConsoleDivPart` 容器）组成；
每个节点自带像素宽 `Width` 与像素左边界 `PointX`，折行、对齐、按钮命中判定全部是像素运算。

| 事实 | 位置（重构树） |
|---|---|
| 节点基类声明 `PointX` / `XsubPixel` / `Width` 与 `SetWidth` | `UI/Game/AConsoleDisplayNode.cs:19-29` |
| 文字节点按字体实测像素宽 | `UI/Game/ConsoleStyledString.cs:74-81` |
| 按钮累加子节点宽（`CalcWidth`）并按累加结果给各子节点定位（`CalcPointX`） | `UI/Game/ConsoleButtonString.cs:222-237`、`:245-268` |
| 折行阈值是像素 | `UI/Game/PrintStringBuffer.cs:208` |
| 可用宽 = 窗口宽 − 形状外扩余量 | `Runtime/Config/Config.cs:226-228` |

```
DrawingParam_ShapePositionShift = (TextDrawingMode != WINAPI) ? max(2, FontSize / 6) : 0
DrawableWidth                   = WindowX - DrawingParam_ShapePositionShift
```

默认配置（`WindowX=760`、`FontSize=18`、`LineHeight=19`、`ＭＳ ゴシック`）下：
`DrawableWidth = 760 - 3 = 757` 像素。

`FontSize` 是**em 高度（像素）**，不是行高：`new Font(name, size, style, GraphicsUnit.Pixel)` 映射到
`LOGFONT.lfHeight = -size`，Win32 规定负值按"字符高度（em）"匹配、正值按"单元高度（cell，含内部行距）"匹配。
等宽 CJK 字体（ＭＳ ゴシック）里全角推进 ≈ em、半角 ≈ em/2，于是：

| 文本 | 推进宽（按 ＭＳ ゴシック 18px 推算） | 757px 可容纳 |
|---|---|---|
| 全角（汉字/假名） | 18px | **42 字** |
| 半角（ASCII、半角片假名） | 9px | **84 字** |

> 这张表是**由字体度量推算**的结果（42×18=756 ≤ 757 < 43×18=774），不是代码里的常量；
> 换字体、换字号都会变。已在 wine + 真 `msgothic.ttc` 下实测成立（42/84），`GRAPHICS` 模式则是 41/83，
> 见 §九「实测」。在 `TEXTRENDERER` 下改用 19 px 字号时，Wine 实测普通半角推进 10 px，常见全角推进 20 px。
> 同一字体里的地图符号还需逐字符区分，见 §九.7。

`XsubPixel` 只记录小数部分，不参与落点：`PointX` 始终是 `int`，`CalcPointX` 用整数累加。
百分比定位（`<img xpos>` 等）走 `LockPointX`：`PointX = rel * FontSize / 100`，小数部分进 `XsubPixel` 后丢弃。

## 二、排版流水线

```
PRINT / PRINTFORM / PRINTHTML / PRINTC ...
  → PrintStringBuffer.Append / AppendButton        攒文本与样式（同款式合并进 StringBuilder）
  → PrintStringBuffer.Flush / FlushSingleLine      把缓冲转成 ConsoleButtonString 列表
      ① ButtonStringCreator / fromCssToButton      按 [..] 按钮标记与 HTML 标签切成按钮
      ② setWidthToButtonList                       逐节点 SetWidth，累加 PointX
      ③ ButtonsToDisplayLines                      超过 DrawableWidth 就切行
  → addDisplayLine                                 设置对齐、登记行号、并入 displayLineList
  → OnPaint → ConsoleDisplayLine.DrawTo            按 PointY 逐行绘制
```

要点：

- **样式/标签会切断"段"**：`Append` 只在样式相同时合并，`@COLOR`、`<font>`、按钮标记都会产生新的
  `ConsoleStyledString`。宽度是**逐段测量再相加**，不是整行一次测量（见 §三.3）。
- 切行后两段都会**重新测宽**（`DivideAt` → `CalcWidth`），不是按比例分配原宽。
- 已测过的节点不会重复测量：`CalcWidth` 只在 `css.Width <= 0` 时调用 `SetWidth`（`ConsoleButtonString.cs:229`）。

## 三、测宽：三条路径 + 一条量化公式

`StringMeasure` 是唯一测宽入口（`UI/Game/StringMeasure.cs`，构造于控制台初始化时）。它持有一张
16×16 的 `Bitmap` 和一个常驻 `Graphics`（1819 起为避免每次新建 `Graphics`），另有一个
`StringFormat(MeasureTrailingSpaces)` 与 `CharacterRange`。

| `描画インターフェース` | 实现 | 返回值 |
|---|---|---|
| `TEXTRENDERER`（默认） | `TextRenderer.MeasureText(graph, s, font, layoutSize, NoPadding \| NoPrefix)`（`:66`） | GDI 的整数推进宽（整数设备单位，量与画同源） |
| `GRAPHICS` | `graph.MeasureCharacterRanges(...)` 取 `Region` 包围盒，再量化（`:55-62`） | 吸附到半字格点阵的整数宽 |
| `WINAPI` | 经典树：`GDI.MeasureText` → `GetTabbedTextExtent`；重构树：**已删除**，`:72` 直接抛异常 | — |

`layoutSize = (WindowX * 2, LineHeight)`：GDI 需要一个布局矩形，宽度给两倍窗口宽是为了让单行不被折断。

### 1. `TEXTRENDERER` 为什么必须带 `NoPadding`

`TextRenderer` 默认会给包围盒加"悬挂字形（overhang）"余量；带 `Size` + `TextFormatFlags` 的重载才不加。
Emuera 传 `NoPadding | NoPrefix`：前者去掉余量，后者避免把 `&` 当快捷键前缀。因此
`MeasureText` 的结果就是**纯文本推进宽**，与 `TextRenderer.DrawText` 用的是同一套 GDI 整数推进量；
绘制侧只传 `NoPrefix`（重构树的部分分支再加 `PreserveGraphicsClipping`），不涉及测宽余量
（`ConsoleStyledString.cs:126-151`）。

实测（§九.1）：`NoPadding` 确实把余量清零 —— `あ` 得 18、`A` 得 9，与 `GetTextExtentPoint32`
逐字节一致；同一串改用默认 flags 是 26 / 17，即每端多 4px。所以 `TEXTRENDERER` 的 `Width` 就是
GDI 的整数推进宽，与绘制同源。

顺带实测：`layoutSize` 对 `TEXTRENDERER` **不构成上限** —— `proposedSize` 只有在 flags 带
`TextFormatFlags.WordBreak` 时才映射成 `DT_WORDBREAK`，而这里只传 `NoPadding | NoPrefix`，
所以 200 个半角量出 1800（见 §九.5）。

### 2. `GRAPHICS` 模式的量化

```csharp
fontDisplaySize = Config.DefaultFont.Size / 2 * 1.04f;            // 18 → 9.36
return (int)((int)((rectF.Width - 1) / fontDisplaySize + 0.95f) * fontDisplaySize);
```

即：

```
units = floor((实测宽 - 1) / 9.36 + 0.95)      // 半角格数
Width = units * 9.36                           // 回到像素
```

作用是把**任意字体**（含比例字体）的实测宽度吸附到同一个 9.36px 点阵上，使"分段测量后相加"不产生
小数漂移。`1.04` 与 `+0.95` 的来历只能从行为判断（源码注释只写「実際には指定したフォントより若干幅をとる？」），
可确定的是：**GRAPHICS 模式下每段宽度都是 `9.36` 的整数倍**。

按 ＭＳ ゴシック 18px 推算，同一配置下两种模式会得到**不同的每行字数**：

| 文本 | GDI 实测 | `TEXTRENDERER` 判定（≤757 收） | `GRAPHICS` 量化（实测值） |
|---|---|---|---|
| 1 全角 | 18 | 18 | 2 格 → 18.72 → **18** |
| 41 全角 | 738 | 738 ✅ | 79 格 → 739.44 → 739 ✅ |
| 42 全角 | 756 | 756 ✅（**42 字/行**） | 81 格 → 758.16 → **758** ❌（41 字/行） |
| 84 半角 | 756 | 756 ✅（**84 字/行**） | 758.16 → **758** ❌（83 字/行） |

量化后的值再取 `int` 会向下截断（`18.72 → 18`、`739.44 → 739`），不是四舍五入；
`9.36f` 是 float，`25 × 9.36f = 233.99999` 之类也会被截掉 1px。以上四行已实测吻合（§九.2）。

也就是说 `GRAPHICS` 模式并不等价于 `TEXTRENDERER`：它每格多 4% 余量，长行会**提前一字换行**。
这是经典树把 `TEXTRENDERER` 设为默认、并把 `GRAPHICS` 留给比例字体用户的实际原因之一。

### 3. 分段测量 ≠ 整串测量

- GDI+ 侧：`MeasureString` 会在串首尾留余量，`DrawString` 又可能画得比量出来窄，所以 Emuera 用
  `MeasureCharacterRanges` + `MeasureTrailingSpaces`（按字符区间取包围盒，绕开整串余量）。
- GDI 侧：Win32 明确「设备可能对字符做 kerning，逐字符 extents 之和不一定等于整串 extent」。
- 因此同一句话被颜色/字体标签切成两段后，`Width` 之和与整句一次测量的结果**可以不同**（GDI 差的少，
  GDI+ 差的多）。折行二分只在**当前段**内做前缀测量（`str[..i]`），不会回头重排整行。

## 四、折行

`PrintStringBuffer.ButtonsToDisplayLines`（`UI/Game/PrintStringBuffer.cs:187`，阈值比较在 `:208`，逐段测宽在 `:419`）：

```csharp
int windowWidth = divWidth > 0 ? divWidth : Config.DrawableWidth;   // :196
...
if (nobr || button.PointX + button.Width <= windowWidth) { 直接排; continue; }
if (!Config.ButtonWrap || lineButtonList.Count == 0
    || (!button.IsButton && !Config.CompatiLinefeedAs1739))
{
    int divIndex = getDivideIndex(button, sm, windowWidth);          // 逐字符二分
    if (divIndex > 0)                { 拆成两段：前段留在本行，后段插回列表另起 }
    else if (lineButtonList.Count > 0) { /* 整段都放不下 → 整段挪到下一行 */ }
    else                             { 直接排在本行（允许溢出，例如比窗口还宽的图） }
}
// 到这里冲掉本行；随后把余下按钮的 PointX 从 0 重新累加（:252-259）
```

| 配置 | 默认 | 对折行的影响 |
|---|---|---|
| `ボタンの途中で行を折りかえさない`（`ButtonWrap`） | NO（= 允许断） | YES 时按钮内部不拆，整段挪到下一行 |
| `ver1739以前の非ボタン折り返しを再現する`（`CompatiLinefeedAs1739`） | NO | YES 时**非按钮文字**也按"整段不拆"处理 |
| `<nobr>` / `nobr` 参数 | — | 该显示行完全不折 |

细节：

1. 二分（`getDivideIndex`，`:544-575`）返回"能放进 `widthLimit = windowWidth - css.PointX` 的最长前缀长度"，
   区间语义是 `biggestFitting / smallestNotFitting`；重构树对 `len == 1` 与"整串放得下"都做了显式处理。
2. `divIndex == 0` 有两种含义，用 `lineButtonList.Count` 区分：**行首**（整段都放不下 → 直接排上去，
   允许溢出，例如比窗口还宽的一张图）与**行内**（这一段整个挪到下一行）。
3. 强制换行用 `buttonList` 里的 `null` 占位表示，`ConsoleDisplayLine.IsLogicalLine` 据此区分
   "逻辑行首"与"自动折出来的续行"，`LINECOUNT`/`CLEARLINE` 只数逻辑行。
4. `PrintStringBuffer.Append` 有 **2000 个 UTF-16 code unit** 上限（`UI/Game/PrintStringBuffer.cs:62-74`），
   超出部分截断并追加溢出提示。注释写「2000 字（全角 1000 字）」——这是按**显示宽**的口语说法，
   实现按 `string.Length` 计数。
5. `PRINTN`（不换行）在重构树新增 `ConsoleDisplayLine.IsLineEnd`：`addDisplayLine` 发现上一行
   `IsLineEnd == false` 时会删掉它、把新行按 `上一行最后一个按钮的 PointX + Width` 平移后拼成一行的按钮表
   （`UI/Game/EmueraConsole.Print.cs:217-226`）。经典树没有这套机制，靠 print buffer 自然拼接。

## 五、对齐

`ConsoleDisplayLine.SetAlignment` 只做整行平移（`movetoX - buttons[0].PointX`），不动单个按钮：

| 对齐 | 重构树 `UI/Game/ConsoleDisplayLine.cs:88-96` | 经典树 `GameView/ConsoleDisplayLine.cs:85-87` |
|---|---|---|
| 居中 | `(customWidth > 0 ? customWidth : DrawableWidth) / 2 - width / 2` | `WindowX / 2 - width / 2` |
| 右对齐 | `(customWidth > 0 ? customWidth : DrawableWidth) - width` | `WindowX - width` |

`width` 是整行按钮宽之和。默认配置下两树相差 3px（757 与 760 之差），即重构树的右/中对齐整体左移 3px。
`customWidth` 供 `ConsoleDivPart` 在 div 内做局部对齐。

`LEFT` 对齐在 `IsLogicalLine` 为真时直接 return（保持 `PointX` 不变），因为逻辑行首的 `PointX` 可能是
`<img xpos>` 之类显式指定的位置，不能被"左对齐"抹平。

## 六、PRINTC：字节数只是初始估计，标尺是"N 个空格的像素宽"

`PRINTC` / `PRINTLC`（右/左对齐的定宽打印）在 `UI/Game/EmueraConsole.Print.cs:533-594`：

```csharp
calcPrintCWidth():                        // 只算一次，缓存在 printCWidth(-L/-L2)
    str = new string(' ', Config.PrintCLength);      // 默认 25 个半角空格
    printCWidth = Measure(str, Config.DefaultFont);

CreateTypeCString(str, alignmentRight):
    length = Encoding.GetEncoding("Shift-JIS").GetByteCount(str);   // 全角 2 字节
    printcLength = Config.PrintCLength;                             // 默认 25，可配置
    右对齐且 length < printcLength：左侧补 (printcLength - length) 个空格
        量宽 → while (宽 > printCWidth && 首字符是空格) 去掉首空格
    左对齐且 length < printcLength + 1：右侧补 (printcLength + 1 - length) 个空格
        量宽 → while (宽 > printCWidthL && 末字符是空格) 去掉末空格
```

- **字段宽 = `Config.PrintCLength` 个半角空格的实测像素宽**（默认 25），不是「N 个字符宽」，也不是「N 个字节宽」。
- 字节数只决定先补多少空格；补完再按实际测宽修剪，所以换成比例字体（空格比半角窄）时，
  最终留下的空格数会变，字段宽度仍锁在 `Config.PrintCLength × 空格宽`。
- `printCWidth` 取 `Config.DefaultFont` 下 N 个普通空格的实测宽。`ＭＳ ゴシック` 的 `TEXTRENDERER` 实测中，
  空格在 18 px 字号下推进 9 px，在 19 px 字号下推进 10 px。`PRINTLC` 初填的额外空格也参与实际测宽与修剪，
  比例字体或符号宽度与 Shift-JIS 字节数不对应时，修剪结果随文本变化。
- 这条退化要求**字节数 == 格数**：ASCII／半角片假名 1 字节 ↔ 1 格，汉字／假名／全角字母 2 字节 ↔ 2 格，
  此时 `length` 恰好是内容格数，补齐量 = `N − 格数`、总宽恰 N 格（`PRINTLC` 则是先补到 N+1 再裁回 N）。
  脱离该字族（结合字符、符号/emoji —— Shift-JIS 记账与显示格数不一致）才看得到「字节只是初始估计」这层含义：
  抬得过头会被修剪吃掉空格，抬得不够就是**欠填**（补不回空格，只能短一格）。
- 字体来自 `Style.Fontname`（可能被 `<font>` 覆盖），而 `printCWidth` 用 `Config.DefaultFont` 计算；
  两处字体不一致时字段宽按默认字体算，文字按样式字体画。
- `PRINTCPERLINE`（默认 3）只是脚本侧"一行摆几列"的约定，不参与引擎排版。

实测（§九.3，默认 N = 25）：25 个半角空格在 `TEXTRENDERER` 下 225px、`GRAPHICS` 量化后 224px，
即字段宽约为 **12.5 个全角**（12 全角 = 216px 放得下，13 全角 = 234px 放不下）。
两模式差 1px，只影响"补空格后修剪"的边界，3 列并排看不出差别。

两树差异：经典树 `calcPrintCWidth` 里 `str += " "` 是**生效**的，所以
`printCWidth = N 空格宽`、`printCWidthL = (N+1) 空格宽`、`printCWidthL2 = (N+2) 空格宽`；
重构树把这两行注释掉了（`EmueraConsole.Print.cs:539-544`），三者都等于 `N 空格宽`
（`printCWidthL2` 在两棵树里都只赋值、无人使用，是死代码）。
后果是**重构树的 `PRINTLC` 会比经典树多裁掉一个尾随空格**（左对齐字段窄一个半角）。

## 七、两棵 C# 树的差异（只列影响排版的）

| # | 项 | 仓库根 `Emuera/`（1.824.x） | `emuera.em/Emuera/`（EMv18/EEv56） |
|---|---|---|---|
| 1 | `WINAPI` 模式 | 支持：`GetTabbedTextExtent` 量宽，`TabbedTextOut` 绘制（`_Library/GDI.cs`，`ConsoleStyledString.GDIDrawTo`） | **删除**；`Config.cs:219` 见到就弹窗并改回 `TEXTRENDERER`，`StringMeasure.cs:72` 抛异常 |
| 2 | 测宽入口 | `string` | 另加 `ReadOnlySpan<char>` 重载（`:35`），二分不再分配子串 |
| 3 | 二分实现 | `lowLength/highLength`，返回 `≤ len-1` | `biggestFitting/smallestNotFitting`，显式处理整串放得下与 `len==1` |
| 4 | 折行宽度 | 固定 `Config.DrawableWidth` | 可传 `divWidth`（`<div>` 内按 div 宽折） |
| 5 | 续行 | 靠 print buffer 拼接 | 新增 `IsLineEnd` + `addDisplayLine` 合并 |
| 6 | 对齐基准 | `Config.WindowX` | `Config.DrawableWidth` / `customWidth` |
| 7 | `PRINTLC` 字段宽 | `(N+1)` 空格宽 | `N` 空格宽（`str += " "` 被注释） |
| 8 | 逐字宽度表 | 无 | 开 Rikaichan 时对每个前缀测一遍（`ConsoleStyledString.cs:82-95`，O(n²)，按 UTF-16 code unit 切分） |
| 9 | 运行环境 | .NET Framework 4.5，无 DPI manifest | net10.0-windows，`PerMonitorV2`（`emuera.manifest:50`） |
| 10 | "格"的显式定义 | 只有 `GRAPHICS` 量化 | 新增 `HTML_STRINGLEN` / `HtmlSubString`：**1 格 = `FontSize/2` 像素**（见本节末） |

### `HTML_STRINGLEN` 与 `HtmlSubString`：唯一显式的"格"

`UI/Game/HtmlManager.cs:87` 与 `Function/Creator.Method.cs:47-56`：

```csharp
length = length * Config.FontSize / 2;                    // 列 → 像素（HtmlSubString 的入参是"列"）

len = 像素宽;
return 2 * len / Config.FontSize + (2 * len % Config.FontSize != 0 ? 1 : 0);   // 像素 → 列，向上取整
```

即：**1 列 = `Config.FontSize / 2` 像素**、向上取整。18px 字号下全角字符换算结果正好是 2 列，
半角是 1 列。换算分母是配置字号，`TextRenderer` 的推进宽来自字体和 GDI 整数取整，两者在奇数字号下也各自计算。
`HTML_STRINGLEN` 省略第 2 参数时使用上述换算。

## 八、Windows 侧机制（为什么代码要这么写）

这一节是 §三 的"为什么"，依据是微软文档；不是 Emuera 自己的规定。

### 1. GDI 与 GDI+ 是两套文字栈

- `TextRenderer` 走 **GDI**（`DrawText` / `ExtTextOut`），`Graphics.DrawString` 走 **GDI+**。
  微软的说明是「GDI generally offers better performance and more accurate text measuring」
  （[Using Fonts and Text](https://learn.microsoft.com/en-us/dotnet/desktop/winforms/advanced/using-fonts-and-text)）。
- GDI 用**设备整数推进量 + hinting/grid fitting**，量多少画多少；GDI+ 是**分辨率无关的浮点排版**，
  量的是设计推进量，绘制时会为显示质量微调字形位置——这正是经典树在 `GRAPHICS` 分支留下
  「プロポーショナルでなくても数ピクセルずれる」注释的原因。

### 2. `TextRenderer` 的默认余量

- `TextRenderer` 默认给包围盒加悬挂字形余量，**只有带 `Size` + `TextFormatFlags` 的重载能关掉**
  （`TextFormatFlags.GlyphOverhangPadding` 是默认值，`NoPadding` 才是"不加"）
  （[TextRenderer](https://learn.microsoft.com/en-us/dotnet/api/system.windows.forms.textrenderer)、
  [TextFormatFlags](https://learn.microsoft.com/en-us/dotnet/api/system.windows.forms.textformatflags)）。
- `TextRenderer` **不支持自定义 tab stop**，只能 `ExpandTabs`（固定 8 字符）——这是它和 GDI
  `TabbedTextOut` 的本质差别。

### 3. `Graphics.MeasureString` 的余量

微软备注：`MeasureString` 「includes a small amount of extra space before and after the string to allow for
overhanging glyphs」，且 `DrawString` 「might display a string narrower than reported by MeasureString」
（[Graphics.MeasureString](https://learn.microsoft.com/en-us/dotnet/api/system.drawing.graphics.measurestring)）；
社区实测默认 `StringFormat` 在两端各加约 1/6 em，建议改用 `StringFormat.GenericTypographic`。
Emuera 的绕法是 `MeasureCharacterRanges`（按字符区间取 `Region` 包围盒）+ `MeasureTrailingSpaces`
（把尾随空格计入），见 §三.3。

### 4. GDI 量宽的两个坑

- `GetTextExtentPoint32`：计算时**不考虑裁剪区**；「设备可能对字符做 kerning，逐字符 extents 之和
  不一定等于整串 extent」
  （[GetTextExtentPoint32](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-gettextextentpoint32a)）。
- `GetTabbedTextExtent`：TAB 宽由 tab stop 数组决定；**`nTabPositions == 0` 且数组为 `NULL` 时，
  TAB 展开为 8 × 平均字符宽**
  （[GetTabbedTextExtent](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-gettabbedtextextenta)）。
  经典树的 `GDI.MeasureText` 正是这么调的。

`\t` 因此在三种模式下有三种语义：

| 模式 | `\t` 处理 |
|---|---|
| `GRAPHICS` | 代码先 `Replace("\t", "        ")`（固定 8 个空格，不看当前列） |
| `TEXTRENDERER` | 未传 `ExpandTabs`，GDI 不按 8 列展开；宽度取决于字体里该字符的推进量（见 §九） |
| `WINAPI` | `GetTabbedTextExtent` 默认 8 × 平均字符宽，按 tab stop 前进 |

### 5. 字号与 `LOGFONT`

`GraphicsUnit.Pixel` 的 `size` 映射为 `lfHeight = -size`；Win32 规定 `lfHeight < 0` 按**字符高度（em）**
匹配、`> 0` 按**单元高度（cell，含 internal leading）**匹配
（[LOGFONTW](https://learn.microsoft.com/en-us/windows/win32/api/wingdi/ns-wingdi-logfontw)）。
所以 `FontSize = 18` 是 em 高，`LineHeight = 19` 是与字体无关的行距，两者不必相等。

### 6. DPI

经典树没有 DPI manifest（.NET Framework 4.5 默认 DPI-unaware）：125%/150% 缩放下由系统整窗位图拉伸，
**布局数值不变、画面发虚**。重构树是 `PerMonitorV2`：`18px` 就是 18 个设备像素，画面清晰、但物理字号随
DPI 变小。比较两树截图时这一条会造成"同样 760×480 看着不一样大"的错觉。

## 九、实测（wine + 真 ＭＳ ゴシック）

用一次性探针（`thoughts/research/2026-11-19-0011-wine-layout-probe.cs`，`thoughts/` 被 gitignore，不随仓库分发；
同目录 `.out.dotnet48.txt` / `.out.mono.txt` 是两份原始输出）按 `StringMeasure` / `GDI.MeasureText` 的原样逻辑复现，在 wine 下编译运行。环境：

| 项 | 值 |
|---|---|
| 运行时 | wine 11.21（Wayland 后端）；两种运行时各跑一遍：**wine-mono 11.3.0** 与 **真 MS .NET Framework 4.8**（`winetricks dotnet48` 单建 prefix，见 §九.6） |
| DPI | `GetDeviceCaps(LOGPIXELSY)` = **96**（无 DPI 虚拟化） |
| 字体 | 真 `msgothic.ttc`（`fc-match "MS Gothic"` 命中，非替换字体）；`new Font("ＭＳ ゴシック", 18, Regular, Pixel)` → `name="MS Gothic"`、`Height=18` |
| 配置 | `WindowX=760`、`FontSize=18`、`LineHeight=19`、`PrintCLength=25` → `DrawableWidth=757` |

### 1. 单字推进宽：全角 18px、半角 9px，三种模式一致

| 文本 | `TextRenderer`(NoPadding\|NoPrefix) | `GetTextExtentPoint32` | `GetTabbedTextExtent` | `MeasureCharacterRanges` 原始 |
|---|---|---|---|---|
| `A` / `a` / `0` / 空格 | 9 | 9 | 9 | 9.00 |
| `あ` / `漢` / `Ａ` | 18 | 18 | 18 | 18.00 |
| `ｱ`（半角片假名） | 9 | 9 | 9 | 9.00 |
| `→` / `￥` | 18 | 18 | 18 | 18.00 |

`Graphics.MeasureString` 的"1/6 em 余量"也核对上了：`あ` 默认 `StringFormat` 是 24.00 = 18 + 3×2，
`あ`×42 是 762.00 = 756 + 3×2，`GenericTypographic` 则是 18.00 / 756.00 —— 余量恒为**每端
`FontSize/6 = 3px`，不随串长累加**。`MeasureCharacterRanges` 取字形区间包围盒，本身不带这份余量，
这正是 `StringMeasure` 用它而不用 `MeasureString` 的原因。

### 2. 每行字数：757px 下的实测边界

| 模式 | 全角（`あ`） | 半角（`A`） |
|---|---|---|
| `TEXTRENDERER` | **42**（756） | **84**（756） |
| `WINAPI`（经典树，`GetTabbedTextExtent`） | 42（756） | 84（756） |
| `GRAPHICS`（量化后） | **41**（739） | **83**（748） |

§一 表与 §三.2 的推算全部成立，且 `GRAPHICS` 确实提前一字（`あ`×42 量化成 758 > 757）。

### 3. `PRINTC` 的字段宽

| 空格数 | `TEXTRENDERER` | `GRAPHICS` 量化 |
|---|---|---|
| 25（重构树 `printCWidth`） | **225** | **224** |
| 26（经典树 `printCWidthL`） | 234 | 233 |
| 27（经典树 `printCWidthL2`） | 243 | 243 |

### 4. `\t` 的实测宽：三种模式完全不同

| 测法 | `"\t"` | `"a\tb"` |
|---|---|---|
| `TextRenderer.MeasureText`（`NoPadding`） | **18** | 36 |
| `GetTextExtentPoint32` | 18 | 36 |
| `GetTabbedTextExtent`（`nTabPositions=0`） | **72**（8 × 9px 平均字宽） | 81（`a`→9，TAB 跳到 72，`b`→81） |
| `GRAPHICS` 分支（代码先把 `\t` 换成 8 个空格） | 72 | 90 |

于是：**重构树的 `TEXTRENDERER` 模式下 TAB 只占 1 个字宽（18px），不是 8 格**；只有经典树的
`WINAPI` 模式（`GetTabbedTextExtent`）才按 8×平均字宽展开。`GetTabbedTextExtent("a\tb",
nTabPositions=1, stops={18})` = 27，说明显式 tab stop 时 TAB 落在 18 的倍数上。
这就是两棵树对同一段含 TAB 脚本观感不同的来源。

### 5. `layoutRect` 只对 GDI+ 是硬边界

`layoutRect` = `1520 × 19`（`WindowX*2 × LineHeight`）。实测（真 .NET 4.8 与 wine-mono 同值）：

| 串 | `MeasureCharacterRanges` 原始宽 | `TextRenderer` |
|---|---|---|
| `A`×168 | 1512.00 | 1512 |
| `A`×169 | **1512.00（饱和）** | 1521 |
| `A`×200 | 1512.00（饱和） | 1800 |

- **GDI+ 会饱和**：它在矩形内折行，只返回**第一行**的包围盒，卡在 `168 × 9 = 1512`
  （84 个全角也正好 1512）。
- **`TextRenderer` 不饱和**：`proposedSize` 只有 flags 里带 `TextFormatFlags.WordBreak` 时才映射成
  `DT_WORDBREAK`，而 `StringMeasure` 只传 `NoPadding | NoPrefix`，于是 `layoutSize` 对测宽没有任何
  封顶作用 —— 200 个半角量出 1800，把 `proposedSize` 改成 `(300,19)` 也仍是 1800。

结论：`TEXTRENDERER` 模式的 `Width` 可以超过 `WindowX * 2`；`MeasureCharacterRanges` 超过 1512 就失去
分辨力。实践上都无关紧要（1512px = 84 个全角，早被 757px 的阈值切开了）。

### 6. 两个运行时的 A/B：真 .NET 4.8 vs wine-mono

同一份 IL 跑在两个 prefix 上：

| prefix | `System.Windows.Forms` | 身份 |
|---|---|---|
| 默认 prefix | wine-mono 11.3.0（`Z:\usr\share\wine\mono\...`） | `filever 4.6.57.0`，Mono 托管实现 |
| 专建 prefix + `winetricks dotnet48` | MS .NET Framework 4.8（`C:\windows\Microsoft.Net\assembly\GAC_MSIL\...`） | `filever 4.8.3761.0 built by: NET48REL1`，`mscoree=native` |

**除下面两行外，两份输出逐格相同**（含 §九.1-§九.5 的全部数字）：

| 差异 | wine-mono | 真 .NET 4.8 |
|---|---|---|
| `new Font("MS Gothic", …)` / `"MS PGothic"`（**ASCII 名**） | 一律回退成 `Liberation Sans`（height 21） | 正确命中（height 18） |
| 屏幕尺寸 | 1646×926（Wayland 合成器） | 1920×1080 |

第一条只影响"手写 ASCII 字体名"的配置 —— 全角名 `ＭＳ ゴシック` / `ＭＳ Ｐゴシック`（`ConfigData.cs` 的
默认值就是全角名）两个运行时都能命中；反过来，脚本里用 `Fontname,MS Gothic` 在 wine-mono 上会**静默**
变成 Liberation Sans，出现"半角不再等宽"的现象。第二条与排版无关。

所以这份实测**不是 mono 的怪癖**：`NoPadding` 清零余量、默认 flags 每端 4px、`proposedSize` 不封顶
（§九.5）、TAB = 18px、`MeasureCharacterRanges` 无余量、`MeasureString` 每端 3px，在 MS .NET 4.8 上
全部复现。剩下的唯一外部变量是**底层 `gdi32` / `gdiplus` 是 Wine 的实现而非 Windows 的**；但推进宽来自
真 `msgothic.ttc` 的整数度量（18/9 精确），且 `TextRenderer` 与 `GetTextExtentPoint32` 互证，
这部分可以直接照用。

### 7. 字符地图中的空格、符号和奇数字号（2026-11-27）

使用 Wine 11.22 和 MS .NET Framework 4.8，`new Font("ＭＳ ゴシック", size, Regular, Pixel)` 解析为 `MS Gothic`。
探针使用和 `StringMeasure.GetDisplayLength` 相同的测宽参数 `NoPadding | NoPrefix`。对单独字符及夹在两个 `X` 之间的字符分别测量，表中两种测法得出的推进量一致。[StringMeasure.cs](../../../emuera.em/Emuera/UI/Game/StringMeasure.cs#L48)

| 字符 | 18 px 字号 | 19 px 字号 |
|---|---:|---:|
| 普通空格 `U+0020`、不换行空格 `U+00A0`、EN SPACE `U+2002`、`U+2004`–`U+200B` | 9 px | 10 px |
| 全角空格 `U+3000`、EM SPACE `U+2003` | 18 px | 20 px |
| `\|`、`·`、`—`（`U+2014`）、`▪`、`█`、`♥`、`╬` | 9 px | 10 px |
| `│`、`─`、`―`（`U+2015`）、`■`、`□`、`→`、`┼` | 18 px | 20 px |
| 窄不换行空格 `U+202F` | 3 px | 3 px |
| 数学中空格 `U+205F` | 4 px | 4 px |

同类符号也会有不同推进宽。例如，18 px 字号下的 `—` 和 `―` 相差一个半角。
补测 5–25 px 的整数字号时，普通空格和 `|` 的推进宽是半字号向上取整，全角空格和 `■` 是半角推进量的两倍。
表中的 `U+202F` 和 `U+205F` 宽度来自此次 Wine 环境。

对场景 24 的 `AA:00`–`AA:22`，探针按脚本替换 `#A`、`#B`、`#C` 后测量行宽，保留每行末尾的 `U+3000`。
C# 字符串变量的裸 `=` 赋值先调用 `SkipHalfSpace`，再调用带 `trim: true` 的 `AnalyseFormattedString`。
这个分支只在文本两端裁掉 ASCII 空格和 Tab，全角空格仍进入字符串和排版。[地图文件](../../example/ERB/24_MAP_PATH.ERB) · [ArgumentBuilder.cs](../../../emuera.em/Emuera/Runtime/Script/Statements/ArgumentBuilder.cs#L1147) · [LexicalAnalyzer.cs](../../../emuera.em/Emuera/Runtime/Script/Parser/LexicalAnalyzer.cs#L1267)

| 测量对象 | 18 px 字号 | 19 px 字号 |
|---|---:|---:|
| 场景 24 的每一行，共 23 行 | 702 px | 780 px |
| 混合空格、线条和方块的探针前缀（见下节） | 117 px | 130 px |
| 地图按钮 `56` | 18 px | 20 px |

C++ 回归逐行比对地图的右边界，并校验混合前缀在整段打印与逐字换色打印时的宽度、绘制推进量和后续按钮位置。
旧版把 18 px 下的混合前缀算成 162 px，第 2 号地图行丢掉末尾全角空格后只剩 684 px。更新后均与上表一致。[QML 回归](../../../src/eraengine/test/qml/tst_console.qml#L640)

## 十、复现方法

在 Windows 上用一个最小 WinForms 程序即可核对（不需要启动游戏）：

```csharp
var font = new Font("ＭＳ ゴシック", 18, FontStyle.Regular, GraphicsUnit.Pixel);
using var bmp = new Bitmap(16, 16);
using var g = Graphics.FromImage(bmp);
var layout = new Size(1520, 19);

// 1) GDI：应为 756（42 全角）、378（42 半角）、756（84 半角）
TextRenderer.MeasureText(g, new string('あ', 42), font, layout,
    TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix).Width

// 2) GDI+：Emuera 走的 MeasureCharacterRanges（应与 1) 接近），以及
//    MeasureString 的余量（应比 1) 大，社区常引每端 1/6 em）
var sf = new StringFormat(StringFormatFlags.MeasureTrailingSpaces);
var ranges = new[] { new CharacterRange(0, 42) };
sf.SetMeasurableCharacterRanges(ranges);
g.MeasureCharacterRanges(new string('あ', 42), font, new RectangleF(0, 0, 1520, 19), sf)[0]
 .GetBounds(g).Width                       // 代入 §三.2 的公式 → GRAPHICS 模式的 Width
g.MeasureString(new string('あ', 42), font, layout, sf).Width

// 3) TAB：对照 GetTabbedTextExtent(nTabPositions = 0, NULL) 与 NoPadding 的 MeasureText
```

再按 §三.2 的公式把 (2) 的结果代入，就能得到 `GRAPHICS` 模式的 `Width`，验证 41 字/行的分界。

Linux 上不必装 Windows，wine 里跑同一段代码即可（本次实测就是这么做的；探针里再补
`GetTextExtentPoint32` / `GetTabbedTextExtent` 两条 P/Invoke 就能一次测完 §九 全表）：

```sh
wine ~/.wine/drive_c/windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe \
     /nologo /r:System.Windows.Forms.dll /r:System.Drawing.dll /out:probe.exe probe.cs
wine probe.exe
```

要在**真 MS .NET 4.8** 上复核（wine 默认只有 wine-mono），另建一个 prefix 即可，不动现有环境：

```sh
export WINEPREFIX=~/.local/share/wineprefixes/dotnet48 WINEARCH=win64
winetricks -q -f dotnet48     # 先装 dotnet40 再装 ndp48，约 10 分钟；会把 prefix 设成 Win7
wine "$WINEPREFIX/drive_c/windows/Microsoft.NET/Framework64/v4.0.30319/csc.exe" ...
```

三个坑（本次踩到）：

- 同一个 `Graphics` 一旦 `GetHdc()`（`GDI.GdiMesureTextStart` 做的就是这件事）就处于 busy 状态，
  再调 `TextRenderer.MeasureText` 会抛 `ObjectBusy` —— 这也解释了为什么一个 `StringMeasure` 实例
  只能二选一地当 `TEXTRENDERER` 或 `WINAPI` 用。测两者要开两个 `Graphics`。
- `winetricks dotnet48` 用 `w_set_winver win7` 把 prefix 设成 Win7，`Environment.OSVersion` 会报
  6.1.7601 —— 与排版无关，看日志别被误导。
- `GetTabbedTextExtent` 的 `nTabPositions` 必须与数组长度一致；传 `nTabPositions=8` 配单元素数组
  会读到栈外，返回值是垃圾。

### Wine 字符地图探针

把下面的探针保存为 `map-width.cs`。输入是仓库自带的场景 24 脚本。探针保留行尾全角空格，并在 `PX` 行输出字符的 Unicode 编码、单独测量宽度和串内推进宽。

```csharp
using System;
using System.Drawing;
using System.IO;
using System.Text.RegularExpressions;
using System.Windows.Forms;

class MapWidth
{
    static int Width(Graphics graphics, Font font, string text)
    {
        return TextRenderer.MeasureText(graphics, text, font, new Size(1520, 20),
            TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix).Width;
    }

    static void Main(string[] args)
    {
        const string prefix = "| \u00A0\u2002—▪█│■\u3000";
        string[] rows = File.ReadAllLines(args[0]);
        using (var bmp = new Bitmap(16, 16))
        using (var graphics = Graphics.FromImage(bmp))
        foreach (int size in new[] { 18, 19 })
        using (var font = new Font("ＭＳ ゴシック", size, FontStyle.Regular, GraphicsUnit.Pixel))
        {
            Console.WriteLine("{0} {1}px", font.Name, size);
            foreach (char ch in prefix + "·―─□→♥╬┼\u2003\u202F\u205F")
                Console.WriteLine("PX U+{0:X4} {1} {2}", (int)ch,
                    Width(graphics, font, ch.ToString()),
                    Width(graphics, font, "X" + ch + "X") - Width(graphics, font, "XX"));
            foreach (string line in rows)
            {
                Match row = Regex.Match(line, @"^AA:(\d\d) = (.+)$");
                if (!row.Success) continue;
                string text = row.Groups[2].Value.Replace("#A", "□").Replace("#B", "■").Replace("#C", "ニ");
                Console.WriteLine("ROW {0} {1}", row.Groups[1].Value, Width(graphics, font, text));
            }
            Console.WriteLine("mixed-prefix {0}", Width(graphics, font, prefix));
            Console.WriteLine("two-digits {0}", Width(graphics, font, "56"));
        }
    }
}
```

在仓库根目录运行。把 `WINEPREFIX` 设为自己的 .NET Framework 4.8 prefix。

```sh
export WINEPREFIX="$HOME/.local/share/wineprefixes/dotnet48"
wine 'C:\windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe' \
  /nologo /r:System.Windows.Forms.dll /r:System.Drawing.dll /out:map-width.exe map-width.cs
wine ./map-width.exe "$(winepath -w "$PWD/test/example/ERB/24_MAP_PATH.ERB")"
```

## 相关文档

- [`PRINT.md`](../commands/PRINT.md)、[`PRINTCK.md`](../commands/PRINTCK.md)、[`PRINTLCK.md`](../commands/PRINTLCK.md)
  —— 命令侧的用法与参数。
- [`PRINTCLENGTH.md`](../functions/PRINTCLENGTH.md)、[`PRINTCPERLINE.md`](../functions/PRINTCPERLINE.md)、
  [`HTML_STRINGLEN.md`](../functions/HTML_STRINGLEN.md) —— 与本文直接相关的三个式中函数。
- [`HTML显示.md`](HTML显示.md) —— 标签子集；[`配置文件.md`](配置文件.md) —— 本文用到的配置项。
- [`CSharp绘制机制.md`](CSharp绘制机制.md) —— 绘制/刷新流程；[`CSharp默认配置.md`](CSharp默认配置.md) —— 默认值表。