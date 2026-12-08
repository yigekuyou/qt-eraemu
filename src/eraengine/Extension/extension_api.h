/*
 * emuera —— Public extension API
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <functional>
#include <optional>
#include <utility>

#include "Extension/ast_token.h"

namespace SkAudio { enum class Command; }

namespace emuera::extension {

struct Argument {
    QString raw;
    QVariant value;
    QString referenceName;
    bool omitted = false;
    bool stringLiteral = false;
    std::function<QVariant()> evaluate;
    std::function<QList<float>()> readColorMatrix;
    std::function<bool(const QVariant&)> assign;
};

struct Call {
    QString name;
    QString source;
    QString location;
    QList<Argument> arguments;
    std::optional<CompoundHead> head; // Present for registered compound expressions and statements.
};

struct SaveRecord {
    quint8 tag = 0;
    QString key;
    QList<QPair<QString, QString>> pairs;
    QStringList strings;
};

// Coordinates use the console's unscaled pixels, with y relative to the
// viewport bottom (or to the current line for SETIMAGELAYERL).
struct ImageLayer {
    QString sprite;
    qint64 depth = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int opacity = 255;
    QList<float> colorMatrix; // Four RGBA output rows, five coefficients each.
    bool followScroll = false;
    bool lineRelative = false;
};

struct Runtime {
    struct Save {
        std::function<QList<SaveRecord>(quint8, const QStringList&)> capture;
        std::function<bool(quint8, const SaveRecord&)> validate;
        std::function<bool(quint8, const SaveRecord&)> restore;
        std::function<void(quint8, const QStringList&)> clear;
    } save;

    std::function<QVariant(const Argument&)> evaluate;
    std::function<QVariant(const QString&, QString&)> evaluateExpression;
    std::function<int()> variadicArgumentCount;
    std::function<bool(const Argument&, const QVariant&)> assign;
    std::function<void(const QVariant&, bool stringResult)> setResult;
    std::function<void(int, const QVariant&, bool stringResult)> setResultAt;

    struct Variables {
        std::function<int(const QString&)> arrayCapacity;
        std::function<qint64(const QString&, int)> readInt;
        std::function<void(const QString&, int, qint64)> writeInt;
        std::function<double(const QString&, int)> readFloat;
        std::function<void(const QString&, int, double)> writeFloat;
        std::function<QString(const QString&, int)> readString;
        std::function<void(const QString&, int, const QString&)> writeString;
    } variables;

    struct Map {
        std::function<bool(const QString&)> create;
        std::function<bool(const QString&)> exists;
        std::function<void(const QString&)> release;
        std::function<bool(const QString&, const QString&, const QString&)> set;
        std::function<int(const QString&, const QString&)> has;
        std::function<int(const QString&, const QString&)> remove;
        std::function<int(const QString&)> clear;
        std::function<int(const QString&)> size;
        std::function<QString(const QString&, const QString&)> get;
        std::function<QString(const QString&)> toXml;
        std::function<bool(const QString&, const QString&)> fromXml;
        std::function<QStringList(const QString&)> keys;
    } map;

    struct Xml {
        std::function<bool(const QString&, const QString&)> document;
        std::function<bool(const QString&)> exists;
        std::function<bool(const QString&)> release;
        std::function<QString(const QString&)> toString;
    } xml;

    struct DataTable {
        std::function<bool(const QString&)> create;
        std::function<bool(const QString&)> exists;
        std::function<void(const QString&)> release;
        std::function<int(const QString&)> clear;
        std::function<int(const QString&, bool)> setCase;
        std::function<int(const QString&)> columnCount;
        std::function<int(const QString&)> rowCount;
    } dataTable;

    std::function<int(const QString&)> variableFlags;
    std::function<bool(const QString&)> isFloatVariable;

    std::function<QString()> saveDirectory;
    std::function<int(const QString&, bool)> functionExists;
    std::function<QString()> currentFunction;
    std::function<QString(int)> displayLine;
    std::function<int(const QString&, const QString&)> csvNoByName;
    std::function<QStringList()> functionNames;
    std::function<QStringList()> variableNames;
    std::function<QStringList()> macroNames;
    std::function<QString()> executableDirectory;
    std::function<QString(const QString&)> resolveScriptPath;
    std::function<std::optional<QStringList>(const QString&, const QString&, bool)> enumerateFiles;
    std::function<int()> fontSize;

    std::function<QString()> textBox;
    std::function<void(const QString&)> setTextBox;
    std::function<void(qint64, bool, bool, bool)> setFlowInput;
    std::function<void(bool, const QString&)> setFlowInputString;
    std::function<QString(const QString&)> gameBaseValue;
    std::function<bool()> forbidUpdateCheck;

    std::function<void(bool, quint32)> setConsoleArgb;
    std::function<quint32(bool)> consoleArgb;

    std::function<void(const QString&)> runtimeError;
    std::function<void(const QString&)> unsupportedInstruction;

    struct Rendering {
        std::function<void(bool)> setBitmapCacheEnabled;
        std::function<bool()> bitmapCacheEnabled;
        std::function<void(const QColor&)> setTextBackground;
        std::function<void()> clearTextBackground;
        std::function<void(int)> setTextDrawingMode;
        std::function<int()> textDrawingMode;
        std::function<void(int, int, int)> setSkiaQuality;
        std::function<int(int)> skiaQuality;
        std::function<void(bool)> setStrictFontFallback;
        std::function<bool()> strictFontFallback;
        std::function<void(const ImageLayer&)> addImageLayer;
        std::function<void(std::optional<qint64>)> clearImageLayers;
        std::function<bool(qint64)> hasImageLayer;
        std::function<qint64(qint64)> lineY;
    } rendering;

    struct Sql {
        std::function<bool(const QString&, const QString&)> connect;
        std::function<bool(const QString&, const QString&)> openFileConnection;
        std::function<bool(const QString&)> disconnect;
        std::function<void()> closeAll;
        std::function<qint64(const QString&, const QString&)> executeNonQuery;
        std::function<int(const QString&, const QString&)> executeReader;
        std::function<QVariant(const QString&, const QString&)> executeScalar;
        std::function<qint64(const QString&, const QString&, const QList<QVariant>&)> executeParamNonQuery;
        std::function<int(const QString&, const QString&, const QList<QVariant>&)> executeParamReader;
        std::function<QVariant(const QString&, const QString&, const QList<QVariant>&)> executeParamScalar;
        std::function<bool(const QString&, const QString&, const QString&)> importMapXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&)> importDataTableXml;
        std::function<bool(const QString&, const QString&, const QString&)> exportMapXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&)> exportDataTableXml;
        std::function<bool(const QString&, const QString&, const QString&, const QString&, const QString&)> importXmlCustom;
        std::function<bool(int)> readerRead;
        std::function<bool(int, int)> readerIsNull;
        std::function<QVariant(int, int)> readerValue;
        std::function<bool(int)> readerClose;
        std::function<QString()> lastError;
    } sql;

    struct Audio {
        quint32 soundPipelines = 0;
        std::function<void(const QString&)> playBgm;
        std::function<void(const QString&, int)> playSound;
        std::function<void()> stopBgm;
        std::function<void()> stopSounds;
        std::function<void(int)> setBgmVolume;
        std::function<void(int)> setSoundVolume;
        std::function<bool(const QString&)> sourceExists;
        std::function<int(int, int, int, bool)> controlSound;
        std::function<int(int, int, bool)> controlBgm;
        std::function<qint64(int, int)> channelInfo;
        std::function<int(int)> isPlayingSound;
        std::function<int()> isPlayingBgm;
        std::function<qint64(SkAudio::Command, const QList<QVariant>&)> skCommand;
    } audio;

    std::function<QString()> consoleFontName; // Configured console font, with host fallback.
    std::function<int()> animeTimer;
    std::function<void(const QString&)> sequenceInput;

    struct Graphics {
        std::function<bool(int id, int x, int y)> polygonPointAdd;
        std::function<bool(int id)> polygonPointClear;
        std::function<bool(int id, bool fill)> drawPolygon;
        std::function<bool(const QString& name, const QString& path, bool currentDirectoryRelative,
                           qint64 x, qint64 y, qint64 width, qint64 height)> spriteCreateFromFile;
    } graphics;

    // Available during an expression callback, including command-style calls.
    // Synchronously invokes a script method using this call's original argument
    // nodes starting at firstArgument. Only a missing method returns nullopt.
    std::function<std::optional<QVariant>(const QString& name, ValueType expectedReturn,
                                          qsizetype firstArgument)> invokeUserMethod;
    std::function<void(bool enabled)> setInputMacroEnabled;
};

enum class ResultTypePolicy : quint8 {
    Fixed,
    NumericPromotion,
};

struct ArgumentShape {
    QString defaultPattern; // A trailing '~' defers evaluation from that position onward.
    QString maxArityPattern;
};

struct SaveCodec {
    quint8 tag = 0;
    QString family;
    std::function<bool(Runtime&, const SaveRecord&)> validate;
    std::function<bool(Runtime&, const SaveRecord&)> restore;
    std::function<QList<SaveRecord>(Runtime&, const QStringList&)> capture;
    std::function<void(Runtime&, const QStringList&)> clear;
};

class Registrar {
public:
    using Statement = std::function<bool(const Call&, Runtime&)>;
    using Expression = std::function<bool(const Call&, Runtime&, QVariant&)>;

    virtual ~Registrar() = default;
    virtual void registerStatement(const QString& name, Statement implementation) = 0;
    virtual void registerExpression(const QString& name, ValueType result,
                                    int minArgs, int maxArgs,
                                    Expression implementation,
                                    ArgumentShape shape = {},
                                    ResultTypePolicy resultPolicy = ResultTypePolicy::Fixed) = 0;
    virtual void registerStub(const QString& name) = 0;
    virtual void registerOpaque(const QString& name) = 0;
    virtual void registerSaveCodec(SaveCodec codec) = 0;
    virtual bool registerCompoundStatement(CompoundHead head, Statement implementation) = 0;
    virtual bool registerCompoundStub(CompoundHead head) = 0;
    // Register one exact spelling for both expression and statement calls.
    virtual bool registerCompoundExpression(CompoundHead head, ValueType result,
                                            int minArgs, int maxArgs, Expression implementation,
                                            ArgumentShape shape = {},
                                            ResultTypePolicy resultPolicy = ResultTypePolicy::Fixed) = 0;
    // Enable an engine-handled compound spelling without installing a callback or stub.
    bool registerEngineCompound(CompoundHead head) {
        return registerCompoundStatement(std::move(head), {});
    }
};

using InstallFunction = void (*)(Registrar&, Runtime&);
inline constexpr int kApiVersion = 6;

} // namespace emuera::extension
