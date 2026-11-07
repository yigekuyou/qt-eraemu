# SPRITEWIDTH

- **类别**：式中函数
- **签名**：
  - int SPRITEWIDTH(str spriteName)
- **文档来源**：`ecd/docs/translation/Command.md`「SPRITEWIDTH `<精灵名>`」小节；zh 套件未收录独立小节

## 语义

获取指定名字精灵的宽度（像素）。精灵未创建或已废弃时返回 0。

在 ecd Command.md 的 GDRAWSPRITE 小节中也作为提示出现：「精灵的尺寸可以用 SPRITEWIDTH(str imgName)、SPRITEHEIGHT(str imgName) 函数获取」。与 SPRITECREATED 搭配可区分「宽度为 0」与「精灵不存在」。

## 用法

### SPRITEWIDTH(spriteName)
- spriteName：精灵资源名（字符串）。
```erb
GCREATE 0, 100, 50
SPRITECREATE("MYSPRITE", 0)
PRINTFORML 宽度 = {SPRITEWIDTH("MYSPRITE")}   ;输出 100
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:151`（`["SPRITEWIDTH"] = new SpriteStateMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:5830`（`sealed class SpriteStateMethod : FunctionMethod`，`GetIntValue`）；辅助：`UI/Game/Image/AppContents.cs:44`（GetSprite）、`UI/Game/Image/CroppedImage.cs` 的 `ASprite.DestBaseSize`

```text
函数 SPRITEWIDTH(参数表):        # SpriteStateMethod 按 Name 分发
    imgname <- 参数[0] 的字符串值
    img <- AppContents.GetSprite(imgname)
    若 img == null 或 !img.IsCreated:
        返回 0
    本函数 Name == "SPRITEWIDTH":
        返回 img.DestBaseSize.Width
        # DestBaseSize 在 ASprite 构造时由切取矩形尺寸决定，负值会被取绝对值
```

## 备注

- SPRITECREATED、SPRITEWIDTH、SPRITEHEIGHT、SPRITEPOSX、SPRITEPOSY 共用 `SpriteStateMethod`，按注册名分支。
- ecd 把它按指令形式记载，源码中为式中函数；文档与源码无冲突。

## 返回值

<!-- AUTO:BEGIN ret -->
- 返回 C# 类型：`long`（实现类 ReturnType）。
- 求值实现：GetIntValue（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5838-5858`）。
- 正常返回：`0`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5843`）；`1`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5847`）；`img.DestBaseSize.Width`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5849`）；`img.DestBaseSize.Height`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5851`）；`img.DestBasePosition.X`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5853`）；`img.DestBasePosition.Y`（`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5855`）。
- 边界/异常：GetIntValue/GetStrValue 中未找到显式 CodeEE；依赖的被调函数异常未解析。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:151`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5830`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:151`、`Runtime/Script/Statements/Function/Creator.Method.cs:5830`、`UI/Game/Image/AppContents.cs:44`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
