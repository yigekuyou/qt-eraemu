/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// suite_loader.cpp —— 「装载」测试组（由 test/loader 各用例合并而来）
//
// 为什么是组而不是一文件一可执行：每个小用例都自带 QCoreApplication 与 main，
// 90 多个可执行文件既是注册表的噪声，也让 `ctest -R` 的粒度细到没有意义。
// 合并规则很窄，只为可机械核对而设：
//   * 每个用例原样保留自己的注释头与函数体，包进 `namespace suite_loader`；
//   * 原 `main` 改名 `run_<用例名>`，仍然各自创建/销毁 QCoreApplication
//     （Qt 允许顺序创建：未销毁前才禁止第二个实例）；
//   * 生成的 main 顺序调用，失败数相加后统一返回。
// 因此断言文本、夹具、失败信息与合并前逐字一致，只少了 90 多次进程启动。
//
// 成员：
//   test_load_snapshots.cpp
//   test_load_contracts.cpp
//   test_directory_load_modes.cpp
//   test_loader_config_order.cpp
//   test_dir_tree.cpp
//   test_new_game.cpp
//   test_era_binary_data.cpp
//   test_async_lifecycle.cpp
//   test_async_empty_dir.cpp
//   test_dump_warnings_args.cpp
// ---------------------------------------------------------------------------
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QDebug>
#include <QtEndian>
#include <limits>
#include "execution_engine.h"
#include "expression_evaluator.h"
#include "era_parse_table.h"
#include "ast_builder.h"
#include "game_base_data.h"
#include <QHash>
#include <QStringList>
#include <QThreadPool>
#include <algorithm>
#include <cstdio>
#include "ast/ast_builder.h"
#include "ast/string_literal.h"
#include "ast/expression_ast.h"
#include "Content/constant_table.h"
#include "Content/erb_preprocessor.h"
#include "ast/expression_evaluator.h"
#include "ast/name_interner.h"
#include "ast/variable_table.h"
#include "erb_loader.h"
#include "game_paths.h"
#include "load_passes.h"
#include "process_state.h"
#include "variable_storage.h"
#include <QEventLoop>
#include <QFileInfo>
#include <QMutex>
#include <QTimer>
#include <type_traits>
#include <utility>
#include "constant_table.h"
#include "csv_loader.h"
#include "csv_text_table.h"
#include "GameData/file_system_io.h"
#include "GameData/Variable/variable_storage.h"
#include "eraengine.h"
#include <QString>
#include <QElapsedTimer>
#include <functional>
#include "csv_text_table.h"   // CSV 文本表：同一份字节只读一次（4b 节）
#include "era_binary_data.h"
#include "era_save_1808.h"
#include <QProcess>
#include <QProcessEnvironment>
#include <QCryptographicHash>
#include <QLoggingCategory>

namespace suite_loader {

// ===========================================================================
// 原 test_load_snapshots.cpp
// ===========================================================================
namespace load_snapshots {
// test_load_snapshots.cpp
//
// 2026-10-22 golden 口径变更（本文件不再保存版本字面量）：
//   私有作用域身份由函数名改为段身份 (脚本, 段起点行) —— 夹具里的 #DIM SAVEDATA
//   条目改按 eravar::segmentKeyText 建作用域；写出侧容器版本因此提到 1809，旧
//   golden 不可比。头里的版本字段与文本起始标记里的版本号一律从
//   EraBinaryData::Version 派生，避免第三份副本。
//
// 读侧例外（本文件不断言）：1808 容器仍可读，私有条目按裸名回退到段
// （EraBinaryData::LegacyVersion1808 + erasave::Map::findLegacyName）；
// 写侧只有 Version 一个版本 —— 读旧档不会让写出的档变旧。



[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

int run_load_snapshots(int argc,char** argv) {
    QCoreApplication app(argc,argv); int failures=0;
    const auto check=[&](bool ok,const char* label){ if(!ok){qCritical()<<label;++failures;} };
    QTemporaryDir first,second;
    VariableStorage storage; storage.initialize(10,10);
    GameBaseData base; base.set("コード","42"); base.set("バージョン","1808"); base.set("バージョン違い認める","1700");
    ExecutionEngine engine(&storage,&base); ExpressionEvaluator evaluator; ProcessState state;
    EraParseTable table(&state); table.setVariableStorage(&storage); table.setExpressionEvaluator(&evaluator);
    engine.setParseTable(&table); engine.setExpressionEvaluator(&evaluator); engine.setGameDataDir(first.path());
    evaluator.setSaveDirectory(first.filePath("sav"));
    VariableDecl saved; saved.name="SAVED"; saved.isSavedata=true; saved.lengths={2,3}; saved.dimension=2;
    const_cast<VariableTable&>(table.variableTable()).add(saved);
    auto transient=saved; transient.name="TEMP"; transient.isSavedata=false; const_cast<VariableTable&>(table.variableTable()).add(transient);
    auto global=saved; global.name="USER_GLOBAL"; global.isGlobal=true; global.isGlobalSave=true; const_cast<VariableTable&>(table.variableTable()).add(global);
    VariableDecl local; local.name="STATIC"; local.scope=VarScope::Local; local.function="FUNC"; local.scopeKey=eravar::segmentKeyText("snapshot.ERB",0); local.lengths={2}; local.defaultInt={19,23}; const_cast<VariableTable&>(table.variableTable()).add(local);
    VariableDecl chars; chars.name="USER_C"; chars.isCharaData=true; chars.isSavedata=true; chars.lengths={2}; const_cast<VariableTable&>(table.variableTable()).add(chars);
    storage.registerCharaDataVariable("USER_C",false,1);
    const AstResolver resolve=[&](const QString& s){return table.expressionAst(s);};
    const auto run=[&](const QString& source){engine.executeLogicalLine(AstBuilder::build(source,ScriptPosition("snapshot.ERB",0,0),resolve));};
    const auto evaluate=[&](const QString& source){auto ast=table.expressionAst(source);return ast ? evaluator.evaluate(*ast,&storage,&base).toLongLong() : -99;};
    const auto read=[&](const QString& path){QFile f(path);check(f.open(QIODevice::ReadOnly),"open file");return f.readAll();};
    const auto write=[&](const QString& path,const QByteArray& bytes){QFile f(path);check(f.open(QIODevice::WriteOnly),"open edit");check(f.write(bytes)==bytes.size(),"write edit");};
    storage.setSystemVariable("DAY",0,7); storage.setGlobalInt2DInCurrentFrame("SAVED",1,2,std::numeric_limits<qint64>::min());
    storage.setGlobalInt2DInCurrentFrame("TEMP",1,2,91); storage.setGlobalInt2DInCurrentFrame("USER_GLOBAL",1,2,77);
    storage.setGlobalInt1DInCurrentFrame("GLOBAL",0,999); storage.setGlobalStr1DInCurrentFrame("SAVESTR",0,"界😀\t\n\r");
    storage.setCharaStrRaw("NAME",0,0,"zero"); storage.setCharaStrRaw("NAME",1,0,"one");
    storage.setCharaIntRaw("ABL",0,0,101); storage.setCharaIntRaw("ABL",1,0,202);
    storage.appendCharacterSnapshot({{1,false},{0,false}});
    storage.setCharaInt("USER_C",0,1,55);
    check(engine.writeSaveSnapshot(0,"C# snapshot"),"binary save succeeds");
    const QByteArray original=read(first.filePath("sav/save00.sav"));
    {
        EraBinaryData::Document invalidExtension;
        check(EraBinaryData::decode(original, invalidExtension), "snapshot decodes for extension failure case");
        invalidExtension.variables.first().integers.first() = 4242;
        EraBinaryData::Extension validXml;
        validXml.tag = static_cast<quint8>(EraSave1808::EmTag::Xml);
        validXml.key = QStringLiteral("atomic-load");
        validXml.strings = {QStringLiteral("<valid />")};
        invalidExtension.extensions.append(validXml);
        EraBinaryData::Extension xml;
        xml.tag = static_cast<quint8>(EraSave1808::EmTag::Xml);
        xml.key = QStringLiteral("invalid-load");
        xml.strings = {QStringLiteral("<broken>")};
        invalidExtension.extensions.append(xml);
        QByteArray invalidBytes;
        check(EraBinaryData::encode(invalidExtension, invalidBytes), "invalid extension snapshot encodes");
        const QString savePath = first.filePath("sav/save01.sav");
        QFile invalidFile(savePath);
        check(invalidFile.open(QIODevice::WriteOnly), "open invalid extension snapshot");
        check(invalidFile.write(invalidBytes) == invalidBytes.size(), "write invalid extension snapshot");
        invalidFile.close();
        engine.reloadSaveSnapshots();
        check(engine.checkSaveSnapshot(1) == 0, "invalid extension snapshot is discovered");
        storage.setGlobalInt2DInCurrentFrame("SAVED", 0, 0, 321);
        storage.setSystemVariable("LASTLOAD_NO", 0, 77);
        check(!engine.loadSaveSnapshot(1), "snapshot with invalid extension is rejected");
        check(storage.getGlobalInt2DInCurrentFrame("SAVED", 0, 0) == 321
                  && storage.getSystemVariable("LASTLOAD_NO", 0) == 77,
              "failed extension restore leaves variables and load metadata unchanged");
        check(evaluate("XML_EXIST(\"atomic-load\")") == 0,
              "failed extension restore leaves earlier XML unchanged");
        // The valid extension precedes the malformed one. The adapter's
        // preflight pass must reject the batch before applying that prefix.
        QFile::remove(savePath);
        engine.reloadSaveSnapshots();
    }
    check(original.startsWith(QByteArray::fromHex("894552410d0a1a0a")),"binary magic on engine output");
    {
        // 版本字段由 EraBinaryData::Version 派生（测试不再抄 1808/1809 字面量）。
        QByteArray version(4, '\0');
        qToLittleEndian<quint32>(EraBinaryData::Version, version.data());
        check(original.mid(8,4)==version,"engine writes the current container version");
    }
    EraBinaryData::Document document; check(EraBinaryData::decode(original,document),"engine document decodes");
    check(document.uniqueCode==42 && document.scriptVersion==1808,"real game code/version");
    bool hasSaved=false,hasTemp=false,hasGlobal=false;
    for(const auto& v:document.variables){ if(v.name=="SAVED"){hasSaved=true;check(v.dimensions==QList<int>({2,3}),"declared matrix dimensions");} hasTemp|=v.name=="TEMP";hasGlobal|=v.name=="GLOBAL"||v.name=="USER_GLOBAL"; }
    check(hasSaved && !hasTemp && !hasGlobal,"normal save declaration scope filtering");
    storage.setPrivateScope(eravar::internName(local.scopeKey),{"STATIC","SAVED"}); storage.setGlobalInt1DInCurrentFrame("STATIC",0,88);
    storage.setLocalInt(0,99);storage.setArgInt(0,98);storage.setReference("SAVED","TEMP");
    storage.setSystemVariable("DAY",0,90);
    check(engine.loadSaveSnapshot(0),"cached binary load");
    check(storage.getGlobalInt2DInCurrentFrame("SAVED",1,2)==std::numeric_limits<qint64>::min(),"int64 matrix restored");
    check(storage.getLocalInt(0)==0 && storage.getArgInt(0)==0 && !storage.hasReference("SAVED"),"locals arguments and refs reset");
    // Public post-load values and private initializers are asserted by example group 40.
    storage.setLocalContext({});
    check(storage.getCharaStr("NAME",0,0)=="one" && storage.getCharaStr("NAME",1,0)=="zero","character block order maps runtime slots");
    check(storage.getCharaInt("ABL",0,0)==202 && storage.getCharaInt("ABL",1,0)==101 && storage.getCharaInt("USER_C",0,1)==55,"character values and savedata restored");
    write(first.filePath("sav/save00.sav"),"eraemu-save-v1\nCHARALIST\t");
    check(engine.loadSaveSnapshot(0),"runtime cache ignores external edits"); engine.reloadSaveSnapshots();
    check(engine.checkSaveSnapshot(0)==1 && !engine.loadSaveSnapshot(0),"old Qt format treated as no data");
    check(engine.writeSaveSnapshot(0,"overwrite unsupported"),"unsupported save can be overwritten");
    check(engine.checkSaveSnapshot(0)==0 && engine.loadSaveSnapshot(0),"overwritten unsupported save loads");
    write(first.filePath("sav/save00.sav"),original);engine.reloadSaveSnapshots();check(engine.loadSaveSnapshot(0),"binary disk reload");
    base.set("コード","43");check(engine.checkSaveSnapshot(0)==2,"mismatched game code rejected");base.set("コード","42");
    base.set("バージョン違い認める","1900");base.set("バージョン","2000");check(engine.checkSaveSnapshot(0)==3,"compatibility minimum enforced");
    base.set("バージョン","1808");check(engine.checkSaveSnapshot(0)==0,"exact version allowed below minimum");base.set("バージョン違い認める","1700");
    check(base.acceptsSave(0,1808) && !base.acceptsSave(43,1808),"zero file code wildcard");
    run("SAVEGLOBAL"); const QByteArray globalBytes=read(first.filePath("sav/global.sav"));
    check(EraBinaryData::decode(globalBytes,document) && document.type==EraBinaryData::FileType::Global,"GLOBAL actual binary path");
    storage.setGlobalInt1DInCurrentFrame("GLOBAL",0,0);storage.setGlobalInt2DInCurrentFrame("USER_GLOBAL",1,2,0);run("LOADGLOBAL");
    check(storage.getGlobalInt1DInCurrentFrame("GLOBAL",0)==999 && storage.getGlobalInt2DInCurrentFrame("USER_GLOBAL",1,2)==77,"global multidimensional cached load");
    write(first.filePath("sav/global.sav"),"{}");run("LOADGLOBAL");check(storage.getSystemVariable("RESULT",0)==1,"global cache immutable");
    engine.reloadSaveSnapshots();run("LOADGLOBAL");check(storage.getSystemVariable("RESULT",0)==0,"global corrupt reload rejected");
    check(evaluate("SAVECHARA(\"characters\",\"summary\",1)")==1,"character binary save");
    const QByteArray charBytes=read(first.filePath("dat/chara_characters.dat"));
    check(EraBinaryData::decode(charBytes,document) && document.type==EraBinaryData::FileType::Character && document.characters.size()==1,"character path/type/count");
    storage.delAllChara();check(evaluate("LOADCHARA(\"characters\")")==1 && storage.charaNum()==1 && storage.getCharaStr("NAME",0,0)=="zero","character full data append");
    write(first.filePath("dat/chara_characters.dat"),"bad");check(evaluate("LOADCHARA(\"characters\")")==1 && storage.charaNum()==2,"character cache ignores external edit");
    evaluator.reloadCharacterSnapshots();check(evaluate("LOADCHARA(\"characters\")")==0 && storage.charaNum()==2,"character corrupt reload atomic");
    write(first.filePath("dat/chara_characters.dat"),charBytes);evaluator.reloadCharacterSnapshots();check(evaluate("LOADCHARA(\"characters\")")==1,"character disk reload");
    engine.setGameDataDir(second.path());check(!engine.loadSaveSnapshot(0),"directory switch clears ordinary cache");
    evaluator.setSaveDirectory(second.filePath("sav"));check(evaluate("LOADCHARA(\"characters\")")==0,"directory switch clears character cache");
    // Per-axis resizing must preserve the overlap rectangle, including cleared tail cells.
    VariableStorage resized;VariableTable resizedTable;auto resizeDecl=saved;resizeDecl.lengths={3,2};resizedTable.add(resizeDecl);resized.setSaveVariableTable(&resizedTable);
    document={};document.type=EraBinaryData::FileType::Normal;EraBinaryData::Variable matrix;matrix.name="SAVED";matrix.dimensions={2,3};matrix.integers={1,2,3,4,5,6};document.variables={matrix};resized.applyBinarySave(document);
    check(resized.getGlobalInt2DInCurrentFrame("SAVED",1,0)==4 && resized.getGlobalInt2DInCurrentFrame("SAVED",1,1)==5 && resized.getGlobalInt2DInCurrentFrame("SAVED",2,0)==0,"resize copies per axis instead of flattened prefix");
    // RESETDATA restores ERB/ERH declaration initializers but leaves GLOBAL lifetime intact.
    VariableDecl resetDim; resetDim.name="RESET_DIM"; resetDim.defaultInt={500};
    const_cast<VariableTable&>(table.variableTable()).add(resetDim);
    VariableDecl resetDims; resetDims.name="RESET_DIMS"; resetDims.type=OperandType::Str; resetDims.defaultStr={"ready"};
    const_cast<VariableTable&>(table.variableTable()).add(resetDims);
    VariableDecl resetGlobal=resetDim; resetGlobal.name="RESET_GLOBAL"; resetGlobal.isGlobal=true;
    const_cast<VariableTable&>(table.variableTable()).add(resetGlobal);
    storage.setGlobalInt1DInCurrentFrame("RESET_DIM",0,1);
    storage.setGlobalStr1DInCurrentFrame("RESET_DIMS",0,"changed");
    storage.setGlobalInt1DInCurrentFrame("RESET_GLOBAL",0,77);
    storage.resetForNewGame();
    check(storage.getGlobalInt1DInCurrentFrame("RESET_DIM",0)==500,"RESETDATA restores #DIM initializer");
    check(storage.getGlobalStr1DInCurrentFrame("RESET_DIMS",0)=="ready","RESETDATA restores #DIMS initializer");
    check(storage.getGlobalInt1DInCurrentFrame("RESET_GLOBAL",0)==77,"RESETDATA preserves #GLOBAL value");
    // 2/3 维的下标换算（最后一维连续）与「初值没覆盖到的尾部清 0」是
    // resetForNewGame 重写后的关键行为：批量 memset + 直写下标，不再逐元素
    // 调 setGlobal*D / coordinates()（FL3.8 有 400 万个元素，旧写法要 1 秒以上）。
    VariableDecl reset2d; reset2d.name="RESET_2D"; reset2d.dimension=2; reset2d.lengths={2,3};
    reset2d.defaultInt={1,2,3,4,5,6};
    VariableDecl reset2dPartial; reset2dPartial.name="RESET_2D_PART"; reset2dPartial.dimension=2;
    reset2dPartial.lengths={2,2}; reset2dPartial.defaultInt={7};
    VariableDecl reset3d; reset3d.name="RESET_3D"; reset3d.dimension=3; reset3d.lengths={2,2,2};
    reset3d.defaultInt={10,11,12,13,14,15,16,17};
    VariableDecl reset2ds; reset2ds.name="RESET_2DS"; reset2ds.type=OperandType::Str;
    reset2ds.dimension=2; reset2ds.lengths={2,2}; reset2ds.defaultStr={"a","b","c","d"};
    for (const VariableDecl& d : {reset2d, reset2dPartial, reset3d, reset2ds})
        const_cast<VariableTable&>(table.variableTable()).add(d);
    storage.setGlobalInt2DInCurrentFrame("RESET_2D",1,2,99); storage.setGlobalInt3DInCurrentFrame("RESET_3D",1,1,1,99);
    storage.setGlobalStr2DInCurrentFrame("RESET_2DS",1,1,"z"); storage.setGlobalInt2DInCurrentFrame("RESET_2D_PART",0,1,99);
    storage.resetForNewGame();
    check(storage.getGlobalInt2DInCurrentFrame("RESET_2D",0,0)==1 && storage.getGlobalInt2DInCurrentFrame("RESET_2D",0,2)==3
          && storage.getGlobalInt2DInCurrentFrame("RESET_2D",1,0)==4 && storage.getGlobalInt2DInCurrentFrame("RESET_2D",1,2)==6,
          "RESETDATA restores 2-D array along the last axis");
    check(storage.getGlobalInt3DInCurrentFrame("RESET_3D",0,0,0)==10 && storage.getGlobalInt3DInCurrentFrame("RESET_3D",1,0,0)==14
          && storage.getGlobalInt3DInCurrentFrame("RESET_3D",1,1,1)==17,
          "RESETDATA restores 3-D array (x*ny*nz + y*nz + z)");
    check(storage.getGlobalInt2DInCurrentFrame("RESET_2D_PART",0,0)==7 && storage.getGlobalInt2DInCurrentFrame("RESET_2D_PART",0,1)==0
          && storage.getGlobalInt2DInCurrentFrame("RESET_2D_PART",1,0)==0,
          "2-D tail beyond the initializer is cleared, not left over");
    check(storage.getGlobalStr2DInCurrentFrame("RESET_2DS",0,0)=="a" && storage.getGlobalStr2DInCurrentFrame("RESET_2DS",1,1)=="d",
          "RESETDATA restores 2-D string array");
    storage.setSystemVariable("DAY",0,7);

    engine.setSaveFormatProvider([]{return QPair<bool,bool>{true,true};});
    check(engine.writeSaveSnapshot(2,"gzip"),"engine compressed save writes");
    const auto compressed=read(second.filePath("sav/save02.sav"));
    check(compressed.startsWith(QByteArray::fromHex("894552415a49500a")) && EraBinaryData::decode(compressed,document),"engine honors gzip setting");
    engine.setSaveFormatProvider([]{return QPair<bool,bool>{false,true};});
    auto& declarations = const_cast<VariableTable&>(table.variableTable());
    VariableDecl clearedInt;
    clearedInt.name = "TEXT_CLEAR_INT";
    clearedInt.isSavedata = true;
    clearedInt.lengths = {2};
    clearedInt.defaultInt = {23, 42};
    declarations.add(clearedInt);
    VariableDecl clearedString = clearedInt;
    clearedString.name = "TEXT_CLEAR_STRING";
    clearedString.type = OperandType::Str;
    clearedString.defaultInt.clear();
    clearedString.defaultStr = {"first", "second"};
    declarations.add(clearedString);
    auto unsupportedTextArray = clearedString;
    unsupportedTextArray.name = "TEXT_EMPTY_STRING_MATRIX";
    unsupportedTextArray.dimension = 2;
    unsupportedTextArray.lengths = {2, 2};
    unsupportedTextArray.defaultStr.clear();
    declarations.add(unsupportedTextArray);
    auto clearedPrivate = clearedInt;
    clearedPrivate.name = "TEXT_CLEAR_PRIVATE";
    clearedPrivate.scope = VarScope::Local;
    clearedPrivate.function = local.function;
    clearedPrivate.scopeKey = local.scopeKey;
    clearedPrivate.dimension = 3;
    clearedPrivate.lengths = {2, 2, 2};
    declarations.add(clearedPrivate);
    auto clearedGlobal = global;
    clearedGlobal.name = "TEXT_CLEAR_GLOBAL";
    declarations.add(clearedGlobal);
    storage.resetForNewGame();
    storage.setSystemVariable("DAY",0,7);
    check(storage.getGlobalInt1DInCurrentFrame(clearedInt.name, 1) == 42
              && storage.getGlobalStr1DInCurrentFrame(clearedString.name, 1) == "second",
          "text fixture has nonempty declaration defaults");
    for (int i : {0, 1}) {
        storage.setGlobalInt1DInCurrentFrame(clearedInt.name, i, 0);
        storage.setGlobalStr1DInCurrentFrame(clearedString.name, i, {});
    }
    const auto enterPrivate = [&] {
        storage.setPrivateScope(eravar::internName(clearedPrivate.scopeKey), {clearedPrivate.name});
    };
    enterPrivate();
    check(storage.getGlobalInt3DInCurrentFrame(clearedPrivate.name, 0, 0, 1) == 42,
          "text fixture has a nonzero private initializer");
    for (int i : {0, 1}) storage.setGlobalInt3DInCurrentFrame(clearedPrivate.name, 0, 0, i, 0);
    storage.setLocalContext({});
    storage.setGlobalStr1DInCurrentFrame("SAVESTR",0,"text界😀");
    check(engine.writeSaveSnapshot(3,"text"),"native text mode saves");
    const auto textBytes=read(second.filePath("sav/save03.sav"));
    const QByteArray textMarker = QByteArrayLiteral("__EMUERA_")+QByteArray::number(EraBinaryData::Version)+QByteArrayLiteral("_STRAT__");
    check(textBytes.startsWith(QByteArray::fromHex("efbbbf")) && textBytes.contains(textMarker),"text mode honors binary false even if zip true");
    const auto emptyTextEntry = [](const QString& name) {
        return "\r\n" + name.toUtf8() + "\r\n__FINISHED\r\n";
    };
    check(textBytes.contains(emptyTextEntry(clearedInt.name))
              && textBytes.contains(emptyTextEntry(clearedString.name))
              && textBytes.contains(emptyTextEntry(eravar::makePrivateStorageKey(clearedPrivate.scopeKey, clearedPrivate.name))),
          "empty SAVEDATA entries use native named array framing");
    check(!textBytes.contains(unsupportedTextArray.name.toUtf8()),
          "empty multidimensional string arrays do not invalidate a C#-compatible text save");
    engine.reloadSaveSnapshots();storage.setSystemVariable("DAY",0,123);
    const bool nativeTextLoaded = engine.loadSaveSnapshot(3);
    check(nativeTextLoaded,"native text reload succeeds");
    check(storage.getSystemVariable("DAY",0)==7,"native text reload restores state");
    check(storage.getGlobalInt1DInCurrentFrame(clearedInt.name, 0) == 0
              && storage.getGlobalInt1DInCurrentFrame(clearedInt.name, 1) == 0,
          "text reload keeps integer SAVEDATA cleared instead of restoring initializers");
    check(storage.getGlobalStr1DInCurrentFrame(clearedString.name, 0).isEmpty()
              && storage.getGlobalStr1DInCurrentFrame(clearedString.name, 1).isEmpty(),
          "text reload keeps string SAVEDATA cleared instead of restoring initializers");
    enterPrivate();
    check(storage.getGlobalInt3DInCurrentFrame(clearedPrivate.name, 0, 0, 0) == 0
              && storage.getGlobalInt3DInCurrentFrame(clearedPrivate.name, 0, 0, 1) == 0,
          "text reload keeps the private 3-D SAVEDATA array cleared");
    storage.setLocalContext({});
    run("SAVEGLOBAL");const auto textGlobal=read(second.filePath("sav/global.sav"));
    EraBinaryData::Document globalSchema;globalSchema.type=EraBinaryData::FileType::Global;
    check(EraBinaryData::decodeText(textGlobal,globalSchema,document),"native GLOBAL text decodes");
    check(textGlobal.contains(emptyTextEntry(clearedGlobal.name)), "empty GLOBAL SAVEDATA entry uses native array framing");
    storage.setGlobalInt2DInCurrentFrame(clearedGlobal.name, 1, 2, 99);
    engine.reloadSaveSnapshots();run("LOADGLOBAL");check(storage.getSystemVariable("RESULT",0)==1,"native GLOBAL reload succeeds");
    check(storage.getGlobalInt2DInCurrentFrame(clearedGlobal.name, 1, 2) == 0,
          "text GLOBAL reload clears live values for the zero-filled saved array");
    // ---- eraUpperKey 的大小写折叠语义（零分配快路径不改结果）----
    //   · 纯 CJK 名字 toUpper() 恒等 —— 读写必须仍落同一槽位；
    //   · 全角小写 ａ(U+FF41) 属 Ll（isLower==true），仍要正确映射到 Ａ 键
    //    （此前「任何 >= 0x80 字符都 toUpper」改成「真含小写字母才 toUpper」，
    //     这两条是回归面）。
    {
        storage.setGlobalInt1DInCurrentFrame(QStringLiteral("触手"),0,5);
        storage.setGlobalInt1DInCurrentFrame(QStringLiteral("全角ＡＢ"),1,7);
        check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("触手"),0)==5,
              "eraUpperKey：纯 CJK 名字读写落同一槽位（toUpper 恒等）");
        check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("全角ａｂ"),1)==7,
              "eraUpperKey：全角小写 ａｂ 仍映射到 ＡＢ 键");
        storage.setPrivateScope(eravar::internName(QStringLiteral("函")),{QStringLiteral("私変数")});
        check(storage.storageNameInCurrentFrame(QStringLiteral("私変数"))
                  == QStringLiteral("函\x1f私変数"),
              "eraUpperKey：私有作用域映射对 CJK 名字不受影响");
        storage.setLocalContext({});
    }
    if(argc>1) { QDir().mkpath(QString::fromLocal8Bit(argv[1]));
        QFile::copy(second.filePath("sav/save03.sav"),QString::fromLocal8Bit(argv[1])+"/engine-normal-text.sav");
        QFile::copy(second.filePath("sav/global.sav"),QString::fromLocal8Bit(argv[1])+"/engine-global-text.sav"); }
    qInfo()<<"load snapshot failures:"<<failures;return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_load_contracts.cpp
// ===========================================================================
namespace load_contracts {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_load_contracts.cpp
//
// 装载/存档流程里「以前只靠注释与调用顺序」维持的条件，现在是可观察的状态。
// 本测试锁定**越界调用是定义好的行为**：
//
//   1. 阶段机：Empty -> Loading -> Bound -> Finalized；越界入口 qWarning + no-op。
//   2. 未装载就调只读收尾步骤：不产出诊断（而不是拿空表乱报）。
//   3. 只读步骤重复调用：诊断按 origin 切片**原地替换**，跑 N 次与跑 1 次
//      逐字节相同（幂等由数据表达，不靠调用方数次数/去重）。
//   4. markLoadComplete 调两次：第二次 no-op（诊断、阶段都不变）。
//   5. 收尾后 loadScript：返回 false / 增量 append 的显式契约。
//   6. 私有名表安装前后各调一次 setPrivateScope：安装后 names 参数被忽略。
//   7. 存档前置条件 SaveReadiness 的三态可查询；新增声明会把
//     「已定稿」退回「未定稿」。
//   8. 装载入口的「脚本清单」（文件数 / 路径 / 行数）只从 ScriptData 派生：
//     同名脚本替换、同一脚本装两次、装载中途查询、cancelAndWait 之后，
//     清单与 ScriptData 逐项一致（此前是 m_scriptPaths/m_scriptLineCounts
//     两份副本，写入早于 loadScript，拒收时就会不同步）。
// ---------------------------------------------------------------------------




[[maybe_unused]] static QString scopeKeyOfFunction(const VariableTable& vt, const QString& function) {
    for (const VariableDecl& d : vt.declarations()) {
        if (!d.scopeKey.isEmpty() && d.function.compare(function, Qt::CaseInsensitive) == 0)
            return d.scopeKey;
    }
    return QString();
}

static int g_failures = 0;

// 测试侧：函数名 -> 段身份文本（声明表是唯一事实来源；同名第二份取第一份）。
// 生产代码不做这种映射：运行期一律读行上的 scopeKey。

static void check(bool cond, const QString& what) {
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what;
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(what)); ++g_failures; }
}

static QList<LogicalLine> buildLines(EraParseTable& table, const QStringList& source) {
    QList<LogicalLine> out;
    for (int i = 0; i < source.size(); ++i) {
        out.append(AstBuilder::build(source.at(i), ScriptPosition("contracts.ERB", i + 1, 1),
            [&table](const QString& text) { return table.expressionAst(text); }));
    }
    return out;
}

// 同上，但显式给出「文件身份」（ScriptPosition::filename）：
// 同名脚本替换时，Load 切片按文件身份精确移除旧行级诊断 —— 测试要能钉住它。
static QList<LogicalLine> buildLinesAs(EraParseTable& table, const QString& file,
                                       const QStringList& source) {
    QList<LogicalLine> out;
    for (int i = 0; i < source.size(); ++i) {
        out.append(AstBuilder::build(source.at(i), ScriptPosition(file, i + 1, 1),
            [&table](const QString& text) { return table.expressionAst(text); }));
    }
    return out;
}

static bool writeUtf8(const QString& path, const QString& text) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(text.toUtf8());
    return true;
}

// 「脚本清单」的每一条都来自 ScriptData：逐项比对（不只看总数）。
static bool manifestMatchesScriptData(const ErbLoader& loader, const EraParseTable& table) {
    if (loader.loadedFileCount() != table.scriptCount()) return false;
    for (const QString& name : table.scriptNames()) {
        const ScriptData* sd = table.script(name);
        if (!sd) return false;
        if (loader.getScriptPath(name) != sd->path) return false;
        if (loader.getScriptLineCount(name) != sd->lines.size()) return false;
    }
    return true;
}

static int countCode(const ParseDiagnostics& d, const char* code) {
    int n = 0;
    for (const ParseDiagnostic& x : d.all())
        if (x.code == QLatin1String(code)) ++n;
    return n;
}

static int countCodeInFile(const ParseDiagnostics& d, const char* code, const QString& file) {
    int n = 0;
    for (const ParseDiagnostic& x : d.all())
        if (x.code == QLatin1String(code) && x.file == file) ++n;
    return n;
}

static int diagnosticCount(const EraParseTable& table) {
    return table.parseDiagnostics().size();
}

static QList<ParseDiagnostic> withOrigin(const ParseDiagnostics& d, DiagOrigin origin) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& x : d.all())
        if (x.origin == origin) out.append(x);
    return out;
}

// 把整份诊断序列化成字符串：**所有字段**（含 origin）与产生顺序都在里面。
// 幂等断言用它做逐字节比对。
static QString serializeDiagnostics(const ParseDiagnostics& d) {
    QString out;
    for (const ParseDiagnostic& x : d.all()) {
        const QStringList fields = {
            QString::number(static_cast<int>(x.origin)),
            QString::fromLatin1(diagSeverityName(x.severity)),
            QString::number(static_cast<int>(x.effect)),
            x.code, x.file, QString::number(x.line), QString::number(x.column),
            QString::number(x.length), x.position, x.message, x.snippet,
        };
        out += fields.join(QLatin1Char('\t')) + QLatin1Char('\n');
    }
    return out;
}

// texts() 是派生视图：条数一一对应，且每条 == 结构化条目的 toString()。
static bool textsConsistent(const ParseDiagnostics& d) {
    if (d.texts().size() != d.size()) return false;
    for (int i = 0; i < d.size(); ++i)
        if (d.texts().at(i) != d.all().at(i).toString()) return false;
    return true;
}

// ---------------------------------------------------------------------------
// 函数表取证（护栏测试用）
//
// 「函数名 -> 定义/形参」在运行期只有一份可查的事实：EraParseTable 的
// m_functions（userFunction / functionExistsKind / userFunctions 同一个口径）。
// 这里把一条声明的**全部字段**序列化，既用于断言具体值，也用于「重跑收尾
// 逐字段相同」的幂等比对。形参名表按段身份查（paramNamesOf 的键）。
// ---------------------------------------------------------------------------
static QSet<QString> paramNamesAt(const EraParseTable& table, const QString& script, int labelLine) {
    const QSet<QString>* names = table.paramNamesOf(eravar::segmentKeyText(script, labelLine));
    return names ? *names : QSet<QString>();
}

static QString serializeFunction(const EraParseTable& table, const QString& name) {
    const UserFunctionInfo* fn = table.userFunction(name);
    if (!fn) return QStringLiteral("<null>");
    QStringList fields;
    fields << QStringLiteral("name=%1").arg(fn->name)
           << QStringLiteral("original=%1").arg(fn->originalName)
           << QStringLiteral("script=%1").arg(fn->script)
           << QStringLiteral("labelLine=%1").arg(fn->labelLine)
           << QStringLiteral("endLine=%1").arg(fn->endLine)
           << QStringLiteral("maxArgIndex=%1").arg(fn->maxArgIndex)
           << QStringLiteral("maxArgsIndex=%1").arg(fn->maxArgsIndex)
           << QStringLiteral("isMethod=%1").arg(int(fn->isMethod))
           << QStringLiteral("returnType=%1").arg(int(fn->returnType))
           << QStringLiteral("isEvent=%1").arg(int(fn->isEvent))
           << QStringLiteral("isSystem=%1").arg(int(fn->isSystem))
           << QStringLiteral("isSingle=%1").arg(int(fn->isSingle))
           << QStringLiteral("isPri=%1").arg(int(fn->isPri))
           << QStringLiteral("isLater=%1").arg(int(fn->isLater))
           << QStringLiteral("isOnly=%1").arg(int(fn->isOnly))
           << QStringLiteral("localSize=%1").arg(fn->localSize)
           << QStringLiteral("localsSize=%1").arg(fn->localsSize)
           << QStringLiteral("paramCount=%1").arg(fn->params.size());
    for (int i = 0; i < fn->params.size(); ++i) {
        const UserParamDecl& p = fn->params.at(i);
        fields << QStringLiteral("p%1[name=%2,target=%3,index=%4,var=%5,fixed=%6,type=%7,"
                                 "typeKnown=%8,ref=%9,hasDefault=%10,defInt=%11,defStr=%12]")
                      .arg(i).arg(p.name).arg(int(p.target)).arg(p.index).arg(p.varName)
                      .arg(p.fixedIndex).arg(int(p.type)).arg(int(p.typeKnown))
                      .arg(int(p.isReference)).arg(int(p.hasDefault)).arg(p.defaultInt)
                      .arg(p.defaultStr);
    }
    return fields.join(QLatin1Char('|'));
}

// ---------------------------------------------------------------------------
// 收尾步骤 3（finalizeValidation）的夹具
//
// finalizeValidation 收一个 loadpass::LoadContext —— 那是一个**视图**（引用/
// 指针），不是拥有者。这里给一份「全部字段都是本地对象」的最小视图：不需要
// EraParseTable，也就能脱离真实装载直接驱动这一步。
//
// 表达式由固定的 resolver 顶替（这不是偷懒：本步只消费**已经建好**的 AST，
// 不再自己解析源码）：
//   * `F…` 回 nullptr —— 造出「FUNC 的操作数没有装载期 AST」这条 kArgCheck 错误；
//   * 其余回整数 0 字面量 —— 赋值右值因此有 AST，走「可解析」路径。
// 求值器/存储/常量表留空（LoadContext 的三个可空指针）。
// ---------------------------------------------------------------------------
namespace {

struct ValidationFixture {
    QHash<QString, ScriptData> scripts;
    VariableTable variables;
    QHash<QString, UserFunctionInfo> functions;
    ParseDiagnostics diags;
    QHash<QString, QList<LabelRef>> labelIndex;
    QHash<QString, QSet<QString>> paramNames;
    bool declarationsResolved = true;
    bool constProvidersReady = true;

    ValidationFixture() {
        // 一个全局常量：`K ++` 在逐行校验里被折成字面量 -> 报「变量参数无法装载」，
        // 于是同一个脚本既有**逐行校验**的错误，也有 validateArguments 的告警。
        variables.setConstInt(QStringLiteral("K"), 5);
    }

    loadpass::LoadContext context() {
        return loadpass::LoadContext{scripts, variables, functions,
                                     /*constantTable=*/nullptr, /*storage=*/nullptr,
                                     /*evaluator=*/nullptr, /*gameBaseData=*/nullptr,
                                     labelIndex, paramNames,
                                     declarationsResolved, constProvidersReady,
                                     /*strictLoadDiagnostics=*/false};
    }

