#include "editor_window.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("erbblocks"));
    QCoreApplication::setApplicationVersion(QStringLiteral("1.0"));
    QCoreApplication::setOrganizationName(QStringLiteral("Emuera"));
    QApplication::setApplicationDisplayName(QStringLiteral("ERB 积木编辑器"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("使用可视化积木编写和导出 ERB 函数库。"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("project"), QStringLiteral("要打开的 .erbblocks 项目"), QStringLiteral("[project]"));
    parser.process(app);
    const QStringList files = parser.positionalArguments();
    if (files.size() > 1) parser.showHelp(1);

    ErbBlocks::EditorWindow window;
    window.show();
    if (!files.isEmpty()) {
        const QString path = files.first();
        QTimer::singleShot(0, &window, [&window, path] { window.loadFile(path); });
    }
    return app.exec();
}
