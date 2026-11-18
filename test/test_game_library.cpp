#include "game_library.h"
#include "GameData/game_paths.h"
#include "GameData/file_system_io.h"
#include "Content/csv_loader.h"
#include "Content/csv_text_table.h"
#include "GameView/audio_pipeline_pool.h"
#include "GameView/resource_image_provider.h"
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QImage>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QtTest>

class GameLibraryTest : public QObject {
    Q_OBJECT
private slots:
    void pathsAndLocalStorage() {
        const QString uri = "content://provider/tree/primary%3Aera%20games/document/opaque%3A42";
        QCOMPARE(GamePaths::normalize(uri), uri);
        FileSystem fs;
        fs.setRootDir(uri);
        QCOMPARE(fs.normalizePath(uri), uri);
        QVERIFY(fs.getDirectoryPath(uri).isEmpty());
        QVERIFY(GamePaths::join(uri, "../outside").isEmpty());
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QCOMPARE(GamePaths::normalize(QUrl::fromLocalFile(temp.path()).toString()), temp.path());
        QCOMPARE(GamePaths::storageRoot(temp.path()), temp.path());
        const QString local = GamePaths::storageRoot(uri);
        QVERIFY(!GamePaths::isContent(local));
        QVERIFY(QFileInfo(local + "/sav").isDir());
        QCOMPARE(GamePaths::storageRoot(uri), local);
        QVERIFY(GamePaths::storageRoot(uri + "-other") != local);
        QVERIFY(QDir(local).entryList(QDir::Files).isEmpty());
    }
    void resourcesRemainInGame() {
        QTemporaryDir temp;
        QDir root(temp.path());
        QVERIFY(root.mkpath("resources/nested"));
        QVERIFY(root.mkpath("sound"));
        QImage image(7, 9, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(root.filePath("resources/nested/picture.png")));
        QFile atlas(root.filePath("resources/nested/atlas.csv"));
        QVERIFY(atlas.open(QIODevice::WriteOnly));
        atlas.write("sprite,picture.png\n");
        atlas.close();
        ResourceImageProvider::setRoot(temp.path());
        QVERIFY(ResourceImageProvider::hasResource("sprite"));
        QFile audio(root.filePath("sound/music.ogg"));
        QVERIFY(audio.open(QIODevice::WriteOnly));
        audio.write("test");
        audio.close();
        AudioPipelinePool pool;
        pool.setSoundDirectory(temp.path());
        QCOMPARE(pool.resolveSource("music"), root.filePath("sound/music.ogg"));
    }
    // The picker hands the engine a SAF tree whose document IDs are opaque.
    // CSV files and resource images must come from the pre-scanned snapshot;
    // appending "CSV/Item.csv" to the tree URI yields a document a provider
    // cannot open, so every assertion below is a URI the provider itself gave.
    void safTreeResolvesCsvAndImages() {
        const QString rootUri = QStringLiteral("content://provider/tree/primary%3Aera%20games");
        const QString csvUri = QStringLiteral("content://provider/tree/primary%3Aera%20games/document/opaque%3Acsv-17");
        const QString erbUri = QStringLiteral("content://provider/tree/primary%3Aera%20games/document/opaque%3Aerb-23");
        const QString resourcesUri = QStringLiteral("content://provider/tree/primary%3Aera%20games/document/opaque%3Ares-31");
        const QString itemUri = QStringLiteral("content://provider/document/unrelated%3A456");
        const QString mainUri = QStringLiteral("content://provider/document/unrelated%3A457");
        const QString listUri = QStringLiteral("content://provider/document/unrelated%3A458");
        const QString atlasUri = QStringLiteral("content://provider/document/unrelated%3A459");

        DirNode root;
        root.path = rootUri;
        DirNode csv;
        csv.name = QStringLiteral("CSV");
        csv.path = csvUri;
        csv.files.append(DirEntry{QStringLiteral("Item.CSV"), itemUri});
        DirNode erb;
        erb.name = QStringLiteral("ERB");
        erb.path = erbUri;
        erb.files.append(DirEntry{QStringLiteral("main.ERB"), mainUri});
        DirNode resources;
        resources.name = QStringLiteral("Resources");
        resources.path = resourcesUri;
        resources.files.append(DirEntry{QStringLiteral("list.csv"), listUri});
        resources.files.append(DirEntry{QStringLiteral("atlas.png"), atlasUri});
        root.subdirs = {csv, erb, resources};

        FileSystem fs;
        fs.setRootTree(root);
        QCOMPARE(fs.getRootDir(), rootUri);
        // CSV: the library's CSV/ERB check and every table lookup go through here.
        QCOMPARE(fs.resolvePath(QStringLiteral("csv/item.csv")), itemUri);
        QCOMPARE(fs.resolveRelativePath(csvUri, QStringLiteral("ITEM.CSV")), itemUri);
        QCOMPARE(fs.listFilesFromTreePath(csvUri, {QStringLiteral(".csv")}, false),
                 QStringList{itemUri});
        QVERIFY(!itemUri.startsWith(rootUri + QLatin1Char('/')));
        // Images: the atlas CSV is discovered under the provider's own spelling,
        // and its source picture resolves beside it, again to a provider document.
        QCOMPARE(fs.resolvePath(QStringLiteral("resources/list.csv")), listUri);
        QCOMPARE(fs.listFilesFromTreePath(resourcesUri, {QStringLiteral(".csv")}, true),
                 QStringList{listUri});
        QCOMPARE(fs.resolveRelativePath(resourcesUri, QStringLiteral("ATLAS.PNG")), atlasUri);
        QCOMPARE(fs.resolveFromTree(QStringLiteral("ERB/main.erb")), mainUri);
        // A document the provider never returned is not openable by guessing.
        QVERIFY(fs.resolvePath(QStringLiteral("content://provider/document/not-in-snapshot")).isEmpty());
        QVERIFY(fs.resolvePath(QStringLiteral("resources/missing.png")).isEmpty());
    }
    // A game accepted by the library must serve its image atlas and CSV tables
    // from that root: atlas rows come from <root>/Resources/*.csv, image sources
    // resolve relative to the atlas CSV, and CSV bytes are decoded exactly once.
    void selectedGameImagesAndCsvLoad() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        const QString game = root.filePath(QStringLiteral("library/game"));
        QVERIFY(QDir().mkpath(game + QStringLiteral("/CSV")));
        QVERIFY(QDir().mkpath(game + QStringLiteral("/ERB")));
        QVERIFY(QDir().mkpath(game + QStringLiteral("/Resources/nested")));