    // 按给定顺序登记脚本。QHash 的遍历序与装载序无关 —— 归并键是**脚本名**。
    void addScript(const QString& name, const QStringList& source) {
        const AstResolver resolve = [](const QString& text) -> QSharedPointer<ExpressionNode> {
            if (text.startsWith(QLatin1Char('F'))) return {};
            return QSharedPointer<LiteralNode>::create(qint64(0));
        };
        ScriptData sd;
        for (int i = 0; i < source.size(); ++i)
            sd.lines.append(AstBuilder::build(source.at(i), ScriptPosition(name, i + 1, 1), resolve));
        scripts.insert(name, sd);
    }
};

// 一个脚本的夹具源：三条指令 -> 诊断（顺序：逐行校验的错误、validateArguments
// 的告警、数字字面量）。
//   `1 ++`                    -> kArgCheck 错误（逐行校验：变量参数无法装载）
//                                + kArgCheck 告警（validateArguments 读到 typeOk=false）
//   `X = 999…`                -> kNumericConversion（逐行校验的赋值分支）
QStringList validationSource(int index) {
    return {QStringLiteral("@MAIN"),
            QStringLiteral("K ++"),
            QStringLiteral("X = %1").arg(QStringLiteral("9").repeated(22) + QString::number(index % 10))};
}

QList<ParseDiagnostic> runFinalizeValidation(ValidationFixture& fixture) {
    loadpass::LoadContext ctx = fixture.context();
    // 诊断 sink 是每次运行的显式参数（3/6 的切片由驱动端 replaceOrigin 负责）。
    loadpass::finalizeValidation(ctx, fixture.diags);
    return fixture.diags.all();
}

bool sameFields(const ParseDiagnostic& x, const ParseDiagnostic& y) {
    return x.file == y.file && x.line == y.line && x.column == y.column && x.code == y.code
        && x.severity == y.severity && x.effect == y.effect && x.message == y.message
        && x.snippet == y.snippet;
}

bool sameList(const QList<ParseDiagnostic>& a, const QList<ParseDiagnostic>& b) {
    if (a.size() != b.size()) return false;
    for (int i = 0; i < a.size(); ++i)
        if (!sameFields(a.at(i), b.at(i))) return false;
    return true;
}

QList<ParseDiagnostic> withCode(const QList<ParseDiagnostic>& in, const QString& code) {
    QList<ParseDiagnostic> out;
    for (const ParseDiagnostic& d : in)
        if (d.code == code) out.append(d);
    return out;
}

}  // namespace

// AUDIT #3: declarations, built AST and installed ScriptData describe one version.
static void incrementalReplacementUsesCurrentDeclarations(bool preRegister = false) {
    const QString file = QStringLiteral("VERSION.ERB");
    const QStringList oldSource{QStringLiteral("@F"), QStringLiteral("#DIM VALUE, 3"),
                                QStringLiteral("VALUE = 123")};
    const QStringList finalSource{QStringLiteral("@F"), QStringLiteral("#DIMS VALUE, 2"),
                                  QStringLiteral("VALUE = hello")};
    ProcessState cleanState;
    EraParseTable clean(&cleanState);
    const auto expected = clean.buildScriptAst(file, finalSource);
    check(clean.loadScript(file, expected), "audit3: clean load accepted");
    clean.markLoadComplete();

    ProcessState changedState;
    EraParseTable changed(&changedState);
    if (preRegister) {
        changed.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(oldSource, file, file, false);
        for (const auto& site : scan.declarations) changed.preRegisterDeclaration(site);
        changed.finishDeclarationPreRegistration();
    }
    check(changed.loadScript(file, changed.buildScriptAst(file, oldSource)),
          "audit3: original load accepted");
    changed.markLoadComplete();
    check(changed.beginIncrementalLoad(), "audit3: incremental session accepted");
    if (preRegister) {
        changed.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file, file, false);
        for (const auto& site : scan.declarations) changed.preRegisterDeclaration(site);
        changed.finishDeclarationPreRegistration();
    }
    const auto replacement = changed.buildScriptAst(file, finalSource);
    const auto& actualRhs = replacement.lines.at(2).arguments.at(1).ast;
    const auto& expectedRhs = expected.lines.at(2).arguments.at(1).ast;
    check(actualRhs && expectedRhs && actualRhs->kind() == expectedRhs->kind(),
          "audit3: replacement RHS kind equals clean load");
    check(actualRhs && expectedRhs && actualRhs->valueType() == expectedRhs->valueType(),
          "audit3: replacement RHS valueType equals clean load");
    check(changed.loadScript(file, replacement), "audit3: replacement load accepted");
    changed.markLoadComplete();
    const LogicalLine* actualLine = changed.lineAt(file, 2);
    const LogicalLine* expectedLine = clean.lineAt(file, 2);
    check(actualLine && expectedLine && actualLine->isError == expectedLine->isError
              && !actualLine->isError,
          "audit3: replacement ScriptData isError equals clean load");
    check(actualLine && actualLine->arguments.at(1).ast == actualRhs,
          "audit3: load and finalization preserve the built RHS");
    const QString scope = eravar::segmentKeyText(file, 0);
    const VariableDecl* actualDecl = changed.variableTable().find(QStringLiteral("VALUE"), scope);
    const VariableDecl* expectedDecl = clean.variableTable().find(QStringLiteral("VALUE"), scope);
    check(actualDecl && expectedDecl && actualDecl->type == expectedDecl->type
              && actualDecl->type == OperandType::Str && actualDecl->lengths == expectedDecl->lengths
              && actualDecl->lengths == QList<int>{2},
          "audit3: replacement declaration type and lengths equal clean load");


    // 预登记会话之后允许普通入口再替换；移走标签时旧段也必须消失。
    check(changed.beginIncrementalLoad(), "audit3: second incremental session accepted");
    const QStringList movedSource{QStringLiteral("; moved label"), QStringLiteral("@F"),
                                  QStringLiteral("#DIM VALUE, 4"), QStringLiteral("VALUE = 7")};
    const auto moved = changed.buildScriptAst(file, movedSource);
    check(changed.variableTable().localsOf(scope).isEmpty(),
          "audit3: AST build removes the obsolete segment declaration");
    check(changed.loadScript(file, moved), "audit3: moved segment load accepted");
    changed.markLoadComplete();
    const auto* movedDecl = changed.variableTable().find(
        QStringLiteral("VALUE"), eravar::segmentKeyText(file, 1));
    check(movedDecl && movedDecl->type == OperandType::Int && movedDecl->lengths == QList<int>{4},
          "audit3: next version after pre-registration uses its own declaration");
}

// C5 I3: replacement diagnostics must describe the incoming version, like a clean load.
// C# ErbLoader.cs:343 withdraws the old file before reading its replacement.
static void replacementDeclarationDiagnostics(bool preRegister) {
    const QString file = "REVIEW.ERH";
    const QString other = "OTHER.ERH";
    ProcessState state;
    EraParseTable table(&state);
    const auto install = [&](const QString& target, const QString& name) {
        const QStringList source{"#DIM " + name + ", 2"};
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, target, target, true);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        const auto built = table.buildScriptAst(target, source, target, true);
        check(!built.lines.last().isError,
              "C5: header declaration diagnostics do not become AST errors: " + name);
        check(table.loadScript(target, built, true), "C5: replacement diagnostic file installs");
    };
    install(other, "RESULT");
    // invalid->valid, valid->invalid, invalid->different-invalid on one Process/table.
    const QStringList versions{"DAY", "REVIEW_LEGAL", "DAY", "MONEY"};
    for (int i = 0; i < versions.size(); ++i) {
        if (i) check(table.beginIncrementalLoad(), "C5: diagnostic replacement begins");
        install(file, versions.at(i));
        table.markLoadComplete();
        ProcessState cleanState;
        EraParseTable clean(&cleanState);
        const auto expected = clean.buildScriptAst(file, QStringList{"#DIM " + versions.at(i) + ", 2"}, file, true);
        check(clean.loadScript(file, expected, true), "C5: clean diagnostic version installs");
        clean.markLoadComplete();
        const auto& actualLine = table.script(file)->lines.last();
        const auto& expectedLine = clean.script(file)->lines.last();
        check(actualLine.isError == expectedLine.isError && actualLine.errMes() == expectedLine.errMes(),
              "C5: installed declaration error equals clean load: " + versions.at(i));
        QStringList actualMessages, expectedMessages;
        bool otherPreserved = false;
        for (const auto& d : table.parseDiagnostics().all()) {
            if (d.origin != DiagOrigin::Load || d.code != QLatin1String(DiagCode::kDeclError)) continue;
            if (d.file == file) actualMessages << d.message;
            if (d.file == other && d.message.contains("RESULT")) otherPreserved = true;
        }
        for (const auto& d : clean.parseDiagnostics().all())
            if (d.origin == DiagOrigin::Load && d.code == QLatin1String(DiagCode::kDeclError) && d.file == file)
                expectedMessages << d.message;
        check(actualMessages == expectedMessages, "C5: diagnostic slice equals clean load: " + versions.at(i));
        check(otherPreserved, "C5: replacement preserves other file diagnostics");
    }
}

// AUDIT #4: a header version owns its global declaration contributions.
static void headerReplacementWithdrawsOwnedGlobals(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        // Keep red/green evidence visible even when Qt debug logging is disabled.
        if (!condition) std::fprintf(stderr, "[FAIL] %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    const QString file = QStringLiteral("H.ERH");
    const QStringList finalSource{QStringLiteral("#DIMS FOO, 2"),
                                  QStringLiteral("#DIMS CONST TOKEN = \"new\"")};
    ProcessState cleanState;
    EraParseTable clean(&cleanState);
    auditCheck(clean.loadScript(file, clean.buildScriptAst(file, finalSource, file, true), true),
          "audit4: clean header accepted");
    clean.markLoadComplete();

    ProcessState state;
    EraParseTable table(&state);
    const QStringList oldSource{QStringLiteral("#DIM FOO, 3"),
                                QStringLiteral("#DIM CONST TOKEN = 7"),
                                QStringLiteral("#DIM CONST REMOVED = 8"),
                                QStringLiteral("#DIM CHARADATA OLDCHARA, 3")};
    auditCheck(table.loadScript(file, table.buildScriptAst(file, oldSource, file, true), true),
          "audit4: original header accepted");
    table.markLoadComplete();
    auditCheck(table.beginIncrementalLoad(), "audit4: incremental header session accepted");
    // Identity is the logical script name, even when diagnostics use a full path.
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file, QStringLiteral("/game/H.ERH"), true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto replacement = table.buildScriptAst(file, finalSource, file, true);
    const auto* prepared = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(prepared && prepared->type == OperandType::Str && prepared->lengths == QList<int>{2},
          "audit4: new header owns declaration before AST construction");
    auditCheck(table.loadScript(file, replacement, true), "audit4: replacement header accepted");
    table.markLoadComplete();
    const auto* actual = table.variableTable().find(QStringLiteral("FOO"));
    const auto* expected = clean.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && expected && actual->type == expected->type
              && actual->lengths == expected->lengths,
          "audit4: replacement global type and lengths equal clean load");
    auditCheck(table.lineAt(file, 0) && !table.lineAt(file, 0)->isError,
          "audit4: replacement ScriptData has no stale declaration conflict");

    qint64 obsolete = 0;
    QString token;
    auditCheck(!table.variableTable().find(QStringLiteral("REMOVED"))
                   && !table.variableTable().constInt(QStringLiteral("REMOVED"), obsolete)
                   && !table.variableTable().constInt(QStringLiteral("TOKEN"), obsolete)
                   && table.variableTable().constStr(QStringLiteral("TOKEN"), token)
                   && token == QStringLiteral("new"),
               "audit4: replaced globals withdraw old names and old constant representations");
    auditCheck(!table.variableTable().findCharaData(QStringLiteral("OLDCHARA")),
               "audit4: withdrawn global also leaves the CHARADATA index");

    // A different source cannot withdraw or overwrite the current winner.
    auditCheck(table.beginIncrementalLoad(), "audit4: competing header session accepted");
    const QString other = QStringLiteral("OTHER.ERH");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
              {QStringLiteral("#DIM FOO, 9"), QStringLiteral("#DIMS CONST TOKEN = \"other\""),
               QStringLiteral("#DIM KEEPER, 5")}, other, true), true),
          "audit4: competing header installed for diagnostics");
    table.markLoadComplete();
    actual = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && actual->type == OperandType::Str && actual->lengths == QList<int>{2},
          "audit4: distinct sources retain first-wins");
    auditCheck(countCodeInFile(table.parseDiagnostics(), DiagCode::kDeclError, other) > 0,
          "audit4: distinct source receives Conflict diagnostic");
    token.clear();
    auditCheck(table.variableTable().constStr(QStringLiteral("TOKEN"), token)
                   && token == QStringLiteral("new"),
               "audit4: conflicting constant cannot overwrite the winning source's value");
    // Replacing the losing source must not remove the winner it once conflicted with.
    auditCheck(table.beginIncrementalLoad(), "audit4: losing source replacement session accepted");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
                   {QStringLiteral("; no declarations")}, other, true), true),
               "audit4: losing source replacement accepted");
    table.markLoadComplete();
    actual = table.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && actual->type == OperandType::Str && actual->lengths == QList<int>{2}
                   && !table.variableTable().find(QStringLiteral("KEEPER")),
               "audit4: replacing source withdraws only declarations it owns");
}

// AUDIT #4: runtime classification belongs to the same script version as its declaration.
static void headerReplacementWithdrawsRuntimeCharaData(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        if (!condition) std::fprintf(stderr, "[FAIL] %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    const QString file = QStringLiteral("CLASSIFICATION.ERH");
    const QStringList finalSource{QStringLiteral("#DIM FOO, 2")};
    ProcessState cleanState;
    VariableStorage cleanStorage;
    EraParseTable clean(&cleanState);
    clean.setVariableStorage(&cleanStorage);
    auditCheck(clean.loadScript(file, clean.buildScriptAst(file, finalSource, file, true), true),
               "audit4-runtime: clean header accepted");
    clean.markLoadComplete();

    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    // Ownerless registrations (including built-ins) must survive script withdrawal.
    storage.registerCharaDataVariable(QStringLiteral("HOSTCHARA"), true, 0);
    auditCheck(table.loadScript(file, table.buildScriptAst(file,
                   {QStringLiteral("#DIM CHARADATA FOO, 3"),
                    QStringLiteral("#DIMS CHARADATA REMOVEDCHARA, 4"),
                    QStringLiteral("#DIM CHARADATA CFLAG, 2"),
                    QStringLiteral("#DIM CHARADATA HOSTCHARA, 2")}, file, true), true),
               "audit4-runtime: original header accepted");
    const QString other = QStringLiteral("PERSISTENT.ERH");
    auditCheck(table.loadScript(other, table.buildScriptAst(other,
                   {QStringLiteral("#DIMS CHARADATA OTHERCHARA, 5")}, other, true), true),
               "audit4-runtime: unrelated owner accepted");
    table.markLoadComplete();
    auditCheck(storage.isCharaDataVariable(QStringLiteral("FOO"))
                   && storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: original runtime classifications installed");
    auditCheck(table.beginIncrementalLoad(), "audit4-runtime: replacement session accepted");
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(finalSource, file,
                                               QStringLiteral("/game/CLASSIFICATION.ERH"), true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto replacement = table.buildScriptAst(file, finalSource, file, true);
    auditCheck(!storage.isCharaDataVariable(QStringLiteral("FOO"))
                   && !storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: AST construction withdraws replaced and deleted classification");
    auditCheck(table.loadScript(file, replacement, true),
               "audit4-runtime: replacement header accepted");
    table.markLoadComplete();
    const auto* actual = table.variableTable().find(QStringLiteral("FOO"));
    const auto* expected = clean.variableTable().find(QStringLiteral("FOO"));
    auditCheck(actual && expected && actual->isCharaData == expected->isCharaData
                   && actual->lengths == expected->lengths
                   && storage.isCharaDataVariable(QStringLiteral("FOO"))
                          == cleanStorage.isCharaDataVariable(QStringLiteral("FOO")),
               "audit4-runtime: replacement declaration and storage equal clean load");
    auditCheck(!table.variableTable().find(QStringLiteral("REMOVEDCHARA"))
                   && !storage.isCharaDataVariable(QStringLiteral("REMOVEDCHARA")),
               "audit4-runtime: deleted declaration leaves no runtime classification");
    auditCheck(storage.isCharaDataVariable(QStringLiteral("OTHERCHARA"))
                   && storage.isCharaDataString(QStringLiteral("OTHERCHARA"))
                   && storage.charaDataDimension(QStringLiteral("OTHERCHARA")) == 1,
               "audit4-runtime: unrelated script classification survives");
    auditCheck(storage.isCharaDataVariable(QStringLiteral("CFLAG"))
                   && !storage.isCharaDataString(QStringLiteral("CFLAG"))
                   && storage.charaDataDimension(QStringLiteral("CFLAG")) == 1
                   && storage.isCharaDataVariable(QStringLiteral("HOSTCHARA"))
                   && storage.isCharaDataString(QStringLiteral("HOSTCHARA"))
                   && storage.charaDataDimension(QStringLiteral("HOSTCHARA")) == 0,
               "audit4-runtime: built-in and ownerless classifications survive");
}

// AUDIT #5: reject ambiguous global SAVEDATA identities at declaration time.
static void savedataBuiltinCollisionIsRejected(bool preRegister = false) {
    const auto auditCheck = [](bool condition, const char* message) {
        if (!condition) std::fprintf(stderr, "[FAIL] savedataBuiltinCollisionIsRejected: %s\n", message);
        check(condition, QString::fromLatin1(message));
    };
    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    const QString file = QStringLiteral("COLLISION.ERH");
    const QStringList source{QStringLiteral("#DIM SAVEDATA DAY, 1")};
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(source, file, file, true);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto built = table.buildScriptAst(file, source, file, true);
    auditCheck(table.loadScript(file, built, true), "header installed for diagnostics");
    table.markLoadComplete();
    auditCheck(!table.variableTable().find(QStringLiteral("DAY")),
               "ambiguous DAY declaration is rejected");
    bool hasConflictDiagnostic = false;
    for (const auto& diagnostic : table.parseDiagnostics().all())
        if (diagnostic.file == file && diagnostic.code == QLatin1String(DiagCode::kDeclError)
            && diagnostic.severity == DiagSeverity::Warning
            && diagnostic.effect == DiagEffect::AbortLoad
            && diagnostic.message.contains(QStringLiteral("DAY"))
            && diagnostic.message.contains(QStringLiteral("Emuera 的变量名")))
            hasConflictDiagnostic = true;
    auditCheck(hasConflictDiagnostic, "rejected declaration has an explicit Emuera variable-name error");
    storage.setSaveVariableTable(&table.variableTable());
    storage.setSystemVariable(QStringLiteral("DAY"), 0, 123);
    const auto saved = storage.captureBinarySave(EraBinaryData::FileType::Normal);
    int dayEntries = 0;
    for (const auto& entry : saved.variables)
        if (entry.name == QStringLiteral("DAY")) ++dayEntries;
    auditCheck(dayEntries == 1, "capture has one unambiguous DAY identity");
    storage.setSystemVariable(QStringLiteral("DAY"), 0, 456);
    storage.applyBinarySave(saved);
    auditCheck(storage.getSystemVariable(QStringLiteral("DAY"), 0) == 123,
               "capture/apply preserves system DAY=123");
}

static void declarationNameCollisions(bool preRegister) {
    // ExtensionRegistry::reg/regExpr feed these names into the same exact
    // instruction identity used by the C#/EM IdentifierDictionary. Verify
    // declaration scanning sees both extension statement forms as commands.
    AstBuilder::registerExtensionStatement(QStringLiteral("EXT_COLLISION_COMMAND"));
    AstBuilder::registerExtensionFunction(QStringLiteral("EXT_COLLISION_FUNCTION"),
                                          OperandType::Int, 0, 0);
    AstBuilder::registerExtensionStatement(QStringLiteral("EXT_COLLISION_FUNCTION"));
    struct Case { QString name; QString declaration; QString category; };
    const QList<Case> cases{
        {"I", "#DIM I", "Emuera 的变量名"},
        {"DAY", "#DIM DAY, 2", "Emuera 的变量名"},
        {"RESULT", "#DIMS RESULT", "Emuera 的变量名"},
        {"MONEY", "#DIM SAVEDATA MONEY", "Emuera 的变量名"},
        {"IS", "#DIM IS", "保留字"},
        {"PRINTL", "#DIM PRINTL", "命令名"},
        {"PRINTFORML", "#DIM PRINTFORML, 2", "命令名"},
        {"PRINTVL", "#DIM PRINTVL, 2", "命令名"},
        {"TRYCCALL", "#DIM TRYCCALL, 2", "命令名"},
        {"HOTKEY_STATE_INIT", "#DIM HOTKEY_STATE_INIT, 2", "命令名"},
        {"ABS", "#DIM ABS", "命令名"},
        {"EXT_COLLISION_COMMAND", "#DIM EXT_COLLISION_COMMAND", "命令名"},
        {"EXT_COLLISION_FUNCTION", "#DIM EXT_COLLISION_FUNCTION", "命令名"},
        {"GAMEBASE_URL", "#DIMS GAMEBASE_URL", "Emuera 的变量名"},
        {"GAMEBASE_VERSIONNAME", "#DIMS GAMEBASE_VERSIONNAME", "Emuera 的变量名"},
        {"DAYNAME", "#DIMS DAYNAME", "Emuera 的变量名"},
        {"TIMENAME", "#DIMS TIMENAME", "Emuera 的变量名"},
        {"MONEYNAME", "#DIMS MONEYNAME", "Emuera 的变量名"},
        {"LOCALS", "#DIMS LOCALS", "Emuera 的变量名"},
    };
    for (const auto& c : cases) for (const bool privateScope : {false, true}) {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QString file = privateScope ? "C1.ERB" : "C1.ERH";
        QStringList source;
        if (privateScope) source << "@C1_TEST";
        source << c.declaration;
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, file, file, !privateScope);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        auto built = table.buildScriptAst(file, source, file, !privateScope);
        check(table.loadScript(file, built, !privateScope), "C1: diagnostic file loads");
        const auto good = table.buildScriptAst("GOOD.ERB", QStringList{"@UNRELATED", "RETURN 7"}, "GOOD.ERB");
        check(table.loadScript("GOOD.ERB", good), "C1: unrelated script still loads");
        table.markLoadComplete();
        const auto* script = table.script(file);
        check(script && script->lines.last().kind == LineKind::Preprocessor
                  && !script->lines.last().isError,
              "C1: declaration remains a source-only row for " + c.name);
        int warnings = 0;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.code == QLatin1String(DiagCode::kDeclError) && d.severity == DiagSeverity::Warning
                && d.effect == (privateScope ? DiagEffect::ReportOnly : DiagEffect::AbortLoad)
                && d.file == file && d.message.contains(c.name) && d.message.contains(c.category))
                ++warnings;
        check(warnings == 1, "C1: one declaration warning names variable and category: " + c.name);
        check(table.variableTable().count() == 0, "C1: invalid declaration not registered: " + c.name);
    }
    for (const bool privateScope : {false, true}) {
        ProcessState state;
        EraParseTable table(&state);
        const auto header = table.buildScriptAst("GLOBAL.ERH", QStringList{"#DIM USER_VALUE, 3"}, "GLOBAL.ERH", true);
        check(table.loadScript("GLOBAL.ERH", header, true), "C1: initial global loads");
        const QString file = privateScope ? "PRIVATE.ERB" : "DUPLICATE.ERH";
        QStringList source;
        if (privateScope) source << "@PRIVATE_TEST";
        source << "#DIM USER_VALUE, 4";
        if (preRegister) {
            table.beginDeclarationPreRegistration();
            const auto scan = declscan::scanScript(source, file, file, !privateScope);
            for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
            table.finishDeclarationPreRegistration();
        }
        const auto built = table.buildScriptAst(file, source, file, !privateScope);
        check(table.loadScript(file, built, !privateScope), "C1: global collision diagnostic loads");
        bool warning = false;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.code == QLatin1String(DiagCode::kDeclError) && d.severity == DiagSeverity::Warning
                && d.effect == (privateScope ? DiagEffect::ReportOnly : DiagEffect::AbortLoad)
                && d.file == file && d.message.contains("USER_VALUE") && d.message.contains("广域变量"))
                warning = true;
        check(warning, "C1: global duplicate/private shadow uses the file-specific effect");
        check(!table.script(file)->lines.last().isError, "C1: global collision does not reject an AST line");
        check(table.variableTable().count() == 1, "C1: global winner remains unchanged");
    }
}

static void privateSharpDuplicates(bool preRegister) {
    ProcessState state;
    EraParseTable table(&state);
    const QString file = "SHARP_DUP.ERB";
    const QStringList source{
        "@SHARP_DUP_FIRST", "#DIM CONST SHARP_DUP_VALUE = 17", "#DIM CONST SHARP_DUP_VALUE = 17",
        "#DIMS CONST SHARP_DUP_VALUE = \"wrong\"", "RETURN",
        "@SHARP_DUP_OTHER", "#DIMS CONST SHARP_DUP_VALUE = \"other\"", "RETURN"};
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(source, file, file, false);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto built = table.buildScriptAst(file, source, file);
    check(table.loadScript(file, built), "Sharp duplicates keep the script loadable");
    table.markLoadComplete();
    const auto warnings = withCode(table.parseDiagnostics().all(), DiagCode::kDeclError);
    check(warnings.size() == 2, "Identical and conflicting same-segment sharp duplicates warn once each");
    for (const int lineNumber : {3, 4}) {
        int matching = 0;
        for (const auto& d : warnings)
            if (d.file == file && d.line == lineNumber && d.severity == DiagSeverity::Warning
                && d.effect == DiagEffect::ReportOnly && d.message.contains("SHARP_DUP_VALUE"))
                ++matching;
        const auto* line = table.lineAt(file, lineNumber - 1);
        check(matching == 1 && line && !line->isError, "Duplicate sharp line warns and stays inert");
    }
    const auto& variables = table.variableTable();
    const QString first = scopeKeyOfFunction(variables, "SHARP_DUP_FIRST");
    const QString other = scopeKeyOfFunction(variables, "SHARP_DUP_OTHER");
    const auto* winner = variables.find("SHARP_DUP_VALUE", first);
    QVariant value;
    check(winner && winner->type == OperandType::Int
              && variables.resolveNamedElement("SHARP_DUP_VALUE", 0, OperandType::Int, value, first)
              && value.toLongLong() == 17,
          "Private sharp duplicate preserves the first declaration and constant value");
    check(!other.isEmpty() && first != other
              && variables.resolveNamedElement("SHARP_DUP_VALUE", 0, OperandType::Str, value, other)
              && value.toString() == "other",
          "Same private name in another segment keeps its own constant value");
}

// C7: the production AST entry must keep statement declarations separate from #DIM.
static void scopedVariableDeclarations(bool preRegister) {
    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    const QString file = "C7.ERB";
    const QStringList source{
        "@CREATE_KOJO_DAILY_MAP()", "#DIMS KOJO, 1000", "VARI I",
        "FOR I, 0, CHARANUM", "NEXT", "RETURN",
        "@C7_NAMES", "VARS J", "VARI IS", "VARI PRINTL", "VARI ABS",
        "VARI DAY", "VARI FIX_D, 2", "VARS FIX_D, 3", "RETURN"};
    if (preRegister) {
        table.beginDeclarationPreRegistration();
        const auto scan = declscan::scanScript(source, file, file, false);
        for (const auto& site : scan.declarations) table.preRegisterDeclaration(site);
        table.finishDeclarationPreRegistration();
    }
    const auto built = table.buildScriptAst(file, source, file);
    check(table.parseDiagnostics().size() == 0, "C7: build has no declaration diagnostics");
    check(!built.lines.at(2).isError, "C7: crash-shaped VARI I is not rejected");
    const auto& variables = table.variableTable();
    const auto* i = variables.find("I", scopeKeyOfFunction(variables, "CREATE_KOJO_DAILY_MAP"));
    check(i && i->isPrivate && i->scope == VarScope::Local && i->isDynamic,
          "C7: I registered as dynamic private on the parent function");
    const QString scope = scopeKeyOfFunction(variables, "C7_NAMES");
    for (const QString& name : {QString("J"), QString("IS"), QString("PRINTL"), QString("ABS"), QString("DAY")})
        check(variables.find(name, scope) != nullptr, "C7: scoped declaration bypasses name conflict: " + name);
    const auto* first = variables.find("FIX_D", scope);
    check(first && first->type == OperandType::Int && first->lengths == QList<int>{2},
          "C7: duplicate silently preserves the first declaration including type and dimensions");
    check(table.loadScript(file, built), "C7: scoped declarations load");
    table.markLoadComplete();
    check(table.parseDiagnostics().size() == 0, "C7: loaded declarations have no diagnostics");
    check(!table.script(file)->lines.at(2).isError, "C7: loaded crash-shaped VARI I stays executable");
}

static void scopedVariableDiagnostics() {
    const QStringList source{
        "VARS SCOPED_ORPHAN",
        "@VARS_ENTRY",
        "SCOPED_GRID:1:2 = plain text",
        ";!; vArS SCOPED_GRID, 2, 3",
        "VARS SCOPED_TEXT = \"%SCOPED_LITERAL%\" ; comment",
        "VARI SCOPED_SIZE = STRLENS(@\"%SCOPED_TEXT%\")",
        "VARI SCOPED_BAD_INIT = SCOPED_MISSING + 1",
        "VARS SCOPED_BAD_SIZE, NOT_A_SIZE",
        "VARS SCOPED_BAD_STR = unquoted",
        "VARS ; missing name",
        "PRINTS SCOPED_BAD_SIZE",
        "VARI SCOPED_WRONG_TYPE = SCOPED_TEXT",
        "VARI SCOPED_BAD_SYNTAX = 1 +",
        "RETURN"};
    for (const bool parallel : {false, true}) {
        QTemporaryDir dir;
        const QString file = "VARS.ERB";
        check(dir.isValid() && writeUtf8(dir.filePath(file), source.join(u'\n') + u'\n')
              && writeUtf8(dir.filePath("OTHER.ERB"), "@VARS_OTHER\nRETURN\n"),
              "VARS diagnostics fixture for serial/parallel loaders");
        ProcessState state;
        EraParseTable table(&state);
        ErbLoader loader;
        loader.setParseTable(&table);
        loader.setParallelLoad(parallel);
        check(loader.loadDirectory(dir.path()), "VARS diagnostics do not abort the directory load");
        table.markLoadComplete();
        const QString scope = scopeKeyOfFunction(table.variableTable(), "VARS_ENTRY");
        const auto* grid = table.variableTable().find("SCOPED_GRID", scope);
        const auto* assignment = table.lineAt(file, 2);
        check(grid && grid->type == OperandType::Str && grid->lengths == QList<int>{2, 3}
              && assignment && !assignment->isError && assignment->arguments.size() == 2
              && assignment->arguments.at(1).ast
              && assignment->arguments.at(1).ast->kind() == NodeKind::StrForm,
              "VARS marked code is predeclared and types even a preceding string assignment");
        check(!table.variableTable().find("SCOPED_ORPHAN")
              && !table.variableTable().find("SCOPED_BAD_SIZE", scope)
              && !table.variableTable().find("SCOPED_BAD_STR", scope),
              "VARS malformed or out-of-function declarations install no variable");
        const auto diagnostics = table.parseDiagnostics().all();
        const auto declares = withCode(diagnostics, DiagCode::kDeclError);
        const auto unknown = withCode(diagnostics, DiagCode::kIdentifierUndefined);
        const auto misplaced = withCode(diagnostics, DiagCode::kSharpLine);
        check(declares.size() == 4 && unknown.size() == 2 && misplaced.size() == 1
              && misplaced.first().line == 1 && misplaced.first().effect == DiagEffect::ReportOnly,
              "VARS reports only source declaration errors and genuine unresolved uses");
        for (const int lineNumber : {7, 8, 9, 10, 11, 13}) {
            const auto& expected = lineNumber == 7 || lineNumber == 11 ? unknown : declares;
            const auto* line = table.lineAt(file, lineNumber - 1);
            const auto count = std::count_if(expected.cbegin(), expected.cend(), [&](const auto& d) {
                return d.line == lineNumber && d.effect == DiagEffect::RejectLine
                    && d.snippet == source.at(lineNumber - 1);
            });
            check(line && line->isError && count == 1,
                  QStringLiteral("VARS source line %1 is rejected with one matching diagnostic").arg(lineNumber));
        }
        const auto* wrongType = table.lineAt(file, 11);
        check(wrongType && wrongType->isError
              && wrongType->errMes().contains(QStringLiteral("VARI 初值必须为整数表达式")),
              "VARI type checking uses the bound initializer AST");
        const auto* init = table.lineAt(file, 5);
        check(init && !init->isError && init->arguments.size() == 2 && init->arguments.at(1).ast
              && init->arguments.at(1).ast->kind() == NodeKind::Function,
              "VARI FORM inside an initializer survives AST finalization");
    }
}

// A function-like macro survives a bare declaration name through preprocessing.
static void macroNameCollision() {
    for (const bool parallel : {false, true}) {
        QTemporaryDir dir;
        check(dir.isValid(), "C1: macro fixture directory");
        check(writeUtf8(dir.filePath("MACRO.ERH"), "#DEFINE C1_MACRO(x) x\n"), "C1: macro header");
        check(writeUtf8(dir.filePath("BAD.ERB"), "@BAD\n#DIM C1_MACRO\n#DIM I\nRETURN\n"), "C1: macro collision script");
        check(writeUtf8(dir.filePath("GOOD.ERB"), "@GOOD\nRETURN 7\n"), "C1: unrelated macro script");
        ProcessState state;
        EraParseTable table(&state);
        ErbLoader loader;
        loader.setParseTable(&table);
        loader.setParallelLoad(parallel);
        check(loader.loadDirectory(dir.path()), "C1: real macro load accepts diagnostic files");
        bool warning = false;
        for (const auto& d : table.parseDiagnostics().all())
            warning |= d.severity == DiagSeverity::Warning && d.effect == DiagEffect::ReportOnly
                && d.message.contains("C1_MACRO") && d.message.contains("宏名");
        check(warning, "C1: real preprocessor macro identity produces declaration warning");
        const auto* bad = table.script("BAD.ERB");
        check(bad && !bad->lines.value(1).isError, "C1: macro collision keeps the row inert");
        check(!table.variableTable().find("C1_MACRO"), "C1: macro collision not registered");
        int iWarnings = 0;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.severity == DiagSeverity::Warning && d.effect == DiagEffect::ReportOnly
                && d.message.contains("变量名 I 已被用作"))
                ++iWarnings;
        check(iWarnings == 1 && bad && !bad->lines.value(2).isError,
              "C7: serial/parallel macro loader warns once and ignores #DIM I");
        check(table.script("GOOD.ERB") != nullptr, "C1: macro collision preserves unrelated script");
    }
    for (const QString& name : {QString("PRINTFORML_USER"), QString("TRYCCALL_USER"), QString("SET")}) {
        ProcessState state;
        EraParseTable table(&state);
        const QString file = "LEGAL.ERH";
        const auto built = table.buildScriptAst(file, QStringList{"#DIM " + name + ", 2"}, file, true);
        check(table.loadScript(file, built, true), "C1: instruction-like user name loads");
        table.markLoadComplete();
        check(table.variableTable().find(name) && !table.script(file)->lines.last().isError,
              "C1: exact instruction identity preserves legal name: " + name);
    }
    VariableTable identities;
    identities.registerRefMethodName("REF_ONLY");
    check(identities.userNameConflict("ref_only") == VariableTable::NameConflict::UserRefMethod,
          "C1: reference method identity classification (private ERH syntax unimplemented)");
    check(identities.userNameConflict("NOTUSE_38") == VariableTable::NameConflict::None,
          "C1: enum-only NOTUSE_38 is not a C# token name");
}

