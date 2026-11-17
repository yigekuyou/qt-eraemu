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
// VariableSize.csv parsing and ConstantData.cs simple main/name size pairing.
#include "variable_config.h"

#include <QCoreApplication>
#include <QStringList>
#include <cstdio>

namespace {
int failures = 0;

void check(bool ok, const QString& message)
{
    if (!ok) {
        std::fprintf(stderr, "[FAIL] %s\n", qPrintable(message));
        ++failures;
    }
}

void nativeDimensions()
{
    VariableConfig config;
    check(config.loadFromText(QStringLiteral(
              "; comment\r\n# comment\n"
              "RESULTS,4,700,800\n"
              "FLAG,5,not-a-dimension\n"
              "CSTRNAME,6,7,8\n"
              "DA,2,3,999\n"
              "DB,3,4, ; comment,with,commas\r\n"
              "TA,2,3,4,999\n"
              "TB,3,4,5, ; trailing padding\n"
              "LOCAL,7,8\n")), "native dimensions: load succeeds");
    check(config.getSize1D("RESULTS") == 4
              && config.getSize2D("RESULTS") == qMakePair(0, 0)
              && config.getSize3D("RESULTS").isEmpty(),
          "known 1D remains 1D with two extra numeric fields");
    check(config.getSize1D("FLAG") == 5 && config.getSize1D("FLAGNAME") == 5,
          "extra non-integer 1D field is ignored and pairing still applies");
    check(config.getSize1D("CSTR") == 6 && config.getSize1D("CSTRNAME") == 6,
          "name declaration remains 1D with extra fields");
    check(config.getSize2D("DA") == qMakePair(2, 3)
              && config.getSize3D("DA").isEmpty(),
          "native 2D ignores extra fields instead of becoming 3D");
    check(config.getSize2D("DB") == qMakePair(3, 4),
          "2D accepts inline comments and trailing padding");
    check(config.getSize3D("TA") == QVector<int>({2, 3, 4})
              && config.getSize3D("TB") == QVector<int>({3, 4, 5}),
          "native 3D accepts legal dimensions and ignores extras");
    check(config.getSize1D("LOCAL") == 7 && config.getSize2D("LOCAL") == qMakePair(0, 0),
          "native metadata fixes rank even when default map has no entry");

    config.loadFromText("DA,9\nTA,9,8\n");
    check(config.getSize2D("DA") == qMakePair(2, 3)
              && config.getSize3D("TA") == QVector<int>({2, 3, 4}),
          "missing required dimensions preserve previous native shapes");
    config.loadFromText("RESULTS,700, \t; comment,with,commas\r\n");
    check(config.getSize1D("RESULTS") == 700,
          "existing RESULTS trailing-comment regression remains supported");
}

void invalidIntegers()
{
    VariableConfig config;
    const int resultDefault = config.getSize1D("RESULT");
    config.loadFromText("RESULT,not-an-int\nDA,2,3\nTA,2,3,4\nRESULTS,4\n");
    check(config.getSize1D("RESULT") == resultDefault,
          "invalid initial integer preserves default length");
    for (const QString& row : QStringList{
             "RESULTS,nope", "RESULTS,2147483648", "RESULTS,-2147483649",
             "RESULTS,1.5", "RESULTS,,9", "RESULTS,", "RESULTS"}) {
        config.loadFromText(row);
        check(config.getSize1D("RESULTS") == 4,
              "invalid 1D declaration preserves prior length: " + row);
    }
    for (const QString& row : QStringList{
             "DA,nope,8", "DA,8,nope", "DA,8,2147483648", "DA,,8", "DA,8,"}) {
        config.loadFromText(row);
        check(config.getSize2D("DA") == qMakePair(2, 3),
              "invalid 2D declaration is atomic: " + row);
    }
    for (const QString& row : QStringList{
             "TA,nope,8,9", "TA,8,nope,9", "TA,8,9,nope",
             "TA,8,9,2147483648", "TA,8,,9", "TA,8,9,"}) {
        config.loadFromText(row);
        check(config.getSize3D("TA") == QVector<int>({2, 3, 4}),
              "invalid 3D declaration is atomic: " + row);
    }
    config.loadFromText("RESULTS, +12 ,extra\n");
    check(config.getSize1D("RESULTS") == 12, "trimmed signed integer remains valid");
    config.loadFromText("RESULTS,0\n");
    check(config.getSize1D("RESULTS") == 0, "zero length compatibility is retained");
    config.loadFromText("RESULTS,-3\n");
    check(config.getSize1D("RESULTS") == -3, "existing negative length semantics are retained");
}

void simpleSizePairs()
{
    // Exact simple-pair list from ConstantData.decideActualArraySize.
    const QStringList names{
        "ABL", "TALENT", "EXP", "MARK", "BASE", "SOURCE", "EX", "EQUIP",
        "TEQUIP", "FLAG", "TFLAG", "CFLAG", "TCVAR", "CSTR", "STAIN",
        "STR", "TSTR", "SAVESTR", "GLOBAL", "GLOBALS"};
    for (const QString& main : names) {
        const QString name = main + "NAME";
        VariableConfig defaults;
        check(defaults.getSize1D(main) > 0
                  && defaults.getSize1D(name) == defaults.getSize1D(main),
              main + ": name table has main default length");
        VariableConfig invalidOnly;
        invalidOnly.loadFromText(main + ",invalid\n" + name + ",2147483648");
        check(invalidOnly.getSize1D(main) == defaults.getSize1D(main)
                  && invalidOnly.getSize1D(name) == defaults.getSize1D(name),
              main + ": invalid-only declarations preserve both defaults");

        const auto expectPair = [&](const QString& text, int expected, const QString& scenario) {
            VariableConfig config;
            config.loadFromText(text);
            check(config.getSize1D(main) == expected && config.getSize1D(name) == expected,
                  main + ": " + scenario);
        };
        expectPair(main + ",4", 4, "single main declaration shrinks both below defaults");
        expectPair(name + ",7", 7, "single name declaration resizes both");
        expectPair(main + ",4\n" + name + ",7", 7, "larger name wins dual declaration");
        expectPair(name + ",4\n" + main + ",7", 7, "larger main wins dual declaration");
        expectPair(main + ",4\n" + name + ",invalid", 4,
                   "invalid name declaration cannot contribute its default");
        expectPair(name + ",4\n" + main + ",invalid", 4,
                   "invalid main declaration cannot contribute its default");
        expectPair(main + ",4\n" + main + ",invalid\n" + name + ",3", 4,
                   "invalid duplicate preserves earlier valid declaration");
        expectPair(main + ",7\n" + main + ",4\n" + name + ",3", 4,
                   "last valid duplicate wins before pair reconciliation");
        expectPair(name + ",0", 0, "single zero declaration synchronizes both");
        expectPair(main + ",0\n" + name + ",4", 4, "zero and nonzero take larger size");

        VariableConfig reloaded;
        reloaded.loadFromText(main + ",4");
        reloaded.loadFromText(name + ",3");
        check(reloaded.getSize1D(main) == 3 && reloaded.getSize1D(name) == 3,
              main + ": explicit declaration tracking is local to each load");
        reloaded.loadDefaults();
        check(reloaded.getSize1D(main) == defaults.getSize1D(main)
                  && reloaded.getSize1D(name) == defaults.getSize1D(name),
              main + ": loadDefaults resets main and name lengths");
    }
}

void unknownCompatibilityAndSeparateRules()
{
    VariableConfig config;
    config.loadFromText("FORK_ONE,4, ; padding\nFORK_TWO,2,3\nFORK_THREE,2,3,4,99\n");
    check(config.getSize1D("FORK_ONE") == 4, "unknown 1D field-count compatibility");
    check(config.getSize2D("FORK_TWO") == qMakePair(2, 3), "unknown 2D compatibility");
    check(config.getSize3D("FORK_THREE") == QVector<int>({2, 3, 4}),
          "unknown 3D compatibility and ignored fourth dimension");
    config.loadFromText("FORK_ONE,5,6\nFORK_TWO,7\nFORK_THREE,8,nope,10\n");
    check(config.getSize2D("FORK_ONE") == qMakePair(5, 6)
              && config.getSize1D("FORK_TWO") == 7,
          "unknown names still infer rank anew on subsequent declarations");
    check(config.getSize3D("FORK_THREE") == QVector<int>({2, 3, 4}),
          "invalid unknown multidimensional declaration preserves earlier size");

    config.loadFromText("FORK_INVALID,2,nope\n");
    check(config.getSize1D("FORK_INVALID") == 0
              && config.getSize2D("FORK_INVALID") == qMakePair(0, 0)
              && config.getSize3D("FORK_INVALID").isEmpty(),
          "invalid unknown name is not registered with zero dimensions");

    const int palamName = config.getSize1D("PALAMNAME");
    const int juel = config.getSize1D("JUEL");
    const int itemName = config.getSize1D("ITEMNAME");
    const int itemPrice = config.getSize1D("ITEMPRICE");
    config.loadFromText("PALAM,4\nITEM,4\nCDFLAG,2,3\nCDFLAGNAME1,4\n");
    check(config.getSize1D("PALAMNAME") == palamName && config.getSize1D("JUEL") == juel,
          "complex PALAM/JUEL coupling remains deferred");
    check(config.getSize1D("ITEMNAME") == itemName && config.getSize1D("ITEMPRICE") == itemPrice,
          "complex ITEM coupling remains deferred");
    check(config.getSize2D("CDFLAG") == qMakePair(2, 3),
          "CDFLAG keeps native 2D parsing without name-size coupling");
}
} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    nativeDimensions();
    invalidIntegers();
    simpleSizePairs();
    unknownCompatibilityAndSeparateRules();
    std::fprintf(stderr, "VariableSize.csv config: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