        const auto writeFile = [](const QString& path, const QByteArray& bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        // Rect sprite with offset columns (7/8), whole-image sprite, duplicate name.
        QVERIFY(writeFile(game + QStringLiteral("/Resources/nested/list.csv"),
                          QStringLiteral("; sprite sheet\r\n"
                                         "SPRITE,atlas.png,2,1,4,3,7,9\r\n"
                                         "WHOLE,atlas.png\r\n"
                                         "SPRITE,atlas.png,0,0,9,9\r\n").toUtf8()));
        // BOM + comment + CRLF: the shapes a Windows-authored game ships.
        QVERIFY(writeFile(game + QStringLiteral("/CSV/Item.csv"),
                          QByteArrayLiteral("\xEF\xBB\xBF")
                              + QStringLiteral("; item table\r\n1,ポーション,10\r\n2,エリクサー,20\r\n").toUtf8()));
        QVERIFY(writeFile(game + QStringLiteral("/ERB/main.ERB"),
                          QByteArrayLiteral("@SYSTEM_TITLE\r\nRETURN\r\n")));

        QImage atlas(20, 10, QImage::Format_RGB32);
        atlas.fill(Qt::red);
        for (int y = 0; y < atlas.height(); ++y)
            for (int x = 10; x < atlas.width(); ++x) atlas.setPixel(x, y, qRgb(0, 0, 255));
        QVERIFY(atlas.save(game + QStringLiteral("/Resources/nested/atlas.png")));
        QImage loose(3, 2, QImage::Format_RGB32);
        loose.fill(Qt::green);
        QVERIFY(loose.save(game + QStringLiteral("/Resources/loose.png")));

        QCoreApplication::setOrganizationName(QStringLiteral("emuera-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("game-library"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           temp.path() + QStringLiteral("/settings"));
        QSettings(QStringLiteral("yigekuyou"), QStringLiteral("eraemu")).clear();
        GameLibrary library;
        library.setScanRoot(root.filePath(QStringLiteral("library")));
        QTRY_VERIFY(!library.busy());
        QCOMPARE(library.games().size(), 1);
        QSignalSpy ready(&library, &GameLibrary::gameReady);
        library.selectGame(game);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(ready.first().first().toString(), game);   // the root the engine receives

        FileSystem fs;
        fs.setRootDir(game);
        // ---- CSV: resolved through the tree, sniffed, decoded once, then parsed
        const QString itemPath = fs.resolvePath(QStringLiteral("csv/item.csv"));
        QCOMPARE(itemPath, game + QStringLiteral("/CSV/Item.csv"));
        CsvTextTable texts;
        bool ok = false;
        const QString itemCsv = texts.get(itemPath, &ok);
        QVERIFY(ok);
        QVERIFY(itemCsv.contains(QStringLiteral("ポーション")));
        QCOMPARE(texts.readCount(), 1);
        QCOMPARE(texts.get(itemPath), itemCsv);   // second consumer shares the bytes
        QCOMPARE(texts.readCount(), 1);
        CsvLoader loader;
        loader.loadContent(QStringLiteral("Item.CSV"), itemCsv);
        QCOMPARE(loader.getRowCount(QStringLiteral("Item")), 2);
        QCOMPARE(loader.getString(QStringLiteral("item"), 0, 1), QStringLiteral("ポーション"));
        QCOMPARE(loader.getValue(QStringLiteral("ITEM"), 1, 2).toInt(), 20);

        // ---- Images: atlas parsed from <root>/Resources/nested/list.csv via the tree
        ResourceImageProvider::setFileSystem(&fs);
        ResourceImageProvider::setRoot(game);
        QCOMPARE(ResourceImageProvider::root(), game);
        QCOMPARE(ResourceImageProvider::staticSpriteCount(), 2);   // duplicate name dropped
        QVERIFY(ResourceImageProvider::hasStaticSprite(QStringLiteral("sprite")));
        QVERIFY(!ResourceImageProvider::hasStaticSprite(QStringLiteral("loose")));   // bare file, not a CSV sprite
        QVERIFY(ResourceImageProvider::hasResource(QStringLiteral("loose")));
        QVERIFY(ResourceImageProvider::hasResource(QStringLiteral("nested/atlas")));
        int width = 0;
        int height = 0;
        QVERIFY(ResourceImageProvider::intrinsicSize(QStringLiteral("sprite"), width, height));
        QCOMPARE(width, 4);
        QCOMPARE(height, 3);
        QVERIFY(ResourceImageProvider::intrinsicSize(QStringLiteral("whole"), width, height));
        QCOMPARE(width, 20);
        QCOMPARE(height, 10);
        int offsetX = -1;
        int offsetY = -1;
        QVERIFY(ResourceImageProvider::spriteOffset(QStringLiteral("sprite"), offsetX, offsetY));
        QCOMPARE(offsetX, 7);
        QCOMPARE(offsetY, 9);
        QVERIFY(ResourceImageProvider::spriteOffset(QStringLiteral("whole"), offsetX, offsetY));
        QCOMPARE(offsetX, 0);   // two-column rows carry no offset
        QCOMPARE(offsetY, 0);

        ResourceImageProvider provider;
        QSize size;
        const QImage sprite = provider.requestImage(QStringLiteral("sprite"), &size, QSize());
        QCOMPARE(size, QSize(4, 3));
        QCOMPARE(sprite.pixelColor(0, 0), QColor(Qt::red));
        const QImage whole = provider.requestImage(QStringLiteral("whole"), &size, QSize());
        QCOMPARE(size, QSize(20, 10));
        QCOMPARE(whole.pixelColor(1, 5), QColor(Qt::red));
        QCOMPARE(whole.pixelColor(15, 5), QColor(Qt::blue));
        QCOMPARE(provider.requestImage(QStringLiteral("loose"), &size, QSize()).size(), QSize(3, 2));
        QVERIFY(provider.requestImage(QStringLiteral("missing"), &size, QSize()).isNull());

        // QUIT/closeGame() drops the game root; the pinned last screen survives.
        QVERIFY(ResourceImageProvider::pinImage(QStringLiteral("sprite")));
        ResourceImageProvider::setRoot(QString());
        QCOMPARE(ResourceImageProvider::staticSpriteCount(), 0);
        QCOMPARE(provider.requestImage(QStringLiteral("sprite"), &size, QSize()).size(), QSize(4, 3));
        ResourceImageProvider::clearPinnedImages();
        QVERIFY(provider.requestImage(QStringLiteral("sprite"), &size, QSize()).isNull());
        ResourceImageProvider::setFileSystem(nullptr);
    }
    void qmlElementMetadata() {
        QQmlEngine engine;
        // Test instance registration independently; app module registration is
        // generated by qt_add_qml_module and checked by qmllint/build.
        qmlRegisterType<GameLibrary>("Emuera.Library.Test", 1, 0, "GameLibrary");
        QQmlComponent component(&engine);
        component.setData("import Emuera.Library.Test 1.0; GameLibrary {}", QUrl());
        QScopedPointer<QObject> instance(component.create());
        QVERIFY2(instance, qPrintable(component.errorString()));
        QVERIFY(instance->metaObject()->indexOfProperty("scanRoot") >= 0);
    }
    void libraryIsBoundedAndPersistent() {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QCoreApplication::setOrganizationName("emuera-tests");
        QCoreApplication::setApplicationName("game-library");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
        QSettings(QStringLiteral("yigekuyou"), QStringLiteral("eraemu")).clear();
        QDir root(temp.path());
        QVERIFY(root.mkpath("library/valid/csv"));
        QVERIFY(root.mkpath("library/valid/ErB"));
        QVERIFY(root.mkpath("library/incomplete/CSV"));
        QVERIFY(root.mkpath("outside/CSV"));
        QVERIFY(root.mkpath("outside/ERB"));
        GameLibrary library;
        library.setScanRoot(QUrl::fromLocalFile(root.filePath("library")).toString());
        QTRY_VERIFY(!library.busy());
        QCOMPARE(library.games().size(), 1);
        QCOMPARE(library.games().first().toMap().value("name").toString(), QString("valid"));
        const QString valid = root.filePath("library/valid");
        QCOMPARE(library.prepareGame(valid), valid);
        QVERIFY(library.prepareGame(root.filePath("outside")).isEmpty());
        QVERIFY(!library.error().isEmpty());
        GameLibrary restored;
        QCOMPARE(restored.scanRoot(), library.scanRoot());
        QVERIFY(restored.games().isEmpty()); // Constructor must not scan saved roots.
        QVERIFY(!restored.busy());
        restored.refresh();
        restored.refresh(); // Duplicate requests coalesce.
        QTRY_VERIFY(!restored.busy());
        QCOMPARE(restored.games().size(), 1);
        const QString oldRoot = library.scanRoot();
        library.setScanRoot(root.filePath("missing"));
        QCOMPARE(library.scanRoot(), oldRoot);
        QVERIFY(!library.error().isEmpty());
        QSignalSpy ready(&restored, &GameLibrary::gameReady);
        restored.selectGame(valid);
        QTRY_COMPARE(ready.size(), 1);
        QCOMPARE(ready.first().first().toString(), valid);
        QVERIFY(!restored.busy());
        QVERIFY(QDir(valid).removeRecursively());
        restored.refresh();
        QTRY_VERIFY(!restored.busy());
        QVERIFY(restored.games().isEmpty());
    }
};
int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    GameLibraryTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_game_library.moc"