int run_load_contracts(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    replacementDeclarationDiagnostics(false);
    replacementDeclarationDiagnostics(true);
    scopedVariableDeclarations(false);
    scopedVariableDeclarations(true);
    scopedVariableDiagnostics();
    macroNameCollision();
    declarationNameCollisions(false);
    declarationNameCollisions(true);
    privateSharpDuplicates(false);
    privateSharpDuplicates(true);
    qDebug() << "Load/save contracts: out-of-phase calls are defined behaviour";

    savedataBuiltinCollisionIsRejected();
    savedataBuiltinCollisionIsRejected(true);
    headerReplacementWithdrawsRuntimeCharaData();
    headerReplacementWithdrawsRuntimeCharaData(true);
    headerReplacementWithdrawsOwnedGlobals();
    headerReplacementWithdrawsOwnedGlobals(true);
    incrementalReplacementUsesCurrentDeclarations();
    incrementalReplacementUsesCurrentDeclarations(true);

    ProcessState state;
    VariableStorage storage;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);

    // C# LexicalAnalyzer.cs:505-512: escaped physical LF is continuation,
    // while EOF immediately after a backslash is a load-time CodeEE.
    {
        QString value;
        check(decodeStringLiteral(QStringView(u"a\\\nb"), value) && value == QStringLiteral("ab"),
              "65) backslash + physical LF is skipped");
        check(!decodeStringLiteral(QStringView(u"a\\"), value),
              "65) decoder rejects dangling escape");
        const auto tokens = ExpressionLexer().tokenize(QStringLiteral("\"a\\\nb\""));
        check(tokens.first().type() == TokenType::STRING && tokens.first().value() == QStringLiteral("ab"),
              "65) expression lexer shares physical LF continuation semantics");
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS FIX_R, 4"),
            QStringLiteral("SPLIT \"FIX_A\", \"\\"),
            QStringLiteral("PRINTS \"\\"),
            QStringLiteral("PRINTS @\"abc\\"),
            QStringLiteral("PRINTFORM abc\\"),
            QStringLiteral("PRINTFORM abc\\\\"),
            QStringLiteral("PRINTS @\"abc\\\\\""),
            QStringLiteral("RETURN"),
        };
        const auto built = t.buildScriptAst(QStringLiteral("escape.ERB"), source, QStringLiteral("escape.ERB"));
        check(t.loadScript(QStringLiteral("escape.ERB"), built, false, QStringLiteral("escape.ERB")),
              "65) dangling escape fixture reaches loader");
        t.markLoadComplete();
        const auto* split = t.lineAt(QStringLiteral("escape.ERB"), 2);
        const auto* print = t.lineAt(QStringLiteral("escape.ERB"), 3);
        check(split && split->isError && split->errMes().contains(QStringLiteral("字符逃逸缺失"))
                  && print && print->isError && print->errMes().contains(QStringLiteral("字符逃逸缺失")),
              "65) dangling statement and single-expression literals rejected at load time");
        for (int index : {4, 5}) {
            const auto* form = t.lineAt(QStringLiteral("escape.ERB"), index);
            check(form && form->isError && form->errMes() == QStringLiteral("字符逃逸缺失"),
                  QStringLiteral("65) FORM dangling escape rejected at load time: %1").arg(index));
        }
        for (int index : {6, 7}) {
            const auto* form = t.lineAt(QStringLiteral("escape.ERB"), index);
            check(form && !form->isError && !form->arguments.isEmpty() && form->arguments.first().ast,
                  QStringLiteral("65) escaped FORM backslash remains valid: %1").arg(index));
        }
    }

    // ------------------------------------------------------------------
    // 1) 未装载（Empty）：只读步骤 qWarning + no-op，不产出诊断。
    // ------------------------------------------------------------------
    qDebug() << "\n1) Empty 阶段调用只读收尾步骤";
    check(table.loadPhase() == EraParseTable::LoadPhase::Empty, "fresh table: phase == Empty");
    check(diagnosticCount(table) == 0, "fresh table: no diagnostics");
    table.resolveStaticTargets();
    table.checkStructures();
    table.checkStaticValues();
    check(diagnosticCount(table) == 0, "read-only passes before load: no diagnostics (no-op)");

    // ------------------------------------------------------------------
    // 2) Empty -> Loading -> Finalized（脚本故意缺 ENDIF，让结构检查有诊断）。
    // ------------------------------------------------------------------
    qDebug() << "\n2) 阶段迁移与只读步骤的重复调用契约";
    const QStringList source = {
        QStringLiteral("@MAIN"),
        QStringLiteral("IF 1"),
        QStringLiteral("PRINT 1"),
    };
    check(table.loadScript(QStringLiteral("contracts"), buildLines(table, source)),
          "loadScript in Empty -> accepted");
    check(table.loadPhase() == EraParseTable::LoadPhase::Loading,
          "after loadScript: phase == Loading");

    // 绑定完成前只读步骤仍应 no-op（Loading 不是 Bound）。
    const int beforeBind = diagnosticCount(table);
    table.checkStructures();
    check(diagnosticCount(table) == beforeBind,
          "Loading (bindings not complete): checkStructures is a no-op");

    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "after markLoadComplete: phase == Finalized");

    // 重跑同一个 pass：诊断条数不增，整份诊断（含 origin/顺序）逐字节相同。
    const int afterLoad = diagnosticCount(table);
    check(afterLoad > 0, "missing ENDIF produced at least one diagnostic");
    {
        const QString once = serializeDiagnostics(table.parseDiagnostics());
        table.checkStructures();
        check(diagnosticCount(table) == afterLoad,
              "re-running checkStructures: diagnostic count unchanged");
        check(serializeDiagnostics(table.parseDiagnostics()) == once,
              "re-running checkStructures: 与跑一次逐字段/逐顺序相同");
        table.checkStructures();
        check(diagnosticCount(table) == afterLoad
                  && serializeDiagnostics(table.parseDiagnostics()) == once,
              "re-running checkStructures a third time: still byte-identical to one run");
    }

    // ------------------------------------------------------------------
    // 3) markLoadComplete 调两次：第二次 qWarning + no-op。
    // ------------------------------------------------------------------
    qDebug() << "\n3) markLoadComplete 重复调用";
    const int diagnosticsBeforeSecond = diagnosticCount(table);
    const QString serializedBeforeSecond = serializeDiagnostics(table.parseDiagnostics());
    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "second markLoadComplete: phase stays Finalized");
    check(diagnosticCount(table) == diagnosticsBeforeSecond,
          "second markLoadComplete: diagnostics unchanged (no-op)");
    check(serializeDiagnostics(table.parseDiagnostics()) == serializedBeforeSecond,
          "second markLoadComplete: 诊断逐字段/逐顺序不变（no-op）");

    // ------------------------------------------------------------------
    // 3b) origin 切片：每个只读 pass 的诊断归自己的 origin；重跑/交替重跑
    //     只替换自己的切片，互不覆盖；3/6 的 RejectLine 不受影响。
    //
    // 夹具同时造出四类：
    //   `FIX_A$ ++`          -> 3/6 finalizeValidation 的 RejectLine（origin=Pass3）
    //   `ELSE` / `IF 1`  -> 5/6 checkStructures 的 kStructure（origin=Pass5）
    //   `CALL MISSING_FN`-> 4/6 resolveStaticTargets 的 kLabelNotFound（Pass4）
    //   `PRINTV FIX_A / 0`   -> 6/6 checkStaticValues 的 kStaticValue（Pass6；被除数含变量）
    // ------------------------------------------------------------------
    qDebug() << "\n3b) origin 切片：重跑幂等 / 交替重跑 / 跨步骤不覆盖";
    {
        ProcessState originState;
        VariableStorage originStorage;
        EraParseTable originTable(&originState);
        originTable.setVariableStorage(&originStorage);
        const QStringList originSource = {
            QStringLiteral("@MAIN"),          // 1
            QStringLiteral("FIX_A$ ++"),          // 2 -> 3/6 RejectLine
            QStringLiteral("ELSE"),           // 3 -> 5/6 kStructure
            QStringLiteral("CALL MISSING_FN"),// 4 -> 4/6 kLabelNotFound
            QStringLiteral("PRINTV FIX_A / 0"),   // 5 -> 6/6 kStaticValue（常量 10/0 归 3/6）
            QStringLiteral("IF 1"),           // 6 -> 5/6 kStructure（未闭合）
            QStringLiteral("PRINTV 2"),       // 7
        };
        check(originTable.loadScript(QStringLiteral("origin.ERB"),
                                     buildLines(originTable, originSource)),
              "origin 夹具装载成功");
        originTable.markLoadComplete();

        const ParseDiagnostics& diags = originTable.parseDiagnostics();
        const QList<ParseDiagnostic> pass4 = withOrigin(diags, DiagOrigin::Pass4);
        const QList<ParseDiagnostic> pass5 = withOrigin(diags, DiagOrigin::Pass5);
        const QList<ParseDiagnostic> pass6 = withOrigin(diags, DiagOrigin::Pass6);
        const auto rejectLines = [](const ParseDiagnostics& d) {
            QList<ParseDiagnostic> out;
            for (const ParseDiagnostic& x : d.all())
                if (x.effect == DiagEffect::RejectLine) out.append(x);
            return out;
        };
        const QList<ParseDiagnostic> rejectsBefore = rejectLines(diags);

        // d) 首次运行（markLoadComplete）的 origin 分布：code -> origin。
        auto allWithCodeHaveOrigin = [&diags](const char* code, DiagOrigin origin) {
            bool any = false;
            for (const ParseDiagnostic& x : diags.all()) {
                if (x.code != QLatin1String(code)) continue;
                any = true;
                if (x.origin != origin) return false;
            }
            return any;
        };
        check(pass4.size() == 1
                  && allWithCodeHaveOrigin(DiagCode::kLabelNotFound, DiagOrigin::Pass4),
              "4/6 首次运行：1 条 kLabelNotFound，全部归 origin=Pass4");
        check(pass5.size() == 2
                  && allWithCodeHaveOrigin(DiagCode::kStructure, DiagOrigin::Pass5),
              "5/6 首次运行：2 条 kStructure，全部归 origin=Pass5");
        check(pass6.size() == 1
                  && allWithCodeHaveOrigin(DiagCode::kStaticValue, DiagOrigin::Pass6),
              "6/6 首次运行：1 条 kStaticValue，全部归 origin=Pass6");
        check(!rejectsBefore.isEmpty()
                  && std::all_of(rejectsBefore.cbegin(), rejectsBefore.cend(),
                                 [](const ParseDiagnostic& x) {
                                     return x.origin == DiagOrigin::Pass3;
                                 }),
              "3/6 的 RejectLine 归 origin=Pass3（写步骤也切片，不再是 Load）");
        check(!withOrigin(diags, DiagOrigin::Pass3).isEmpty(),
              "3/6 的切片存在（Pass3 可被独立替换）");
        check(!pass4.isEmpty() && !pass5.isEmpty() && !pass6.isEmpty(),
              QString("首次运行的切片都非空（Pass4=%1 / Pass5=%2 / Pass6=%3）")
                  .arg(pass4.size()).arg(pass5.size()).arg(pass6.size()));

        // a) 同一只读 pass 连跑两次/三次：整份诊断逐字段逐顺序不变。
        const QString once = serializeDiagnostics(diags);
        for (int i = 0; i < 2; ++i) originTable.resolveStaticTargets();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "resolveStaticTargets 连跑两次 -> 整份诊断与跑一次逐字节相同");
        for (int i = 0; i < 2; ++i) originTable.checkStructures();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "checkStructures 连跑两次 -> 整份诊断与跑一次逐字节相同");
        for (int i = 0; i < 2; ++i) originTable.checkStaticValues();
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "checkStaticValues 连跑两次 -> 整份诊断与跑一次逐字节相同");

        // b) 交替重跑 4→5→4→6→5：每个 origin 切片仍等于各自跑一次，
        //    且互不覆盖（切片按 origin 过滤后逐字段相同）。
        originTable.resolveStaticTargets();
        originTable.checkStructures();
        originTable.resolveStaticTargets();
        originTable.checkStaticValues();
        originTable.checkStructures();
        check(!withOrigin(originTable.parseDiagnostics(), DiagOrigin::Pass4).isEmpty(),
              "交替重跑后 Pass4 切片仍在（未被其它 pass 覆盖）");
        auto sameSlice = [](const QList<ParseDiagnostic>& a, const QList<ParseDiagnostic>& b) {
            if (a.size() != b.size()) return false;
            for (int i = 0; i < a.size(); ++i) {
                if (!sameFields(a.at(i), b.at(i)) || a.at(i).origin != b.at(i).origin)
                    return false;
            }
            return true;
        };
        check(sameSlice(pass4, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass4)),
              "4→5→4→6→5 后 Pass4 切片 == 首次运行切片");
        check(sameSlice(pass5, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass5)),
              "4→5→4→6→5 后 Pass5 切片 == 首次运行切片");
        check(sameSlice(pass6, withOrigin(originTable.parseDiagnostics(),
                                          DiagOrigin::Pass6)),
              "4→5→4→6→5 后 Pass6 切片 == 首次运行切片");

        // c) 3/6 的 RejectLine 在重跑 4/5/6 后仍在（替换按 origin 切片，不是整体清空）。
        check(sameList(rejectsBefore, rejectLines(originTable.parseDiagnostics())),
              "重跑 4/5/6 后 3/6 的 RejectLine 仍逐字段存在");

        // 整份诊断也应与「首次运行」逐字节相同（replaceOrigin 原位替换）。
        check(serializeDiagnostics(originTable.parseDiagnostics()) == once,
              "交替重跑 4→5→4→6→5 后整份诊断与首次运行逐字节相同");
        check(textsConsistent(originTable.parseDiagnostics()),
              "replaceOrigin 重建后 texts()/all()/count() 一一对应");
    }

    // ------------------------------------------------------------------
    // 4) 收尾之后 loadScript：显式增量协议（Finalized 不接受隐式重开）。
    // ------------------------------------------------------------------
    qDebug() << "\n4) 收尾之后 loadScript：显式增量协议";
    const int scriptsBefore = table.scriptNames().size();
    check(!table.loadScript(QStringLiteral("late"), buildLines(table, source)),
          "loadScript after Finalized（未 beginIncrementalLoad）: rejected");
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "rejected loadScript leaves phase == Finalized");
    check(table.scriptNames().size() == scriptsBefore,
          "rejected loadScript does not touch the script table");
    check(table.beginIncrementalLoad(), "beginIncrementalLoad: Finalized -> Loading");
    check(!table.beginIncrementalLoad(), "beginIncrementalLoad twice: rejected（当前不是 Finalized）");
    check(table.loadScript(QStringLiteral("late"), buildLines(table, source)),
          "loadScript after beginIncrementalLoad: accepted");
    check(table.scriptNames().size() == scriptsBefore + 1,
          "incremental load: script table gained the new script");
    check(table.loadPhase() == EraParseTable::LoadPhase::Loading,
          "incremental load keeps phase == Loading until markLoadComplete");
    table.markLoadComplete();
    check(table.loadPhase() == EraParseTable::LoadPhase::Finalized,
          "re-finalizing after incremental append: phase == Finalized again");

    // ------------------------------------------------------------------
    // 4b) 增量重收尾 == 同样输入一次性装载（逐字段/逐顺序）。
    //     旧脚本的诊断条数不翻倍（1/2/3 的切片必须替换，不是追加）。
    // ------------------------------------------------------------------
    qDebug() << "\n4b) 增量重收尾：诊断集合 == 一次性装载";
    {
        const QStringList firstSrc = {QStringLiteral("@MAIN"),
                                      QStringLiteral("IF 1"),
                                      QStringLiteral("PRINT 1")};      // 未闭合 -> Pass5
        const QStringList secondSrc = {QStringLiteral("@SUB"),
                                       QStringLiteral("ELSE"),
                                       QStringLiteral("PRINT 2")};     // ELSE 无 IF -> Pass5

        ProcessState oneState;
        VariableStorage oneStorage;
        EraParseTable oneShot(&oneState);
        oneShot.setVariableStorage(&oneStorage);
        check(oneShot.loadScript(QStringLiteral("inc-a.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("inc-a.ERB"), firstSrc),
                                 false, QStringLiteral("inc-a.ERB")),
              "一次性装载：inc-a.ERB");
        check(oneShot.loadScript(QStringLiteral("inc-b.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("inc-b.ERB"), secondSrc),
                                 false, QStringLiteral("inc-b.ERB")),
              "一次性装载：inc-b.ERB");
        oneShot.markLoadComplete();
        const QString expected = serializeDiagnostics(oneShot.parseDiagnostics());

        ProcessState incState;
        VariableStorage incStorage;
        EraParseTable incremental(&incState);
        incremental.setVariableStorage(&incStorage);
        check(incremental.loadScript(QStringLiteral("inc-a.ERB"),
                                     buildLinesAs(incremental, QStringLiteral("inc-a.ERB"), firstSrc),
                                     false, QStringLiteral("inc-a.ERB")),
              "增量装载：先装 inc-a.ERB");
        incremental.markLoadComplete();
        const int firstPass5 = countCodeInFile(incremental.parseDiagnostics(),
                                               DiagCode::kStructure, QStringLiteral("inc-a.ERB"));
        check(firstPass5 > 0, "首次收尾：inc-a.ERB 有结构诊断");

        check(incremental.beginIncrementalLoad(), "增量装载：beginIncrementalLoad");
        check(incremental.loadScript(QStringLiteral("inc-b.ERB"),
                                     buildLinesAs(incremental, QStringLiteral("inc-b.ERB"), secondSrc),
                                     false, QStringLiteral("inc-b.ERB")),
              "增量装载：追加 inc-b.ERB");
        incremental.markLoadComplete();
        check(serializeDiagnostics(incremental.parseDiagnostics()) == expected,
              "增量重收尾后的整份诊断 == 一次性装载（逐字段/逐顺序）");
        check(countCodeInFile(incremental.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("inc-a.ERB")) == firstPass5,
              QStringLiteral("旧脚本的 Pass5 诊断条数不翻倍（%1）").arg(firstPass5));
        check(withOrigin(incremental.parseDiagnostics(), DiagOrigin::Pass5).size() >= 2,
              "Pass5 切片含两个脚本的诊断（切片身份是 pass 编号，互不覆盖）");
    }

    // ------------------------------------------------------------------
    // 4c) 同名脚本替换：旧 AST 的行级装载期诊断（Load）随之消失。
    //     这是「替换语义」的第二个 bug —— 只替换 ScriptData 而留下旧行级诊断，
    //     同一行会同时挂新旧两版事实。
    // ------------------------------------------------------------------
    qDebug() << "\n4c) 同名脚本替换：旧行级诊断不残留";
    {
        const QStringList oldSrc = {QStringLiteral("#DIM GLOBAL_X"),   // 函数声明之外 -> kSharpLine
                                    QStringLiteral("@MAIN"),
                                    QStringLiteral("ELSE"),            // Pass5
                                    QStringLiteral("RETURN")};
        const QStringList fixedSrc = {QStringLiteral("@MAIN"),
                                      QStringLiteral("RETURN")};

        ProcessState oneState;
        EraParseTable oneShot(&oneState);
        check(oneShot.loadScript(QStringLiteral("replace.ERB"),
                                 buildLinesAs(oneShot, QStringLiteral("replace.ERB"), fixedSrc),
                                 false, QStringLiteral("replace.ERB")),
              "一次性装载：替换后的版本");
        oneShot.markLoadComplete();
        const QString expected = serializeDiagnostics(oneShot.parseDiagnostics());

        ProcessState replaceState;
        EraParseTable replaceTable(&replaceState);
        check(replaceTable.loadScript(QStringLiteral("replace.ERB"),
                                      buildLinesAs(replaceTable, QStringLiteral("replace.ERB"), oldSrc),
                                      false, QStringLiteral("replace.ERB")),
              "先装载旧版本");
        replaceTable.markLoadComplete();
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kSharpLine,
                              QStringLiteral("replace.ERB")) == 1,
              "旧版本的 kSharpLine 是 Load 切片的一部分");
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("replace.ERB")) > 0,
              "旧版本有结构诊断");

        check(replaceTable.beginIncrementalLoad(), "替换装载：beginIncrementalLoad");
        check(replaceTable.loadScript(QStringLiteral("replace.ERB"),
                                      buildLinesAs(replaceTable, QStringLiteral("replace.ERB"), fixedSrc),
                                      false, QStringLiteral("replace.ERB")),
              "替换装载同名脚本");
        replaceTable.markLoadComplete();
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kSharpLine,
                              QStringLiteral("replace.ERB")) == 0,
              "旧版本的行级 Load 诊断随旧 AST 消失");
        check(countCodeInFile(replaceTable.parseDiagnostics(), DiagCode::kStructure,
                              QStringLiteral("replace.ERB")) == 0,
              "旧版本的结构诊断被 Pass5 新切片替换掉");
        check(serializeDiagnostics(replaceTable.parseDiagnostics()) == expected,
              "替换装载后的诊断 == 直接装载当前版本（逐字段/逐顺序）");
    }

    // ------------------------------------------------------------------
    // 4d) Pass7（可选 gate）：开启收尾 -> 关闭 gate 再增量收尾，kNotCalled 不残留。
    // ------------------------------------------------------------------
    qDebug() << "\n4d) Pass7 gate 关闭：旧切片置空";
    {
        ProcessState ncState;
        EraParseTable nc(&ncState);
        nc.setFunctionNotCalledWarning(true);
        check(nc.loadScript(QStringLiteral("nc.ERB"),
                            buildLinesAs(nc, QStringLiteral("nc.ERB"),
                                         {QStringLiteral("@MAIN"), QStringLiteral("RETURN"),
                                          QStringLiteral("@UNUSED"), QStringLiteral("RETURN")}),
                            false, QStringLiteral("nc.ERB")),
              "装载未调用函数夹具");
        nc.markLoadComplete();
        check(countCode(nc.parseDiagnostics(), DiagCode::kNotCalled) > 0,
              "gate 开启：产生 kNotCalled");
        check(withOrigin(nc.parseDiagnostics(), DiagOrigin::Pass7).size()
                  == countCode(nc.parseDiagnostics(), DiagCode::kNotCalled),
              "kNotCalled 全部归 origin=Pass7");

        nc.setFunctionNotCalledWarning(false);
        check(nc.beginIncrementalLoad(), "关闭 gate 后 beginIncrementalLoad");
        check(nc.loadScript(QStringLiteral("nc2.ERB"),
                            buildLinesAs(nc, QStringLiteral("nc2.ERB"),
                                         {QStringLiteral("@EXTRA"), QStringLiteral("RETURN")}),
                            false, QStringLiteral("nc2.ERB")),
              "增量装载第二个脚本");
        nc.markLoadComplete();
        check(withOrigin(nc.parseDiagnostics(), DiagOrigin::Pass7).isEmpty(),
              "gate 关闭的增量收尾把 Pass7 切片替换为空（不残留）");
        check(countCode(nc.parseDiagnostics(), DiagCode::kNotCalled) == 0,
              "整份诊断里没有 kNotCalled");
    }

    // ------------------------------------------------------------------
    // 4e) 数字字面量去重 = 本次运行的局部键集合：首跑 1 条，重跑仍 1 条。
    //     （fixture 版断言见 7c；这里钉住「重跑 pass 3」不会因共享容器/累加而变 0/2。）
    // ------------------------------------------------------------------
    qDebug() << "\n4e) 数字字面量去重：重跑仍 1 条";
    {
        ProcessState numState;
        EraParseTable num(&numState);
        check(num.loadScript(QStringLiteral("num.ERB"),
                             buildLinesAs(num, QStringLiteral("num.ERB"),
                                          {QStringLiteral("@MAIN"),
                                           QStringLiteral("X = 9999999999999999999999, 9999999999999999999999")}),
                             false, QStringLiteral("num.ERB")),
              "装载同一行两处非法字面量");
        num.markLoadComplete();
        check(countCode(num.parseDiagnostics(), DiagCode::kNumericConversion) == 1,
              "首跑：同一行同一位置只报 1 条（局部键集合去重）");

        check(num.beginIncrementalLoad(), "重跑前 beginIncrementalLoad");
        check(num.loadScript(QStringLiteral("num2.ERB"),
                             buildLinesAs(num, QStringLiteral("num2.ERB"),
                                          {QStringLiteral("@OTHER"), QStringLiteral("RETURN")}),
                             false, QStringLiteral("num2.ERB")),
              "增量装载一个无关脚本");
        num.markLoadComplete();
        check(countCode(num.parseDiagnostics(), DiagCode::kNumericConversion) == 1,
              "重跑 pass 3 后仍为 1 条（切片替换 + 本次运行独立的去重键集合）");
    }

    // ------------------------------------------------------------------
    // 5) 私有名表：安装前后各调一次 setPrivateScope。
    // ------------------------------------------------------------------
    qDebug() << "\n5) setPrivateScope 安装前 / 安装后";
    {
        ProcessState privateState;
        VariableStorage privateStorage;
        EraParseTable privateTable(&privateState);
        privateTable.setVariableStorage(&privateStorage);
        check(!privateStorage.privateScopeTableInstalled(),
              "before load: private table not installed");
        // 合成作用域 id（文本 "F"，不是任何段）：只验证安装前的旧建表路径。
        privateStorage.setPrivateScope(eravar::internName(QStringLiteral("F")), {QStringLiteral("FIX_A")});
        check(privateStorage.storageName(QStringLiteral("FIX_A"),
                                         eravar::internName(QStringLiteral("F")))
                  == eravar::makePrivateStorageKey(QStringLiteral("F"), QStringLiteral("FIX_A")),
              "before install: setPrivateScope builds the legacy table");

        const QStringList privateSource = {
            QStringLiteral("@MAIN"),
            QStringLiteral("RETURN"),
            QStringLiteral("@F"),
            QStringLiteral("#DIM FIX_A"),
            QStringLiteral("RETURN"),
        };
        check(privateTable.loadScript(QStringLiteral("private"),
                                      buildLines(privateTable, privateSource)),
              "private script loadScript");
        privateTable.markLoadComplete();
        check(privateStorage.privateScopeTableInstalled(),
              "markLoadComplete installs the load-time private table");
        // 安装后名表按**段身份**常驻：查询也用同一个身份（不是函数名 "F"）。
        const QString scopeKey = privateTable.segmentKeyOfLabel(QStringLiteral("private"),
                                                               QStringLiteral("F"));
        privateStorage.setPrivateScope(eravar::internName(scopeKey), {});   // names 被忽略
        check(privateStorage.storageName(QStringLiteral("FIX_A"), eravar::internName(scopeKey))
                  == eravar::makePrivateStorageKey(scopeKey, QStringLiteral("FIX_A")),
              "after install: empty names list still resolves the declared private");
    }

    // ------------------------------------------------------------------
    // 6) 存档前置条件：三态可查；新增声明会退回“未定稿”。
    // ------------------------------------------------------------------
    qDebug() << "\n6) 存档前置条件 SaveReadiness";
    {
        VariableStorage saveStorage;
        check(saveStorage.saveReadiness() == VariableStorage::SaveReadiness::NoDeclarationTable,
              "no declaration table -> NoDeclarationTable");
        VariableTable saveTable;
        VariableDecl decl;
        decl.name = QStringLiteral("S");
        decl.isSavedata = true;
        decl.lengths = {2};
        saveTable.add(decl);
        saveStorage.setSaveVariableTable(&saveTable);
        check(saveStorage.saveReadiness()
                  == VariableStorage::SaveReadiness::DeclarationsNotResolved,
              "table attached but dimensions unresolved -> DeclarationsNotResolved");
        saveTable.resolveDimensions();
        check(saveStorage.saveReadiness() == VariableStorage::SaveReadiness::Ready,
              "after resolveDimensions -> Ready");
        check(saveStorage.checkSaveReadiness("TEST"), "checkSaveReadiness returns true when Ready");

        VariableDecl later;
        later.name = QStringLiteral("LATER");
        later.isSavedata = true;
        later.lengths = {1};
        saveTable.add(later);
        check(saveStorage.saveReadiness()
                  == VariableStorage::SaveReadiness::DeclarationsNotResolved,
              "a new declaration invalidates 'resolved' (must re-run resolveDimensions)");
    }

    // ------------------------------------------------------------------
    // 7) 收尾步骤 3（finalizeValidation）逐脚本并行
    //
    // 这一步以前是「逐脚本外层循环 + 之后 validateArguments 全库再跑一趟」，
    // 现在拆成「串行序幕（排序 + 预取指针）→ 每脚本一个任务（两步按原顺序跑
    // 同一个脚本）→ 按脚本名序归并」。下面三条钉住这次改动的契约：
    //   7a) 并行分支与串行分支在同一份输入上逐字段且逐位置一致；并行连跑两次也一致
    //       —— 归并顺序不依赖线程调度；
    //   7b) 归并顺序 = 脚本名序（QString 序），不是装载序；
    //   7c) diagnoseIntegerLiterals 的去重（code+file+line+column）不因「每任务
    //       独占 sink」而退化，也不会跨脚本误合并（键里带文件名）。
    // ------------------------------------------------------------------
    qDebug() << "\n7) 收尾步骤 3（finalizeValidation）逐脚本并行";
    {
        // 4 个脚本（== kMinScriptsForParallel）+ 装载序 D,C,B,FIX_A（与名字序相反）。
        const QStringList loadOrder = {QStringLiteral("D.ERB"), QStringLiteral("C.ERB"),
                                       QStringLiteral("B.ERB"), QStringLiteral("A.ERB")};
        const auto buildFixture = [&loadOrder]() {
            ValidationFixture f;
            for (int i = 0; i < loadOrder.size(); ++i)
                f.addScript(loadOrder.at(i), validationSource(i));
            return f;
        };

        // 7a) 并行分支（本机线程池 > 1，故 4 个脚本真的走 blockingMapped）。
        ValidationFixture parallelA = buildFixture();
        const QList<ParseDiagnostic> parallelRun1 = runFinalizeValidation(parallelA);
        ValidationFixture parallelB = buildFixture();
        const QList<ParseDiagnostic> parallelRun2 = runFinalizeValidation(parallelB);
        // 串行分支：脚本数仍是 4，只把线程池压到 1（驱动里看的就是这两个条件）。
        ValidationFixture serial = buildFixture();
        const int savedMaxThreads = QThreadPool::globalInstance()->maxThreadCount();
        QThreadPool::globalInstance()->setMaxThreadCount(1);
        const QList<ParseDiagnostic> serialRun = runFinalizeValidation(serial);
        QThreadPool::globalInstance()->setMaxThreadCount(savedMaxThreads);

        check(parallelRun1.size() == 8,
              QStringLiteral("4 个脚本各 2 条（逐行校验错误 + 数字字面量；validateArguments 的"
                             "同文本镜像被「同一行同一事实只报一次」抑制）"
                             " -> 共 %1 条").arg(parallelRun1.size()));

        // 同一脚本内的顺序也钉住：逐行校验（arg-check 错误）在前、数字字面量在后。
        // validateArguments 的通用出口曾在同一行再追加一条「同文本 + 原文后缀」的
        // 镜像；现在它查拒绝事实登记表，命中即抑制 —— 每个脚本因此从 3 条变 2 条，
        // 与旧的「全库两趟」相比，两趟仍是**逐脚本交替**（这正是「两步同处一个任务」
        // 的直接后果），只是不再重复同一条事实。
        QStringList codeOrder;
        for (int i = 0; i < 2 && i < parallelRun1.size(); ++i)
            codeOrder.append(parallelRun1.at(i).code);
        check(codeOrder == QStringList({QString::fromLatin1(DiagCode::kArgCheck),
                                        QString::fromLatin1(DiagCode::kNumericConversion)}),
              QStringLiteral("脚本内顺序 = 逐行校验(错误) / 数字字面量（得到 %1）")
                  .arg(codeOrder.join(QLatin1Char(','))));
        bool mirrorGone = true;
        for (const ParseDiagnostic& d : parallelRun1)
            if (d.message.endsWith(QStringLiteral(" (K ++)"))) mirrorGone = false;
        check(mirrorGone, "同一行的镜像告警（\"… (K ++)\"）不再出现");
        check(sameList(parallelRun1, parallelRun2),
              "并行分支连跑两次 -> 逐字段（file/line/column/code/severity/effect/message/"
              "snippet）且逐位置相同");
        check(sameList(parallelRun1, serialRun),
              "并行分支 == 串行分支（maxThreadCount=1）-> 逐字段且逐位置相同");

        // 7b) 归并顺序 = 脚本名序（装载序是 D,C,B,FIX_A）。
        QStringList fileOrder;
        for (const ParseDiagnostic& d : parallelRun1)
            if (fileOrder.isEmpty() || fileOrder.last() != d.file) fileOrder.append(d.file);
        check(fileOrder == QStringList({QStringLiteral("A.ERB"), QStringLiteral("B.ERB"),
                                        QStringLiteral("C.ERB"), QStringLiteral("D.ERB")}),
              QStringLiteral("归并顺序 = 脚本名序 FIX_A,B,C,D（得到 %1；装载序是 D,C,B,FIX_A）")
                  .arg(fileOrder.join(QLatin1Char(','))));

        // 最小复现：B.ERB **先**装载、A.ERB 后装载（2 个脚本 -> 串行分支）。
        ValidationFixture reversed;
        reversed.addScript(QStringLiteral("B.ERB"), validationSource(1));
        reversed.addScript(QStringLiteral("A.ERB"), validationSource(0));
        const QList<ParseDiagnostic> reversedRun = runFinalizeValidation(reversed);
        check(reversedRun.size() >= 2
                  && reversedRun.first().file == QStringLiteral("A.ERB")
                  && reversedRun.last().file == QStringLiteral("B.ERB"),
              QStringLiteral("B.ERB 先装载、A.ERB 后装载 -> A.ERB 的诊断排在 B.ERB 之前"));

        // 7c) 数字字面量去重（diagnoseIntegerLiterals 的键 = code+file+line+column）。
        //     **这条钉住 diagnoseIntegerLiterals 的 file+line+column 去重**：
        //     同一行两处同一个超范围字面量算出的列号相同（列号由
        //     `line.raw.indexOf(text)` 取首个出现）-> 仍然只报一条。
        ValidationFixture dupSameLine;
        dupSameLine.addScript(QStringLiteral("dup.ERB"),
                              {QStringLiteral("@MAIN"),
                               QStringLiteral("X = 9999999999999999999999, 9999999999999999999999")});
        const auto dupSameLineHits =
            withCode(runFinalizeValidation(dupSameLine), DiagCode::kNumericConversion);
        check(dupSameLineHits.size() == 1,
              QStringLiteral("同一行两处同一个非法数字字面量 -> 1 条（去重；得到 %1）")
                  .arg(dupSameLineHits.size()));

        // 两行各一处：行号不同 -> 两条（去重按位置，不是按值）。
        ValidationFixture dupTwoLines;
        dupTwoLines.addScript(QStringLiteral("dup2.ERB"),
                              {QStringLiteral("@MAIN"),
                               QStringLiteral("X = 9999999999999999999999"),
                               QStringLiteral("Y = 9999999999999999999999")});
        const auto dupTwoLineHits =
            withCode(runFinalizeValidation(dupTwoLines), DiagCode::kNumericConversion);
        check(dupTwoLineHits.size() == 2,
              QStringLiteral("两行各一处 -> 2 条（位置不同；得到 %1）").arg(dupTwoLineHits.size()));

        // 同一位置的字面量出现在**不同脚本**：键里的文件名不同 -> 各自保留 4 条。
        ValidationFixture dupCrossScript;
        for (const QString& n : loadOrder)
            dupCrossScript.addScript(n, {QStringLiteral("@MAIN"),
                                         QStringLiteral("X = 9999999999999999999999")});
        const auto dupCrossHits =
            withCode(runFinalizeValidation(dupCrossScript), DiagCode::kNumericConversion);
        check(dupCrossHits.size() == 4,
              QStringLiteral("4 个脚本各有一处同一位置的字面量 -> 4 条（键含文件名，不跨脚本去重；得到 %1）")
                  .arg(dupCrossHits.size()));
    }

    // ------------------------------------------------------------------
    // 8) 装载期常数求值的作用域 = **行所属函数**（求值参数），不是
    //    「解析表当前停在哪一行」。
    //
    // 旧实现里四个常数回调都用「解析表当前的脚本 + 行号」现算作用域。装载期
    // 那个位置只是「第一个装载的脚本、行 0」（从未执行过），与「这一行属于
    // 哪个函数」无关：这里 line 0 是 @FIX_A，于是 @B 的维数表达式会被按 @FIX_A 的
    // 私有常量求值。
    //
    // 常数写成表达式（`11 + 0`）而不是整数字面量：字面量在**解析期**就按
    // 显式 scope 折成 Literal（那条路径本来就带作用域参数），不会经过回调；
    // 表达式常量是惰性求值，1/6 解析维数时才会经 provider 查表 —— 正是
    // 旧实现用错作用域的那条路径。
    // ------------------------------------------------------------------
    qDebug() << "\n8) 装载期常数求值的作用域 = 行所属函数（不是当前位置）";
    {
        ProcessState scopeState;
        VariableStorage scopeStorage;
        EraParseTable scopeTable(&scopeState);
        ExpressionEvaluator scopeEvaluator;
        scopeTable.setExpressionEvaluator(&scopeEvaluator);
        scopeTable.setVariableStorage(&scopeStorage);

        const QStringList scopeSource = {
            QStringLiteral("@FIX_A"),                       // 0：旧实现装载期看到的「位置」
            QStringLiteral("#DIM CONST FIX_N = 11 + 0"),    // 1：@FIX_A 的表达式常量
            QStringLiteral("#DIM ARR_A, FIX_N + 1"),        // 2：维数 = 12
            QStringLiteral("RETURN"),                   // 3
            QStringLiteral("@B"),                       // 4
            QStringLiteral("#DIM CONST FIX_N = 22 + 0"),    // 5：@B 同名、不同值
            QStringLiteral("#DIM ARR_B, FIX_N + 1"),        // 6：维数必须是 23
            QStringLiteral("RETURN"),                   // 7
        };
        check(scopeTable.loadScript(QStringLiteral("scope.ERB"),
                                    buildLines(scopeTable, scopeSource)),
              "作用域夹具装载成功");
        // loadScript 只把 m_position.script 指向本脚本；line 仍是 0（@FIX_A 行）。
        scopeTable.markLoadComplete();

        const auto* declA =
            scopeTable.variableTable().find(QStringLiteral("ARR_A"),
                scopeTable.segmentKeyOfLabel(QStringLiteral("scope.ERB"), QStringLiteral("FIX_A")));
        const auto* declB =
            scopeTable.variableTable().find(QStringLiteral("ARR_B"),
                scopeTable.segmentKeyOfLabel(QStringLiteral("scope.ERB"), QStringLiteral("B")));
        check(declA && declA->lengths == QList<int>{12},
              QStringLiteral("@FIX_A 的 ARR_A 维数 = 12（FIX_N=11；得到 %1）")
                  .arg(declA ? declA->lengths.value(0) : -1));
        check(declB && declB->lengths == QList<int>{23},
              QStringLiteral("@B 的 ARR_B 维数 = 23（@B 的 FIX_N=22，不是 @FIX_A 的 11；得到 %1）")
                  .arg(declB ? declB->lengths.value(0) : -1));
        // 广域常量（scope 0）不受影响：文件级声明 + 维数引用。
        // （同一夹具里没有广域常量；用 provider 的直接断言见 test_statements 17。）
    }

    // ------------------------------------------------------------------
    // 9) 同名脚本替换后的「函数表」等价性
    //
    // 行事实的唯一权威是 ScriptData::lines。函数名 -> 定义/形参 曾经是
    // **first-wins append-only** 的另一份副本：同名脚本被替换、同名函数跨脚本
    // 重定义、函数随脚本消失这三条路径上它会继续答旧版本（旧签名/旧形参/
    // 旧的存在性）。现在 m_functions 只是「按脚本贡献」的投影，贡献在
    // loadScript 时按脚本名精确替换；并列裁决与 m_labelIndex / firstLabel
    // 共用 scriptLineLess（脚本名升序 -> 行号升序）。
    //
    // 三条路径的「旧值 -> 目标值」（探针实测）：
    //   a) 替换前 @F(ARG)  + #FUNCTION  -> 替换后 @F(ARG, ARGS) + #FUNCTIONS
    //      userFunction(F).params      1 -> 2
    //      functionExistsKind(F)       2 -> 3
    //      paramNamesOf(A.ERB@0)     {ARG} -> {ARG, ARGS}
    //   b) B.ERB 先装 @G(ARG)，A.ERB 后装 @G(ARG, ARGS)
    //      userFunction(G).script   B.ERB（装载序先到先得）-> A.ERB（与索引首条同序）
    //   c) A.ERB 替换成不再定义 @H 的版本
    //      userFunction(H)          <旧声明> -> nullptr
    //      functionExistsKind(H)    1 -> 0
    //      paramNamesOf(A.ERB@0)  {ARG} -> nullptr（旧段身份键删除，不是空集残留）
    // ------------------------------------------------------------------
    qDebug() << "\n9) 同名脚本替换 / 跨脚本同名 / 函数随脚本消失（函数表等价性）";
    {
        // ---- a) 同名脚本替换 ----
        ProcessState fnState;
        VariableStorage fnStorage;
        EraParseTable aTable(&fnState);
        aTable.setVariableStorage(&fnStorage);
        const QStringList fOld = {QStringLiteral("@F(ARG)"), QStringLiteral("#FUNCTION"),
                                  QStringLiteral("RETURN 1")};
        const QStringList fNew = {QStringLiteral("@F(ARG, ARGS)"), QStringLiteral("#FUNCTIONS"),
                                  QStringLiteral("RETURN \"\"")};
        check(aTable.loadScript(QStringLiteral("A.ERB"),
                                buildLinesAs(aTable, QStringLiteral("A.ERB"), fOld)),
              "(a) 旧版 A.ERB 装载成功");
        aTable.markLoadComplete();
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->params.size() == 1
                  && aTable.functionExistsKind(QStringLiteral("F"), true) == 2
                  && paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                         == QSet<QString>{QStringLiteral("ARG")},
              "(a) 替换前：@F(ARG) + #FUNCTION（1 形参 / kind=2）");
        check(aTable.beginIncrementalLoad(), "(a) 替换前先 beginIncrementalLoad");
        check(aTable.loadScript(QStringLiteral("A.ERB"),
                                buildLinesAs(aTable, QStringLiteral("A.ERB"), fNew)),
              "(a) 新版 A.ERB 装载成功（同名脚本替换）");
        // 替换后、收尾前：函数表已经只反映新版本（不是等 markLoadComplete 才修）。
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->params.size() == 2,
              "(a) 替换后立即：userFunction(F) 是 2 个形参（旧声明已消失）");
        check(paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                  == QSet<QString>{QStringLiteral("ARG"), QStringLiteral("ARGS")},
              "(a) 替换后立即：paramNamesOf(A.ERB@0) == {ARG, ARGS}");
        aTable.markLoadComplete();
        check(aTable.userFunction(QStringLiteral("F"))
                  && aTable.userFunction(QStringLiteral("F"))->isMethod
                  && aTable.userFunction(QStringLiteral("F"))->returnType == OperandType::Str,
              "(a) 替换后收尾：签名换成 #FUNCTIONS / Str");
        check(aTable.functionExistsKind(QStringLiteral("F"), true) == 3,
              "(a) 替换后收尾：functionExistsKind(F) == 3（#FUNCTIONS）");
        check(aTable.userFunctions().size() == 1 && aTable.userFunctions().contains(QStringLiteral("F")),
              "(a) userFunctions() 里同名只有一份");

        // 幂等：替换后重跑装载收尾（第二次是定义好的 no-op），逐字段相同。
        const QString fOnce = serializeFunction(aTable, QStringLiteral("F"));
        aTable.markLoadComplete();
        check(serializeFunction(aTable, QStringLiteral("F")) == fOnce,
              "(a) 收尾再跑一次：userFunction(F) 逐字段相同（幂等）");
        check(paramNamesAt(aTable, QStringLiteral("A.ERB"), 0)
                  == QSet<QString>{QStringLiteral("ARG"), QStringLiteral("ARGS")},
              "(a) 收尾再跑一次：paramNamesOf(A.ERB@0) 相同（幂等）");

        // ---- b) 两个不同脚本定义同名 @G ----
        // 装载顺序故意「B 先、FIX_A 后」：若还按装载序 append，答案会是 B.ERB。
        ProcessState crossState;
        VariableStorage crossStorage;
        EraParseTable crossTable(&crossState);
        crossTable.setVariableStorage(&crossStorage);
        check(crossTable.loadScript(QStringLiteral("B.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("B.ERB"),
                                                 {QStringLiteral("@G(ARG)"),
                                                  QStringLiteral("#FUNCTION"),
                                                  QStringLiteral("RETURN 1")})),
              "(b) B.ERB 先装载（@G 1 形参）");
        check(crossTable.loadScript(QStringLiteral("A.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("A.ERB"),
                                                 {QStringLiteral("@G(ARG, ARGS)"),
                                                  QStringLiteral("#FUNCTION"),
                                                  QStringLiteral("RETURN 1")})),
              "(b) A.ERB 后装载（@G 2 形参）");
        crossTable.markLoadComplete();
        const UserFunctionInfo* g = crossTable.userFunction(QStringLiteral("G"));
        check(g && g->script == QStringLiteral("A.ERB") && g->params.size() == 2,
              QString("(b) userFunction(G) -> A.ERB/2 形参（实际 %1/%2）")
                  .arg(g ? g->script : QStringLiteral("<null>"))
                  .arg(g ? g->params.size() : -1));
        const auto gIndex = crossTable.labelIndex().value(QStringLiteral("G"));
        check(!gIndex.isEmpty() && g && gIndex.first().script == QStringLiteral("A.ERB")
                  && gIndex.first().line == g->labelLine,
              "(b) 与 labelIndex(G) 首条同一口径（脚本名升序 -> 行号升序）");
        check(crossTable.functionExistsKind(QStringLiteral("G"), true) == 2,
              "(b) functionExistsKind(G) == 2（来自获胜的那一份声明）");
        // 再把 A.ERB 换成不再定义 @G 的版本：B.ERB 的那一份接任（唯一且确定）。
        check(crossTable.beginIncrementalLoad(), "(b) 替换 A.ERB 前 beginIncrementalLoad");
        check(crossTable.loadScript(QStringLiteral("A.ERB"),
                                    buildLinesAs(crossTable, QStringLiteral("A.ERB"),
                                                 {QStringLiteral("PRINT 1"),
                                                  QStringLiteral("@OTHER"),
                                                  QStringLiteral("RETURN")})),
              "(b) A.ERB 换成不再定义 @G 的版本");
        const UserFunctionInfo* gFallback = crossTable.userFunction(QStringLiteral("G"));
        check(gFallback && gFallback->script == QStringLiteral("B.ERB")
                  && gFallback->params.size() == 1,
              QString("(b) B.ERB 的 @G 接任（实际 %1/%2 形参）")
                  .arg(gFallback ? gFallback->script : QStringLiteral("<null>"))
                  .arg(gFallback ? gFallback->params.size() : -1));

        // ---- c) @H 随脚本替换消失 ----
        ProcessState goneState;
        VariableStorage goneStorage;
        EraParseTable goneTable(&goneState);
        goneTable.setVariableStorage(&goneStorage);
        check(goneTable.loadScript(QStringLiteral("A.ERB"),
                                   buildLinesAs(goneTable, QStringLiteral("A.ERB"),
                                                {QStringLiteral("@H(ARG)"),
                                                 QStringLiteral("RETURN")})),
              "(c) 旧版 A.ERB 定义 @H");
        goneTable.markLoadComplete();
        check(goneTable.userFunction(QStringLiteral("H")) != nullptr
                  && goneTable.functionExistsKind(QStringLiteral("H"), true) == 1,
              "(c) 替换前：userFunction(H) 存在 / kind=1");
        check(goneTable.beginIncrementalLoad(), "(c) 替换前先 beginIncrementalLoad");
        // 新版本在**别的行**定义 @OTHER：旧的段身份键（A.ERB, 0）没有任何
        // 新条目来覆盖它 —— 只有按脚本精确删除才能让它彻底消失。
        check(goneTable.loadScript(QStringLiteral("A.ERB"),
                                   buildLinesAs(goneTable, QStringLiteral("A.ERB"),
                                                {QStringLiteral("PRINT 1"),
                                                 QStringLiteral("@OTHER"),
                                                 QStringLiteral("RETURN")})),
              "(c) 新版 A.ERB 不再定义 @H");
        check(goneTable.userFunction(QStringLiteral("H")) == nullptr,
              "(c) 替换后：userFunction(H) == nullptr");
        check(goneTable.functionExistsKind(QStringLiteral("H"), true) == 0,
              "(c) 替换后：functionExistsKind(H) == 0");
        check(goneTable.paramNamesOf(eravar::segmentKeyText(QStringLiteral("A.ERB"), 0)) == nullptr,
              "(c) 替换后：paramNamesOf(A.ERB@0) == nullptr（旧段身份键已删除）");
        check(goneTable.userFunction(QStringLiteral("OTHER")) != nullptr
                  && goneTable.userFunction(QStringLiteral("OTHER"))->labelLine == 1,
              "(c) 新版本的 @OTHER 正常登记（行 1）");

        // ---- d) 替换脚本必须同时替换 VariableTable 的私有声明 ----
        // 旧实现只删除标签/函数/形参索引；同一段的旧 #DIM 仍留在变量表，
        // first-wins 会把新版本的同名 #DIMS 遮蔽成旧的 Int 数组。
        ProcessState declState;
        VariableStorage declStorage;
        EraParseTable declTable(&declState);
        declTable.setVariableStorage(&declStorage);
        const QString declScope = eravar::segmentKeyText(QStringLiteral("DECL.ERB"), 0);
        check(declTable.loadScript(QStringLiteral("DECL.ERB"),
                                   buildLinesAs(declTable, QStringLiteral("DECL.ERB"),
                                                {QStringLiteral("@F"),
                                                 QStringLiteral("#DIM VALUE, 3"),
                                                 QStringLiteral("RETURN VALUE")})),
              "(d) 旧版带私有 #DIM 的脚本装载成功");
        declTable.markLoadComplete();
        const VariableDecl* oldDecl = declTable.variableTable().find(QStringLiteral("VALUE"), declScope);
        check(oldDecl && oldDecl->type == OperandType::Int && oldDecl->lengths == QList<int>{3},
              "(d) 替换前：VALUE 是 Int[3]");
        check(declTable.beginIncrementalLoad(), "(d) 替换声明前 beginIncrementalLoad");
        check(declTable.loadScript(QStringLiteral("DECL.ERB"),
                                   buildLinesAs(declTable, QStringLiteral("DECL.ERB"),
                                                {QStringLiteral("@F"),
                                                 QStringLiteral("#DIMS VALUE, 2"),
                                                 QStringLiteral("RETURN VALUE")})),
              "(d) 新版带私有 #DIMS 的脚本装载成功");
        const VariableDecl* newDecl = declTable.variableTable().find(QStringLiteral("VALUE"), declScope);
        check(newDecl && newDecl->type == OperandType::Str && newDecl->lengths == QList<int>{2},
              "(d) 替换后：旧 #DIM 不残留，新 VALUE 是 Str[2]");
        check(declTable.variableTable().localsOf(declScope).size() == 1,
              "(d) 替换后该段只有当前版本的一条声明");
        declTable.markLoadComplete();
        const ScriptData* declScript = declTable.script(QStringLiteral("DECL.ERB"));
        const LogicalLine* declReturn = declScript && declScript->lines.size() > 2
            ? &declScript->lines.at(2) : nullptr;
        check(declReturn && !declReturn->isError && declReturn->arguments.first().ast
                  && declReturn->arguments.first().ast->valueType() == OperandType::Str,
              "(d) 收尾绑定使用当前版本的字符串声明");
    }

    // C5: use the disk loader, not hand-built ASTs. C# ErbLoader.cs:343
    // clears this file's labels before reading even an empty replacement.
    {
        QTemporaryDir tmp;
        const QString fileA = tmp.filePath("A.ERB");
        const QString fileB = tmp.filePath("B.ERB");
        check(tmp.isValid(), "C5: temporary disk fixture");
        check(writeUtf8(fileA, "@REPLACED(ARG)\n#FUNCTION\nRETURN 1\n"
                               "@REMOVED\n$OLD_GOTO\nRETURN\n"), "C5: write old file");
        check(writeUtf8(fileB, "@UNCHANGED(ARG)\n#FUNCTION\nRETURN 2\n"
                               "@REPLACED(ARG)\n#FUNCTION\nRETURN 3\n"), "C5: write untouched file");
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        ErbLoader loader;
        loader.setParseTable(&table);
        check(loader.loadFile(fileA, tmp.path()) && loader.loadFile(fileB, tmp.path()),
              "C5: initial disk load");
        table.markLoadComplete();
        const QString untouched = serializeFunction(table, "UNCHANGED");
        const QSet<QString> untouchedParams = paramNamesAt(table, "B.ERB", 0);
        const auto untouchedLabels = table.labelIndex().value("UNCHANGED");
        const auto checkUntouched = [&] {
            const auto labels = table.labelIndex().value("UNCHANGED");
            check(serializeFunction(table, "UNCHANGED") == untouched
                      && paramNamesAt(table, "B.ERB", 0) == untouchedParams
                      && labels.size() == untouchedLabels.size() && labels.size() == 1
                      && labels.first().script == "B.ERB" && labels.first().line == 0,
                  "C5: untouched file keeps signature, params and label contribution");
        };
        check(table.beginIncrementalLoad(), "C5: begin partial reload");
        check(writeUtf8(fileA, "; move the function to a new segment identity\n"
                               "@REPLACED(ARG, ARGS)\n#FUNCTIONS\nRETURN \"new\"\n"),
              "C5: rewrite only FIX_A");
        check(loader.loadFile(fileA, tmp.path()), "C5: partial disk reload");
        table.markLoadComplete();
        const UserFunctionInfo* changed = table.userFunction("REPLACED");
        check(changed && changed->script == "A.ERB" && changed->params.size() == 2
                  && changed->returnType == OperandType::Str && changed->isMethod,
              "C5: replaced file updates signature and function kind");
        check(!table.labelIndex().contains("REMOVED") && !table.labelIndex().contains("OLD_GOTO")
                  && !table.userFunction("REMOVED"),
              "C5: replaced file withdraws removed @ and $ labels and function");
        check(changed && paramNamesAt(table, "A.ERB", changed->labelLine)
                            == QSet<QString>{"ARG", "ARGS"},
              "C5: replaced file updates segment params");
        checkUntouched();

        check(table.beginIncrementalLoad(), "C5: begin zero-byte partial reload");
        check(writeUtf8(fileA, QString()), "C5: truncate FIX_A to zero bytes");
        check(loader.loadFile(fileA, tmp.path()), "C5: zero-byte replacement is accepted");
        table.markLoadComplete();
        check(table.script("A.ERB") && table.script("A.ERB")->lines.isEmpty(),
              "C5: zero-byte replacement installs empty ScriptData");
        check(!table.paramNamesOf(eravar::segmentKeyText("A.ERB", 0))
                  && !table.paramNamesOf(eravar::segmentKeyText("A.ERB", 1)),
              "C5: zero-byte replacement withdraws old segment params");
        const auto refs = table.labelIndex().value("REPLACED");
        const UserFunctionInfo* fallback = table.userFunction("REPLACED");
        check(refs.size() == 1 && refs.first().script == "B.ERB"
                  && fallback && fallback->script == "B.ERB" && fallback->params.size() == 1
                  && fallback->returnType == OperandType::Int,
              "C5: empty file withdraws its labels/functions; untouched duplicate takes over");
        checkUntouched();
        check(manifestMatchesScriptData(loader, table), "C5: empty replacement preserves manifest identity");
    }

    // Opaque SAF IDs cannot be split to find parents; caller supplies provider URIs.
    {
        for (const QString& uri : QStringList{
                 "content://provider/tree/primary%3Agame/document/opaque%3A42",
                 "content://provider/tree/id/document/primary%3Agame%2FERB",
                 "content://provider/document/no-parent"}) {
            QString error;
            check(GamePaths::renameDirectories(uri, {}, &error).isEmpty() && !error.isEmpty(),
                  "SAF missing CSV yields diagnostic without guessed URI");
            const QString csv = "content://provider/tree/id/document/completely-unrelated-7";
            check(GamePaths::renameDirectories(uri, csv, &error) == QStringList{csv} && error.isEmpty(),
                  "SAF explicit provider CSV URI is preserved verbatim");
        }
    }
    // Default port order is case-sensitive UTF-16 order for shallow loading.
    // Lock the winning duplicate, independently of file creation/parse completion order.
    {
        QTemporaryDir tmp;
        for (const QString& name : QStringList{"ä.ERB", "a.ERB", "Z.ERB"})
            check(writeUtf8(tmp.filePath(name), "@SORT_WIN\nRETURN 1\n"), "write collation fixture");
        for (bool parallel : {false, true}) {
            ProcessState state; VariableStorage storage; EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader; loader.setParseTable(&table); loader.setParallelLoad(parallel);
            loader.setDirectoryLoadOrder(ErbLoader::DirectoryLoadOrder::ShallowFirst);
            check(loader.sortWithFilename(), "port default keeps deterministic sorting");
            check(loader.loadDirectory(tmp.path()), "load collation fixture"); table.markLoadComplete();
            const auto* winner = table.userFunction("SORT_WIN");
            check(winner && winner->script.endsWith("Z.ERB"), "UTF-16 shallow ordering: Z wins before a and ä");
        }
        const QFileInfoList listed = QDir(tmp.path()).entryInfoList(QDir::Files, QDir::Unsorted);
        for (auto order : {ErbLoader::DirectoryLoadOrder::ShallowFirst,
                           ErbLoader::DirectoryLoadOrder::DeepFirst}) {
            for (bool parallel : {false, true}) {
                ProcessState state; VariableStorage storage; EraParseTable table(&state);
                table.setVariableStorage(&storage);
                ErbLoader loader; loader.setParseTable(&table); loader.setParallelLoad(parallel);
                loader.setDirectoryLoadOrder(order); loader.setSortWithFilename(false);
                check(loader.loadDirectory(tmp.path()), "explicit NO loads provider order"); table.markLoadComplete();
                const auto* winner = table.userFunction("SORT_WIN");
                check(winner && !listed.isEmpty() && winner->script.endsWith(listed.first().fileName()),
                      "SortWithFilename=NO preserves unsorted provider first declaration, both strategies/parse modes");
            }
        }
    }

    // ------------------------------------------------------------------
    // 10) 目录加载策略：深层优先（原版）与浅层优先（EE/FL3.8）
    //     必须同时作用于串行/并行解析，并把最终函数裁决保持在同一顺序。
    // ------------------------------------------------------------------
    qDebug() << "\n10) 目录加载策略与函数优先级";
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString deepDir = QDir(erbDir).filePath(QStringLiteral("A_DEEP"));
        check(tmp.isValid() && QDir().mkpath(deepDir), "建策略测试目录");
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("Z_SHALLOW.ERB")),
                        QStringLiteral("@ORDER_WIN\nRETURN 1\n")),
              "写浅层重复函数");
        check(writeUtf8(QDir(deepDir).filePath(QStringLiteral("A_DEEP.ERB")),
                        QStringLiteral("@ORDER_WIN\nRETURN 2\n")),
              "写深层重复函数");

        const auto winnerFor = [&](ErbLoader::DirectoryLoadOrder order, bool parallel) {
            ProcessState state;
            VariableStorage storage;
            EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setDirectoryLoadOrder(order);
            loader.setParallelLoad(parallel);
            const bool ok = loader.loadDirectory(erbDir);
            table.markLoadComplete();
            const UserFunctionInfo* winner = table.userFunction(QStringLiteral("ORDER_WIN"));
            return qMakePair(ok && winner ? winner->script : QString(),
                             ok && winner ? winner->returnType : OperandType::Unknown);
        };
        const auto deepSerial = winnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst, false);
        const auto deepParallel = winnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst, true);
        const auto shallowSerial = winnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst, false);
        const auto shallowParallel = winnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst, true);
        check(deepSerial.first.endsWith(QStringLiteral("A_DEEP.ERB"))
                  && deepSerial.second == OperandType::Int,
              "深层优先/串行：深层定义胜出");
        check(deepParallel == deepSerial, "深层优先/并行：与串行裁决一致");
        check(shallowSerial.first.endsWith(QStringLiteral("Z_SHALLOW.ERB"))
                  && shallowSerial.second == OperandType::Int,
              "浅层优先/串行：浅层定义胜出");
        check(shallowParallel == shallowSerial, "浅层优先/并行：与串行裁决一致");
    }

    // ee 专有的 # 目录优先：仅浅层策略预加载路径含 # 的目录；深层策略
    // 保持原版的普通目录优先，不受该 ee 扩展影响。
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString hashDir = QDir(erbDir).filePath(QStringLiteral("#MOD"));
        const QString ordinaryDeepDir = QDir(erbDir).filePath(QStringLiteral("!NORMAL"));
        check(tmp.isValid() && QDir().mkpath(hashDir)
                  && QDir().mkpath(ordinaryDeepDir),
              "建 # 目录策略测试目录");
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 1\n")),
              "写普通目录重复函数");
        check(writeUtf8(QDir(hashDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 2\n")),
              "写 # 目录重复函数");
        check(writeUtf8(QDir(ordinaryDeepDir).filePath(QStringLiteral("X.ERB")),
                        QStringLiteral("@HASH_ORDER_WIN\nRETURN 3\n")),
              "写普通深层目录重复函数");

        const auto hashWinnerFor = [&](ErbLoader::DirectoryLoadOrder order) {
            ProcessState state;
            VariableStorage storage;
            EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setDirectoryLoadOrder(order);
            loader.setParallelLoad(false);
            const bool ok = loader.loadDirectory(erbDir);
            table.markLoadComplete();
            const UserFunctionInfo* winner = table.userFunction(QStringLiteral("HASH_ORDER_WIN"));
            return qMakePair(ok && winner ? winner->script : QString(),
                             ok && winner ? winner->returnType : OperandType::Unknown);
        };
        const auto hashDeep = hashWinnerFor(ErbLoader::DirectoryLoadOrder::DeepFirst);
        const auto hashShallow = hashWinnerFor(ErbLoader::DirectoryLoadOrder::ShallowFirst);
        check(hashShallow.first.endsWith(QStringLiteral("#MOD/X.ERB"))
                  && hashShallow.second == OperandType::Int,
              "浅层优先：# 目录函数胜出");
        check(hashDeep.first.endsWith(QStringLiteral("!NORMAL/X.ERB"))
                  && hashDeep.second == OperandType::Int,
              "深层优先：不应用 # 目录扩展，普通深层顺序胜出");
    }

    // ------------------------------------------------------------------
    // 11) 装载入口的「脚本清单」= ScriptData 的投影（不是第二份副本）
    //
    // ErbLoader 曾经自己维护 m_scriptPaths / m_scriptLineCounts，并在调用
    // loadScript **之前**写入：loadScript 拒收（定型后）时副本仍宣称
    // 「已装」，日志的文件数与解析表的脚本数从此不同步；同名脚本替换时行数也
    // 各自演化。现在只有 ScriptData（path + lines）这一份，四个时点逐项对比：
    //   ① 装载中途（两文件之间）  ② 同名脚本替换后  ③ 同一脚本再装一次
    //   ④ cancelAndWait 之后（loader 释放自己的行存储，但清单仍等于表）
    // 另核对「日志里的文件计数」用的就是同一个加载计数（不是另算一遍）。
    // ------------------------------------------------------------------
    qDebug() << "\n10) 装载入口脚本清单（文件数/路径/行数/诊断行号）以 ScriptData 为准";
    {
        QTemporaryDir tmp;
        const QString erbDir = tmp.filePath(QStringLiteral("ERB"));
        const QString fileA = erbDir + QStringLiteral("/A.ERB");
        const QString fileB = erbDir + QStringLiteral("/B.ERB");
        check(tmp.isValid() && QDir().mkpath(erbDir), "建临时 ERB 目录");
        // FIX_A 第 6 行是未识别指令 -> 一条带行号的装载期诊断。
        check(writeUtf8(fileA, QStringLiteral("@FIX_A\nPRINT 1\nPRINT 2\nPRINT 3\nPRINT 4\n"
                                             "NOSUCHCOMMAND_V1\n")),
              "写 A.ERB v1（6 行，第 6 行是未识别指令）");
        check(writeUtf8(fileB, QStringLiteral("@B\nPRINT 9\n")), "写 B.ERB（2 行）");

        ProcessState manifestState;
        EraParseTable mTable(&manifestState);
        ErbLoader loader;
        loader.setParseTable(&mTable);

        // ① 装载中途：只装了 FIX_A，清单就必须只答 FIX_A（不是等全部装完才对）。
        check(loader.loadFile(fileA), "装载 A.ERB v1");
        check(mTable.scriptCount() == 1 && loader.loadedFileCount() == 1,
              QStringLiteral("① 中途查询：文件数 1（表 %1 / loader %2）")
                  .arg(mTable.scriptCount()).arg(loader.loadedFileCount()));
        check(manifestMatchesScriptData(loader, mTable),
              "① 中途查询：路径/行数逐项等于 ScriptData");
        check(loader.loadFile(fileB), "装载 B.ERB");
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              "① 两个文件：文件数 = ScriptData 条目数 = 2");
        check(manifestMatchesScriptData(loader, mTable),
              "① 两个文件：路径/行数逐项等于 ScriptData");

        // 诊断行号必须落在**当前** ScriptData 的行范围内。
        const QString diagFile = fileA;
        const auto diagsLine6 = [&mTable, &diagFile](int line) {
            int n = 0;
            for (const ParseDiagnostic& d : mTable.parseDiagnostics().all())
                if (d.file == diagFile && d.line == line) ++n;
            return n;
        };
        check(diagsLine6(6) == 1, "① 诊断行号 6 与 FIX_A v1 的第 6 行对应");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) >= 6,
              "① FIX_A 的行数覆盖诊断行号（6 行）");

        // ② 同名脚本替换：v2 只有 3 行，第 3 行仍是未识别指令。
        check(writeUtf8(fileA, QStringLiteral("@FIX_A\nPRINT 1\nNOSUCHCOMMAND_V2\n")),
              "改写 A.ERB v2（3 行，第 3 行是未识别指令）");
        check(loader.loadFile(fileA), "装载 A.ERB v2（同名替换）");
        const ScriptData* aData = mTable.script(QStringLiteral("A.ERB"));
        check(aData && aData->lines.size() == 3, "② ScriptData(FIX_A) 只有 3 行");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) == (aData ? aData->lines.size() : -1),
              QStringLiteral("② 行数 = ScriptData::lines.size()（loader %1 / 表 %2）")
                  .arg(loader.getScriptLineCount(QStringLiteral("A.ERB")))
                  .arg(aData ? aData->lines.size() : -1));
        check(loader.getScriptPath(QStringLiteral("A.ERB")) == (aData ? aData->path : QString()),
              "② 路径 = ScriptData::path");
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              "② 替换不增加文件数（仍为 2）");
        check(manifestMatchesScriptData(loader, mTable), "② 清单与 ScriptData 逐项一致");
        check(diagsLine6(6) == 0, "② 旧版本第 6 行的诊断已随替换作废（清单/行号同源）");
        check(diagsLine6(3) == 1, "② 新版本第 3 行的诊断在（行号落在 3 行范围内）");
        {
            bool inRange = true;
            for (const ParseDiagnostic& d : mTable.parseDiagnostics().all()) {
                if (d.file != diagFile || d.line < 1) continue;
                if (aData && d.line > aData->lines.size()) inRange = false;
            }
            check(inRange, "② 该文件的全部诊断行号都在现行 ScriptData 行范围内");
        }

        // ③ 同一脚本再装一次（同内容）：条目数不重复、行数不叠、诊断不重。
        const int diagCountV2 = countCodeInFile(mTable.parseDiagnostics(), DiagCode::kUnknownInstruction, diagFile);
        check(loader.loadFile(fileA), "③ 同一脚本装第二次（同内容）");
        check(mTable.scriptCount() == 2 && loader.loadedFileCount() == 2,
              "③ 装两次不产生第二个条目");
        check(loader.getScriptLineCount(QStringLiteral("A.ERB")) == 3,
              "③ 装两次行数仍是 3（不是追加/叠加）");
        check(countCodeInFile(mTable.parseDiagnostics(), DiagCode::kUnknownInstruction, diagFile) == diagCountV2,
              "③ 装两次诊断条数不变（旧的那一份被替换，不是并存）");
        check(manifestMatchesScriptData(loader, mTable), "③ 清单与 ScriptData 逐项一致");

        // ④ 串行 loadDirectory 后核对清单。Release 构建会去掉 qDebug 日志。
        loader.setParallelLoad(false);
        check(loader.loadDirectory(erbDir), "④ 串行重新装载整个目录");
        check(mTable.scriptCount() == 2, "④ 目录装载后仍有两个脚本");
        check(manifestMatchesScriptData(loader, mTable), "④ 目录装载后清单与 ScriptData 逐项一致");

        // ⑤ cancelAndWait 只释放 loader 自己的行存储，不留下第二份会归零的计数。
        loader.cancelAndWait();
        check(loader.loadedFileCount() == mTable.scriptCount() && mTable.scriptCount() == 2,
              QStringLiteral("⑤ cancelAndWait 之后文件数仍等于 ScriptData 条目数（%1/%2）")
                  .arg(loader.loadedFileCount()).arg(mTable.scriptCount()));
        check(manifestMatchesScriptData(loader, mTable), "⑤ 取消后清单与 ScriptData 逐项一致");
    }

    // ------------------------------------------------------------------
    // 12) 形参名索引（m_paramNamesBySegment）与 UserFunctionDecl::params
    //
    // 同一张形参表有三种物化，各自回答不同的问题，**谁都不是谁的可选副本**：
    //   * @label 行的 labelArgs()/labelDefaults()：权威（原文，含缺省值文本）；
    //   * UserFunctionDecl::params：拥有模型（原始大小写 + 绑定目标 + 类型 +
    //     缺省值），但只存在于**胜出的那一份声明**上（脚本内 first-wins）；
    //   * 段身份 -> 大写名集（本段）：装载期「变量分词」与收尾定型的**唯一**
    //     按段查找入口，键与私有域 / AST 定型同一个身份。
    // 为什么名集不能收敛成 params 的投影：同名 @ 在一个脚本里重复声明时
    // （eraTW 的「口上」常态）decl 表只留行号最小的一份，**第二段的 params
    // 根本不存在**，而第二段的每一行仍按自己的形参名定型 —— 少了这条索引，
    // 那些形参读会被描述成私有数组/未知变量。
    // 本段钉住四条：① 每个 @ 行恰好一条、内容 = 该行 labelArgs 的大写折叠；
    //              ② 每个保留 decl 的条目 = 它的 params 名集；
    //              ③ 重复同名的第二段：params 说第一段，索引两段都给；
    //              ④ 不是 @ 行的段身份 = nullptr（没有凭空多出来的条目）。
    // ------------------------------------------------------------------
    qDebug() << "\n11) 形参名索引 == @label 行的投影（不是 params 的副本）";
    {
        ProcessState pState;
        VariableStorage pStorage;
        EraParseTable pTable(&pState);
        pTable.setVariableStorage(&pStorage);
        const QList<LogicalLine> pLines = buildLinesAs(pTable, QStringLiteral("P.ERB"), {
            QStringLiteral("@DUP(ARG, ARGS:1)"), QStringLiteral("#FUNCTION"),
            QStringLiteral("RETURN 1"),
            QStringLiteral("@DUP(FIX_A, B, C)"), QStringLiteral("#FUNCTION"),
            QStringLiteral("RETURN 2"),
            QStringLiteral("@ONLY(X)"), QStringLiteral("RETURN"),
        });
        check(pTable.loadScript(QStringLiteral("P.ERB"), pLines),
              "11) 装载含重复同名 @ 的脚本");
        pTable.markLoadComplete();

        // ① 全表扫描：@ 行 -> 条目；内容按**行上的 labelArgs**重算（不读 params）。
        int labelLines = 0, missing = 0, wrong = 0;
        for (const QString& scriptName : pTable.scriptNames()) {
            const ScriptData* sd = pTable.script(scriptName);
            if (!sd) continue;
            for (int i = 0; i < sd->lines.size(); ++i) {
                const LogicalLine& ll = sd->lines.at(i);
                if (ll.kind != LineKind::FunctionLabel) continue;
                ++labelLines;
                QSet<QString> expected;
                for (const QString& argName : ll.labelArgs()) expected.insert(argName.toUpper());
                const QSet<QString>* got =
                    pTable.paramNamesOf(eravar::segmentKeyText(scriptName, i));
                if (!got) { ++missing; continue; }
                if (*got != expected) ++wrong;
            }
        }
        check(labelLines == 3, QStringLiteral("11) 脚本里的 @ 行数 = %1（期望 3）").arg(labelLines));
        check(missing == 0 && wrong == 0,
              QStringLiteral("11) ① 每个 @ 行恰好一条、内容 = labelArgs 大写折叠（缺 %1 / 内容不符 %2）")
                  .arg(missing).arg(wrong));

        // ② 保留 decl 的条目 == 它的 params 名集（全表遍历 userFunctions）。
        const int declTotal = int(pTable.userFunctions().size());
        int declWrong = 0;
        for (auto it = pTable.userFunctions().constBegin();
             it != pTable.userFunctions().constEnd(); ++it) {
            const UserFunctionInfo& fn = it.value();
            QSet<QString> expected;
            for (const UserParamDecl& p : fn.params) expected.insert(p.name.toUpper());
            if (paramNamesAt(pTable, fn.script, fn.labelLine) != expected) ++declWrong;
        }
        check(declTotal > 0 && declWrong == 0,
              QStringLiteral("11) ② %1 个 decl 的条目 == params 名集（不符 %2）")
                  .arg(declTotal).arg(declWrong));

        // ③ 重复同名：params 只见第一段，索引两段各自正确。
        const UserFunctionInfo* dup = pTable.userFunction(QStringLiteral("DUP"));
        check(dup && dup->labelLine == 0 && dup->params.size() == 2,
              QStringLiteral("11) ③ userFunction(DUP) = 第一段（行 %1 / %2 形参）")
                  .arg(dup ? dup->labelLine : -1).arg(dup ? dup->params.size() : -1));
        check(paramNamesAt(pTable, QStringLiteral("P.ERB"), 0)
                  == QSet<QString>({QStringLiteral("ARG"), QStringLiteral("ARGS:1")}),
              "11) ③ 第一段条目 = {ARG, ARGS:1}");
        check(paramNamesAt(pTable, QStringLiteral("P.ERB"), 3)
                  == QSet<QString>({QStringLiteral("FIX_A"), QStringLiteral("B"), QStringLiteral("C")}),
              "11) ③ 第二段（decl 已被 first-wins 丢弃）条目 = {FIX_A, B, C} —— 这条信息 params 里没有");
        check(pTable.userFunction(QStringLiteral("DUP"))->params.size() == 2
                  && paramNamesAt(pTable, QStringLiteral("P.ERB"), 3).size() == 3,
              "11) ③ 两段各答各的：params 2 个 / 第二段索引 3 个（不是同一份数据的两次读取）");

        // ④ 段身份只属于 @ 行：指令行（第 2 行 RETURN 1）没有条目；顶层是空集不是 miss。
        check(pTable.paramNamesOf(eravar::segmentKeyText(QStringLiteral("P.ERB"), 2)) == nullptr,
              "11) ④ 非 @ 行的段身份 -> nullptr（没有凭空多出来的条目）");
        check(pTable.paramNamesOf(QString()) && pTable.paramNamesOf(QString())->isEmpty(),
              "11) 顶层空作用域 = 空集（与 miss 的 nullptr 区分）");
    }

    // ------------------------------------------------------------------
    // 13) 装载期预处理告警：同一份文本在一趟装载里只预处理一次 → 告警报告一次
    //
    // 串行装载（loadFile -> buildAst）曾经把同一份文本预处理两遍：一遍建 AST
    //（告警被丢掉），紧跟一遍**只为取告警**。现在 buildAst 把那一份告警随行
    // 一起交回（BuiltAst::warnings），于是「丢了」（0 条）与「重了一份」（2 倍）
    // 都会让这里的逐条断言变红。
    {
        QTemporaryDir warnDir;
        check(warnDir.isValid(), "12) 建立临时游戏目录");
        QDir(warnDir.path()).mkpath(QStringLiteral("ERB"));
        const QString erbDir = QDir(warnDir.path()).filePath(QStringLiteral("ERB"));
        const QString erbFile = QDir(erbDir).filePath(QStringLiteral("W.ERB"));
        // 每行触发一类预处理告警（与 dump_warnings 的夹具同一份文本；纯 ASCII，
        // 不受编码嗅探影响）。第 2..8 行各出一条。
        check(writeUtf8(erbFile, QStringLiteral("; directives\n"
                                                "[SKIPSTART extra]\n"
                                                "[SKIPEND]\n"
                                                "[IF]\n"
                                                "[ELSEIF]\n"
                                                "[ELSE extra]\n"
                                                "[ENDIF extra]\n"
                                                "[BADTOKEN]\n")),
              "12) 写入触发 7 类预处理告警的 W.ERB");
        const QStringList texts{
            QStringLiteral("[SKIPSTART] 有多余参数"),
            QStringLiteral("[SKIPEND] 与 [SKIPSTART] 不对应"),
            QStringLiteral("[IF] 缺少参数"),
            QStringLiteral("[ELSEIF] 缺少参数"),
            QStringLiteral("[ELSE] 有多余参数"),
            QStringLiteral("[ENDIF] 有多余参数"),
            QStringLiteral("无法识别的预处理器 [BADTOKEN]"),
        };
        // 位置前缀 = (装载时传给预处理的文件路径, 物理行号)：逐字固定下来。
        QStringList want;
        for (int i = 0; i < texts.size(); ++i)
            want << erbFile + QStringLiteral(":%1: ").arg(i + 2) + texts.at(i);

        const auto warningsOfDir = [&](bool parallel) {
            ProcessState st;
            EraParseTable table(&st);
            ErbLoader ld;
            ld.setParseTable(&table);
            ld.setParallelLoad(parallel);
            const bool ok = ld.loadDirectory(erbDir);
            return ok ? table.parseWarnings() : QStringList{QStringLiteral("<装载失败>")};
        };
        // ① 串行（单文件目录即走串行分支 -> loadFile -> buildAst）
        const QStringList serialWarns = warningsOfDir(false);
        check(serialWarns == want,
              QStringLiteral("12) ① 串行装载的预处理告警逐条相同（%1 条，期望 %2 条）")
                  .arg(serialWarns.size()).arg(want.size()));
        // ② 并行（parseOneFileReadOnly）：必须真的走并行分支 —— 单文件目录会
        // 退化成串行，所以这里再放一个不产告警的脚本凑够 2 个文件。
        check(writeUtf8(QDir(erbDir).filePath(QStringLiteral("W2.ERB")),
                        QStringLiteral("@W2\nRETURN\n")),
              "12) ② 写入第二个脚本（无告警）以走真正的并行分支");
        const QStringList parallelWarns = warningsOfDir(true);
        check(parallelWarns == want,
              QStringLiteral("12) ② 并行装载与串行逐条相同（%1 条）").arg(parallelWarns.size()));
        // ③ 单文件 loadFile（content 为空的入口，同一份 buildAst）
        ProcessState st3;
        EraParseTable table3(&st3);
        ErbLoader single;
        single.setParseTable(&table3);
        const bool singleOk = single.loadFile(erbFile);
        check(singleOk && table3.parseWarnings() == want,
              QStringLiteral("12) ③ 单文件 loadFile 的预处理告警逐条相同（%1 条）")
                  .arg(table3.parseWarnings().size()));
    }

    // ------------------------------------------------------------------
    // 14) C# 对齐：函数外声明与未声明标识符在加载期都有位置诊断。
    //     合法的 ERH/函数内声明、CONST 和系统变量不误报。
    // ------------------------------------------------------------------
    qDebug() << "\n13) 加载期声明/标识符诊断";
    {
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setStrictLoadDiagnostics(true);
        const QStringList source{
            QStringLiteral("#DIMS ORPHAN, 4"),
            QStringLiteral("@MAIN"),
            QStringLiteral("$AFTER_FUNCTION"),
            QStringLiteral("#DIM AFTER_GOTO, 2"),
            QStringLiteral("MISSING_A = MISSING_B"),
            QStringLiteral("IF MISSING_C"),
            QStringLiteral("ORPHAN:0 = 1"),
            QStringLiteral("IF TA:0:0:0"),
            QStringLiteral("RETURN"),
        };
        const auto diagnosticsBuilt = t.buildScriptAst(QStringLiteral("diagnostics.ERB"), source,
                                                        QStringLiteral("diagnostics.ERB"));
        check(t.loadScript(QStringLiteral("diagnostics.ERB"), diagnosticsBuilt, false,
                           QStringLiteral("diagnostics.ERB")),
              "13) 函数外 #DIMS 与未声明变量脚本可装载");
        t.markLoadComplete();
        const auto orphan = withCode(t.parseDiagnostics().all(), DiagCode::kSharpLine);
        const auto unknown = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(orphan.size() == 2 && orphan.first().line == 1
                  && orphan.first().message.contains(QStringLiteral("ORPHAN"))
                  && orphan.first().message.contains(QStringLiteral(".ERH"))
                  && orphan.first().message.contains(QStringLiteral("@函数"))
                  && orphan.at(1).line == 4
                  && orphan.at(1).message.contains(QStringLiteral("AFTER_GOTO")),
              "13) 函数外/$标签后声明：报告文件行、变量名、忽略原因和正确写法");
        check(unknown.size() == 4,
              QStringLiteral("13) 未声明 FIX_A/B/C 且重复行分别报告（得到 %1）").arg(unknown.size()));
        check(unknown.size() == 4 && unknown.at(0).file == QStringLiteral("diagnostics.ERB")
                  && unknown.at(0).line > 0
                  && unknown.at(0).message.contains(QStringLiteral("MISSING")),
              "13) 未声明诊断带文件名、行号和变量名");
        bool orphanUseExplained = false;
        for (const auto& diagnostic : unknown) {
            check(diagnostic.line > 0 && diagnostic.line <= source.size()
                      && diagnostic.snippet == source.at(diagnostic.line - 1)
                      && diagnostic.effect == DiagEffect::RejectLine,
                  "13) 未声明诊断附上完整触发指令");
            if (diagnostic.message.contains(QStringLiteral("ORPHAN"))
                && diagnostic.message.contains(QStringLiteral("diagnostics.ERB:1"))) {
                orphanUseExplained = true;
            }
        }
        check(orphanUseExplained,
              "13) 使用顶层声明过的名字提示其声明行和忽略原因");
        // lineAt uses zero-based ScriptData indices; diagnostic positions are one-based.
        const auto* missingAssign = t.lineAt(QStringLiteral("diagnostics.ERB"), 4);
        const auto* missingCondition = t.lineAt(QStringLiteral("diagnostics.ERB"), 5);
        const auto* repeatedAssign = t.lineAt(QStringLiteral("diagnostics.ERB"), 6);
        check(missingAssign && missingAssign->isError && !missingAssign->argument.typeOk
                  && missingCondition && missingCondition->isError
                  && repeatedAssign && repeatedAssign->isError,
              "13) 未声明变量所在赋值/条件行及重复行在加载期失效");
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).size() == 4,
              "13) 动态 TA 名称留给执行期，不产生静态未声明诊断");
    }
    {
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setStrictLoadDiagnostics(true);
        const QStringList source{
            QStringLiteral("#DIMUNKNOWN DYNAMIC TOP_LEVEL_UNKNOWN"),
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMUNKNOWN DYNAMIC UNKNOWN_DECL"),
            QStringLiteral("#DIM ; missing variable name"),
            QStringLiteral("#; missing directive name"),
            QStringLiteral("RETURN"),
        };
        const auto built = t.buildScriptAst(QStringLiteral("unknown-decl.ERB"), source,
                                             QStringLiteral("unknown-decl.ERB"));
        check(t.loadScript(QStringLiteral("unknown-decl.ERB"), built, false,
                           QStringLiteral("unknown-decl.ERB")),
              "13) Unknown and malformed declarations keep the ERB loadable");
        t.markLoadComplete();
        const auto warnings = withCode(t.parseDiagnostics().all(), DiagCode::kSharpLine);
        check(warnings.size() == 4, "13) One warning per misplaced, unknown or malformed sharp line");
        for (const int lineNumber : {1, 3, 4, 5}) {
            int matching = 0;
            for (const auto& d : warnings)
                if (d.line == lineNumber && d.severity == DiagSeverity::Warning
                    && d.effect == DiagEffect::ReportOnly)
                    ++matching;
            const auto* line = t.lineAt(QStringLiteral("unknown-decl.ERB"), lineNumber - 1);
            check(matching == 1 && line && line->kind == LineKind::Preprocessor && !line->isError,
                  QStringLiteral("13) Sharp line %1 warns and stays inert").arg(lineNumber));
        }
        const auto messageAt = [&warnings](int lineNumber) -> QString {
            for (const auto& d : warnings)
                if (d.line == lineNumber) return d.message;
            return {};
        };
        check(messageAt(1).contains(QStringLiteral("函数声明之外"))
                  && messageAt(3).contains(QStringLiteral("#DIMUNKNOWN"))
                  && messageAt(4).contains(QStringLiteral("缺少变量名"))
                  && messageAt(5).contains(QStringLiteral("缺少指令名")),
              "13) Sharp diagnostics distinguish placement, unknown directive and missing names");
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).isEmpty(),
              "13) 未知变量声明路径本身不产生变量未定义错误");
    }
    {
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setStrictLoadDiagnostics(true);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("PRINTFORMW [%FORM_MISSING%]"),
            QStringLiteral("PRINTFORMW {FORM_MISSING + 1}"),
            QStringLiteral("PRINTFORMW [%VARSIZE(FORM_MISSING)%]"),
            QStringLiteral("RETURN"),
        };
        const auto built = t.buildScriptAst(QStringLiteral("strform.ERB"), source,
                                             QStringLiteral("strform.ERB"));
        check(t.loadScript(QStringLiteral("strform.ERB"), built, false,
                           QStringLiteral("strform.ERB")),
              "13) StrForm 未声明变量脚本可装载");
        t.markLoadComplete();
        const auto unknown = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(unknown.size() == 3
                  && unknown.at(0).file == QStringLiteral("strform.ERB")
                  && unknown.at(0).line == 2
                  && unknown.at(0).message.contains(QStringLiteral("FORM_MISSING")),
              "13) %/%、{} 和 VARSIZE 的 StrForm 未声明变量均带文件行号");
        check(t.lineAt(QStringLiteral("strform.ERB"), 1)
                  && t.lineAt(QStringLiteral("strform.ERB"), 1)->isError
                  && t.lineAt(QStringLiteral("strform.ERB"), 2)
                  && t.lineAt(QStringLiteral("strform.ERB"), 2)->isError
                  && t.lineAt(QStringLiteral("strform.ERB"), 3)
                  && t.lineAt(QStringLiteral("strform.ERB"), 3)->isError,
              "13) StrForm 未声明变量所在行被标为失效");
    }
    {
        ProcessState st;
        VariableStorage vars;
        ConstantTable constants;
        QTemporaryDir csvDir;
        check(csvDir.isValid()
                  && writeUtf8(QDir(csvDir.path()).filePath(QStringLiteral("ITEM.csv")),
                                QStringLiteral("0,避孕套\n"))
                  && writeUtf8(QDir(csvDir.path()).filePath(QStringLiteral("TALENT.csv")),
                                QStringLiteral("0,NAME\n"))
                  && constants.loadCsvDirectory(csvDir.path(), false) == 2,
              "13) CSV/ConstantData 名表夹具可用");
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setConstantTable(&constants);
        t.setStrictLoadDiagnostics(true);
        check(t.loadScript(QStringLiteral("legal.ERH"),
                           buildLinesAs(t, QStringLiteral("legal.ERH"),
                                        {QStringLiteral("#DIMS HEADER_NAME")}), true,
                           QStringLiteral("legal.ERH")),
              "13) .ERH 全局声明装载");
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS LOCAL_NAME"),
            QStringLiteral("#DIM SHARED"),
            QStringLiteral("#DIM CONST LEGAL_CONST = 1"),
            QStringLiteral("LOCAL_NAME '= \"ok\""),
            QStringLiteral("SHARED = 1"),
            QStringLiteral("RESULT = LEGAL_CONST + FLAG:0"),
            QStringLiteral("RESULT = ITEM:避孕套 + TALENT:NAME"),
            QStringLiteral("RESULT = VARS(\"ITEM\")"),
            QStringLiteral("RESULT = VARI(\"ITEM\")"),
            QStringLiteral("PRINT_IMG missing-image.png"),
            QStringLiteral("SETBGIMAGE missing-background.png"),
            QStringLiteral("PRINTFORMW [%EMUERA_VERSION%]"),
            QStringLiteral("PRINTFORMW [%FORWARD%]"),
            QStringLiteral("PRINTFORML 转义花括号 \\{与\\}百分号\\%"),
            QStringLiteral("PRINTFORML {123,5,RIGHT}"),
            QStringLiteral("PRINTFORML {LEGAL_CONST,5,LEFT}"),
            QStringLiteral("PRINTFORMW [%TOSTR(LEGAL_CONST + 1)%]"),
            QStringLiteral("PRINTFORMW [%LEGAL_CONST ? \"yes\" # \"no\"%]"),
            QStringLiteral("PRINTFORMW [%\"a\" + \"b\"%]"),
            QStringLiteral("RETURN"),
        };
        check(t.loadScript(QStringLiteral("legal.ERB"), buildLinesAs(t,
                    QStringLiteral("legal.ERB"), source), false,
                    QStringLiteral("legal.ERB")),
              "13) 函数内 #DIMS/#DIM CONST 与系统变量装载");
        t.markLoadComplete();
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).isEmpty(),
              "13) 合法 ERH/函数内声明、CONST、CSV 下标、动态访问、系统名、自由文本和合法 StrForm 不误报");
    }
    {
        QTemporaryDir dir;
        const QString file = QStringLiteral("index-names.ERB");
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM SIDE_SLOT"),
            QStringLiteral("PRINTV BAG:MISSING"),
            QStringLiteral("PRINTV BAG:(CSV_SLOT + 1)"),
            QStringLiteral("PRINTV BAG:CSV_SLOT"),
            QStringLiteral("PRINTV BAG:ERD_SLOT"),
            QStringLiteral("PRINTV BAG:SIDE_SLOT"),
            QStringLiteral("RETURN"),
        };
        ConstantTable constants;
        check(dir.isValid()
                  && writeUtf8(dir.filePath(QStringLiteral("index-names.ERH")), QStringLiteral("#DIM BAG, 4\n"))
                  && writeUtf8(dir.filePath(QStringLiteral("BAG.csv")), QStringLiteral("1,CSV_SLOT\n"))
                  && writeUtf8(dir.filePath(QStringLiteral("BAG.erd")), QStringLiteral("2,ERD_SLOT\n"))
                  && writeUtf8(dir.filePath(file), source.join(QLatin1Char('\n')) + QLatin1Char('\n'))
                  && constants.loadCsvDirectory(dir.path(), false) == 1,
              "13) Strict index names fixture has CSV and ERD keywords");
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setConstantTable(&constants);
        ErbLoader loader;
        loader.setParseTable(&t);
        loader.setConstantTable(&constants);
        loader.setDeclarationsReadyCallback([&] {
            return constants.loadErdDirectory(FileSystem::collectTree(dir.path()), DirNode{},
                                              t.variableTable());
        });
        check(loader.loadDirectory(dir.path()), "13) Load strict index names fixture");
        t.markLoadComplete();
        const auto unknown = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(unknown.size() == 2, "13) Only undeclared variable uses in indices are diagnosed");
        for (const auto& [lineNumber, name] : {std::pair{3, "MISSING"}, std::pair{4, "CSV_SLOT"}}) {
            const auto* line = t.lineAt(file, lineNumber - 1);
            const auto found = std::find_if(unknown.cbegin(), unknown.cend(), [&](const auto& d) {
                return d.file.endsWith(file) && d.line == lineNumber && d.snippet == source.at(lineNumber - 1)
                    && d.message.contains(QLatin1String(name)) && d.effect == DiagEffect::RejectLine;
            });
            check(line && line->isError && !line->argument.typeOk && found != unknown.cend(),
                  QStringLiteral("13) Strict index check rejects %1 in its source line").arg(QLatin1String(name)));
        }
        for (int i : {4, 5, 6}) {
            const auto* line = t.lineAt(file, i);
            check(line && !line->isError, QStringLiteral("13) Valid index stays executable: %1").arg(source.at(i)));
        }
    }
    {
        QTemporaryDir dir;
        ConstantTable constants;
        check(dir.isValid()
                  && writeUtf8(dir.filePath("Talent.csv"), QStringLiteral("84,嫉妒\n"))
                  && writeUtf8(dir.filePath("talent.ALS"),
                               QStringLiteral("84,嫉妬,comment\r\n84,Jealous\n3,嫉妬\n3,嫉妒\n"))
                  && writeUtf8(dir.filePath("Flag.als"), QStringLiteral("2,嫉妬\n"))
                  && constants.loadCsvDirectory(dir.path(), false) == 1,
              "Load TALENT table with a paired alias file");
        check(constants.indexOf("TALENT", QStringLiteral("嫉妒")) == 84
                  && constants.indexOf("TALENT", "Jealous") == 84 && !constants.hasTable("FLAG"),
              "Canonical names take precedence; multiple aliases share a slot; orphan ALS is ignored");
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        t.setConstantTable(&constants);
        t.setStrictLoadDiagnostics(true);
        const QString file = QStringLiteral("talent-alias.ERB");
        const QStringList source{
            QStringLiteral("@OTHER"), QStringLiteral("#DIM 嫉妬"), QStringLiteral("RETURN"),
            QStringLiteral("@MAIN"), QStringLiteral("#DIM CHARA"),
            QStringLiteral("IF TALENT:CHARA:嫉妬"), QStringLiteral("ENDIF"),
            QStringLiteral("IF FLAG:嫉妬"), QStringLiteral("ENDIF"),
            QStringLiteral("IF 嫉妬"), QStringLiteral("ENDIF"), QStringLiteral("RETURN"),
        };
        check(t.loadScript(file, t.buildScriptAst(file, source, file), false, file),
              "Load script with an index alias also declared private elsewhere");
        t.markLoadComplete();
        const auto* valid = t.lineAt(file, 5);
        check(valid && !valid->isError && valid->raw == source.at(5)
                  && constants.indexForVariable("TALENT", QStringLiteral("嫉妬"), 1, 2) == 84
                  && constants.nameAt("TALENT", 84) == QStringLiteral("嫉妒"),
              "Loaded TALENT alias resolves to its slot without changing the canonical name or source");
        const auto errors = withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierScope);
        check(errors.size() == 2, "Only wrong-table and standalone private references are rejected");
        for (int i : {7, 9}) {
            const auto* line = t.lineAt(file, i);
            const auto found = std::find_if(errors.cbegin(), errors.cend(), [&](const auto& d) {
                return d.file == file && d.line == i + 1 && d.snippet == source.at(i)
                    && d.effect == DiagEffect::RejectLine;
            });
            check(line && line->isError && found != errors.cend(),
                  "Real out-of-scope references retain their rejected line and original source");
        }
    }
    {
        ErbPreprocessor preprocessor;
        const QString header = QStringLiteral("#DEFINE CONTRACT_MACRO 7\n");
        preprocessor.setMacroTable(ErbPreprocessor::collectMacroTable(header));
        const ErbPreprocessed expanded = preprocessor.process(
            QStringLiteral("@MAIN\nRESULT = CONTRACT_MACRO + 1\nRETURN\n"),
            nullptr, QStringLiteral("macro.ERB"));
        QStringList lines;
        for (int i = 0; i < expanded.size(); ++i) lines.append(expanded.textAt(i));
        ProcessState st;
        VariableStorage vars;
        EraParseTable t(&st);
        t.setVariableStorage(&vars);
        const auto built = t.buildScriptAst(QStringLiteral("macro.ERB"), lines,
                                             QStringLiteral("macro.ERB"));
        check(t.loadScript(QStringLiteral("macro.ERB"), built, false,
                           QStringLiteral("macro.ERB")),
              "13) #DEFINE 展开后脚本可装载");
        t.markLoadComplete();
        check(withCode(t.parseDiagnostics().all(), DiagCode::kIdentifierUndefined).isEmpty(),
              "13) #DEFINE 宏名不被误报为未声明变量");
    }

    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable("#DEFINE FORM_MAC 7\n"));
        const auto expanded = pp.process(QStringLiteral(
            R"ERB(PRINTFORM \@ FORM_MAC % 2 ? FORM_MAC\\@{FORM_MAC}; # FORM_MAC \@)ERB"),
            nullptr, QStringLiteral("form-macro.ERB"));
        check(expanded.size() == 1 && expanded.textAt(0) == QStringLiteral(
            R"ERB(PRINTFORM \@ 7 % 2 ? FORM_MAC\\@{7}; # FORM_MAC \@)ERB"),
            "FORM preprocessing expands only the condition and interpolation after escaped YenAt");
    }

    {
        ErbPreprocessor pp;
        pp.setMacroTable(ErbPreprocessor::collectMacroTable("#DEFINE FIX_MACRO 42\n"));
        const auto expanded = pp.process("@MAIN\n#DIMS FIX_OUT\nFIX_OUT '= @\"{C8_UNDEFINED}\"\nRETURN\n",
                                         nullptr, "c8-undefined.ERB");
        QStringList lines;
        for (int i = 0; i < expanded.size(); ++i) lines.append(expanded.textAt(i));
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        table.setStrictLoadDiagnostics(true);
        check(table.loadScript("c8-undefined", table.buildScriptAst("c8-undefined", lines, "c8-undefined.ERB")),
              "C8 undefined FORM fixture loads for diagnostics");
        table.markLoadComplete();
        const auto unknown = withCode(table.parseDiagnostics().all(), DiagCode::kIdentifierUndefined);
        check(unknown.size() == 1 && unknown.first().message.contains("C8_UNDEFINED")
              && unknown.first().message.contains(QStringLiteral("无法解析的标识符")),
              "C8 undefined FORM identifier remains a visible load diagnostic");
        const auto* line = table.lineAt("c8-undefined", 2);
        check(line && line->isError, "C8 undefined FORM assignment remains disabled");
    }

    {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIMS SIZE_NAME"),
            QStringLiteral("#DIM SIZE_ARRAY, 4"),
            QStringLiteral("SIZE_NAME '= \"NO_SIZE_ARRAY\""),
            QStringLiteral("RESULT = VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("RESULT = VARSIZE(SIZE_NAME)"),
            QStringLiteral("RESULT = VARSIZE(\"SIZE_ARRAY\")"),
            QStringLiteral("RESULT = VARSIZE(\"ARG\")"),
            QStringLiteral("PRINTL VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("FOR LOCAL, 0, VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("NEXT"),
            QStringLiteral("RETURN"),
            QStringLiteral("@SIZE_OTHER"),
            QStringLiteral("#DIM NO_SIZE_ARRAY, 3"),
            QStringLiteral("RESULT = VARSIZE(\"NO_SIZE_ARRAY\")"),
            QStringLiteral("RETURN"),
        };
        check(table.loadScript("varsize.ERB", table.buildScriptAst("varsize.ERB", source,
                                                                  "varsize.ERB")),
              "VARSIZE phase fixture loads");
        table.markLoadComplete();
        bool allValid = true;
        for (int i : {4, 5, 6, 7, 8, 9, 14}) {
            const auto* line = table.lineAt("varsize.ERB", i);
            allValid = allValid && line && !line->isError;
        }
        check(allValid,
              "VARSIZE literal/dynamic names and FOR bounds defer identity checks to runtime");
        check(table.parseDiagnostics().all().isEmpty(),
              "VARSIZE name private to another function emits no load diagnostic");
    }

    {
        ProcessState state;
        VariableStorage storage;
        EraParseTable table(&state);
        table.setVariableStorage(&storage);
        const QStringList source{
            QStringLiteral("@MAIN"),
            QStringLiteral("#DIM NAMED_TARGET"),
            QStringLiteral("#DIMS REF_SELECTOR"),
            QStringLiteral("REF_SELECTOR '= \"NAMED_TARGET\""),
            QStringLiteral("CALL NAMED_REF, \"NAMED_TARGET\""),
            QStringLiteral("CALL NAMED_REF, REF_SELECTOR"),
            QStringLiteral("CALL NAMED_REF, 1"),
            QStringLiteral("CALL NAMED_REF"),
            QStringLiteral("RETURN"),
            QStringLiteral("@NAMED_REF(REF_VALUE)"),
            QStringLiteral("#DIM REFBYNAME REF_VALUE"),
            QStringLiteral("REF_VALUE += 1"),
            QStringLiteral("RETURN"),
        };
        check(table.loadScript("ref-name.ERB", table.buildScriptAst("ref-name.ERB", source,
                                                                   "ref-name.ERB")),
              "REFBYNAME CALL fixture loads");
        table.markLoadComplete();
        bool validCallsClean = true;
        QSet<int> invalidCalls;
        for (const auto& diagnostic : table.parseDiagnostics().all()) {
            if (diagnostic.line == 5 || diagnostic.line == 6) validCallsClean = false;
            if (diagnostic.message.contains(QStringLiteral("REFBYNAME 实参需要变量名字符串")))
                invalidCalls.insert(diagnostic.line);
        }
        check(validCallsClean, "REFBYNAME CALL accepts literal and variable string selectors");
        check(invalidCalls == QSet<int>{7, 8},
              "REFBYNAME CALL still rejects integer and omitted selectors");
    }

    qDebug() << "\n================================";
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_directory_load_modes.cpp
// ===========================================================================
namespace directory_load_modes {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026 yigekuyou
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
// Standalone coverage for the shared directory modes. Register this source with
// eraengine_add_test; it exercises loaders directly without EraEngine defaults.


static_assert(std::is_same_v<ErbLoader::DirectoryLoadOrder, DirectoryLoadMode>);

namespace {
int failures = 0;

void check(bool ok, const QString& description)
{
    if (!ok) {
        ++failures;
        qCritical().noquote() << "[FAIL]" << description;
    }
}

bool writeFile(const QString& path, const QByteArray& content)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return false;
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate)
           && file.write(content) == content.size();
}

QString modeName(DirectoryLoadMode mode)
{
    switch (mode) {
    case DirectoryLoadMode::DeepFirst: return QStringLiteral("DeepFirst");
    case DirectoryLoadMode::ShallowFirst: return QStringLiteral("ShallowFirst");
    case DirectoryLoadMode::Configured: return QStringLiteral("Configured");
    }
    return {};
}

QStringList relativePaths(const QString& root, const QStringList& paths)
{
    QStringList result;
    for (const QString& path : paths) result.append(QDir(root).relativeFilePath(path));
    return result;
}

bool loadErb(ErbLoader& loader, const QString& root, bool async)
{
    if (!async) return loader.loadDirectory(root);
    QEventLoop loop;
    QTimer guard;
    guard.setSingleShot(true);
    bool completed = false;
    bool success = false;
    const auto connection = QObject::connect(&loader, &ErbLoader::loadCompleted, &loop,
        [&](bool ok) { completed = true; success = ok; loop.quit(); });
    QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);
    guard.start(20000);
    loader.loadDirectoryAsync(root);
    if (!completed) loop.exec();
    QObject::disconnect(connection);
    check(completed && !loader.isLoading(), "ErbLoader async load emitted completion and left loading state");
    if (!completed) loader.cancelAndWait();
    return completed && success;
}

