/*
 * emuera —— Public extension API
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <functional>
#include <optional>

namespace emuera::extension {

// Values exposed at the extension boundary.  The implementation may keep an
// internal AST node behind these callbacks, but that node never crosses this
// header boundary.
struct Argument {
    QString raw;
    QVariant value;
    QString referenceName;
    bool omitted = false;
    bool stringLiteral = false;
    // Lazy evaluation is needed by statement extensions whose arguments are
    // parsed as source text.  Assignment is present only for a writable
    // variable reference.
    std::function<QVariant()> evaluate;
    std::function<bool(const QVariant&)> assign;
};

struct Call {
    QString name;
    QString source;
    QString location;
    QList<Argument> arguments;
};

// Host services deliberately use values and callbacks.  No AST, storage,
// save-container, QWidget, or engine implementation type is part of this ABI.
struct Runtime {
    std::function<QVariant(const Argument&)> evaluate;
    std::function<bool(const Argument&, const QVariant&)> assign;
    std::function<void(const QVariant&, bool stringResult)> setResult;

    std::function<QString()> saveDirectory;
    std::function<int(const QString&, bool)> functionExists;
    std::function<QString()> currentFunction;
    std::function<QString(int)> displayLine;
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

    struct Audio {
        quint32 soundPipelines = 0;
        std::function<void(const QString&)> playBgm;
        std::function<void(const QString&, int)> playSound;
        std::function<void()> stopBgm;
        std::function<void()> stopSounds;
        std::function<void(int)> setBgmVolume;
        std::function<void(int)> setSoundVolume;
        std::function<bool(const QString&)> sourceExists;
    } audio;
};

enum class ValueType : quint8 {
    Unknown,
    Int,
    Str,
};

struct ArgumentShape {
    QString defaultPattern;
    QString maxArityPattern;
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
                                    ArgumentShape shape = {}) = 0;
    virtual void registerStub(const QString& name) = 0;
};

// Portable save payload.  A codec can use one of the three payload forms
// without exposing EraBinaryData or VariableStorage to extension code.
struct SaveRecord {
    quint8 tag = 0;
    QString key;
    QList<QPair<QString, QString>> pairs;
    QStringList strings;
};

struct SaveCodec {
    quint8 tag = 0;
    std::function<bool(const SaveRecord&)> validate;
    std::function<bool(const SaveRecord&)> restore;
    std::function<QList<SaveRecord>()> capture;
    std::function<void()> clear;
};

using InstallFunction = void (*)(Registrar&, Runtime&);
inline constexpr int kApiVersion = 1;

} // namespace emuera::extension
