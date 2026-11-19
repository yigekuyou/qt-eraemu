pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import io.yigekuoyou.eraengine

// C# ConfigDialog 的 QML 实现：数据定义由 EraEngine::configItems() 提供，
// 字体由 GuiManager 管理，保存统一走 ConfigLoader。
Dialog {
    id: dlg
    required property EraEngine engine
    property GuiManager gui: engine.gui
    title: qsTr("配置 / 设置")
    modal: true
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent.width - 24, 720)
    height: Math.min(parent.height - 24, 620)
    standardButtons: Dialog.Save | Dialog.Cancel

    // 配置项显示名：键是 emuera.config / CSV/_default.config 里的日文原文
    // （读写都用它，不能翻译）。界面文本一律走 qsTr，其他语言由
    // i18n/emuera_<lang>.ts 提供；未装 .qm 时显示下面的中文源文本。
    // 译名对照 C# ConfigData.setDefault 的英文名与
    // test/data/language/配置文件.md 的语义说明。
    readonly property var configLabels: ({
        "大文字小文字の違いを無視する": qsTr("忽略大小写"),
        "_Rename.csvを利用する": qsTr("启用 _Rename.csv"),
        "_Replace.csvを利用する": qsTr("启用 _Replace.csv"),
        "マウスを使用する": qsTr("使用鼠标"),
        "メニューを使用する": qsTr("显示菜单"),
        "デバッグコマンドを使用する": qsTr("允许调试命令"),
        "多重起動を許可する": qsTr("允许同时启动多个实例"),
        "オートセーブを行なう": qsTr("自动存档"),
        "キーボードマクロを使用する": qsTr("使用键盘宏"),
        "ウィンドウの高さを可変にする": qsTr("窗口高度可调整"),
        "描画インターフェース": qsTr("绘制接口"),
        "ウィンドウ幅": qsTr("窗口宽度"),
        "ウィンドウ高さ": qsTr("窗口高度"),
        "ウィンドウ位置X": qsTr("窗口位置 X"),
        "ウィンドウ位置Y": qsTr("窗口位置 Y"),
        "起動時のウィンドウ位置を指定する": qsTr("启动时指定窗口位置"),
        "起動時にウィンドウを最大化する": qsTr("启动时最大化窗口"),
        "履歴ログの行数": qsTr("历史记录行数"),
        "PRINTCを並べる数": qsTr("PRINTC 每行并排数"),
        "PRINTCの文字数": qsTr("PRINTC 每列字符数"),
        "フォント名": qsTr("字体名称"),
        "フォントサイズ": qsTr("字体大小"),
        "一行の高さ": qsTr("每行高度"),
        "文字色": qsTr("文字颜色"),
        "背景色": qsTr("背景颜色"),
        "選択中文字色": qsTr("选中文字颜色"),
        "履歴文字色": qsTr("历史记录文字颜色"),
        "フレーム毎秒": qsTr("每秒帧数（FPS）"),
        "最大スキップフレーム数": qsTr("最大跳帧数"),
        "スクロール行数": qsTr("滚轮滚动行数"),
        "無限ループ警告までのミリ秒数": qsTr("无限循环警告阈值（毫秒）"),
        "表示する最低警告レベル": qsTr("最低显示警告等级"),
        "ロード時にレポートを表示する": qsTr("装载时显示报告"),
        "ロード時に引数を解析する": qsTr("装载时解析参数"),
        "呼び出されなかった関数を無視する": qsTr("忽略未被调用的函数"),
        "関数が見つからない警告の扱い": qsTr("找不到函数时的警告处理"),
        "関数が呼び出されなかった警告の扱い": qsTr("函数未被调用时的警告处理"),
        "デバッグコマンドを使用した時にMASTERの名前を変更する": qsTr("使用调试命令时更改 MASTER 的名字"),
        "ボタンの途中で行を折りかえさない": qsTr("不在按钮中途换行"),
        "サブディレクトリを検索する": qsTr("检索子目录"),
        "読み込み順をファイル名順にソートする": qsTr("按文件名排序读取顺序"),
        "最終更新コード": qsTr("最终更新代码（内部）"),
        "表示するセーブデータ数": qsTr("每页显示的存档数"),
        "eramaker互換性に関する警告を表示する": qsTr("显示 eramaker 兼容性警告"),
        "システム関数の上書きを許可する": qsTr("允许覆盖系统函数"),
        "システム関数が上書きされたとき警告を表示する": qsTr("系统函数被覆盖时显示警告"),
        "関連づけるテキストエディタ": qsTr("关联的文本编辑器"),
        "テキストエディタコマンドライン指定": qsTr("文本编辑器命令行类型"),
        "エディタに渡す行指定引数": qsTr("传给编辑器的行号参数"),
        "同名の非イベント関数が複数定義されたとき警告する": qsTr("同名非事件函数重复定义时警告"),
        "解釈不可能な行があっても実行する": qsTr("存在无法解析的行时仍执行"),
        "CALLNAMEが空文字列の時にNAMEを代入する": qsTr("CALLNAME 为空时用 NAME 代替"),
        "セーブデータをsavフォルダ内に作成する": qsTr("存档保存到 sav 文件夹"),
        "擬似変数RANDの仕様をeramakerに合わせる": qsTr("RAND 伪变量遵循 eramaker 规格"),
        "DRAWLINEを常に新しい行で行う": qsTr("DRAWLINE 总是另起一行"),
        "関数・属性については大文字小文字を無視しない": qsTr("函数与属性区分大小写"),
        "全角スペースをホワイトスペースに含める": qsTr("全角空格视为空白"),
        "ver1739以前の非ボタン折り返しを再現する": qsTr("重现 ver1739 以前的非按钮折行"),
        "内部で使用する東アジア言語": qsTr("内部使用的东亚语言"),
        "ONEINPUT系命令でマウスによる2文字以上の入力を許可する": qsTr("ONEINPUT 系命令允许鼠标输入 2 个以上字符"),
        "イベント関数のCALLを許可する": qsTr("允许 CALL 事件函数"),
        "SPキャラを使用する": qsTr("使用 SP 角色"),
        "セーブデータをバイナリ形式で保存する": qsTr("以二进制格式保存存档"),
        "ユーザー関数の全ての引数の省略を許可する": qsTr("允许省略用户函数的全部参数"),
        "ユーザー関数の引数に自動的にTOSTRを補完する": qsTr("用户函数参数自动补 TOSTR"),
        "FORM中の三連記号を展開しない": qsTr("不展开 FORM 中的三连符号"),
        "DirectoryLoadMode": qsTr("目录装载顺序（引擎扩展）"),
        "RealRounding": qsTr("浮点结果取整方式（TIMES）"),
        "TIMESの計算をeramakerにあわせる": qsTr("TIMES 计算遵循 eramaker"),
        "キャラクタ変数の引数を補完しない": qsTr("不自动补全角色变量参数"),
        "文字列変数の代入に文字列式を強制する": qsTr("字符串变量赋值必须用字符串表达式"),
        "UPDATECHECKを許可しない": qsTr("禁止使用 UPDATECHECK"),
        "ERD機能を利用する": qsTr("启用 ERD 功能"),
        "VARSIZEの次元指定をERD機能に合わせる": qsTr("VARSIZE 的维度指定遵循 ERD"),
        "ERDで定義した識別子とローカル変数の重複を確認する": qsTr("检查 ERD 标识符与局部变量重名"),
        "行連結の改行コードの置換文字列": qsTr("行连接时换行符的替换字符串"),
        "外部プラグインが有効時に警告を表示する": qsTr("启用外部插件时显示警告"),
        "セーブデータを圧縮して保存する": qsTr("压缩保存存档"),
        "CONFIGファイルの内容を英語で保存する": qsTr("配置文件以英文项名保存"),
        "Emueraの表示言語": qsTr("Emuera 界面语言"),
        "Emueraのアイコンのパス": qsTr("Emuera 图标路径"),
        "表示したテキストをクリップボードにコピーする": qsTr("把显示的文本复制到剪贴板"),
        "テキスト中の<>タグを無視する": qsTr("忽略文本中的 <> 标签"),
        "<>を次の文で置き換える": qsTr("用下列文本替换 <>"),
        "新しい行のみコピーする": qsTr("只复制新行"),
        "画面のリフレッシュ時にクリップボードとバッファを消去する": qsTr("刷新画面时清空剪贴板与缓冲"),
        "左クリックをトリガーにする": qsTr("左键单击作为触发"),
        "ホイールクリックをトリガーにする": qsTr("滚轮单击作为触发"),
        "ダブルクリックをトリガーにする": qsTr("双击作为触发"),
        "WAITをトリガーにする": qsTr("WAIT 作为触发"),
        "INPUTをトリガーにする": qsTr("INPUT 作为触发"),
        "クリップボードに貼り付ける行数": qsTr("复制到剪贴板的行数"),
        "総バッファサイズ": qsTr("缓冲区总大小"),
        "スクロールの行数": qsTr("滚动行数（剪贴板）"),
        "クリップボードの更新間隔(ミリ秒)": qsTr("剪贴板更新间隔（毫秒）"),
        "Rikaichanを使用する": qsTr("启用 Rikaichan"),
        "Rikaichanのファイルパス": qsTr("Rikaichan 词典路径"),
        "ポップアップの背景色": qsTr("弹出框背景色"),
        "ポップアップの文字色": qsTr("弹出框文字色"),
        "翻訳中の語句を強調表示する": qsTr("高亮显示正在翻译的词句"),
        "Ctrl-Zで元に戻す機能を有効にする": qsTr("启用 Ctrl-Z 撤销"),
        "起動時にデバッグウインドウを表示する": qsTr("启动时显示调试窗口"),
        "デバッグウインドウを最前面に表示する": qsTr("调试窗口总是置顶"),
        "デバッグウィンドウ幅": qsTr("调试窗口宽度"),
        "デバッグウィンドウ高さ": qsTr("调试窗口高度"),
        "デバッグウィンドウ位置を指定する": qsTr("指定调试窗口位置"),
        "デバッグウィンドウ位置X": qsTr("调试窗口位置 X"),
        "デバッグウィンドウ位置Y": qsTr("调试窗口位置 Y"),
    })

    function labelFor(key) {
        return configLabels[key] || key;
    }

    contentItem: ScrollView {
        clip: true
        ColumnLayout {
            width: Math.max(0, dlg.width - 36)
            spacing: 6
            Repeater {
                model: dlg.engine.configItems()
                delegate: RowLayout {
                    id: row
                    required property var modelData
                    Layout.fillWidth: true
                    // 显示名见上方 configLabels（qsTr）；原始键名放进悬浮提示，
                    // 方便用户对照配置文件手改；分组目前只有「系统」，不占宽度。
                    Label {
                        text: dlg.labelFor(row.modelData.key)
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        HoverHandler { id: labelHover }
                        ToolTip.visible: labelHover.hovered
                        ToolTip.delay: 400
                        ToolTip.text: row.modelData.key
                    }
                    CheckBox {
                        visible: row.modelData.type === "bool"
                        checked: dlg.engine.configValue(row.modelData.key).toLowerCase() === "true"
                                  || dlg.engine.configValue(row.modelData.key) === "1"
                        onToggled: dlg.engine.setConfigValue(row.modelData.key, checked ? "true" : "false")
                    }
                    SpinBox {
                        visible: row.modelData.type === "int"
                        from: -2147483647; to: 2147483647
                        value: Number(dlg.engine.configValue(row.modelData.key) || 0)
                        onValueModified: dlg.engine.setConfigValue(row.modelData.key, String(value))
                    }
                    ComboBox {
                        visible: row.modelData.type === "enum"
                        model: row.modelData.key === "内部で使用する東アジア言語"
                               ? ["JAPANESE", "KOREAN", "CHINESE_HANS", "CHINESE_HANT"]
                               : ["AUTO", "UTF-8", "UTF-8-BOM", "SHIFT-JIS", "GB18030", "BIG5"]
                        currentIndex: Math.max(0, indexOfValue(dlg.engine.configValue(row.modelData.key)))
                        onActivated: dlg.engine.setConfigValue(row.modelData.key, currentText)
                    }
                    ComboBox {
                        objectName: "realRoundingCombo"
                        visible: row.modelData.type === "rounding"
                        textRole: "text"
                        valueRole: "value"
                        model: [
                            { text: qsTr("四舍五入"), value: "round" },
                            { text: qsTr("向下取整"), value: "floor" },
                            { text: qsTr("向上取整"), value: "ceil" }
                        ]
                        currentIndex: Math.max(0, indexOfValue(dlg.engine.configValue(row.modelData.key)))
                        onActivated: dlg.engine.setConfigValue(row.modelData.key, currentValue)
                    }
                    ComboBox {
                        objectName: row.modelData.type === "directoryLoadMode" ? "directoryLoadModeCombo" : ""
                        visible: row.modelData.type === "directoryLoadMode"
                        textRole: "text"
                        valueRole: "value"
                        model: [
                            { text: qsTr("深层优先"), value: "DeepFirst" },
                            { text: qsTr("浅层优先"), value: "ShallowFirst" },
                            { text: qsTr("遵循子目录开关"), value: "Configured" }
                        ]
                        // configItems() 已提供规范化的值，不依赖 ComboBox 模型的初始化顺序。
                        currentIndex: row.modelData.value === "ShallowFirst" ? 1
                                      : row.modelData.value === "Configured" ? 2 : 0
                        onActivated: dlg.engine.setConfigValue(row.modelData.key, currentValue)
                    }
                    Loader {
                        active: row.modelData.type === "font"
                        visible: active
                        Layout.preferredWidth: 230
                        sourceComponent: FontFamilyComboBox { gui: dlg.gui }
                    }
                    TextField {
                        visible: row.modelData.type === "string"
                        text: dlg.engine.configValue(row.modelData.key)
                        Layout.preferredWidth: 230
                        onEditingFinished: dlg.engine.setConfigValue(row.modelData.key, text)
                    }
                }
            }
        }
    }
    onAccepted: dlg.engine.saveConfigFiles()
}