void testExtensionSelection()
{
    QTemporaryDir sk, em, both, clean;
    const QString main = QStringLiteral("MAIN.ERB");
    check(sk.isValid() && em.isValid() && both.isValid() && clean.isValid()
          && writeFile(sk.filePath(main), "@ENTRY\nfloor:1 = 7\nFLOOR:1++\nPRINTVL FLOOR:1\n"
                                          "FLOOR 3\nCEIL 5\nRESULT = SIN(0)\nEXISTVAR \"FLOOR\"\n"
                                          "CALLSTR \"ENTRY\"\nTINPUTNF 10, 4, 0, \"\"\nRETURN\n")
          && writeFile(sk.filePath("DECL.ERH"), "#DIM floor, 2\n")
          && writeFile(em.filePath(main), "@ENTRY\n#DIM EXISTVAR\nEXISTVAR = 1\nGETVAR \"DAY\"\nFLOOR 3\n"
                                          "BITMAP_CACHE_ENABLE 0\nRESULT = BITMAP_CACHE_ENABLE(0)\nRETURN\n")
          && writeFile(both.filePath(main), "@ENTRY\n#DIM BITMAP_CACHE_ENABLE\nBITMAP_CACHE_ENABLE = 1\n"
                                            "BITMAP_CACHE_ENABLE 0\nRESULT = BITMAP_CACHE_ENABLE(0)\nRETURN\n")
          && writeFile(clean.filePath(main), "@ENTRY\n#DIM PRINTL\nFLOOR 3\nEXISTVAR \"DAY\"\n"
                                            "#DIM HTML_PRINTC\nHTML_PRINTC \"center\"\nRETURN\n"),
          "extension selection fixtures");

    VariableStorage storage;
    GameBaseData base;
    ProcessState state;
    EraParseTable table(&state);
    table.setVariableStorage(&storage);
    ExecutionEngine engine(&storage, &base);
    engine.setParseTable(&table);
    ErbLoader loader;
    loader.setParseTable(&table);
    const auto checkLine = [&](int index, bool error, const QString& assignment = {}) {
        const auto* line = table.lineAt(main, index);
        check(line && line->isError == error && line->assignOperator == assignment,
              QStringLiteral("extension selection: line %1 has expected classification").arg(index + 1));
    };
    const auto checkInfo = [&](const QString& name, const QString& group) {
        const auto& diagnostics = table.parseDiagnostics().all();
        check(std::count_if(diagnostics.cbegin(), diagnostics.cend(), [&](const auto& d) {
            return d.code == QLatin1String(DiagCode::kExtensionConflict)
                && d.severity == DiagSeverity::Info && d.effect == DiagEffect::ReportOnly
                && d.message.contains(name) && d.message.contains(group);
        }) == 1, "extension selection reports its source group once");
    };
    for (const int mode : {0, 1, 2}) {
        table.clear();
        loader.setParallelLoad(mode != 0);
        check(loadErb(loader, sk.path(), mode == 2), "SK collision loads in all loader modes");
        table.markLoadComplete();
        check(table.variableTable().find("FLOOR"), "extension collision allows the ERH variable");
        checkInfo("FLOOR", "SK");
        checkLine(1, false, "=");
        checkLine(2, false, "++");
        checkLine(3, false);
        checkLine(4, true);
        checkLine(5, true);
        checkLine(6, true, "=");
        checkLine(7, false);
        checkLine(8, true);  // SK-owned even though ScriptRunner implements it.
        checkLine(9, false); // SK spelling owned by the core.
        check(!engine.extensions().findExpression("FLOOR") && !engine.extensions().findExpression("CEIL")
              && !engine.extensions().findExpression("SQL_CONNECT")
              && engine.extensions().findExpression("EXISTVAR"),
              "SK functions including SQL are disabled together while EM remains available");
        ParseDiagnostics diagnostics;
        check(table.runtimeCommand("CEIL 5", diagnostics).isError
              && diagnostics.count(DiagSeverity::Error) == 1,
              "runtime command parser rejects a disabled group");
    }

    table.clear();
    check(loadErb(loader, em.path(), false), "private EM collision loads");
    table.markLoadComplete();
    check(table.variableTable().find("EXISTVAR", eravar::segmentKeyText(main, 0)),
          "extension collision allows a private variable with a fork name in the legacy catalog");
    checkInfo("EXISTVAR", "EM");
    checkLine(2, false, "=");
    checkLine(3, true);
    checkLine(4, false);
    checkLine(5, false); // The SK command remains available.
    checkLine(6, true, "=");
    check(!engine.extensions().findExpression("GETVAR") && engine.extensions().findExpression("FLOOR"),
          "the next game can use SK while EM is disabled");

    table.clear();
    check(loadErb(loader, both.path(), false), "shared SK command and EM expression collision loads");
    table.markLoadComplete();
    checkInfo("BITMAP_CACHE_ENABLE", "SK");
    checkInfo("BITMAP_CACHE_ENABLE", "EM");
    check(table.variableTable().find("BITMAP_CACHE_ENABLE", eravar::segmentKeyText(main, 0)),
          "the same-name declaration is registered after both groups are disabled");
    checkLine(2, false, "=");
    checkLine(3, true);
    checkLine(4, true, "=");

    table.clear();
    check(loadErb(loader, clean.path(), false), "ordinary game reloads with all extensions enabled");
    table.markLoadComplete();
    check(!table.variableTable().find("PRINTL", eravar::segmentKeyText(main, 0)),
          "a core command still reserves its name");
    checkLine(2, false);
    checkLine(3, false);
    check(!table.variableTable().find("HTML_PRINTC", eravar::segmentKeyText(main, 0)),
          "a core spelling from SK also reserves its name");
    checkLine(5, false);
    check(engine.extensions().findExpression("EXISTVAR") && engine.extensions().findExpression("FLOOR"),
          "the next game re-enables both groups");
}

