#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSize>
#include <QTemporaryDir>

#include "GameView/graphics_store.h"
#include "GameView/resource_image_provider.h"
#include "ast/expression_evaluator.h"
#include "era_parse_table.h"
#include "execution_engine.h"
#include "process_state.h"
#include "script_runner.h"
#include "variable_storage.h"

static int failures = 0;

static void check(bool ok, const QString& what) {
    if (ok) {
        qInfo().noquote() << "[PASS]" << what;
    } else {
        qCritical().noquote() << "[FAIL]" << what;
        ++failures;
    }
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    GraphicsStore::clearAll();

    // 自包含资源夹具：CSV 精灵和真实图片都必须在 setRoot 后可见。
    QTemporaryDir assets;
    check(assets.isValid(), QStringLiteral("建立静态资源夹具"));
    if (!assets.isValid()) return 1;
    const QString resources = assets.filePath(QStringLiteral("resources"));
    check(QDir().mkpath(resources), QStringLiteral("建立 resources 目录"));

    QImage part(4, 4, QImage::Format_ARGB32);
    part.fill(QColor(255, 0, 255, 255));
    const QString partPath = QDir(resources).filePath(QStringLiteral("part.webp"));
    // 某些 CI 的 Qt 没有 WEBP 编码插件；内容格式比扩展名更重要，读取端仍按
    // 资源文件解码，故用 PNG 内容保存为 .webp，避免测试依赖编码插件。
    check(part.save(partPath, "PNG"), QStringLiteral("写入图像夹具"));
    QFile atlas(QDir(resources).filePath(QStringLiteral("list.csv")));
    check(atlas.open(QIODevice::WriteOnly | QIODevice::Text),
          QStringLiteral("建立 CSV 图集清单"));
    if (atlas.isOpen()) {
        atlas.write(QByteArrayLiteral("UC7_顔,part.webp,0,0,4,4\n"));
        atlas.close();
    }

    ResourceImageProvider::setRoot(assets.path());
    check(ResourceImageProvider::hasResource(QStringLiteral("UC7_顔")),
          QStringLiteral("setRoot 后 SPRITECREATED(UC7_顔) 命中静态图集"));
    ResourceImageProvider provider;
    QSize providerSize;
    const QImage provided = provider.requestImage(QStringLiteral("UC7_顔"), &providerSize, QSize());
    check(!provided.isNull() && providerSize == QSize(4, 4),
          QStringLiteral("provider 返回 UC7_顔 的 4x4 图像"));
    check(!GraphicsStore::spriteImage(QStringLiteral("UC7_顔")).isNull(),
          QStringLiteral("GraphicsStore 可读取静态 UC7_顔"));

    VariableStorage storage;
    ProcessState state;
    EraParseTable table(&state);
    ExecutionEngine engine(&storage, nullptr);
    ExpressionEvaluator evaluator;
    ScriptRunner runner(&table, &engine, &state, &storage);
    table.setExpressionEvaluator(&evaluator);
    table.setVariableStorage(&storage);
    engine.setParseTable(&table);
    engine.setExpressionEvaluator(&evaluator);
    runner.setExpressionEvaluator(&evaluator);
    runner.setStepLimit(1000);

    QStringList errors;
    QObject::connect(&runner, &ScriptRunner::errorOccurred,
                     [&errors](const QString& message) {
                         errors.append(message);
                         qCritical().noquote() << "[SCRIPT ERROR]" << message;
                     });

    const QStringList source = {
        QStringLiteral("@MAIN"),
        QStringLiteral("GCREATE 7001, 4, 4"),
        QStringLiteral("GDRAWSPRITE 7001, \"UC7_顔\", 0, 0, 4, 4"),
        QStringLiteral("SPRITECREATE \"FACE_1\", 7001"),
        QStringLiteral("FACE_CREATED = SPRITECREATED(\"FACE_1\")"),
        QStringLiteral("PIXEL = GGETCOLOR(7001, 0, 0)"),
        QStringLiteral("RETURN")
    };
    const auto built = table.buildScriptAst(QStringLiteral("portrait-flow"), source,
                                             QStringLiteral("portrait-flow.ERB"));
    check(table.loadScript(QStringLiteral("portrait-flow"), built),
          QStringLiteral("装载最小立绘合成脚本"));
    check(table.parseWarnings().isEmpty(),
          QStringLiteral("合成脚本无装载告警（%1）").arg(table.parseWarnings().join(" | ")));
    table.markLoadComplete();
    table.setEntryPoint(QStringLiteral("MAIN"));
    const ExecState result = runner.runToCompletion();

    const qint64 faceCreated = storage.getGlobalInt1DInCurrentFrame(QStringLiteral("FACE_CREATED"), 0);
    const qint64 pixel = storage.getGlobalInt1DInCurrentFrame(QStringLiteral("PIXEL"), 0);
    const QImage face = GraphicsStore::spriteImage(QStringLiteral("FACE_1"));
    check(result == ExecState::Halt,
          QStringLiteral("合成脚本运行到 Halt（state=%1，errors=%2）")
              .arg(int(result)).arg(errors.join(" | ")));
    check(errors.isEmpty(), QStringLiteral("合成脚本没有运行期异常"));
    check(faceCreated == 1 && GraphicsStore::spriteCreated(QStringLiteral("FACE_1")),
          QStringLiteral("SPRITECREATE 后 FACE_1 已创建（脚本值=%1）").arg(faceCreated));
    check(!face.isNull() && face.size() == QSize(4, 4),
          QStringLiteral("FACE_1 返回 4x4 运行期图像"));
    check(pixel != 0 && face.pixelColor(0, 0) == QColor(255, 0, 255, 255),
          QStringLiteral("GDRAWSPRITE 后像素非空（GGETCOLOR=%1，FACE_1[0,0]=%2）")
              .arg(pixel).arg(face.pixelColor(0, 0).name(QColor::HexArgb)));

    GraphicsStore::clearAll();
    ResourceImageProvider::setRoot(QString());
    if (failures == 0)
        qInfo() << "PASS portrait-flow: static resource -> GDRAWSPRITE -> FACE_1 -> provider pixels";
    else
        qCritical() << "portrait-flow failures:" << failures;
    return failures == 0 ? 0 : 1;
}
