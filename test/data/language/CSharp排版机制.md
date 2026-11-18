# C# Emuera 文字排版机制（测宽 / 折行 / 对齐 / PRINTC）

> 本文记录 C# 参考实现里「打印出来的文字如何量宽、在哪里折行、如何左右居中」的语义。
> 依据树是 `emuera.em/Emuera/`（EMv18/EEv56），并与仓库根 `Emuera/`（1.824.x 经典树）逐项对照。
> 绘制/刷新流程见 [`CSharp绘制机制.md`](CSharp绘制机制.md)，配置项默认值见 [`CSharp默认配置.md`](CSharp默认配置.md)。
> 本文只写 C# 事实；本移植（`src/eraengine`）的差异与取舍见 [`../../change/README.md`](../../change/README.md)。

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
DrawingParam_ShapePositionShift = (TextDrawingMode == GRAPHICS) ? max(2, FontSize / 6) : 0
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
> 换字体、换字号都会变，见 §九「待实测」。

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

| 文本 | GDI 实测 | `TEXTRENDERER` 判定（≤757 收） | `GRAPHICS` 量化 |
|---|---|---|---|
| 1 全角 | 18 | 18 | 2 格 → 18.72 |
| 41 全角 | 738 | 738 ✅ | 79 格 → 739.4 ✅ |
| 42 全角 | 756 | 756 ✅（**42 字/行**） | 81 格 → 758.2 ❌（41 字/行） |
| 84 半角 | 756 | 756 ✅（**84 字/行**） | 758.2 ❌（83 字/行） |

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
    右对齐且 length < 25：左侧补 (25 - length) 个空格
        量宽 → while (宽 > printCWidth && 首字符是空格) 去掉首空格
    左对齐且 length < 26：右侧补 (26 - length) 个空格
        量宽 → while (宽 > printCWidthL && 末字符是空格) 去掉末空格
```

- **字段宽 = 25 个半角空格的实测像素宽**，不是 25 个字符宽，也不是 25 个字节宽。
- 字节数只决定先补多少空格；补完再按实际测宽修剪，所以换成比例字体（空格比半角窄）时，
  最终留下的空格数会变，字段宽度仍锁在 `25 × 空格宽`。
- 字体来自 `Style.Fontname`（可能被 `<font>` 覆盖），而 `printCWidth` 用 `Config.DefaultFont` 计算；
  两处字体不一致时字段宽按默认字体算，文字按样式字体画。
- `PRINTCPERLINE`（默认 3）只是脚本侧"一行摆几列"的约定，不参与引擎排版。

两树差异：经典树 `calcPrintCWidth` 里 `str += " "` 是**生效**的，所以
`printCWidth = 25 空格宽`、`printCWidthL = 26 空格宽`、`printCWidthL2 = 27 空格宽`；
重构树把这两行注释掉了（`EmueraConsole.Print.cs:539-544`），三者都等于 25 空格宽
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
| 7 | `PRINTLC` 字段宽 | 26 空格宽 | 25 空格宽（`str += " "` 被注释） |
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
半角是 1 列。这是 C# 侧唯一把"像素宽"与"格"绑死的地方，也是理解 `HTML_STRINGLEN` 省略第 2 参数时
返回值的钥匙。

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

## 九、待实测（文中标注为推断的部分）

1. **42 字/行、84 半角/行**：由"ＭＳ ゴシック 18px 全角推进 = 18px"推算，未在 Windows 上实测。
2. **`TEXTRENDERER` 下 `\t` 的实际宽度**：只能确定代码没请求展开，具体推进量取决于字体与 GDI 版本。
3. **`GRAPHICS` 的量化分界**：受 1.04 与 +0.95 影响，具体每行能放多少字可能有 ±1 字浮动。
4. **`GRAPHICS` 的长串上限**：`layoutRect` 是 `(WindowX*2) × LineHeight`，比它还长的单段文字会被 GDI+
   按默认换行规则折进矩形，测宽会饱和（不是无限宽）。实际很难触发（1520px ≈ 169 个半角）。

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

## 相关文档

- [`PRINT.md`](../commands/PRINT.md)、[`PRINTCK.md`](../commands/PRINTCK.md)、[`PRINTLCK.md`](../commands/PRINTLCK.md)
  —— 命令侧的用法与参数。
- [`PRINTCLENGTH.md`](../functions/PRINTCLENGTH.md)、[`PRINTCPERLINE.md`](../functions/PRINTCPERLINE.md)、
  [`HTML_STRINGLEN.md`](../functions/HTML_STRINGLEN.md) —— 与本文直接相关的三个式中函数。
- [`HTML显示.md`](HTML显示.md) —— 标签子集；[`配置文件.md`](配置文件.md) —— 本文用到的配置项。
- [`CSharp绘制机制.md`](CSharp绘制机制.md) —— 绘制/刷新流程；[`CSharp默认配置.md`](CSharp默认配置.md) —— 默认值表。