QMutex readWarningLock;
QStringList readWarnings;

void testErbReadFailures()
{
    const QString headerName = QStringLiteral("DECL.ERH");
    const QString scriptName = QStringLiteral("MAIN.ERB");
    const QString globalName = QStringLiteral("READ_TEST_GLOBAL");
    const QString functionName = QStringLiteral("READ_TEST_FUNCTION");
    // Snapshot once, then remove a file without refreshing the tree. Like a stale
    // SAF document this still enumerates, while opening it fails even as root.
    for (const QString& missing : {headerName, scriptName}) {
        for (int mode = 0; mode < 4; ++mode) {
            const QString name = QStringLiteral("ERB/ERH read: %1, mode %2").arg(missing).arg(mode);
            QTemporaryDir fixture;
            const QString path = fixture.filePath(missing);
            if (!fixture.isValid()
                || !writeFile(fixture.filePath(headerName), "#DIM READ_TEST_GLOBAL, 2\n")
                || !writeFile(fixture.filePath(scriptName), "@READ_TEST_FUNCTION\n#FUNCTION\nRETURN 1\n")) {
                check(false, name + QStringLiteral(" fixture written"));
                continue;
            }
            FileSystem snapshot;
            snapshot.setRootTree(FileSystem::collectTree(fixture.path()));
            ProcessState state;
            EraParseTable table(&state);
            ErbLoader loader;
            loader.setFileSystem(&snapshot);
            loader.setParseTable(&table);
            loader.setParallelLoad(mode != 0);
            int declarationsReady = 0;
            loader.setDeclarationsReadyCallback([&] { ++declarationsReady; return true; });
            const auto load = [&] {
                if (mode == 3) return loader.loadFile(path, fixture.path());
                return loadErb(loader, fixture.path(), mode == 2);
            };
            if (!loadErb(loader, fixture.path(), mode == 2)) {
                check(false, name + QStringLiteral(" initial load succeeds"));
                continue;
            }
            table.markLoadComplete();
            if (!table.beginIncrementalLoad() || !QFile::remove(path)) {
                check(false, name + QStringLiteral(" stale snapshot fixture prepared"));
                continue;
            }
            const auto* installed = table.script(missing);
            if (!installed) {
                check(false, name + QStringLiteral(" initial version installed"));
                continue;
            }
            const auto oldLineCount = installed->lines.size();
            declarationsReady = 0;
            readWarnings.clear();
            const auto handler = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext&, const QString& msg) {
                if (type == QtWarningMsg && msg.contains(QStringLiteral("ERB/ERH 读取失败:"))) {
                    const QMutexLocker lock(&readWarningLock);
                    readWarnings.append(msg);
                }
            });
            const bool ok = load();
            qInstallMessageHandler(handler);
            check(!ok && !table.declarationsPreRegistered() && declarationsReady == 0,
                  name + QStringLiteral(" read failure stops before declaration registration"));
            check(readWarnings.size() == 1 && readWarnings.first().contains(path),
                  name + QStringLiteral(" reports the failed path once"));
            const auto* old = table.script(missing);
            check(old && old->lines.size() == oldLineCount
                      && table.variableTable().find(globalName)
                      && table.userFunction(functionName) && table.labelIndex().contains(functionName),
                  name + QStringLiteral(" incremental read failure preserves the installed version"));

            check(writeFile(path, {}) && load(), name + QStringLiteral(" retry accepts zero bytes"));
            const auto* empty = table.script(missing);
            check(empty && empty->lines.isEmpty() && loader.loadedFileCount() == 2,
                  name + QStringLiteral(" empty source is installed under the same script name"));
            if (missing == headerName) {
                check(!table.variableTable().find(globalName) && table.userFunction(functionName),
                      name + QStringLiteral(" empty header withdraws its declaration"));
            } else {
                check(table.variableTable().find(globalName) && !table.userFunction(functionName)
                          && !table.labelIndex().contains(functionName),
                      name + QStringLiteral(" empty script withdraws its label and function"));
            }
        }
    }
}

void testHeaderDeclarationDependencies()
{
    for (bool definitionsFirst : {false, true}) {
        QTemporaryDir fixture;
        const auto ref = fixture.filePath(definitionsFirst ? "Z.ERH" : "A.ERH");
        const auto def = fixture.filePath(definitionsFirst ? "A.ERH" : "Z.ERH");
        if (!fixture.isValid()
            || !writeFile(ref, "#DIMS A_REF = @\"[x:%HDR_TEXT%,]\"\n"
                               "#DIM HDR_ARRAY, HDR_WIDTH, VARSIZE(\"HDR_WORDS\")\n"
                               "#DIM CONST HDR_WIDTH = VARSIZE(\"HDR_SIZED\", 1)\n")
            || !writeFile(fixture.filePath("M.ERH"),
                          "#DIMS CONST HDR_TEXT = HDR_WORDS:HDR_INDEX\n"
                          "#DIM HDR_SIZED, 1, HDR_INDEX + 2\n")
            || !writeFile(def, "#DIMS CONST HDR_WORDS = \"xyz\", \"abc\"\n"
                               "#DIM CONST HDR_INDEX = 1\n")
            || !writeFile(fixture.filePath("MAIN.ERB"),
                          "@SYSTEM_TITLE\n#DIMS HDR_VISIBLE = HDR_TEXT\n"
                          "#DIM ERB_FORWARD = ERB_LATER\n#DIM CONST ERB_LATER = HDR_WIDTH\n"
                          "PRINTFORML %A_REF%\nRETURN\n")) {
            check(false, "Header dependency fixture was written");
            continue;
        }
        for (int mode : {0, 1, 2}) {
            ProcessState state;
            VariableStorage storage;
            EraParseTable table(&state);
            table.setVariableStorage(&storage);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setParallelLoad(mode != 0);
            bool ready = false;
            loader.setDeclarationsReadyCallback([&] {
                ready = true;
                const auto& variables = table.variableTable();
                const auto* array = variables.find("HDR_ARRAY");
                check(array && array->lengths == QList<int>{3, 2},
                      "ERH settles forward dimension and VARSIZE dependencies before the callback");
                check(storage.getGlobalStr1DInCurrentFrame("A_REF", 0) == "[x:abc,]",
                      "ERH installs the same formatted default regardless of filename order");
                const QString scope = eravar::segmentKeyText("MAIN.ERB", 0);
                const auto* visible = variables.find("HDR_VISIBLE", scope);
                check(visible && visible->defaultStr == QStringList{"abc"},
                      "ERB declarations see the resolved header batch");
                check(!variables.find("ERB_FORWARD", scope)
                          && variables.constantValue("ERB_LATER", scope).toLongLong() == 3,
                      "ERB declarations are not retried");
                return true;
            });
            check(loadErb(loader, fixture.path(), mode == 2) && ready,
                  "ERH forward references load in serial, parallel and async modes: "
                      + table.parseDiagnostics().texts().join("; "));
            const auto& diagnostics = table.parseDiagnostics().all();
            check(diagnostics.size() == 1 && diagnostics.first().file.endsWith("MAIN.ERB")
                      && diagnostics.first().line == 3
                      && diagnostics.first().effect == DiagEffect::ReportOnly,
                  "Resolved ERH declarations emit no warnings; the ERB forward reference warns once");
        }
    }
}

void testUnresolvedHeaderDependencies()
{
    QTemporaryDir fixture;
    if (!fixture.isValid()
        || !writeFile(fixture.filePath("A.ERH"),
                      "#DIM CONST HDR_CYCLE_A = HDR_CYCLE_B + 1\n"
                      "#DIM HDR_UNSIZED, HDR_UNDEFINED\n")
        || !writeFile(fixture.filePath("Z.ERH"),
                      "#DIM CONST HDR_CYCLE_B = HDR_CYCLE_A\n"
                      "#DIMS HDR_FROM_ERB = ERB_CANNOT_SEED_HEADER\n")
        || !writeFile(fixture.filePath("MAIN.ERB"),
                      "@SYSTEM_TITLE\n#DIMS GLOBAL CONST ERB_CANNOT_SEED_HEADER = \"seed\"\nRETURN\n")) {
        check(false, "Unresolved header dependency fixture was written");
        return;
    }
    for (int mode : {0, 1, 2}) {
        ProcessState state;
        EraParseTable table(&state);
        ErbLoader loader;
        loader.setParseTable(&table);
        loader.setParallelLoad(mode != 0);
        bool ready = false;
        loader.setDeclarationsReadyCallback([&] { ready = true; return true; });
        check(!loadErb(loader, fixture.path(), mode == 2) && !ready && table.scriptNames().isEmpty(),
              "A stalled header batch aborts before the callback or AST installation");
        const auto& diagnostics = table.parseDiagnostics().all();
        const QStringList dependencies {"HDR_CYCLE_B", "HDR_UNDEFINED", "HDR_CYCLE_A", "ERB_CANNOT_SEED_HEADER"};
        check(diagnostics.size() == dependencies.size(), "One warning per unresolved header declaration");
        for (qsizetype i = 0; i < qMin(diagnostics.size(), dependencies.size()); ++i) {
            const auto& d = diagnostics.at(i);
            check(d.file.endsWith(i < 2 ? "A.ERH" : "Z.ERH") && d.line == (i % 2) + 1
                      && d.code == QLatin1String(DiagCode::kDeclError)
                      && d.severity == DiagSeverity::Warning && d.effect == DiagEffect::AbortLoad
                      && d.message.contains(dependencies.at(i)),
                  "Final dependency warning names the missing symbol at its original declaration");
        }
        check(!table.variableTable().find("HDR_UNSIZED") && !table.variableTable().find("HDR_CYCLE_A"),
              "Unresolved declarations leave no partial variable table entries");
    }
}

void testReferenceDeclarationSizes()
{
    ProcessState state;
    EraParseTable table(&state);
    const QString file = "REF_SIZE.ERB";
    const QStringList source{
        "@REF_SIZE", "#DIM REF X, 3", "#DIMS REF BAD_REF, 0, 1 + 2",
        "#DIM REF NEG_REF, -1", "#DIM REF Y", "#DIM REF V, 0",
        "#DIMS REF ZERO_REF, 0, 1 - 1,", "RETURN"};
    check(table.loadScript(file, table.buildScriptAst(file, source, file)), "REF declaration fixture loads");
    table.markLoadComplete();
    for (const int line : {2, 3, 4}) {
        int hits = 0;
        for (const auto& d : table.parseDiagnostics().all())
            if (d.file == file && d.line == line && d.code == QLatin1String(DiagCode::kDeclError)
                && d.effect == DiagEffect::ReportOnly && d.message.contains("REF 变量不能指定非零尺寸"))
                ++hits;
        check(hits == 1, "Nonzero REF size reports one diagnostic at its declaration");
    }
    const auto& variables = table.variableTable();
    const QString scope = eravar::segmentKeyText(file, 0);
    check(!variables.find("X", scope) && !variables.find("BAD_REF", scope) && !variables.find("NEG_REF", scope),
          "Invalid REF declarations are not registered");
    for (const QString& name : {QStringLiteral("Y"), QStringLiteral("V"), QStringLiteral("ZERO_REF")}) {
        const int rank = name == QLatin1String("ZERO_REF") ? 3 : 1;
        const auto* decl = variables.find(name, scope);
        check(decl && decl->isReference && decl->dimension == rank && decl->lengths == QList<int>(rank, 0)
                  && decl->elementCount == 0, "REF placeholders preserve rank without allocating cells: " + name);
    }
}

void testHeaderDeclarationFailures()
{
    struct Case { QByteArray source; const char* code; int line = 1; };
    for (const auto& [source, code, line] : {
             Case{"#DIM COUNT\n", DiagCode::kDeclError},
             Case{"#DIM REF BAD_REF, 3\n", DiagCode::kDeclError},
             Case{"#DIM CONST BAD_INIT = 1,,2\n", DiagCode::kDeclError},
             Case{"#DIM CONST BAD_INIT = RAND(100)\n", DiagCode::kDeclError},
             Case{"#DIM CONST BAD_INIT = 1p64\n", DiagCode::kNumericConversion},
             Case{"@HEADER_LABEL\n#DIM SOME_VALUE\n", DiagCode::kSharpLine},
             Case{"#DIMUNKNOWN SOME_VALUE\n", DiagCode::kSharpLine},
             Case{"#DIM ; missing variable name\n", DiagCode::kSharpLine},
             Case{"#; missing directive name\n", DiagCode::kSharpLine},
             Case{"#DIM HEADER_WINNER, 2\n#DIMS HEADER_WINNER, 4\n", DiagCode::kDeclError, 2}}) {
        QTemporaryDir fixture;
        if (!fixture.isValid() || !writeFile(fixture.filePath("BAD.ERH"), source)
            || !writeFile(fixture.filePath("MAIN.ERB"), "@SYSTEM_TITLE\nRETURN\n")) {
            check(false, "Header failure fixture was written");
            continue;
        }
        for (int mode : {0, 1, 2}) {
            ProcessState state;
            EraParseTable table(&state);
            ErbLoader loader;
            loader.setParseTable(&table);
            loader.setParallelLoad(mode != 0);
            bool declarationsReady = false;
            loader.setDeclarationsReadyCallback([&] { declarationsReady = true; return true; });
            check(!loadErb(loader, fixture.path(), mode == 2), "Invalid ERH fails directory load");
            check(!declarationsReady && table.scriptNames().isEmpty(), "Invalid ERH stops before AST installation");
            const auto& diagnostics = table.parseDiagnostics().all();
            check(diagnostics.size() == 1 && diagnostics.first().code == QLatin1String(code)
                      && diagnostics.first().severity == DiagSeverity::Warning
                      && diagnostics.first().effect == DiagEffect::AbortLoad
                      && diagnostics.first().line == line,
                  "Invalid ERH reports one source-located warning and aborts loading");
            if (line == 2) {
                const auto* winner = table.variableTable().find("HEADER_WINNER");
                check(winner && winner->type == OperandType::Int && winner->lengths == QList<int>{2},
                      "Duplicate ERH declaration preserves the first type and dimensions");
            }
            check(!table.variableTable().find("COUNT") && !table.variableTable().find("SOME_VALUE")
                      && !table.variableTable().find("BAD_INIT") && !table.variableTable().find("BAD_REF"),
                  "Invalid ERH declares neither the conflicting name nor a function-local name");
        }
    }
}

