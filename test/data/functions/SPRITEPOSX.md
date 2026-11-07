# SPRITEPOSX

- **类别**：式中函数
- **签名**：
  - int SPRITEPOSX(str spriteName)
- **文档来源**：`ecd/docs/translation/Command.md`「SPRITEPOSX `<精灵名>`」小节；zh 套件 Resource.md 提及精灵有 posx 相对位置（未单列本函数）

## 语义

获取指定名字精灵相对位置的 X 值。精灵未创建或已废弃时返回 0。

由于「相对位置 X 为 0」与「未创建或已废弃」都返回 0，需要区分时应另外调用 `SPRITECREATED`（文档明确提醒）。

## 用法

### SPRITEPOSX(spriteName)
- spriteName：精灵资源名（字符串）。
```erb
IF SPRITECREATED("MYSPRITE")
	PRINTFORML 相对位置 = ({SPRITEPOSX("MYSPRITE")}, {SPRITEPOSY("MYSPRITE")})
ENDIF
```

## 源码实现（emuera.em/Emuera）

- 注册：`Runtime/Script/Statements/Function/Creator.cs:155`（`["SPRITEPOSX"] = new SpriteStateMethod()`）
- 实现：`Runtime/Script/Statements/Function/Creator.Method.cs:5830`（`sealed class SpriteStateMethod : FunctionMethod`，`GetIntValue`）；辅助：`UI/Game/Image/AppContents.cs:44`（GetSprite）、`UI/Game/Image/CroppedImage.cs` 的 `ASprite.DestBasePosition`

```text
函数 SPRITEPOSX(参数表):        # SpriteStateMethod 按 Name 分发
    imgname <- 参数[0] 的字符串值
    img <- AppContents.GetSprite(imgname)
    若 img == null 或 !img.IsCreated:
        返回 0
    本函数 Name == "SPRITEPOSX":
        返回 img.DestBasePosition.X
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
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.cs:155`。
- 权威源码定位：`emuera.em/Emuera/Runtime/Script/Statements/Function/Creator.Method.cs:5830`。
- 文档源码引用：`Runtime/Script/Statements/Function/Creator.cs:155`、`Runtime/Script/Statements/Function/Creator.Method.cs:5830`、`UI/Game/Image/AppContents.cs:44`。
<!-- AUTO:END ret -->

## 可执行示例

<!-- AUTO:BEGIN ex -->
- 已抽取 0 个可执行示例，其中 0 个带期望断言。
<!-- AUTO:END ex -->