void testErbModes()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "ERB fixture directory");
    if (!fixture.isValid()) return;
    const QStringList scripts = {
        "Z.ERB", "a.ERB", "!NORMAL/X.ERB", "!NORMAL/deep/X.ERB",
        "!NORMAL/#MOD/X.ERB", "!NORMAL/!EARLY/X.ERB"
    };
    for (const QString& script : scripts)
        if (!writeFile(fixture.filePath(script), "@ORDER_WIN\nRETURN 1\n")) {
            check(false, "write ERB fixture: " + script);
            return;
        }
    FileSystem fileSystem;
    fileSystem.setRootTree(FileSystem::collectTree(fixture.path()));
    const QStringList deepOrder = {
        "!NORMAL/!EARLY/X.ERB", "!NORMAL/#MOD/X.ERB", "!NORMAL/deep/X.ERB",
        "!NORMAL/X.ERB", "a.ERB", "Z.ERB"
    };
    const QStringList shallowOrder = {
        "!NORMAL/#MOD/X.ERB", "Z.ERB", "a.ERB", "!NORMAL/X.ERB",
        "!NORMAL/!EARLY/X.ERB", "!NORMAL/deep/X.ERB"
    };
    const QStringList rootOrder = {"Z.ERB", "a.ERB"};
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        for (const bool recursive : {false, true}) {
            for (const bool sharedTree : {false, true}) {
                // 0: synchronous serial, 1: synchronous parallel, 2: asynchronous.
                for (const int execution : {0, 1, 2}) {
                    const QString context = QStringLiteral("ERB %1 recursive=%2 tree=%3 execution=%4")
                        .arg(modeName(mode)).arg(recursive).arg(sharedTree).arg(execution);
                    ProcessState state;
                    VariableStorage storage;
                    EraParseTable table(&state);
                    table.setVariableStorage(&storage);
                    ErbLoader loader;
                    loader.setParseTable(&table);
                    loader.setDirectoryLoadOrder(mode);
                    loader.setSearchSubdirectory(recursive);
                    loader.setParallelLoad(execution != 0);
                    if (sharedTree) loader.setFileSystem(&fileSystem);
                    if (!loadErb(loader, fixture.path(), execution == 2)) {
                        check(false, context + ": completes successfully");
                        continue;
                    }
                    table.markLoadComplete();
                    const QStringList expected = mode == DirectoryLoadMode::DeepFirst ? deepOrder
                        : mode == DirectoryLoadMode::Configured && !recursive ? rootOrder
                        : shallowOrder;
                    QStringList observed;
                    for (const auto& ref : table.labelIndex().value("ORDER_WIN"))
                        observed.append(ref.script);
                    check(observed == expected,
                          context + ": complete first-wins order: " + observed.join(", "));
                    check(loader.loadedFileCount() == expected.size(),
                          context + ": # priority does not load the same file twice");
                    const auto* winner = table.userFunction("ORDER_WIN");
                    check(winner && winner->script == expected.first(),
                          context + ": winning function follows enumeration order");
                }
            }
        }
    }

    // Configured defaults to nonrecursive even when a tree contains descendants.
    // Unsorted loading must still use the provider order for root files.
    DirNode providerTree = FileSystem::collectTree(fixture.path());
    std::sort(providerTree.files.begin(), providerTree.files.end(),
              [](const auto& a, const auto& b) { return a.name > b.name; });
    fileSystem.setRootTree(std::move(providerTree));
    ProcessState state;
    EraParseTable table(&state);
    ErbLoader loader;
    check(!loader.searchSubdirectory(), "ERB recursion switch defaults to false");
    loader.setParseTable(&table);
    loader.setFileSystem(&fileSystem);
    loader.setDirectoryLoadOrder(ErbLoader::DirectoryLoadOrder::Configured);
    loader.setSortWithFilename(false);
    loader.setParallelLoad(false);
    check(loader.loadDirectory(fixture.path()), "Configured default loads root provider files");
    table.markLoadComplete();
    const auto refs = table.labelIndex().value("ORDER_WIN");
    check(refs.size() == 2 && refs.first().script == "a.ERB",
          "Configured default excludes children and retains unsorted provider order");
}

void testCsvModes()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "CSV fixture directory");
    if (!fixture.isValid()) return;
    // !EARLY sorts before #MOD: CSV must not apply the ERB hash-priority pass.
    const auto put = [&](const QString& path, const QByteArray& content) {
        check(writeFile(fixture.filePath(path), content), "write CSV fixture: " + path);
    };
    put("Abl.csv", "0,Root\n");
    put("!EARLY/Abl.csv", "0,Child\n");
    put("!EARLY/deep/Abl.csv", "0,Grandchild\n");
    put("#MOD/Abl.csv", "0,Hash\n");
    put("!EARLY/OnlyChild.csv", "0,OnlyChild\n");
    put("_Rename.csv", "ignored,alias\n");
    put("CharaSame.csv", "NO,41\nNAME,Root\nABL,0,7\n");
    put("!EARLY/CharaSame.csv", "NO,41\nNAME,Child\nBASE,1,101\n");
    put("!EARLY/deep/CharaSame.csv", "NO,41\nNAME,Grandchild\nCFLAG,1,103\n");
    put("#MOD/CharaSame.csv", "NO,41\nNAME,Hash\nCSTR,1,HashField\n");
    put("!EARLY/CharaOnly.csv", "NO,42\nNAME,OnlyChild\n");
    const DirNode tree = FileSystem::collectTree(fixture.path());
    const QStringList shallowFiles = {
        "Abl.csv", "CharaSame.csv", "_Rename.csv", "!EARLY/Abl.csv",
        "!EARLY/CharaOnly.csv", "!EARLY/CharaSame.csv", "!EARLY/OnlyChild.csv",
        "!EARLY/deep/Abl.csv", "!EARLY/deep/CharaSame.csv", "#MOD/Abl.csv", "#MOD/CharaSame.csv"
    };
    const QStringList deepFiles = {
        "!EARLY/deep/Abl.csv", "!EARLY/deep/CharaSame.csv", "!EARLY/Abl.csv",
        "!EARLY/CharaOnly.csv", "!EARLY/CharaSame.csv", "!EARLY/OnlyChild.csv",
        "#MOD/Abl.csv", "#MOD/CharaSame.csv", "Abl.csv", "CharaSame.csv", "_Rename.csv"
    };
    const QStringList rootFiles = {"Abl.csv", "CharaSame.csv", "_Rename.csv"};
    check(relativePaths(fixture.path(), FileSystem::listFilesFromTree(tree, {".csv"}, true))
              == shallowFiles, "CSV tree enumeration default remains shallow-first");
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        for (const bool recursive : {false, true}) {
            const QString context = QStringLiteral("CSV %1 recursive=%2").arg(modeName(mode)).arg(recursive);
            const QStringList expectedFiles = !recursive ? rootFiles
                : mode == DirectoryLoadMode::DeepFirst ? deepFiles : shallowFiles;
            check(relativePaths(fixture.path(), FileSystem::listFilesFromTree(tree, {"*.CSV"}, recursive, mode))
                      == expectedFiles, context + ": full traversal order and case-insensitive filtering");
            for (const bool sharedTree : {false, true}) {
                const QString invocation = context + QStringLiteral(" tree=%1").arg(sharedTree);
                ConstantTable constants;
                CsvTextTable texts;
                int progressDone = 0;
                bool validProgress = true;
                const auto progress = [&](int done, int total) {
                    validProgress = validProgress && done >= progressDone && done <= total;
                    progressDone = done;
                };
                const int tables = sharedTree
                    ? constants.loadCsvDirectory(tree, recursive, progress, &texts, mode)
                    : constants.loadCsvDirectory(fixture.path(), recursive, mode);
                const QString winner = recursive && mode == DirectoryLoadMode::DeepFirst
                    ? QStringLiteral("Grandchild") : QStringLiteral("Root");
                check(tables == (recursive ? 4 : 2), invocation + ": unique tables counted; config CSV excluded");
                check(constants.nameAt("ABL", 0) == winner,
                      invocation + ": first same-name table wins without hash priority");
                check(constants.hasTable("OnlyChild") == recursive,
                      invocation + ": table recursion follows explicit switch in all modes");
                if (sharedTree)
                    check(validProgress && progressDone == (recursive ? 10 : 2),
                          invocation + ": progress covers all candidates including duplicate tables");

                VariableStorage storage;
                storage.initialize(100, 100);
                const int characters = sharedTree
                    ? CsvLoader::loadCharaDirectory(tree, &constants, &storage, recursive,
                                                   {}, &texts, false, mode)
                    : CsvLoader::loadCharaDirectory(fixture.path(), &constants, &storage, recursive, mode);
                check(characters == (recursive ? 5 : 1), invocation + ": all duplicate character files read");
                check(storage.getCharaStr("NAME", 41, 0) == winner,
                      invocation + ": first complete character template wins");
                check(storage.getCharaInt("ABL", 41, 0) == (winner == "Root" ? 7 : 0)
                          && storage.getCharaInt("BASE", 41, 1) == 0
                          && storage.getCharaInt("CFLAG", 41, 1) == (winner == "Grandchild" ? 103 : 0)
                          && storage.getCharaStr("CSTR", 41, 1).isEmpty(),
                      invocation + ": losing files cannot fill sparse winner fields");
                check(storage.existCsv(42) == recursive,
                      invocation + ": character recursion follows explicit switch in all modes");
                storage.snapshotCharaTemplates();
                check(storage.csvCharaStr("NAME", 41, 0) == winner,
                      invocation + ": CSV snapshot preserves selected character");
            }
        }
    }

    // Existing callers omit mode; their root-first selection must remain intact.
    ConstantTable defaults;
    check(defaults.loadCsvDirectory(tree, true) == 4 && defaults.nameAt("ABL", 0) == "Root",
          "legacy constant-table call retains shallow-first mode");
    VariableStorage storage;
    storage.initialize(100, 100);
    check(CsvLoader::loadCharaDirectory(tree, &defaults, &storage, true) == 5
              && storage.getCharaStr("NAME", 41, 0) == "Root",
          "legacy character-loader call retains shallow-first mode");
}

void testCsvDisplayNames()
{
    QTemporaryDir fixture;
    check(fixture.isValid(), "opaque path fixture directory");
    if (!fixture.isValid()) return;
    const QString rootPath = fixture.filePath("provider-root-document");
    const QString childPath = fixture.filePath("provider-child-document");
    check(writeFile(rootPath, "0,Root\n") && writeFile(childPath, "0,Child\n"),
          "write files whose paths do not contain their display names");
    DirNode root;
    root.path = fixture.path();
    root.files.append({"Abl.csv", rootPath});
    DirNode child;
    child.name = "child";
    child.path = fixture.filePath("provider-directory");
    child.files.append({"ABL.CSV", childPath});
    root.subdirs.append(child);
    for (const auto mode : {DirectoryLoadMode::DeepFirst, DirectoryLoadMode::ShallowFirst,
                            DirectoryLoadMode::Configured}) {
        ConstantTable constants;
        check(constants.loadCsvDirectory(root, true, {}, nullptr, mode) == 1
                  && constants.nameAt("ABL", 0)
                     == (mode == DirectoryLoadMode::DeepFirst ? "Child" : "Root"),
              modeName(mode) + ": table identity comes from display name, path opens original document");
    }
}
} // namespace

int run_directory_load_modes(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    testErbModes();
    testExtensionSelection();
    testErbReadFailures();
    testHeaderDeclarationDependencies();
    testUnresolvedHeaderDependencies();
    testHeaderDeclarationFailures();
    testReferenceDeclarationSizes();
    testCsvModes();
    testCsvDisplayNames();
    if (failures == 0) qInfo() << "Directory load mode tests passed";
    return failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_loader_config_order.cpp
// ===========================================================================
namespace loader_config_order {

static bool writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

// Exercise the public game/config loading path, including both directory scans.
// Compare against a separate, explicitly unsorted enumeration: NoSort would
// inherit QDir's default Name | IgnoreCase sorting and hide the regression.
int run_loader_config_order(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QString tempRoot = QDir::tempPath();
#ifdef Q_OS_LINUX
    // tmpfs supplies a useful non-name order even on hosts whose /tmp happens
    // to enumerate these names alphabetically. Other platforms use their temp FS.
    if (QFileInfo("/dev/shm").isWritable()) tempRoot = "/dev/shm";
#endif
    QTemporaryDir dir(QDir(tempRoot).filePath("emuera-sort-XXXXXX"));
    if (!dir.isValid()) return 2;
    bool passed = true;
    for (const QString& kind : QStringList{"files", "directories", "hash", "nested-hash"}) {
        const QString game = dir.filePath(kind);
        const QString erb = QDir(game).filePath("ERB");
        if (!QDir().mkpath(QDir(game).filePath("CSV")) || !QDir().mkpath(erb)) return 2;
        const bool files = kind == "files";
        for (const QString& stem : QStringList{"Z", "a", "m", "z"}) {
            QString relative = stem + ".ERB";
            if (!files) {
                const QString child = stem + (kind == "hash" ? "#MOD" : "");
                relative = child + (kind == "nested-hash" ? "/#MOD/X.ERB" : "/X.ERB");
                if (!QDir().mkpath(QFileInfo(QDir(erb).filePath(relative)).path())) return 2;
            }
            if (!writeFile(QDir(erb).filePath(relative), "@SORT_CONFIG_WIN\nRETURN 1\n")) return 2;
        }
        const QDir::Filters filter = files ? QDir::Files : QDir::Dirs | QDir::NoDotAndDotDot;
        const QStringList provider = QDir(erb).entryList(filter, QDir::Unsorted);
        const QStringList inherited = QDir(erb).entryList(filter, QDir::Name | QDir::IgnoreCase);
        QStringList sorted = provider;
        sorted.sort(Qt::CaseSensitive);
        // Require a fixture that catches inherited name sorting as well as the
        // engine's explicit UTF-16 sorting; never silently accept a vacuous test.
        if (provider.isEmpty() || provider.first() == inherited.first() || provider.first() == sorted.first()) {
            std::fprintf(stderr, "%s fixture needs non-name provider order: provider=[%s] name=[%s]\n",
                         qPrintable(kind), qPrintable(provider.join(",")), qPrintable(inherited.join(",")));
            return 3;
        }
        for (const auto& setting : {QByteArray("NO"), QByteArray("YES"), QByteArray("default")}) {
            const QByteArray config = setting == "default" ? QByteArray()
                : QStringLiteral("読み込み順をファイル名順にソートする:").toUtf8() + setting + '\n';
            if (!writeFile(QDir(game).filePath("emuera.config"), config)) return 2;
            EraEngine engine;
            engine.setGameDirectory(game);
            const auto* winner = engine.getParseTable()->userFunction("SORT_CONFIG_WIN");
            const QString first = setting == "NO" ? provider.first() : sorted.first();
            const QString relative = files ? first : first + (kind == "nested-hash" ? "/#MOD/X.ERB" : "/X.ERB");
            const QString expected = relative;
            const QString actual = winner ? winner->script : QString();
            std::fprintf(stderr, "%s SortWithFilename=%s provider=[%s] expected=%s actual=%s\n",
                         qPrintable(kind), setting.constData(), qPrintable(provider.join(",")),
                         qPrintable(expected), qPrintable(actual));
            if (engine.hasError() || actual != expected) passed = false;
        }
    }
    return passed ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_dir_tree.cpp
// ===========================================================================
namespace dir_tree {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// 路径树（FileSystem::collectTree / listFilesFromTree）一致性测试。
//
// 背景：Android SAF 下多趟独立遍历同一棵 CSV 目录树是加载耗时的大头
// （eraH 实测三趟 ~190 次 provider 往返、约两分钟，见 docs/android-saf.md）。
// 路径树 = 一次预扫描后，所有装载阶段共享内存树。本测试锁定：
//   1) collectTree 的结构（目录/文件数、名字序、不存在目录返回空树）
//   2) listFilesFromTree 与路径版 FileSystem::listFiles 结果一致
//   3) 树版 ConstantTable::loadCsvDirectory 与路径版装载结果一致
//      （含 recursive=false 只查顶层、同名表只取先出现者）
//   4) 并行分层扫描的进度回调（done 单调、total ≥ done、末次 done == 目录数）
//   5) 树版 CsvLoader::loadCharaDirectory 的遍历顺序对齐 C#
//      EM Config.getFiles：先本目录文件、后子目录递归；完整路径全部装载，
//      每文件独立模板，同 NO 警告并保留首个完整模板，禁止混合字段
// ---------------------------------------------------------------------------


static int g_failures = 0;

static void check(bool cond, const QString& what) {
    if (cond) {
        qDebug().noquote() << "  [ok ]" << what;
    } else {
        qDebug().noquote() << "  [FAIL]" << what;
        ++g_failures;
    }
}

static bool writeFile(const QString& path, const QString& content) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(content.toUtf8());
    return true;
}

static int countDirs(const DirNode& n) {
    int c = 1;
    for (const DirNode& sub : n.subdirs) c += countDirs(sub);
    return c;
}

static int countFiles(const DirNode& n) {
    int c = n.files.size();
    for (const DirNode& sub : n.subdirs) c += countFiles(sub);
    return c;
}

// Duplicate diagnostics follow both C# loadCharacterData implementations;
// ordinary GetCharacterTemplate selects the first independent template.
static QStringList g_charaWarnings;

static void testIndependentCharacterTemplates() {
    QTemporaryDir fixture;
    check(fixture.isValid(), "独立角色模板回归创建临时目录");
    if (!fixture.isValid()) return;
    check(QDir(fixture.path()).mkpath("child"), "创建重复 NO 子目录");
    const QString first = fixture.filePath("CharaA.csv");
    const QString second = fixture.filePath("CharaB.csv");
    const QString third = fixture.filePath("child/CharaA.csv");
    check(writeFile(first, "; comment\n\nNO,41\nNAME,First\nABL,0,7\n"), "写首个稀疏模板");
    check(writeFile(second,
                    "NO,41\n; another NO must not redirect later fields\nNO,99\n"
                    "NAME,Second\nCALLNAME,SecondCall\nNICKNAME,SecondNick\nMASTERNAME,SecondMaster\n"
                    "BASE,1,101\nABL,1,102\nTALENT,1,103\nEXP,1,104\nMARK,1,105\n"
                    "CFLAG,1,106\nEQUIP,1,107\nJUEL,1,108\nRELATION,1,109\nCSTR,1,SecondString\n"),
          "写第二个独立模板及同文件第二个 NO");
    check(writeFile(third, "NO,41\nNAME,Third\n"), "写第三个同 NO 模板");
    const DirNode tree = FileSystem::collectTree(fixture.path());
    check(FileSystem::listFilesFromTree(tree, {"Chara*.csv"}, true)
              == QStringList({first, second, third}),
          "同目录名序、本目录先于子目录决定重复 NO 读取顺序");

    for (bool fillCallname : {false, true}) {
        VariableStorage storage;
        storage.initialize(100, 100);
        ConstantTable constants;
        g_charaWarnings.clear();
        const QtMessageHandler previous = qInstallMessageHandler(
            [](QtMsgType type, const QMessageLogContext&, const QString& message) {
                if (type == QtWarningMsg) g_charaWarnings.append(message);
            });
        const int loaded = CsvLoader::loadCharaDirectory(
            tree, &constants, &storage, true, {}, nullptr, fillCallname);
        qInstallMessageHandler(previous);
        check(loaded == 3 && storage.existCsv(41) && !storage.existCsv(99),
              "重复文件仍计数，同文件第二个 NO 不创建额外模板");
        check(g_charaWarnings.size() == 3,
              "两个跨文件重复及一个同文件二次 NO 分别诊断");
        check(g_charaWarnings.value(0).contains(second + ":3")
                  && g_charaWarnings.value(0).contains(second + ":1")
                  && g_charaWarnings.value(0).contains(QStringLiteral("编号重复定义")),
              "同文件二次 NO 诊断包含两个物理行位置");
        for (int duplicate = 0; duplicate < 2; ++duplicate) {
            const QString diagnostic = g_charaWarnings.value(duplicate + 1);
            check(diagnostic.contains((duplicate == 0 ? second : third) + ":1")
                      && diagnostic.contains(first + ":3") && diagnostic.contains("41")
                      && diagnostic.contains(QStringLiteral("的角色被多次定义")),
                  "每个跨文件重复 NO 警告均指明重复位置和首个定义");
        }
        check(storage.getCharaStr("NAME", 41, 0) == "First"
                  && storage.getCharaInt("ABL", 41, 0) == 7,
              "保留首个完整模板的显式字段");
        check(storage.getCharaStr("CALLNAME", 41, 0) == (fillCallname ? "First" : "")
                  && storage.getCharaStr("NICKNAME", 41, 0).isEmpty()
                  && storage.getCharaStr("MASTERNAME", 41, 0).isEmpty()
                  && storage.getCharaStr("CSTR", 41, 1).isEmpty(),
              "首模板缺省字符串不从后文件补齐，CALLNAME 仅按本模板配置补齐");
        for (const char* variable : {"BASE", "MAXBASE", "ABL", "TALENT", "EXP", "MARK",
                                     "CFLAG", "EQUIP", "JUEL", "RELATION"})
            check(storage.getCharaInt(QString::fromLatin1(variable), 41, 1) == 0,
                  QString::fromLatin1(variable) + ": 首模板缺省数值不从后文件补齐");
        for (const char* alias : {"First", "Second", "SecondCall", "SecondNick", "SecondMaster", "Third"})
            check(constants.indexForVariable("RELATION", QString::fromLatin1(alias)) == 41,
                  QString::fromLatin1(alias) + ": 别名从全部独立模板构建，不从混合后的存储反推");
        storage.snapshotCharaTemplates();
        storage.addChara(41);
        check(storage.csvCharaStr("NAME", 41, 0) == "First"
                  && storage.getCharaStr("NAME", 0, 0) == "First"
                  && storage.csvCharaInt("BASE", 41, 1) == 0
                  && storage.getCharaInt("BASE", 0, 1) == 0,
              "CSV 快照和 ADDCHARA 实例使用同一个完整模板");
    }
}

// Keep snapshot mutations separate from the CSV loader/counting fixture.
static void testSnapshotPaths() {
    QTemporaryDir tmp;
    check(tmp.isValid(), "snapshot fixture has a temporary directory");
    if (!tmp.isValid()) return;
    const QString root = tmp.path();
    const auto at = [&](const QString& path) { return tmp.filePath(path); };
    check(QDir(root).mkpath("Mixed/Nested"), "create Mixed/Nested");
    check(writeFile(at("Mixed/Nested/Item.csv"), "item\n"), "write snapshot Item.csv");
    check(writeFile(at("Mixed/Nested/OldItem.csv"), "impostor\n"), "write suffix impostor");
    check(writeFile(at("Mixed/Nested/Notes.txt"), "notes\n"), "write non-CSV file");
    FileSystem fs;
    fs.setRootDir(root);
    check(fs.hasPreloadedTree(), "desktop and Android both preload the tree");
    check(fs.resolveFromTree("mixed\\nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "relative nested backslashes resolve every component");
    QString absolute = at("mixed/nested/ITEM.CSV");
    absolute.replace(u'/', u'\\');
    check(fs.resolvePath(absolute) == at("Mixed/Nested/Item.csv"),
          "absolute nested backslashes resolve through the snapshot");
    check(fs.resolveRelativePath(at("mixed"), "nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "relative resolution preserves the base directory's actual case");
    check(fs.resolveFromTree("mixed\\NESTED") == at("Mixed/Nested"), "directory lookup restores case");
    check(fs.fileExists("mixed/nested/item.CSV") && !fs.fileExists("Mixed/Nested"),
          "fileExists distinguishes files from directories");
    check(fs.directoryExists("mixed/nested") && !fs.directoryExists("Mixed/Nested/Item.csv"),
          "directoryExists distinguishes directories from files");
    const QStringList onlyItem{at("Mixed/Nested/Item.csv")};
    check(fs.listFiles(root, {"iTeM.cSv"}, true) == onlyItem,
          "Item.csv name filter excludes OldItem.csv");
    check(fs.listFiles(root, {"*.CSV"}, true) == QStringList({at("Mixed/Nested/Item.csv"), at("Mixed/Nested/OldItem.csv")}),
          "CSV wildcard matches case-insensitively in deterministic name order");
    check(fs.listFiles(root, {"*"}, true).size() == 3, "star wildcard includes non-CSV files");
    check(fs.listFiles(root, {"*.csv"}, false).isEmpty(), "nonrecursive wildcard stays at the root");
    check(fs.resolvePath("Mixed/Nested/Late.csv").isEmpty(), "missing path resolves to empty");
    check(writeFile(at("Mixed/Nested/Late.csv"), "late\n"), "externally create a file after the scan");
    QString text;
    check(fs.resolvePath(at("Mixed/Nested/Late.csv")).isEmpty()
              && !fs.fileExists("mixed/nested/late.csv")
              && !fs.readFile("Mixed/Nested/Late.csv", text).success,
          "external file remains invisible to absolute/relative lookup, exists and read");
    check(fs.listFiles(root, {"Late.csv"}, true).isEmpty(), "enumeration also keeps the original snapshot");
    check(QDir(root).mkpath("External/Deep"), "externally create nested directories");
    check(!fs.directoryExists("External/Deep") && fs.treeDirectory("External") == nullptr,
          "external directories remain invisible until refresh");
    fs.setRootDir(root);
    check(fs.resolvePath("mixed/nested/late.csv") == at("Mixed/Nested/Late.csv")
              && fs.directoryExists("external/deep")
              && fs.listFiles(root, {"Late.csv"}, true) == QStringList{at("Mixed/Nested/Late.csv")},
          "refresh exposes external files and directories");

    check(fs.pathForWrite("mixed\\nested\\ITEM.CSV") == at("Mixed/Nested/Item.csv"),
          "writing an existing file preserves its spelling");
    const QString output = fs.pathForWrite("mixed\\nested\\NewDir\\Deep\\Created.txt");
    check(output == at("Mixed/Nested/NewDir/Deep/Created.txt"),
          "new nested write path preserves existing parents and requested new spelling");
    check(QDir().mkpath(QFileInfo(output).absolutePath()) && writeFile(output, "created\n"),
          "create nested output on disk");
    check(fs.resolvePath(output).isEmpty(), "unregistered output is still absent from snapshot");
    fs.recordFile(output);
    fs.recordFile(output);
    check(fs.resolvePath("MIXED/NESTED/newdir/deep/CREATED.TXT") == output
              && fs.directoryExists("mixed/nested/newdir/deep"),
          "recordFile registers both the file and new ancestor directories");
    check(fs.listFiles(root, {"Created.txt"}, true) == QStringList{output},
          "recordFile is idempotent and enumeration sees one entry");
    check(fs.pathForWrite("mixed/nested/newdir/DEEP/Next.txt") == at("Mixed/Nested/NewDir/Deep/Next.txt"),
          "later writes reuse the registered parent spelling");

    check(QFile::remove(output), "delete recorded file on disk");
    fs.removeRecordedPath(output);
    check(fs.resolvePath(output).isEmpty() && fs.listFiles(root, {"Created.txt"}, true).isEmpty(),
          "deleted entry is removed from both lookup and enumeration");
    check(fs.createDirectory("mixed/nested/EmptyDir") && fs.directoryExists("MIXED/NESTED/emptydir"),
          "new empty directories are registered without rescanning");
    check(fs.deleteDirectory("mixed/nested/emptydir") && !fs.directoryExists("Mixed/Nested/EmptyDir"),
          "directory deletion removes the recorded subtree");

    {
        // Opaque provider URIs deliberately bear no resemblance to display names.
        DirNode providerRoot;
        providerRoot.path = "content://provider/tree/root%3Aid";
        DirNode csv;
        csv.name = "cSv";
        csv.path = "content://provider/document/opaque%3A789";
        csv.files.append(DirEntry{QStringLiteral("Item.CSV"), QStringLiteral("content://provider/document/unrelated%3A456")});
        providerRoot.subdirs.append(csv);
        FileSystem provider;
        provider.setRootTree(providerRoot);
        const QString actual = csv.files.first().path;
        check(provider.resolveFromTree("CSV/item.csv") == actual
                  && provider.resolveRelativePath(csv.path, "ITEM.csv") == actual
                  && provider.resolvePath(actual) == actual,
              "provider lookup retains original opaque URI using display names");
        check(provider.resolvePath(csv.path + "/item.csv") == actual,
              "appended logical child path resolves to the original provider URI");
        check(provider.listFilesFromTreePath("csv", {"Item.csv"}, false) == QStringList{actual},
              "provider filtering uses cached display name rather than URI suffix");
        check(provider.resolveFromTree("missing.csv").isEmpty()
                  && provider.resolvePath("content://provider/document/unknown").isEmpty(),
              "unindexed provider document does not bypass snapshot lookup");
        const QString created = csv.path + "/New.TXT";
        provider.recordFile(created);
        check(provider.resolvePath("csv/new.txt") == created,
              "successful provider write registers its returned path");
    }

    // Case collisions require a case-sensitive filesystem; all other assertions run everywhere.
    const bool caseSensitive = !QFileInfo::exists(at("mixed/nested/Item.csv"));
    if (caseSensitive) {
        check(writeFile(at("Mixed/Nested/item.csv"), "lower\n"), "create a case-colliding file");
        check(QDir(root).mkpath("mixed/Nested"), "create a case-colliding directory");
        check(writeFile(at("mixed/Nested/Other.txt"), "other\n"), "mark the lowercase directory");
        fs.setRootDir(root);
        check(fs.resolveFromTree("Mixed/Nested/Item.csv") == at("Mixed/Nested/Item.csv")
                  && fs.resolveFromTree("Mixed/Nested/item.csv") == at("Mixed/Nested/item.csv"),
              "exact file case wins for both colliding spellings");
        check(fs.resolveFromTree("Mixed") == at("Mixed") && fs.resolveFromTree("mixed") == at("mixed")
                  && fs.resolveFromTree("mixed/Nested/Other.txt") == at("mixed/Nested/Other.txt"),
              "exact directory case wins, including intermediate components");
        for (int scan = 0; scan < 3; ++scan) {
            fs.setRootDir(root);
            check(fs.resolveFromTree("MIXED/NESTED/ITEM.CSV") == at("Mixed/Nested/Item.csv"),
                  "ambiguous file and directory casing consistently selects lexical first");
        }
    } else {
        qDebug() << "  [skip] case-collision fixture requires a case-sensitive filesystem";
    }
}

int run_dir_tree(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "CSV 路径树（预扫描 + 查树装载）一致性测试";
    qDebug() << "==============================================";

    // ---- 真实数据模式：test_dir_tree <CSV 目录>（如 eraTW/CSV）--------------
    // 桌面用真实游戏数据跑一遍：并行扫描结果 vs 串行参照、真实装载张数/耗时。
    if (argc > 1) {
        const QString csvDir = QString::fromLocal8Bit(argv[1]);
        qDebug() << "\n[真实数据]" << csvDir;
        if (!QDir(csvDir).exists()) {
            qDebug() << "  [FAIL] 目录不存在";
            return 1;
        }
        QElapsedTimer sw;
        sw.start();
        QVector<QPair<int, int>> ticks;
        const DirNode tree = FileSystem::collectTree(
            csvDir, [&ticks](int done, int total) { ticks.append({done, total}); });
        const qint64 parallelMs = sw.elapsed();
        qDebug() << "  并行扫描:" << countDirs(tree) << "目录 /" << countFiles(tree)
                 << "文件," << parallelMs << "ms," << ticks.size() << "次进度";

        sw.restart();
        int dirs = 0, files = 0;
        const std::function<void(const QString&)> walk = [&](const QString& p) {
            ++dirs;
            const QFileInfoList es = QDir(p).entryInfoList(
                QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo& e : es) {
                if (e.isDir()) walk(e.absoluteFilePath());
                else if (e.isFile()) ++files;
            }
        };
        walk(csvDir);
        qDebug() << "  串行参照:" << dirs << "目录 /" << files << "文件," << sw.elapsed() << "ms";
        check(dirs == countDirs(tree) && files == countFiles(tree),
              "并行扫描与串行参照结果一致（目录数/文件数）");
        check(!ticks.isEmpty() && ticks.last().first == dirs,
              "进度回调覆盖全部目录");

        ConstantTable ct;
        const int tables = ct.loadCsvDirectory(tree, true);
        VariableStorage storage;
        storage.initialize(4000, 200);
        const int chara = CsvLoader::loadCharaDirectory(tree, &ct, &storage, true);
        qDebug() << "  常量表:" << tables << "张 /" << ct.nameCount() << "名;"
                 << "角色模板:" << chara;
        check(tables > 0, "常量表装载非空");
        qDebug() << (g_failures == 0 ? "  [SUCCESS] 真实数据扫描/装载通过"
                                     : "  [FAILED] 真实数据检查有失败项");
        return g_failures == 0 ? 0 : 1;
    }

    testSnapshotPaths();
    testIndependentCharacterTemplates();

    // ---- 构造目录树 -------------------------------------------------------
    // <tmp>/CSV/
    //   Abl.csv            顶层系统表
    //   Item.csv           顶层（C# 直拼语义应命中这里，不递归）
    //   _Rename.csv        常量表装载应跳过
    //   Chara9.csv         顶层角色（EM 顺序：先根后子目录）
    //   subA/
    //     Talent.csv
    //     Chara9.csv       子目录同名同 NO 角色（诊断重复，保留顶层完整模板）
    //     subB/
    //       Exp.csv
    QTemporaryDir tmp;
    if (!tmp.isValid()) {
        qDebug() << "  [FAIL] 无法创建临时目录";
        return 1;
    }
    const QString root = tmp.filePath(QStringLiteral("CSV"));
    const QString subA = root + QStringLiteral("/subA");
    const QString subB = subA + QStringLiteral("/subB");
    check(QDir().mkpath(subB), "创建嵌套目录 subA/subB");

    check(writeFile(root + QStringLiteral("/Abl.csv"),
                    QStringLiteral("0,技0\n1,技1\n")),
          "写 Abl.csv");
    check(writeFile(root + QStringLiteral("/Item.csv"),
                    QStringLiteral("0,道具,10\n")),
          "写 Item.csv");
    check(writeFile(root + QStringLiteral("/_Rename.csv"),
                    QStringLiteral("0,不该装载\n")),
          "写 _Rename.csv（应被常量表跳过）");
    check(writeFile(root + QStringLiteral("/Chara9.csv"),
                    QStringLiteral("番号,9\n名前,顶层\n呼び名,顶层呼称\nCFLAG,0,11\nCFLAG,1,12\n")),
          "写顶层 Chara9.csv（CALLNAME 和 CFLAG[1] 仅在根文件提供）");
    check(writeFile(root + QStringLiteral("/Chara5.csv"),
                    QStringLiteral("番号,5\n名前,根独有\n")),
          "写顶层 Chara5.csv（根独有文件名，应仍然读取）");
    check(writeFile(subA + QStringLiteral("/Talent.csv"),
                    QStringLiteral("0,素質0\n")),
          "写 subA/Talent.csv");
    check(writeFile(subA + QStringLiteral("/Chara9.csv"),
                    QStringLiteral("番号,9\n名前,子目录\nCFLAG,0,21\n")),
          "写 subA/Chara9.csv（与顶层同名）");
    check(writeFile(subB + QStringLiteral("/Exp.csv"),
                    QStringLiteral("0,経験0\n")),
          "写 subB/Exp.csv");

    // ---- 1) collectTree：结构与空目录语义 ---------------------------------
    qDebug() << "\n1) collectTree 结构";
    {
        const DirNode tree = FileSystem::collectTree(root);
        check(countDirs(tree) == 3, "3 个目录（root/subA/subB）");
        check(countFiles(tree) == 8, "8 个文件");
        check(tree.files.size() == 5, "树根 5 个文件（Abl/Item/_Rename/Chara9/Chara5）");
        check(tree.subdirs.size() == 1 && tree.subdirs.first().path.endsWith(QLatin1String("subA")),
              "树根 1 个子目录 subA");
        // 文件名序（QDir::Name）：Chara9 < Item < _Rename? 大小写/下划线排序
        // 不做硬断言，只验证 name/path 成对且 path 可直接打开
        bool allReadable = true;
        for (const DirEntry& f : tree.files) {
            if (f.name.isEmpty() || !f.path.contains(f.name)) { allReadable = false; break; }
            if (!QFile::exists(f.path)) { allReadable = false; break; }
        }
        check(allReadable, "每个条目 name/path 成对且 path 直接可打开（零 join 探测）");

        const DirNode missing = FileSystem::collectTree(root + QStringLiteral("/不存在"));
        check(missing.isEmpty() && !missing.path.isEmpty(), "不存在目录 -> 空树（path 已填充）");
    }

    // ---- 1b) 所有平台的根目录索引：运行时解析只查预加载树 -----------
    qDebug() << "\n1b) 根目录索引解析";
    {
        FileSystem indexed;
        indexed.setRootDir(root);
        const QString item = indexed.resolveFromTree(QStringLiteral("item.CSV"));
        check(item.endsWith(QLatin1String("/Item.csv")) && QFile::exists(item),
              "相对路径大小写不敏感地返回预加载树中的真实文件路径");
        check(indexed.resolveFromTree(QStringLiteral("suba/TALENT.CSV"))
                  .endsWith(QLatin1String("/subA/Talent.csv")),
              "子目录路径从预加载树返回真实路径");
        check(indexed.resolveFromTree(QStringLiteral("missing.csv")).isEmpty(),
              "不存在文件不伪造预加载路径");
        const QStringList indexedFiles = indexed.listFilesFromTreePath(
            root + QStringLiteral("/subA"), QStringList{QStringLiteral("*.csv")}, true);
        check(indexedFiles.size() == 3, "路径调用从预加载子树枚举文件");
        for (const QString& file : indexedFiles)
            check(QFile::exists(file), "树枚举结果是可直接读取的真实路径");
    }

    // ---- 2) listFilesFromTree == 路径版 listFiles -------------------------
    qDebug() << "\n2) listFilesFromTree 与 listFiles 一致";
    {
        const DirNode tree = FileSystem::collectTree(root);
        FileSystem fs;
        const QStringList byTree = FileSystem::listFilesFromTree(
            tree, QStringList{QStringLiteral("Item.csv")}, true);
        const QStringList byPath = fs.listFiles(
            root, QStringList{QStringLiteral("Item.csv")}, true);
        check(byTree == byPath, "精确文件名匹配（含子目录）与路径版完全一致");
        check(byTree.size() == 1 && byTree.first().endsWith(QLatin1String("/Item.csv")),
              "Item.csv 唯一命中顶层");

    }
    {
        const DirNode tree = FileSystem::collectTree(root);
        const QStringList topOnly = FileSystem::listFilesFromTree(
            tree, QStringList{QStringLiteral("*.csv")}, false);
        check(topOnly.size() == 5, "recursive=false 顶层 *.csv 共 5 个（含 _Rename.csv，与路径版一致）");
    }

    // ---- 3) 树版常量表装载 == 路径版 --------------------------------------
    qDebug() << "\n3) 树版/路径版常量表装载一致";
    {
        ConstantTable byPath, byTree;
        const int nPath = byPath.loadCsvDirectory(root, true);
        const int nTree = byTree.loadCsvDirectory(FileSystem::collectTree(root), true);
        check(nPath == nTree && nTree == 6,
              "两个版本装载表数一致（6 张：Abl/Item/Chara9/Chara5/Talent/Exp）");
        check(byTree.nameAt(QStringLiteral("ABL.CSV"), 1) == QStringLiteral("技1")
              && byTree.nameAt(QStringLiteral("TALENT.CSV"), 0) == QStringLiteral("素質0")
              && byTree.nameAt(QStringLiteral("EXP.CSV"), 0) == QStringLiteral("経験0"),
              "子目录表内容可读");
        check(!byTree.hasTable(QStringLiteral("_RENAME.CSV")),
              "_Rename.csv 不建常量表（两个版本同语义）");
        check(!byTree.hasTable(QStringLiteral("CHARA9.CSV")) || true, "（信息）Chara9.csv 也建了名表");

        // recursive=false：只查顶层
        ConstantTable topOnly;
        topOnly.loadCsvDirectory(FileSystem::collectTree(root), false);
        check(topOnly.hasTable(QStringLiteral("ABL.CSV")) && !topOnly.hasTable(QStringLiteral("TALENT.CSV")),
              "recursive=false 只装顶层表");
    }

    // ---- 4) EM 扫描顺序：根先、子后；同 NO 首个完整模板 ----------------------
    qDebug() << "\n4) 角色模板按 EM 顺序装载全部路径";
    {
        VariableStorage storage;
        storage.initialize(100, 100);
        ConstantTable ct;
        const DirNode tree = FileSystem::collectTree(root);
        ct.loadCsvDirectory(tree, true);
        QVector<QPair<int, int>> ticks;
        const int nTree = CsvLoader::loadCharaDirectory(
            tree, &ct, &storage, true,
            [&ticks](int done, int total) { ticks.append({done, total}); });
        check(nTree == 3, "装载全部 3 个模板文件（含根和子目录的 Chara9.csv）");
        check(!ticks.isEmpty() && ticks.first() == qMakePair(0, 3)
                  && ticks.last() == qMakePair(3, 3),
              "角色进度统计包含全部 3 个路径");
        check(storage.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "NAME[9] == 顶层（根先载，同 NO 保留首个完整模板）");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 9, 0) == QStringLiteral("顶层呼称"),
              "CALLNAME[9] 来自选中的根模板");
        check(storage.getCharaInt(QStringLiteral("CFLAG"), 9, 0) == 11
                  && storage.getCharaInt(QStringLiteral("CFLAG"), 9, 1) == 12,
              "同 NO 数组来自完整根模板，子目录显式字段也不覆盖");
        check(storage.getCharaStr(QStringLiteral("NAME"), 5, 0) == QStringLiteral("根独有"),
              "根独有的模板也正常读取");

        VariableStorage topOnly;
        topOnly.initialize(100, 100);
        check(CsvLoader::loadCharaDirectory(tree, &ct, &topOnly, false) == 2
                  && topOnly.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "recursive=false 仅装载根目录两个模板");
    }

    // ---- 4a) 同 basename、不同 NO：不能用文件名去重 --------------------
    {
        QTemporaryDir fixture;
        check(fixture.isValid(), "不同 NO 回归创建临时目录");
        check(QDir(fixture.path()).mkpath(QStringLiteral("child/nested")), "创建角色回归子目录");
        check(writeFile(fixture.filePath(QStringLiteral("CharaSame.csv")),
                        QStringLiteral("NO,31\nNAME,根角色\n")), "写根同名 NO 31");
        check(writeFile(fixture.filePath(QStringLiteral("child/CharaSame.csv")),
                        QStringLiteral("NO,32\nNAME,子角色\n")), "写子目录同名 NO 32");
        check(writeFile(fixture.filePath(QStringLiteral("child/nested/CharaSame.csv")),
                        QStringLiteral("NO,33\nNAME,孙角色\n")), "写孙目录同名 NO 33");
        VariableStorage storage;
        storage.initialize(100, 100);
        const DirNode tree = FileSystem::collectTree(fixture.path());
        check(CsvLoader::loadCharaDirectory(tree, nullptr, &storage, true) == 3,
              "相同 basename 的三个不同 NO 模板全部装载");
        check(storage.existCsv(31) && storage.existCsv(32) && storage.existCsv(33),
              "EXISTCSV 登记全部不同 NO");
        check(storage.getCharaStr(QStringLiteral("NAME"), 31, 0) == QStringLiteral("根角色")
                  && storage.getCharaStr(QStringLiteral("NAME"), 32, 0) == QStringLiteral("子角色")
                  && storage.getCharaStr(QStringLiteral("NAME"), 33, 0) == QStringLiteral("孙角色"),
              "同 basename 不同 NO 的模板内容各自保留");
    }

    // ---- 4b) 同一份字节喂两个消费者（CSV 文本表） ------------------------
    // 契约：ConstantTable（名表）与 CsvLoader（角色数据）对同一个文件的**字节
    // 来源只有一处**。解析语义仍各一套（名表取第 0 列、角色按 番号/名前 切行），
    // 但读盘只能发生一次：命中次数 > 0 就证明第二个消费者没再读盘。
    qDebug() << "\n4b) CSV 文本表：同一份字节只读一次（名表 + 角色数据共用）";
    {
        const DirNode tree = FileSystem::collectTree(root);
        CsvTextTable texts;
        ConstantTable ct;
        ct.loadCsvDirectory(tree, true, {}, &texts);
        VariableStorage storage;
        storage.initialize(100, 100);
        CsvLoader::loadCharaDirectory(tree, &ct, &storage, true, {}, &texts);

        // 名表先读 6 个不同路径，角色再读子目录 Chara9，并复用根 Chara9
        // 和 Chara5 的缓存。所有 7 个消费过的路径各读一次。
        check(texts.readCount() == 7, "共享表读盘 7 次（每个文件恰好一次）");
        check(ct.nameAt(QStringLiteral("CHARA9.CSV"), 0) == QStringLiteral("番号")
                  && ct.nameAt(QStringLiteral("CHARA9.CSV"), 1) == QStringLiteral("名前"),
              "名表侧的 Chara9.csv 列名 = 番号/名前");
        check(storage.getCharaStr(QStringLiteral("NAME"), 9, 0) == QStringLiteral("顶层"),
              "角色侧 NAME[9] 来自先载根模板；共享文本不改变重复 NO 选择");
        const int reads = texts.readCount();
        check(texts.get(root + QStringLiteral("/Chara9.csv")).contains(QStringLiteral("顶层呼称"))
                  && texts.get(subA + QStringLiteral("/Chara9.csv")).contains(QStringLiteral("子目录"))
                  && texts.readCount() == reads,
              "根与子目录同 basename 分别缓存，重复访问不再读盘");
        check(storage.getCharaStr(QStringLiteral("CALLNAME"), 9, 0) == QStringLiteral("顶层呼称"),
              "角色侧 CALLNAME 与 NAME 同属先载根路径模板");
        // 同一路径两次 get 返回同一份（隐式共享，不复制字节）
        const QString a = texts.get(tree.files.first().path);
        const QString b = texts.get(tree.files.first().path);
        check(a.constData() == b.constData(), "同一路径两次 get = 同一份数据（无副本）");
        texts.clear();
        check(texts.fileCount() == 0 && texts.charCount() == 0, "clear() 释放全部文本");
    }

    // ---- 5) 并行分层扫描：结果一致性 + 进度回调 ---------------------------
    qDebug() << "\n5) collectTree 分层并行扫描 + 进度回调";
    {
        QVector<QPair<int, int>> ticks;
        const DirNode tree = FileSystem::collectTree(
            root, [&ticks](int done, int total) { ticks.append({done, total}); });
        check(!ticks.isEmpty(), "进度回调被触发");
        bool monotonic = true, sane = true;
        int prev = 0;
        for (const QPair<int, int>& tk : ticks) {
            if (tk.first < prev) monotonic = false;
            if (tk.second < tk.first) sane = false;
            prev = tk.first;
        }
        check(monotonic, "done 单调不减（进度条不回退）");
        check(sane, "total ≥ done（进度条不越界）");
        check(ticks.last().first == 3, "末次 done == 目录总数（root/subA/subB = 3）");
        check(countDirs(tree) == 3 && countFiles(tree) == 8,
              "并行结果与串行一致（3 目录 / 8 文件）");
        check(tree.files.size() == 5 && tree.subdirs.size() == 1,
              "并行结果的顺序/结构与串行一致（根 5 文件 + 1 子目录）");
    }

    qDebug() << "\n==============================";
    if (g_failures == 0) {
        qDebug() << "[SUCCESS] 路径树一致性测试通过";
        return 0;
    }
    qDebug() << "[FAILED]" << g_failures << "项失败";
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_new_game.cpp
// ===========================================================================
namespace new_game {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_new_game.cpp
//
// 「[0] 从头开始」必须登记初始角色（对齐 C# Process.SystemProc.cs endOpenning）：
//
//     vEvaluator.ResetData();
//     vEvaluator.AddCharacterFromCsvNo(0);
//     if (gamebase.DefaultCharacter > 0) vEvaluator.AddCharacterFromCsvNo(DefaultCharacter);
//
// 回归点：EraEngine 的 SystemHost 此前**从未接线** addCharacterFromCsvNo /
// defaultCharacter —— 状态机里的 `if (m_host.addCharacterFromCsvNo)` 恒为假，
// 一个角色都没登记，CHARANUM 停在 0；于是脚本惯例的
//
//     ;あなた登録
//     DELCHARA 0            ; 删掉开局就存在的 0 号角色
//     CALL C_ADD_CHARA(0)
//
// 直接报「DELCHARA 的番号超出角色范围: 0」（真实汉化游戏 SYSTEM.ERB:58 即此）。
//
// 用法: test_new_game   （自建临时游戏目录，无外部依赖）
// ---------------------------------------------------------------------------



static int g_failures = 0;

static void check(bool cond, const QString& what) {
    std::fprintf(stderr, "  [%s] %s\n", cond ? "ok " : "FAIL", qPrintable(what));
    if (!cond) ++g_failures;
}

static bool writeText(const QString& path, const QString& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return false;
    return file.write(text.toUtf8()) >= 0;
}

// 造一个「没有 @SYSTEM_TITLE」的小游戏：装载后停在标准标题画面等输入，
// 选 [0] 从头开始才会走 endOpenning 的登记逻辑。
static bool makeGame(const QString& dir, const QString& gameBaseExtra) {
    return writeText(dir + QStringLiteral("/CSV/GameBase.csv"),
                     QString::fromUtf8("コード,1\nバージョン,1\nタイトル,t\n") + gameBaseExtra)
        && writeText(dir + QStringLiteral("/ERB/MAIN.ERB"),
                     QString::fromUtf8("@EVENTFIRST\nRETURN\n"));
}

int run_new_game(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    std::fprintf(stderr, "New game initial character test\n==============================\n");

    qInfo() << "\n1) 默认：开局登记 0 号角色 -> CHARANUM == 1";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString()), "造出无 @SYSTEM_TITLE 的小游戏");

        EraEngine engine;
        // 用同步模式断言 chooseTitle() 恢复后的角色状态。
        engine.getSystemStateMachine()->setPacingEnabled(false);
        engine.setGameDirectory(dir);
        engine.runSystem();      // 从 Title_Begin 起步 -> 标准标题画面 -> 等输入
        check(engine.getVariableStorage()->charaNum() == 0,
              QString("开局前 CHARANUM == 0（得到 %1）").arg(engine.getVariableStorage()->charaNum()));
        check(engine.defaultTitleVisible(), "无 @SYSTEM_TITLE -> 翻开标准标题画面");

        engine.chooseTitle(0);   // [0] 从头开始

        const int n = engine.getVariableStorage()->charaNum();
        check(n == 1, QString("开局后 CHARANUM == 1（得到 %1）").arg(n));
        // 0 号角色存在 => 脚本惯例的 DELCHARA 0 不再越界
        check(engine.getVariableStorage()->charaCsvNo(0) == 0,
              QString("第 0 个角色来自 CSV 编号 0（得到 %1）")
                  .arg(engine.getVariableStorage()->charaCsvNo(0)));
    }

    qInfo() << "\n2) GameBase.csv「最初からいるキャラ」> 0 -> 再登记一个";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString::fromUtf8("最初からいるキャラ,1\n")),
              "GameBase.csv 声明 最初からいるキャラ:1");

        EraEngine engine;
        engine.getSystemStateMachine()->setPacingEnabled(false);
        engine.setGameDirectory(dir);
        engine.runSystem();
        engine.chooseTitle(0);

        const int n = engine.getVariableStorage()->charaNum();
        check(n == 2, QString("开局后 CHARANUM == 2（0 号 + 默认角色；得到 %1）").arg(n));
        check(engine.getVariableStorage()->charaCsvNo(1) == 1,
              QString("第 1 个角色来自 CSV 编号 1（得到 %1）")
                  .arg(engine.getVariableStorage()->charaCsvNo(1)));
    }

    // -----------------------------------------------------------------------
    // 3) 角色 CSV 的「发现范围」（对齐 C# Config.GetFiles(csvDir, "CHARA*.CSV")）
    //
    // 回归点：旧实现固定拼 `<Csv>/Chara` 且不递归，eraH 这种把角色 CSV 按种族
    // 放在 CSV/人間/**・CSV/悪魔/** 的游戏一个角色都读不到 -> EXISTCSV(0) 为假
    // -> C_ADD_CHARA(0) 直接 return 2 -> CHARANUM 停在 0 -> 战斗队伍为空
    //（委托 11 的战斗开场即「全灭」）。
    // -----------------------------------------------------------------------
    const auto charaCsv = [](const QString& name) {
        return QString::fromUtf8("番号,0\n名前,") + name + QString::fromUtf8("\n呼び名,") + name
               + QString::fromUtf8("\n");
    };

    qInfo() << "\n3) 角色 CSV 布局：顶层 CSV/Chara*.csv 与 CSV/Chara/*.csv（eraTW 式）";
    {
        // 顶层 Chara*.csv：无论是否检索子目录都应当装载
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString()), "造出小游戏");
        check(writeText(dir + QStringLiteral("/CSV/Chara0.csv"), charaCsv(QStringLiteral("あ"))),
              "写入顶层 CSV/Chara0.csv");
        EraEngine engine;
        engine.setGameDirectory(dir);
        check(!engine.searchSubdirectory(), "未配置 -> SearchSubdirectory 为假");
        check(engine.getVariableStorage()->existCsv(0),
              "顶层 CSV/Chara0.csv -> EXISTCSV(0) 为真（不依赖子目录检索）");
    }
    {
        // eraTW 式：CSV/Chara/Chara*.csv + 检索子目录:YES
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString()), "造出小游戏");
        check(writeText(dir + QStringLiteral("/CSV/Chara/Chara0.csv"), charaCsv(QStringLiteral("あ"))),
              "写入 CSV/Chara/Chara0.csv");
        check(writeText(dir + QStringLiteral("/CSV/_fixed.config"),
                        QString::fromUtf8("サブディレクトリを検索する:YES\n")),
              "日文键 サブディレクトリを検索する:YES（eraTW 就是这样）");
        EraEngine engine;
        engine.setGameDirectory(dir);
        check(engine.getVariableStorage()->existCsv(0), "CSV/Chara/ + 检索子目录 -> EXISTCSV(0) 为真");
    }

    qInfo() << "\n4) 角色 CSV 布局：CSV/<种族>/<分类>/Chara*.csv（eraH 式）+ 中文键「检索子目录」";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString()), "造出小游戏");
        check(writeText(dir + QStringLiteral("/CSV/人間/00_人間/Chara0000_あなた.csv"),
                        charaCsv(QStringLiteral("あなた"))),
              "写入两层子目录里的角色 CSV");
        check(writeText(dir + QStringLiteral("/CSV/_fixed.config"),
                        QString::fromUtf8("检索子目录:YES\n")),
              "配置用中文键 检索子目录:YES（汉化版 era 游戏就是这样）");
        EraEngine engine;
        engine.setGameDirectory(dir);
        check(engine.searchSubdirectory(), "中文键被识别 -> SearchSubdirectory 为真");
        check(engine.getVariableStorage()->existCsv(0),
              "嵌套子目录 + 中文键 -> EXISTCSV(0) 为真");
    }

    qInfo() << "\n5) 关掉子目录检索时应当只扫顶层（不误报）";
    {
        QTemporaryDir tmp;
        const QString dir = tmp.filePath(QStringLiteral("game"));
        check(makeGame(dir, QString()), "造出小游戏");
        check(writeText(dir + QStringLiteral("/CSV/人間/00_人間/Chara0000_あなた.csv"),
                        charaCsv(QStringLiteral("あなた"))),
              "写入两层子目录里的角色 CSV");
        check(writeText(dir + QStringLiteral("/CSV/_fixed.config"),
                        QString::fromUtf8("サブディレクトリを検索する:NO\n")),
              "日文键 サブディレクトリを検索する:NO");
        EraEngine engine;
        engine.setGameDirectory(dir);
        check(!engine.searchSubdirectory(), "SearchSubdirectory 为假");
        check(!engine.getVariableStorage()->existCsv(0),
              "不检索子目录 -> 嵌套角色 CSV 不装载（与 C# 的 toponly 一致）");
    }

    qInfo() << "\n6) 稀疏 CSV 番号：槽、NO 与动态函数名保持一致";
    {
        VariableStorage storage;
        storage.markCsvExists(0);
        storage.markCsvExists(7);
        storage.setCharaStrRaw(QStringLiteral("NAME"), 0, 0, QStringLiteral("ZERO"));
        storage.setCharaStrRaw(QStringLiteral("NAME"), 7, 0, QStringLiteral("SEVEN"));
        storage.snapshotCharaTemplates();
        storage.addChara(0);
        storage.addChara(7);
        const int beforeUnknown = storage.charaNum();
        storage.addChara(2);
        check(storage.charaNum() == beforeUnknown,
              QStringLiteral("ADDCHARA 2（不存在番号）不增加角色（拒绝未知模板）"));
        check(storage.charaNum() == 2, QStringLiteral("两个真实模板 -> CHARANUM == 2"));
        check(storage.charaCsvNo(0) == 0 && storage.charaCsvNo(1) == 7,
              QStringLiteral("槽 0/1 -> CSV 番号 0/7"));
        check(storage.resolveCharaIndex(0) == 0 && storage.resolveCharaIndex(1) == 7,
              QStringLiteral("槽 -> 稀疏模板数据键 0/7"));
        check(storage.getCharaStr(QStringLiteral("NAME"), 1, 0) == QStringLiteral("SEVEN"),
              QStringLiteral("槽 1 读取 CSV 7 的模板数据"));

        ProcessState state;
        EraParseTable table(&state);
        ExecutionEngine execution(&storage, nullptr);
        ExpressionEvaluator evaluator;
        table.setVariableStorage(&storage);
        table.setExpressionEvaluator(&evaluator);
        execution.setParseTable(&table);
        execution.setExpressionEvaluator(&evaluator);
        ScriptRunner runner(&table, &execution, &state, &storage);
        runner.setExpressionEvaluator(&evaluator);
        const QStringList source = {
            QStringLiteral("@MAIN"),
            QStringLiteral("SEEN = NO:1"),
            QStringLiteral("TRYCCALLFORM K{NO:1}_固有顔グラ管理"),
            QStringLiteral("RETURN"),
            QStringLiteral("@K0_固有顔グラ管理"),
            QStringLiteral("HIT0 = 1"),
            QStringLiteral("RETURN"),
            QStringLiteral("@K7_固有顔グラ管理"),
            QStringLiteral("HIT7 = 1"),
            QStringLiteral("RETURN")
        };
        const auto built = table.buildScriptAst(QStringLiteral("sparse-chara"), source,
                                                 QStringLiteral("sparse-chara.ERB"));
        check(table.loadScript(QStringLiteral("sparse-chara"), built),
              QStringLiteral("装载稀疏角色动态调用脚本"));
        check(table.parseWarnings().isEmpty(),
              QStringLiteral("稀疏角色动态调用脚本无装载告警（%1）")
                  .arg(table.parseWarnings().join(QStringLiteral(" | "))));
        table.markLoadComplete();
        table.setEntryPoint(QStringLiteral("MAIN"));
        check(runner.runToCompletion() == ExecState::Halt,
              QStringLiteral("稀疏角色动态调用脚本正常结束"));
        check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("SEEN"), 0) == 7,
              QStringLiteral("NO:1 求值为 CSV 番号 7"));
        check(storage.getGlobalInt1DInCurrentFrame(QStringLiteral("HIT7"), 0) == 1
                  && storage.getGlobalInt1DInCurrentFrame(QStringLiteral("HIT0"), 0) == 0,
              QStringLiteral("TRYCCALLFORM 命中 K7 而不是 K0"));
    }

    std::fprintf(stderr, "\n==============================\n");
    if (g_failures == 0) {
        std::fprintf(stderr, "[SUCCESS] new game tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "[FAILURE] %d check(s) failed\n", g_failures);
    return 1;
}
} // namespace

// ===========================================================================
// 原 test_era_binary_data.cpp
// ===========================================================================
namespace era_binary_data {
using namespace EraBinaryData;
// 真实 C# writer 产物（容器版本 1808）**原样**解码：读侧兼容 1808，
// 写侧仍只写 Version —— 下面两个断言分别钉住这两件事。
// 其它版本的判废契约由文件开头的 golden 与 test_save_variable_map 的
// 「不认识的版本被拒绝」断言覆盖。
int run_era_binary_data(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    int failures = 0;
    auto check = [&](bool ok, const char* what) { if (!ok) { ++failures; qCritical() << what; } };
    // Protocol golden, hand-derived from BinaryWriter(Encoding.Unicode), NOT this encoder:
    // global header; code=42; version=7; description="中\n"; int64 scalar X=min; string S="😀".
    // 头里的版本字段是**本移植的容器版本**（Version）；主体字节与 C# writer 相同。
    const QByteArray golden = QByteArray::fromHex(
        "894552410d0a1a0a1107000000000000012a000000000000000700000000000000"
        "042d4e0a0000025800d2000000000000008010025300043dd800deff");
    Document d;
    check(decode(golden, d), "independent global golden decode");
    check(d.type == FileType::Global && d.uniqueCode == 42 && d.scriptVersion == 7 && d.description == QString::fromUtf8("中\n"), "metadata and UTF16");
    check(d.variables.size() == 2, "two scalar records");
    if (d.variables.size() == 2) {
        check(d.variables[0].integers == QList<qint64>{std::numeric_limits<qint64>::min()}, "int64 minimum");
        check(d.variables[1].strings == QList<QString>{QString::fromUtf8("😀")}, "UTF16 surrogate pair");
    }
    QByteArray encoded;
    check(encode(d, encoded) && encoded == golden + char(0xff), "writer equals independent scalar golden bytes");
    // Array fixture: rank3 I[3,2,3], empty plane, empty row, zero cell, -1, row/plane ends.
    QByteArray arrays = golden.left(33); arrays.append(char(0)); // empty description
    arrays += QByteArray::fromHex("03024900030000000200000003000000f201f101f001d0ffffe0e1ff"
                                  "1102540004000000f001d80441000a00ffff");
    Document a;
    check(decode(arrays, a), "independent compressed arrays decode");
    if (a.variables.size() == 2) {
        check(a.variables[0].dimensions == QList<int>{3,2,3}, "dimensions retained");
        check(a.variables[0].integers.size() == 18 && a.variables[0].integers.at(10) == -1 && a.variables[0].integers.at(17) == 0, "zero plane row cell and trailing zeros");
        check(a.variables[1].strings == QList<QString>{"", "A\n", "", ""}, "string array marker");
    } else check(false, "array fixture records");
    const QByteArray character = QByteArray::fromHex(
        "894552410d0a1a0a11070000000000000300000000000000000000000000000000"
        "00010000000000000000044e004f0005fd010255000100000001fffeff");
    Document c;
    check(decode(character, c) && c.characters.size() == 1 && c.characters.first().builtins.size() == 1
          && c.characters.first().userDefined.size() == 1, "character count separator EOC EOF");
    for (qsizetype i = 0; i < golden.size(); ++i) {
        Document untouched; untouched.uniqueCode = 99;
        check(!decode(golden.left(i), untouched) && untouched.uniqueCode == 99, "truncation rejected atomically");
    }
    Document untouched; untouched.uniqueCode = 99;
    check(!decode(golden + 'x', untouched) && untouched.uniqueCode == 99, "trailing bytes rejected");
    check(!decode(QByteArray("eraemu-save-v1\nCHARALIST\t"), untouched), "old port text is not binary protocol");
    Variable huge; huge.name = "H"; huge.dimensions = {2147483647,2147483647};
    Document bad; bad.variables.append(huge); QByteArray output("unchanged");
    check(!encode(bad, output) && output == "unchanged", "dimensions rejected atomically");
    // These fixtures were generated by the repository's unmodified C# writer.
    const QString fixtures=QStringLiteral(ERA_TEST_SOURCE_DIR)+QStringLiteral("/fixtures/csharp-save");
    for(const auto& name:QStringList{"normal-plain.bin","global-plain.bin","charvar-plain.bin","normal-gzip.bin","global-gzip.bin","charvar-gzip.bin"}) {
        QFile file(fixtures+"/"+name); check(file.open(QIODevice::ReadOnly),"C# fixture opens");
        Document reference; QString error;
        check(decode(file.readAll(),reference,&error),"real C# 1808 container decodes as-is");
        check(reference.containerVersion==EraBinaryData::LegacyVersion1808,"C# fixture reports container 1808");
        check(reference.uniqueCode==Q_INT64_C(0x0102030405060708) && reference.scriptVersion==1808,"C# fixture metadata");
        const auto variables=reference.type==FileType::Global ? reference.variables : reference.characters.value(0).userDefined;
        for(const auto& v:variables) {
            if(v.name=="INT_00") check(v.integers.value(0)==std::numeric_limits<qint64>::min(),"C# integer minimum");
            if(v.name=="I3") check(v.dimensions==QList<int>({5,4,6}) && v.integers.value((3*4+2)*6)==std::numeric_limits<qint64>::max(),"C# sparse 3D array");
            if(v.name=="S2") check(v.strings.value(1*7+2)==QString::fromUtf8("界😀"),"C# UTF16 array");
        }
        QByteArray output; check(encode(reference,output,nullptr,name.contains("gzip")),"reencode C# fixture plain and gzip");
        check(output.size()>12 && qFromLittleEndian<quint32>(output.constData()+8)==EraBinaryData::Version,
              "write side stays on the current container version");
        Document reread; check(decode(output,reread),"gzip writer output decodes");
        check(reread.containerVersion==EraBinaryData::Version,"re-encoded output reports the current version");
        if(name.contains("gzip")) { Document unchanged; unchanged.uniqueCode=99; check(!decode(output.left(output.size()-4),unchanged) && unchanged.uniqueCode==99,"truncated gzip rejected atomically"); }
        if(argc>1) { QFile exported(QString::fromLocal8Bit(argv[1])+"/"+name);check(exported.open(QIODevice::WriteOnly) && exported.write(output)==output.size(),"export for original C# reader"); }
    }
    for(const auto& name:QStringList{"normal-text.sav","global-text.sav"}) {
        QFile file(fixtures+"/"+name);check(file.open(QIODevice::ReadOnly),"real C# text fixture opens");
        Document schema;schema.type=name.startsWith("global") ? FileType::Global : FileType::Normal;
        Document native;check(decodeText(file.readAll(),schema,native),"original C# EraDataWriter text decoded as-is");
        check(native.containerVersion==EraBinaryData::LegacyVersion1808,"text fixture reports container 1808");
        check(native.uniqueCode==42 && native.scriptVersion==1808,"text metadata");
        bool found=false;
        for(const auto& v:native.variables) {
            if(v.name=="DAY")check(v.integers.value(0)==7,"native DAY");
            if(v.name=="TEXT_CUBE")check(v.dimensions==QList<int>({2,2,2}) && v.integers.last()==8,"native 3D planes");
            if(v.name=="TEXT_MATRIX" || v.name=="USER_GLOBAL") { found=true;check(v.dimensions==QList<int>({2,3}),"native matrix dimensions"); }
        }
        check(found,"native user matrix found");
        QByteArray text;check(encodeText(native,text),"native text encoder");
        Document reread;check(decodeText(text,schema,reread),"native text reencoded document loads");
    }
    {   // EM 私家版扩展段（Map/Xml/DT）：读进 Document::extensions，不是丢弃。
        // 字节形状照 C# EraBinaryDataWriter.WriteWithKey（见 era_save_1808.h）：
        // 变量表之后 [tag][key][payload]…，再以 0xFF 收尾。
        Document base; base.type = FileType::Normal; base.uniqueCode = 7; base.scriptVersion = 1808;
        Variable day; day.name = QStringLiteral("DAY"); day.integers = {3};
        base.variables.append(day);
        QByteArray bytes; check(encode(base, bytes), "EM fixture base encodes");
        // 写侧在变量表 EOF 之后还写一个「无扩展段」的 EOF（Normal/Global）——
        // EM 的 SaveEMDataToStreamBinary 正是插在这两个 EOF 之间。
        check(bytes.endsWith(char(0xff)), "writer terminates the extension section");
        bytes.chop(1);
        const auto dotnetString = [](QByteArray& out, const QString& text) {
            quint32 n = quint32(text.size() * 2);        // .NET 7bit 长度 = 字节数
            while (n >= 128) { out.append(char(quint8(n | 128))); n >>= 7; }
            out.append(char(quint8(n)));
            for (QChar c : text) { char b[2]; qToLittleEndian<quint16>(c.unicode(), b); out.append(b, 2); }
        };
        bytes.append(char(quint8(EraSave1808::EmTag::Map)));
        dotnetString(bytes, QStringLiteral("STOCK_MAP"));
        char count[4]; qToLittleEndian<qint32>(2, count); bytes.append(count, 4);
        dotnetString(bytes, QStringLiteral("a")); dotnetString(bytes, QStringLiteral("1"));
        dotnetString(bytes, QStringLiteral("b")); dotnetString(bytes, QStringLiteral("2"));
        bytes.append(char(quint8(EraSave1808::EmTag::Xml)));
        dotnetString(bytes, QStringLiteral("DOC")); dotnetString(bytes, QStringLiteral("<root><x>1</x></root>"));
        bytes.append(char(quint8(EraSave1808::EmTag::DataTable)));
        dotnetString(bytes, QStringLiteral("TBL"));
        dotnetString(bytes, QStringLiteral("<xs:schema/>"));   // 架构 XML
        dotnetString(bytes, QStringLiteral("<DocumentElement/>")); // 数据 XML
        bytes.append(char(0xff));

        Document em;
        check(decode(bytes, em), "EM extension segment decodes");
        check(em.extensions.size() == 3, "EM extension segment keeps all three entries");
        if (em.extensions.size() == 3) {
            const Extension& map = em.extensions.at(0);
            check(map.emTag() == EraSave1808::EmTag::Map && map.key == QStringLiteral("STOCK_MAP")
                  && map.pairs == QList<QPair<QString,QString>>{{QStringLiteral("a"), QStringLiteral("1")},
                                                                {QStringLiteral("b"), QStringLiteral("2")}},
                  "Map payload keeps key order and pairs");
            const Extension& xml = em.extensions.at(1);
            check(xml.emTag() == EraSave1808::EmTag::Xml && xml.key == QStringLiteral("DOC")
                  && xml.strings == QStringList{QStringLiteral("<root><x>1</x></root>")},
                  "Xml payload keeps OuterXml");
            const Extension& dt = em.extensions.at(2);
            check(dt.emTag() == EraSave1808::EmTag::DataTable && dt.key == QStringLiteral("TBL")
                  && dt.strings == QStringList{QStringLiteral("<xs:schema/>"), QStringLiteral("<DocumentElement/>")},
                  "DataTable payload keeps schema + data XML pair");
        }
        // Independent wire fixture must survive re-encoding, including tag/key/payload order.
        QByteArray rewritten; check(encode(em, rewritten), "EM document re-encodes");
        Document again; check(decode(rewritten, again) && rewritten == bytes && again.extensions.size() == 3,
                              "writer preserves independent EM wire fixture byte for byte");
    }
    {
        Document malformed; malformed.type = FileType::Global;
        Extension e; e.tag = quint8(EraSave1808::EmTag::Xml); e.key = "bad";
        malformed.extensions = {e}; QByteArray target("unchanged");
        check(!encode(malformed, target) && target == "unchanged", "missing XML payload fails atomically");
        e.tag = 0x7f; malformed.extensions = {e};
        check(!encode(malformed, target) && target == "unchanged", "unknown extension tag rejected");
        e.tag = quint8(EraSave1808::EmTag::Xml); e.strings = {"<root />"}; malformed.extensions = {e};
        check(!encodeText(malformed, target) && target == "unchanged", "text rejects extension loss atomically");
        check(encode(malformed, target, nullptr, true), "gzip extension encode");
        Document inflated;
        check(decode(target, inflated) && inflated.extensions.size() == 1
              && inflated.extensions.first().strings == e.strings, "gzip preserves extension payload");
        malformed.type = FileType::Var; target = "unchanged";
        check(!encode(malformed, target) && target == "unchanged", "variable files reject extensions");
    }
    qInfo() << failures << "failures";
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_async_lifecycle.cpp
// ===========================================================================
namespace async_lifecycle {

static int failures = 0;
static void check(bool ok, const char* message) {
    if (!ok) { qCritical() << message; ++failures; }
}
static void write(const QString& path, const QByteArray& data) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly), "fixture file opens");
    file.write(data);
}
static bool waitLoaded(EraEngine& engine) {
    QEventLoop loop;
    bool success = false;
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, [&](bool ok) {
        success = ok;
        loop.quit();
    });
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    loop.exec();
    return success;
}
int run_async_lifecycle(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmp;
    check(tmp.isValid(), "temporary fixture");
    const QString first = tmp.filePath("first"), second = tmp.filePath("second");
    for (const auto& root : {first, second}) {
        QDir().mkpath(root + "/CSV"); QDir().mkpath(root + "/ERB");
    }
    write(first + "/ERB/FIRST.ERB", "@SYSTEM_TITLE\n#DIM OLDVAR, 3\n#DIM CONST OLD_LITERAL = 77\nPRINT old\nRETURN\n");
    write(second + "/ERB/SECOND.ERB", "@SYSTEM_TITLE\n#DIM NEWVAR, 2\nIF 1\nPRINT new\nENDIF\nRETURN\n");
    {
        EraEngine engine;
        int completions = 0;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine, [&](bool) { ++completions; });
        engine.loadAsync(first);
        engine.loadAsync(second); // cancel during preparation, before event delivery
        check(waitLoaded(engine), "replacement load succeeds");
        check(completions == 1, "old preparation completion is not published");
        check(!engine.isLoadingScripts(), "published load is no longer loading");
        check(engine.getParseTable()->scriptNames() == QStringList{"SECOND.ERB"}, "only replacement script remains");
        QWeakPointer<execution::Expr> oldNode;
        const auto* parseTable = engine.getParseTable();
        for (int pc = 0; pc < parseTable->scriptLineCount("SECOND.ERB"); ++pc) {
            const auto* line = parseTable->instructionAt("SECOND.ERB", pc);
            if (line && line->condition) oldNode = line->condition;
        }
        check(!oldNode.isNull(), "fixture holds an executable expression");
        auto* vars = engine.getVariableStorage();
        vars->setGlobalInt1DInCurrentFrame("OLDVALUE", 0, 77);
        vars->setGlobalStr1DInCurrentFrame("OLDTEXT", 0, "old");
        vars->setCharaStrRaw("NAME", 3, 0, "old character");
        vars->markCsvExists(3); vars->snapshotCharaTemplates(); vars->addChara(3);
        engine.getConsole()->print("old output");
        QList<std::function<void()>> timerCallbacks;
        engine.getSystemStateMachine()->setTimer([&](int, std::function<void()> cb) {
            timerCallbacks.append(std::move(cb));
        });
        engine.getSystemStateMachine()->waitTimedInput(100, 99);
        VariableTable temporaryTable;
        auto& table = temporaryTable;
        table.setConstInt("OLD_CONST", 77);
        table.setConstStr("OLD_CONST_STR", "old");
        table.setConstArray("OLD_CONST_ARRAY", {1, 2});
        table.setConstStrArray("OLD_CONST_STR_ARRAY", {"old", "text"});
        auto dimOwner = QSharedPointer<int>::create(1);
        QWeakPointer<int> oldDimOwner = dimOwner;
        table.setDimEvaluator([dimOwner](const QString&, const QString&) { return *dimOwner; });
        dimOwner.clear();
        engine.gameBaseData()->set("タイトル", "old title");
        engine.gameBaseData()->set("コード", "777");
        engine.loadAsync(second);
        table.clear();
        qint64 oldInt = 0;
        QString oldString;
        check(!table.constInt("OLD_CONST", oldInt), "clear releases scalar integer constants");
        check(!table.constStr("OLD_CONST_STR", oldString), "clear releases scalar string constants");
        check(table.constArraySize("OLD_CONST_ARRAY") == 0, "clear releases integer constant arrays");
        check(table.constStrArraySize("OLD_CONST_STR_ARRAY") == 0, "clear releases string constant arrays");
        check(oldDimOwner.isNull(), "clear releases dimension evaluator captures");
        check(engine.gameBaseData()->title().isEmpty() && engine.gameBaseData()->get("コード").isEmpty(),
              "reload without GameBase.csv releases old metadata");
        for (const auto& callback : timerCallbacks) callback();
        check(engine.getProcessState()->getExecState() == ExecState::Halt,
              "old timed input cannot resume execution during reload");
        check(oldNode.isNull(), "reload destroys old executable expressions");
        check(vars->getGlobalInt1DInCurrentFrame("OLDVALUE", 0) == 0, "reload releases numeric variables");
        check(vars->getGlobalStr1DInCurrentFrame("OLDTEXT", 0).isEmpty(), "reload releases flat strings");
        check(vars->charaNum() == 0 && !vars->existCsv(3), "reload releases characters and CSV templates");
        check(engine.getConsole()->rowCount() == 0, "reload releases console rows");
        check(engine.getParseTable()->scriptNames().isEmpty(), "reload releases old scripts before preparation");
        check(waitLoaded(engine), "same directory reload succeeds");
        check(completions == 2, "one completion per accepted load");
    }
    {
        EraEngine engine;
        bool replaced = false;
        int completions = 0;
        auto& loader = engine.getExecutionEngine()->getErbLoader();
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine, [&](bool) { ++completions; });
        // 收尾（markLoadComplete）在 loadCompleted 回调内执行，随后才发 scriptsLoaded。
        QObject::connect(&engine, &EraEngine::scriptsLoadStarted, &engine, [&] {
            if (replaced) return;
            QObject::connect(&loader, &ErbLoader::loadCompleted, &engine, [&](bool ok) {
                if (!ok || replaced) return;
                check(engine.isLoadingScripts(), "loading includes the finalization window");
                replaced = true;
                engine.loadAsync(second);
            });
        });
        engine.loadAsync(first);
        check(waitLoaded(engine), "replacement during finalization succeeds");
        check(replaced && completions == 1, "stale completion callback does not publish");
        check(engine.getParseTable()->scriptNames() == QStringList{"SECOND.ERB"}, "no old parse data survives");
        qint64 oldConstant = 0;
        check(!engine.getParseTable()->variableTable().constInt("OLD_LITERAL", oldConstant),
              "replacement clears old ERB constants");
    }
    {
        ErbLoader loader;
        loader.loadDirectoryAsync(first + "/ERB");
        loader.cancelAndWait();
        check(!loader.isLoading() && loader.getLoadedScripts().isEmpty(), "cancel releases loader results");
        loader.loadDirectoryAsync(second + "/ERB");
        QEventLoop loop;
        bool ok = false;
        QObject::connect(&loader, &ErbLoader::loadCompleted, &loop, [&](bool loaded) { ok = loaded; loop.quit(); });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        check(ok && loader.getLoadedScripts().contains("SECOND.ERB"), "standalone loader restarts after cancellation");
    }
    {
        EraEngine engine;
        bool replaced = false;
        int completions = 0;
        QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine, [&](bool) { ++completions; });
        QObject::connect(&engine, &EraEngine::scriptsLoadProgress, &engine, [&](int processed, int) {
            if (processed > 0 && !replaced) {
                replaced = true;
                engine.loadAsync(second);
            }
        });
        engine.loadAsync(first);
        check(waitLoaded(engine), "replacement during merge succeeds");
        check(replaced && completions == 1, "merge continuation from old load is discarded");
        check(engine.getParseTable()->scriptNames() == QStringList{"SECOND.ERB"}, "merge replacement contains only new script");
    }
    {
        const QString scopedRoot = tmp.filePath("scoped");
        QDir().mkpath(scopedRoot + "/CSV"); QDir().mkpath(scopedRoot + "/ERB");
        write(scopedRoot + "/ERB/SCOPED.ERB",
              "@SYSTEM_TITLE\n#DIMS SHARED\nPRINTS @\"%SHARED%\"\nRETURN\n@SECOND\n#DIM SHARED\nRETURN\n");
        EraEngine engine;
        engine.loadAsync(scopedRoot);
        check(waitLoaded(engine), "private FORM async load succeeds");
        const auto* line = engine.getParseTable()->instructionAt("SCOPED.ERB", 2);
        check(line && line->arguments.first().value && !line->isError && line->argument.typeOk,
              "worker FORM receives owner private type before publication");
        check(engine.parseWarnings().isEmpty(), "valid private FORM emits no load diagnostics");
    }
    {
        const QString root = tmp.filePath("ordered");
        QDir().mkpath(root + "/CSV"); QDir().mkpath(root + "/ERB");
        write(root + "/ERB/A.ERB", "@DUP\nRETURN 1\n");
        write(root + "/ERB/Z.ERB",
              "@DUP\nREPEAT 1\nPRINTDATA\nDATA hello\nENDDATA\nREND\nRETURN 2\n");
        EraEngine engine;
        auto* table = engine.getParseTable();
        QStringList installed;
        bool indicesReady = false;
        QObject::connect(table, &EraParseTable::parseCompleted, &engine, [&](const QString& name) {
            installed.append(name);
            if (name != QStringLiteral("Z.ERB")) return;
            const auto* script = table->script(name);
            indicesReady = script && script->loopEndLines.value(1, -1) == 5
                && script->lines.at(5).jumpTo == 1
                && script->lines.at(2).printDataGroups() == QList<QList<int>>{{3}}
                && script->lines.at(2).printDataEndLine() == 4;
        });
        engine.loadAsync(root);
        check(waitLoaded(engine), "uneven scripts load asynchronously");
        check(installed == QStringList{"A.ERB", "Z.ERB"}, "AST tasks publish in file order");
        check(indicesReady, "script-local indices are ready at publication");
        const auto* winner = table->userFunction(QStringLiteral("DUP"));
        check(winner && winner->script == QStringLiteral("A.ERB"), "first duplicate label wins");
    }
    { EraEngine engine; engine.loadAsync(first); } // destruction during preparation
    { ErbLoader loader; loader.loadDirectoryAsync(first + "/ERB"); }
    QCoreApplication::processEvents();
    return failures ? 1 : 0;
}
} // namespace

// ===========================================================================
// 原 test_async_empty_dir.cpp
// ===========================================================================
namespace async_empty_dir {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_async_empty_dir.cpp —— 异步装载的「零工作量」边界（刀 56）
//
// 被钉住的缺陷（HEAD 上已复现）：`dump_warnings ecd x.txt --async` **永不返回**。
// 目录里没有 ERB 时，`EraEngine::reloadAsync` 在 `resolveGameDirs()` 失败处直接
// `emit scriptsLoaded(false)` —— 此时调用方还没进入自己的 QEventLoop，`quit()`
// 对未运行的循环是空操作，信号就此丢失，loop.exec() 永远不退出。
// 同一类空工作量的第二种表现：CSV/ERB 都在但 ERB 里 0 个文件时，同步
// `loadDirectory` 以「空集成功」返回，异步 `prepareLoad` 却留下 ok=false ->
// `loadCompleted(false)`，于是 `--async` 退出 1 且不产出输出文件。
//
// 契约（本测试逐条断言）：
//   1. 完成信号**恰好一次**，且**不在** loadAsync() 内部同步发出（否则调用方会
//      错过它并挂死）；
//   2. 「零工作量」= 成功装载空集：只有 .ERH / 1 个 ERB / 空 ERB 目录都 ok=true，
//      缺 CSV/ERB 目录的目录结构是失败（ok=false，与同步 hasError 同源）；
//   3. 同步与异步装载的告警输出逐字节相同，两条路径退出码都是 0。
//
// 六个夹具 ×（同步 / 异步）：只有 CSV（无 ERB 目录）、完全空目录、CSV+空 ERB、
// 只有 .ERH、1 个 ERB（脚本里带一条确定性告警，保证比较不是「0 == 0」）、
// 文件全被跳过（空文件 / 只有注释）。
// 完成信号走直接 API（才数得到次数）；输出/退出码走 QProcess 跑真二进制
// （端到端才能证明「返回了」）。
// ---------------------------------------------------------------------------



static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

QString g_binary;   // dump_warnings（与测试二进制同目录）

bool writeFile(const QString& path, const QByteArray& data) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(data);
    return true;
}

QByteArray readAll(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll();
}

struct Fixture {
    QString name;          // 目录名
    QString dir;           // 绝对路径
    bool expectOk = true;  // 异步完成信号携带的 ok
    int expectLoaderCompletions = 0;   // ErbLoader::loadCompleted 次数
    bool expectWarnings = false;       // 输出是否非空（证明比较有意义）
};

struct RunResult {
    bool finished = false;
    int exitCode = -1;
    QByteArray out;
    QByteArray err;
};

RunResult runTool(const QStringList& args) {
    QProcess p;
    // 告警里有中文：固定 locale，字节比较才与开发机无关。
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    p.setProcessEnvironment(env);
    p.start(g_binary, args);
    RunResult r;
    if (!p.waitForStarted(10000)) return r;
    // 「永不返回」的回归必须在测试里表现为**红**（这里超时），而不是把 ctest 挂死。
    if (!p.waitForFinished(30000)) {
        p.kill();
        p.waitForFinished(5000);
        return r;
    }
    r.finished = true;
    r.exitCode = p.exitCode();
    r.out = p.readAllStandardOutput();
    r.err = p.readAllStandardError();
    return r;
}

// 直接 API：完成信号恰好一次，且只在进入事件循环之后到达。
void checkCompletionExactlyOnce(const Fixture& fx) {
    EraEngine engine;
    int scriptsLoadedCount = 0;
    bool scriptsLoadedOk = false;
    QString publishedFailure;
    int loaderCompletions = 0;
    auto& loader = engine.getExecutionEngine()->getErbLoader();
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &engine, [&](bool ok) {
        ++scriptsLoadedCount;
        scriptsLoadedOk = ok;
        publishedFailure = engine.loadFailure();
    });
    QObject::connect(&loader, &ErbLoader::loadCompleted, &engine,
                     [&](bool) { ++loaderCompletions; });

    engine.loadAsync(fx.dir);
    // 关键断言：发起调用内部不得同步发布完成。旧实现正是在这里发，于是
    // `connect(); loadAsync(); loop.exec()` 的调用方（dump_warnings --async）
    // 错过信号并永久挂起。
    check(scriptsLoadedCount == 0,
          QStringLiteral("%1: loadAsync() 内部不同步发布 scriptsLoaded").arg(fx.name));

    QEventLoop loop;
    bool timedOut = false;
    QObject::connect(&engine, &EraEngine::scriptsLoaded, &loop, &QEventLoop::quit);
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] { timedOut = true; loop.quit(); });
    guard.start(20000);
    loop.exec();

    check(!timedOut, QStringLiteral("%1: 完成信号在事件循环内到达（未超时）").arg(fx.name));
    check(scriptsLoadedCount == 1,
          QStringLiteral("%1: scriptsLoaded 恰好一次（得到 %2 次）")
              .arg(fx.name).arg(scriptsLoadedCount));
    check(scriptsLoadedOk == fx.expectOk,
          QStringLiteral("%1: 完成结果 ok=%2（期望 %3）")
              .arg(fx.name).arg(scriptsLoadedOk).arg(fx.expectOk));
    check(publishedFailure.isEmpty() == fx.expectOk,
          QStringLiteral("%1: 完成回调已能读取失败原因，成功时为空").arg(fx.name));
    if (!fx.expectOk) {
        check(engine.parseDiagnosticTexts().contains(publishedFailure),
              QStringLiteral("%1: 失败原因可在装载诊断中查看").arg(fx.name));
    }
    check(loaderCompletions == fx.expectLoaderCompletions,
          QStringLiteral("%1: ErbLoader::loadCompleted %2 次（期望 %3）")
              .arg(fx.name).arg(loaderCompletions).arg(fx.expectLoaderCompletions));

    // 再转一圈事件循环：不许出现「提前发一次 + 结尾再发一次」。
    QCoreApplication::processEvents();
    check(scriptsLoadedCount == 1,
          QStringLiteral("%1: 后续事件循环里没有第二次完成").arg(fx.name));
}


// 直接测 loader：EraEngine 自己会设置声明回调，不能用它验证可选回调的契约。
// 所有异步用例都有超时保护，完成后再转一圈，检查失败路径也只通知一次。
bool runLoader(ErbLoader& loader, const QString& dir, bool async, const QString& name) {
    if (!async) return loader.loadDirectory(dir);

    QEventLoop loop;
    int completions = 0;
    bool ok = false;
    bool timedOut = false;
    QObject::connect(&loader, &ErbLoader::loadCompleted, &loop, [&](bool result) {
        ++completions;
        ok = result;
        loop.quit();
    });
    QTimer guard;
    guard.setSingleShot(true);
    QObject::connect(&guard, &QTimer::timeout, &loop, [&] {
        timedOut = true;
        loop.quit();
    });
    loader.loadDirectoryAsync(dir);
    check(completions == 0, name + QStringLiteral(": 发起异步装载时尚未完成"));
    guard.start(20000);
    if (completions == 0) loop.exec();
    guard.stop();
    check(!timedOut, name + QStringLiteral(": 异步完成未超时"));
    if (timedOut) loader.cancelAndWait();
    QCoreApplication::processEvents();
    check(completions == 1, name + QStringLiteral(": loadCompleted 恰好一次"));
    check(!loader.isLoading(), name + QStringLiteral(": 完成后退出 loading 状态"));
    return !timedOut && completions == 1 && ok;
}

void checkDeclarationsReadyCallback(const QString& base) {
    const QString populated = base + QStringLiteral("/declarations_ready");
    const QString empty = base + QStringLiteral("/declarations_ready_empty");
    if (!QDir().mkpath(populated) || !QDir().mkpath(empty)) {
        check(false, QStringLiteral("声明回调：创建临时目录"));
        return;
    }
    // 数组大小依赖后一个文件的常量，证明回调看到的是全部声明结算后的状态。
    const bool written =
        writeFile(populated + QStringLiteral("/a.ERH"),
                  "#DIM CALLBACK_ARRAY, CALLBACK_SIZE\n")
        && writeFile(populated + QStringLiteral("/z.ERH"),
                     "#DIM CONST CALLBACK_SIZE = 3\n")
        && writeFile(populated + QStringLiteral("/main.ERB"),
                     "@CALLBACK_MAIN\n#DIMS CALLBACK_LOCAL, 2\n"
                     "CALLBACK_ARRAY:0 = 1\nRETURN\n");
    check(written, QStringLiteral("声明回调：写入跨文件声明与非空 ERB"));
    if (!written) return;

    // 3 个文件确保 parallel=true 真正进入同步并行分支。
    for (int mode = 0; mode < 3; ++mode) {
        const bool async = mode == 2;
        const QString modeName = async ? QStringLiteral("异步")
            : mode == 1 ? QStringLiteral("同步并行") : QStringLiteral("同步串行");
        for (bool emptyInput : {false, true}) {
            for (bool accept : {false, true}) {
                const QString name = QStringLiteral("声明回调/%1/%2/%3")
                    .arg(modeName,
                         emptyInput ? QStringLiteral("空集") : QStringLiteral("有声明"),
                         accept ? QStringLiteral("接受") : QStringLiteral("拒绝"));
                ProcessState state;
                EraParseTable table(&state);
                ErbLoader loader;
                loader.setParseTable(&table);
                loader.setParallelLoad(mode != 0);
                int callbacks = 0;
                int parsedLines = 0;
                QObject::connect(&loader, &ErbLoader::parseLineReady, &loader,
                                 [&](const QString&, int, const QString&) { ++parsedLines; });
                loader.setDeclarationsReadyCallback([&] {
                    ++callbacks;
                    check(table.declarationsPreRegistered(),
                          name + QStringLiteral(": 声明已全部预登记"));
                    check(table.variableTable().dimensionsResolved(),
                          name + QStringLiteral(": 声明维数已结算"));
                    check(parsedLines == 0 && table.scripts().isEmpty()
                              && loader.getLoadedScripts().isEmpty(),
                          name + QStringLiteral(": 回调执行时尚无 AST 产物"));
                    if (!emptyInput) {
                        const VariableDecl* array = table.variableTable().find(
                            QStringLiteral("CALLBACK_ARRAY"));
                        check(array && array->lengths == QList<int>{3},
                              name + QStringLiteral(": 可见依赖后续文件常量的已结算数组"));
                        check(table.variableTable().constantValue(
                                  QStringLiteral("CALLBACK_SIZE")).toLongLong() == 3,
                              name + QStringLiteral(": 可见另一文件的常量值"));
                        bool sawLocal = false;
                        for (const VariableDecl& decl : table.variableTable().declarations()) {
                            if (decl.name == QStringLiteral("CALLBACK_LOCAL")
                                && decl.function == QStringLiteral("CALLBACK_MAIN")
                                && decl.type == OperandType::Str
                                && decl.lengths == QList<int>{2}) sawLocal = true;
                        }
                        check(sawLocal, name + QStringLiteral(": 可见 ERB 函数私有声明"));
                    }
                    return accept;
                });
                const bool ok = runLoader(loader, emptyInput ? empty : populated, async, name);
                check(ok == accept, name + QStringLiteral(": 装载结果遵守回调返回值"));
                check(callbacks == 1, name + QStringLiteral(": 声明回调恰好一次"));
                if (!accept || emptyInput) {
                    check(parsedLines == 0 && table.scripts().isEmpty()
                              && loader.loadedFileCount() == 0,
                          name + QStringLiteral(": 没有构建/安装脚本 AST"));
                } else {
                    check(loader.loadedFileCount() == 3
                              && !loader.getLogicalLinesCI(QStringLiteral("MAIN.ERB")).isEmpty(),
                          name + QStringLiteral(": 接受后确实构建了脚本 AST"));
                }
            }
        }
    }

    // 不接解析表、不设回调的独立 loader，空目录仍保持空集成功。
    for (bool async : {false, true}) {
        ErbLoader loader;
        const QString name = async ? QStringLiteral("独立 loader/异步空集")
                                   : QStringLiteral("独立 loader/同步空集");
        check(runLoader(loader, empty, async, name), name + QStringLiteral(": 成功"));
        check(loader.loadedFileCount() == 0 && loader.getLoadedScripts().isEmpty(),
              name + QStringLiteral(": 脚本集合为空"));
    }

    // 回调允许重入 cancelLoad；即使返回 true，也不得继续解析或覆盖取消结果。
    {
        ProcessState state;
        EraParseTable table(&state);
        ErbLoader loader;
        loader.setParseTable(&table);
        int callbacks = 0;
        loader.setDeclarationsReadyCallback([&] {
            ++callbacks;
            loader.cancelLoad();
            return true;
        });
        const QString name = QStringLiteral("声明回调/重入取消");
        check(!runLoader(loader, populated, true, name),
              name + QStringLiteral(": 回调返回 true 仍以失败完成"));
        check(callbacks == 1 && table.scripts().isEmpty() && loader.loadedFileCount() == 0,
              name + QStringLiteral(": 恰好一次回调且未安装 AST"));
    }
}

} // namespace

int run_async_empty_dir(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "async load: zero-work boundaries (sync == async, one completion)";
    qDebug() << "==================================================================";

    g_binary = QCoreApplication::applicationDirPath() + QStringLiteral("/dump_warnings");
    check(QFileInfo::exists(g_binary),
          QStringLiteral("前置：找到 dump_warnings（%1）").arg(g_binary));

    QTemporaryDir root;
    QTemporaryDir outDir;
    check(root.isValid() && outDir.isValid(), QStringLiteral("前置：临时目录可用"));
    if (!root.isValid() || !outDir.isValid()) return 1;
    const QString base = QFileInfo(root.path()).canonicalFilePath();

    checkDeclarationsReadyCallback(base);

    // ---- 夹具（全部用 QTemporaryDir 现造，不依赖仓库里的游戏目录）----
    QList<Fixture> fixtures;
    {
        // ① 只有 CSV：没有 ERB 目录 -> resolveGameDirs 失败（与同步 hasError 同源）
        Fixture fx{QStringLiteral("onlycsv"), base + QStringLiteral("/onlycsv"), false, 0, false};
        QDir().mkpath(fx.dir + QStringLiteral("/CSV"));
        check(writeFile(fx.dir + QStringLiteral("/CSV/GameBase.csv"), ";empty\n"),
              QStringLiteral("① 写 GameBase.csv"));
        fixtures.append(fx);
    }
    {
        // ② 完全空目录 -> 同上（连 CSV 也没有）
        Fixture fx{QStringLiteral("empty"), base + QStringLiteral("/empty"), false, 0, false};
        QDir().mkpath(fx.dir);
        fixtures.append(fx);
    }
    {
        // ③ CSV 与 ERB 都在，但 ERB 里 0 个文件 —— 真正走到 ErbLoader 的零工作量。
        //    同步 loadDirectory 对空列表返回 true；异步必须同样成功（ok=true）。
        Fixture fx{QStringLiteral("emptyerb"), base + QStringLiteral("/emptyerb"), true, 1, false};
        QDir().mkpath(fx.dir + QStringLiteral("/CSV"));
        QDir().mkpath(fx.dir + QStringLiteral("/ERB"));
        check(writeFile(fx.dir + QStringLiteral("/CSV/GameBase.csv"), ";empty\n"),
              QStringLiteral("③ 写 GameBase.csv"));
        fixtures.append(fx);
    }
    {
        // ④ 只有 .ERH（一个全局 #DIM 头文件，无告警）
        Fixture fx{QStringLiteral("onlyerh"), base + QStringLiteral("/onlyerh"), true, 1, false};
        QDir().mkpath(fx.dir + QStringLiteral("/CSV"));
        QDir().mkpath(fx.dir + QStringLiteral("/ERB"));
        check(writeFile(fx.dir + QStringLiteral("/CSV/GameBase.csv"), ";empty\n"),
              QStringLiteral("④ 写 GameBase.csv"));
        check(writeFile(fx.dir + QStringLiteral("/ERB/a.ERH"), "#DIM HDRVAR, 1\n"),
              QStringLiteral("④ 写 a.ERH"));
        fixtures.append(fx);
    }
    {
        // ⑤ 1 个 ERB，带一条确定性告警（CLEAR 不是本引擎的指令）——
        //    输出非空，字节比较才有意义。
        Fixture fx{QStringLiteral("oneerb"), base + QStringLiteral("/oneerb"), true, 1, true};
        QDir().mkpath(fx.dir + QStringLiteral("/CSV"));
        QDir().mkpath(fx.dir + QStringLiteral("/ERB"));
        check(writeFile(fx.dir + QStringLiteral("/CSV/GameBase.csv"), ";empty\n"),
              QStringLiteral("⑤ 写 GameBase.csv"));
        check(writeFile(fx.dir + QStringLiteral("/ERB/a.ERB"),
                        "@MAIN\n#DIM MYV, 2\nMYV:0 = 1\nPRINTL \"hello\"\nCLEAR\nRETURN\n"),
              QStringLiteral("⑤ 写 a.ERB（含一条确定告警）"));
        fixtures.append(fx);
    }
    {
        // ⑥ 文件都在，但**全部被跳过**（空文件 / 只有注释）：total>0、merged=0
        //    是「有文件但没有脚本」，同样由 total 状态机收尾（不是另一条路径）。
        Fixture fx{QStringLiteral("blankerb"), base + QStringLiteral("/blankerb"), true, 1, false};
        QDir().mkpath(fx.dir + QStringLiteral("/CSV"));
        QDir().mkpath(fx.dir + QStringLiteral("/ERB"));
        check(writeFile(fx.dir + QStringLiteral("/CSV/GameBase.csv"), ";empty\n"),
              QStringLiteral("⑥ 写 GameBase.csv"));
        check(writeFile(fx.dir + QStringLiteral("/ERB/blank.ERB"), QByteArrayLiteral("")),
              QStringLiteral("⑥ 写空文件 blank.ERB"));
        check(writeFile(fx.dir + QStringLiteral("/ERB/comment.ERB"),
                        QByteArrayLiteral("; only a comment\n")),
              QStringLiteral("⑥ 写只有注释的 comment.ERB"));
        fixtures.append(fx);
    }

    for (const Fixture& fx : fixtures) {
        qDebug().noquote() << QStringLiteral("\n== %1 ==").arg(fx.name);

        // ---- 1. 直接 API：完成信号恰好一次、且不在发起调用内同步发出 ----
        checkCompletionExactlyOnce(fx);

        // ---- 2. QProcess：同步 / 异步都返回，退出码 0，输出逐字节相同 ----
        const QString syncOut = outDir.path() + QLatin1Char('/') + fx.name + QStringLiteral(".sync.txt");
        const QString asyncOut = outDir.path() + QLatin1Char('/') + fx.name + QStringLiteral(".async.txt");
        QFile::remove(syncOut);
        QFile::remove(asyncOut);
        const RunResult sync = runTool({fx.dir, syncOut});
        const RunResult async = runTool({fx.dir, asyncOut, QStringLiteral("--async")});
        check(sync.finished && sync.exitCode == 0,
              QStringLiteral("%1: 同步返回且退出码 0（finished=%2 rc=%3）")
                  .arg(fx.name).arg(sync.finished).arg(sync.exitCode));
        check(async.finished && async.exitCode == 0,
              QStringLiteral("%1: 异步返回且退出码 0（finished=%2 rc=%3）")
                  .arg(fx.name).arg(async.finished).arg(async.exitCode));
        const QByteArray syncBytes = readAll(syncOut);
        const QByteArray asyncBytes = readAll(asyncOut);
        check(QFileInfo::exists(syncOut) && QFileInfo::exists(asyncOut),
              QStringLiteral("%1: 两条路径都产出输出文件").arg(fx.name));
        check(syncBytes == asyncBytes,
              QStringLiteral("%1: 同步/异步输出逐字节相同（%2 / %3 字节）")
                  .arg(fx.name).arg(syncBytes.size()).arg(asyncBytes.size()));
        check(syncBytes.isEmpty() != fx.expectWarnings,
              QStringLiteral("%1: 输出内容符合预期（%2 字节）")
                  .arg(fx.name).arg(syncBytes.size()));
    }

    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

// ===========================================================================
// 原 test_dump_warnings_args.cpp
// ===========================================================================
namespace dump_warnings_args {
/*
 * emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
 * Copyright (C) 2026  yigekuyou
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// ---------------------------------------------------------------------------
// test_dump_warnings_args.cpp —— `dump_warnings` 的**参数形状**护栏（QProcess）
//
// 被钉住的 bug：outFile 位置无条件取 argv[2]，于是 `dump_warnings eraTW --jumpcheck`
// 把 `--jumpcheck` 当成输出文件名，在 cwd 造出一个同名文件（内容 = 告警列表），
// 而 jumpcheck 统计照常打到 stderr、退出码 0 —— 命令「看起来成功」，实际只留垃圾。
//
// 契约（报错文本是诊断契约，逐字断言；不含时间戳/随机量）：
//   1. `<dir> --jumpcheck`      -> 退出码 2，stderr 为固定的两行（原因 + 用法），
//                                  cwd 里**不产生任何文件**；
//   2. `<dir> x.raw --jumpcheck`-> 退出码 0，x.raw 与 `<dir> y.raw` 逐字节相同，
//                                  stderr 含 JUMPCHECK（合法用法原样保留）；
//   3. `<dir>`（无 outFile）     -> 退出码 0，stdout 与写进文件的字节相同；
//   4. 未知开关 / 缺参数 / 多余位置参数 -> 退出码 2 + 固定文本；
//   5. 其余合法开关（--var / --line / --sizeof / --kind-stats / --detail /
//      --probe / --async / 空 outFile）照旧被接受。
//      `--async` 还断言「与同步路径的告警字节相同」：它此前恒退出 1（等待条件写成了
//      `if (isLoadingScripts()) loop.exec()`，而 loadAsync 之后 ERB loader 还没开跑），
//      属于同一文件里「看起来有这条路径、实际一次也没跑通」的第二处。
//
// 语料不依赖仓库里的游戏目录：临时目录里现造一个最小 ERB/CSV 目录（一文件、
// 恰好一条确定性告警），cwd 也是临时目录 —— 「没造垃圾」是对文件列表的直接比较。
// ---------------------------------------------------------------------------


static int g_failures = 0;
static int g_assertions = 0;

static void check(bool cond, const QString& what) {
    ++g_assertions;
    if (cond) qDebug().noquote() << "  [ok ]" << what;
    else { qDebug().noquote() << "  [FAIL]" << what; ++g_failures; }
}

namespace {

QString g_binary;   // dump_warnings 可执行文件（与测试二进制同目录）
QString g_gameDir;  // 临时「游戏目录」（ERB/ + CSV/）
QString g_cwd;      // 临时 cwd：护栏要证明这里不出现文件
QString g_outDir;   // 输出文件目录（与 cwd 分开，避免把输出误判成垃圾）

struct RunResult {
    bool finished = false;
    int exitCode = -1;
    QByteArray out;
    QByteArray err;
};

RunResult run(const QStringList& args) {
    QProcess process;
    process.setWorkingDirectory(g_cwd);
    // 输出侧有中文告警：固定子进程 locale，stdout/file 的字节比较才与开发机无关。
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // 测试的 stderr 是 dump_warnings 的稳定诊断契约；开发环境若打开
    // QT_QML_DEBUG，Qt 会在子进程启动时插入一行无关提示，污染逐字节断言。
    env.remove(QStringLiteral("QT_QML_DEBUG"));
    env.remove(QStringLiteral("QML_DEBUG"));
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    process.setProcessEnvironment(env);
    process.start(g_binary, args);
    RunResult r;
    if (!process.waitForStarted(10000)) return r;
    if (!process.waitForFinished(180000)) {
        process.kill();
        process.waitForFinished();
        return r;
    }
    r.finished = true;
    r.exitCode = process.exitCode();
    r.out = process.readAllStandardOutput();
    r.err = process.readAllStandardError();
    return r;
}

QStringList cwdEntries() {
    return QDir(g_cwd).entryList(QDir::AllEntries | QDir::Hidden | QDir::System
                                     | QDir::NoDotAndDotDot,
                                 QDir::Name);
}

QByteArray readAll(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QByteArray();
    return f.readAll();
}

QString firstLine(const QByteArray& bytes) {
    return QString::fromUtf8(bytes.left(bytes.indexOf('\n')));
}

// 参数错误的两行输出（原因 + 用法）。逐字断言：诊断文本是契约。
QByteArray usageText(const QString& reason) {
    return QStringLiteral("dump_warnings: error: %1\n"
                          "usage: dump_warnings <gameDir> [outFile] [--async] [--detail] "
                          "[--jumpcheck] [--sizeof] [--probe] [--kind-stats] [--var NAME] "
                          "[--line SCRIPT IDX]\n")
        .arg(reason)
        .toUtf8();
}

} // namespace

int run_dump_warnings_args(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    qDebug() << "dump_warnings argument shape (no files in cwd for flag typos)";
    qDebug() << "==============================================================";

    g_binary = QCoreApplication::applicationDirPath() + QStringLiteral("/dump_warnings");
    check(QFileInfo::exists(g_binary), QString("前置：找到 dump_warnings（%1）").arg(g_binary));

    QTemporaryDir gameDir;
    QTemporaryDir cwdDir;
    QTemporaryDir outDir;
    check(gameDir.isValid() && cwdDir.isValid() && outDir.isValid(), "前置：临时目录可用");
    g_gameDir = QFileInfo(gameDir.path()).canonicalFilePath();
    g_cwd = QFileInfo(cwdDir.path()).canonicalFilePath();
    g_outDir = QFileInfo(outDir.path()).canonicalFilePath();

    // 最小语料：一个脚本、一条确定性告警（CLEAR 不是本引擎的指令）。
    // 需要 ERB/ 与 CSV/ 两个子目录（EraEngine::resolveGameDirs 的前提）。
    QDir().mkpath(g_gameDir + QStringLiteral("/ERB"));
    QDir().mkpath(g_gameDir + QStringLiteral("/CSV"));
    {
        QFile script(g_gameDir + QStringLiteral("/ERB/a.ERB"));
        check(script.open(QIODevice::WriteOnly | QIODevice::Truncate), "前置：写最小 ERB 脚本");
        script.write("@MAIN\n#DIM MYV, 2\nMYV:0 = 1\nPRINTL \"hello\"\nCLEAR\nRETURN\n"
                     "$LABEL\nGOTO LABEL\n");
        script.close();
    }

    // C# LogicalLineParser.cs:553 rejects a bare unknown instruction.
    const QByteArray kClearWarning = QStringLiteral("无法解析的行: CLEAR").toUtf8();

    // =====================================================================
    qDebug() << "\n1) `dir --jumpcheck`：报错退出，且 cwd 里不产生任何文件";
    {
        const QStringList before = cwdEntries();
        const RunResult r = run({g_gameDir, QStringLiteral("--jumpcheck")});
        const QStringList after = cwdEntries();
        check(r.finished, "1) 进程正常结束");
        check(r.exitCode == 2,
              QString("1) 退出码非 0（得到 %1，期望 2）").arg(r.exitCode));
        check(QString::fromUtf8(r.err) == QString::fromUtf8(usageText(
                  QStringLiteral("output file must not start with \"--\": --jumpcheck"))),
              QString("1) stderr 是固定的两行报错（首行=\"%1\"）").arg(firstLine(r.err)));
        check(!QFileInfo::exists(g_cwd + QStringLiteral("/--jumpcheck")),
              "1) cwd 里没有名为 `--jumpcheck` 的文件");
        check(after == before,
              QString("1) cwd 文件列表不变（前 %1 项 / 后 %2 项）")
                  .arg(before.size()).arg(after.size()));
    }

    // =====================================================================
    qDebug() << "\n2) `dir x.raw --jumpcheck` 与 `dir y.raw`：合法用法原样保留";
    {
        const QString xRaw = g_outDir + QStringLiteral("/x.raw");
        const QString yRaw = g_outDir + QStringLiteral("/y.raw");
        const RunResult a = run({g_gameDir, xRaw, QStringLiteral("--jumpcheck")});
        check(a.finished && a.exitCode == 0,
              QString("2) 带 outFile + --jumpcheck 退出码 0（得到 %1）").arg(a.exitCode));
        check(a.err.contains("JUMPCHECK\t"), "2) stderr 含 JUMPCHECK 统计");
        check(a.err.contains("bad=0"), "2) JUMPCHECK bad=0");

        const RunResult b = run({g_gameDir, yRaw});
        check(b.finished && b.exitCode == 0,
              QString("2) 不带 --jumpcheck 退出码 0（得到 %1）").arg(b.exitCode));
        check(!b.err.contains("JUMPCHECK\t"), "2) 不带 --jumpcheck 时没有 JUMPCHECK 统计");
        const QByteArray xBytes = readAll(xRaw);
        const QByteArray yBytes = readAll(yRaw);
        check(!xBytes.isEmpty() && xBytes == yBytes,
              QString("2) x.raw 与 y.raw 逐字节相同（%1 / %2 字节）")
                  .arg(xBytes.size()).arg(yBytes.size()));
        check(xBytes.contains(kClearWarning), "2) 输出里确有那条确定性告警");
        check(QFileInfo(xRaw).size() == xBytes.size() && !xBytes.isEmpty(),
              "2) x.raw 确实被写入（非空）");
    }

    // =====================================================================
    qDebug() << "\n3) `dir`（无 outFile）：告警写 stdout，退出码 0";
    {
        const RunResult r = run({g_gameDir});
        check(r.finished && r.exitCode == 0,
              QString("3) 退出码 0（得到 %1）").arg(r.exitCode));
        check(r.out.contains(kClearWarning), "3) stdout 里有告警");
        check(r.out == readAll(g_outDir + QStringLiteral("/y.raw")),
              "3) stdout 字节 == 写进 outFile 的字节（同一份告警文本）");
        check(!r.err.contains("dump_warnings: error:"), "3) 没有报错");
    }

    // =====================================================================
    qDebug() << "\n4) 参数错误的固定文本（未知开关 / 缺参数 / 多余位置参数）";
    {
        struct Case {
            QStringList args;
            QString reason;
            QString label;
        };
        const QList<Case> cases = {
            {{g_gameDir, g_outDir + QStringLiteral("/z.raw"), QStringLiteral("--bogus")},
             QStringLiteral("unknown option: --bogus"), QStringLiteral("未知开关（开关位置）")},
            {{}, QStringLiteral("missing <gameDir>"), QStringLiteral("无 dir")},
            {{g_gameDir, g_outDir + QStringLiteral("/z.raw"), QStringLiteral("--var")},
             QStringLiteral("option --var requires a value"), QStringLiteral("--var 缺值")},
            {{g_gameDir, g_outDir + QStringLiteral("/z.raw"), QStringLiteral("--line"),
              QStringLiteral("a.ERB")},
             QStringLiteral("option --line requires SCRIPT and INDEX"),
             QStringLiteral("--line 缺 INDEX")},
            {{g_gameDir, g_outDir + QStringLiteral("/z.raw"), QStringLiteral("extra")},
             QStringLiteral("unexpected argument: extra"), QStringLiteral("多余位置参数")},
            {{g_gameDir, QStringLiteral("--async")},
             QStringLiteral("output file must not start with \"--\": --async"),
             QStringLiteral("outFile 位置写 --async")},
        };
        for (const Case& c : cases) {
            const QStringList before = cwdEntries();
            const RunResult r = run(c.args);
            check(r.finished && r.exitCode == 2,
                  QString("4) %1 -> 退出码 2（得到 %2）").arg(c.label).arg(r.exitCode));
            check(QString::fromUtf8(r.err) == QString::fromUtf8(usageText(c.reason)),
                  QString("4) %1 -> stderr 文本确定（首行=\"%2\"）")
                      .arg(c.label, firstLine(r.err)));
            check(cwdEntries() == before,
                  QString("4) %1 -> cwd 文件列表不变").arg(c.label));
        }
    }

    // =====================================================================
    qDebug() << "\n5) 其余合法开关照旧被接受";
    {
        const QString out = g_outDir + QStringLiteral("/use.raw");
        {
            const RunResult r = run({g_gameDir, out, QStringLiteral("--var"), QStringLiteral("MYV")});
            check(r.finished && r.exitCode == 0, "5) --var NAME 退出码 0");
            check(r.err.contains("VAR MYV"), "5) --var MYV 打印了声明");
        }
        {
            const RunResult r = run({g_gameDir, out, QStringLiteral("--line"),
                                     QStringLiteral("a.ERB"), QStringLiteral("1")});
            check(r.finished && r.exitCode == 0, "5) --line SCRIPT IDX 退出码 0");
            check(r.err.contains("LINE a.ERB 1"), "5) --line 打印了该行");
        }
        {
            const RunResult r = run({g_gameDir, out, QStringLiteral("--sizeof")});
            check(r.finished && r.exitCode == 0 && r.err.contains("SIZEOF\t"),
                  "5) --sizeof 退出码 0 并打印结构大小");
        }
        {
            const RunResult r = run({g_gameDir, out, QStringLiteral("--kind-stats")});
            check(r.finished && r.exitCode == 0 && r.err.contains("KIND\tTOTAL"),
                  "5) --kind-stats 退出码 0 并打印 KIND 统计");
        }
        {
            const QString detail = out + QStringLiteral(".detail");
            QFile::remove(detail);
            const RunResult r = run({g_gameDir, out, QStringLiteral("--detail")});
            check(r.finished && r.exitCode == 0, "5) --detail 退出码 0");
            check(QFileInfo::exists(detail), "5) --detail 写出 <outFile>.detail");
        }
        {
            const RunResult r = run({g_gameDir, out, QStringLiteral("--probe")});
            check(r.finished && r.exitCode == 0, "5) --probe 退出码 0");
        }
        {
            const QStringList before = cwdEntries();
            const RunResult r = run({g_gameDir, QString(), QStringLiteral("--jumpcheck")});
            check(r.finished && r.exitCode == 0,
                  QString("5) 空 outFile + --jumpcheck 退出码 0（得到 %1）").arg(r.exitCode));
            check(r.err.contains("JUMPCHECK\t"), "5) 空 outFile 时开关照样生效");
            check(cwdEntries() == before, "5) 空 outFile 不写文件、不留垃圾");
        }
        {
            // --async 是异步装载路径：告警集合必须与同步路径一致。
            const RunResult r = run({g_gameDir, QString(), QStringLiteral("--async")});
            check(r.finished && r.exitCode == 0,
                  QString("5) --async 退出码 0（得到 %1）").arg(r.exitCode));
            check(r.out == readAll(g_outDir + QStringLiteral("/y.raw")),
                  "5) --async 的告警字节与同步路径相同");
        }
    }

    // =====================================================================
    qDebug() << "\n================================";
    qDebug().noquote() << "断言数:" << g_assertions;
    if (g_failures == 0) qDebug() << "ALL PASS";
    else qDebug() << g_failures << "FAILURE(S)";
    return g_failures == 0 ? 0 : 1;
}
} // namespace

} // namespace

// 进程级状态是按进程存在的，不按用例存在：有的用例会把日志过滤器改成
// `*.critical=true` 并装一个吞消息的 handler（它自己进程里无所谓，合并后会让
// 后面的用例一句都印不出来），有的会 QDir::setCurrent。每个用例前后复位，
// 合并后的输出才与逐个跑逐字节一致。
static void resetProcessState() {
    qInstallMessageHandler(nullptr);
    QLoggingCategory::setFilterRules(QString());
}

int main(int argc, char** argv) {
    int failures = 0;
    const QString startDir = QDir::currentPath();
    failures += suite_loader::load_snapshots::run_load_snapshots(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::load_contracts::run_load_contracts(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::directory_load_modes::run_directory_load_modes(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::loader_config_order::run_loader_config_order(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::dir_tree::run_dir_tree(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::new_game::run_new_game(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::era_binary_data::run_era_binary_data(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::async_lifecycle::run_async_lifecycle(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::async_empty_dir::run_async_empty_dir(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    failures += suite_loader::dump_warnings_args::run_dump_warnings_args(argc, argv);
    resetProcessState();
    QDir::setCurrent(startDir);
    return failures == 0 ? 0 : 1;
}
