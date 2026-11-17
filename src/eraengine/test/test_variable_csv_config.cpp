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
// VariableSize.csv parsing and ConstantData.cs main/name size reconciliation.
#include "variable_config.h"

#include <QCoreApplication>
#include <QStringList>
#include <algorithm>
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

void unknownCompatibility()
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
}

void palamSizeGroup()
{
    // Literal expectations from both ConstantData.decideActualArraySize
    // implementations. In particular, the three arrays need not be equal.
    const struct Scenario {
        const char* text;
        int palam;
        int juel;
        int names;
        const char* label;
    } scenarios[] = {
        {"", 200, 200, 200, "defaults"},
        {"PALAM,100", 100, 200, 200, "single PALAM shrink keeps JUEL"},
        {"PALAM,300", 300, 200, 300, "single PALAM growth raises names"},
        {"JUEL,100", 200, 100, 200, "single JUEL shrink keeps PALAM"},
        {"JUEL,300", 200, 300, 300, "single JUEL growth raises names"},
        {"PALAMNAME,100", 100, 200, 200, "name-only shrink sets PALAM before JUEL floor"},
        {"PALAMNAME,300", 300, 200, 300, "name-only growth leaves JUEL unchanged"},
        {"PALAM,100\nJUEL,150", 100, 150, 150, "both numeric arrays can shrink names"},
        {"PALAM,150\nJUEL,100", 150, 100, 150, "larger PALAM supplies names"},
        {"PALAM,300\nPALAMNAME,400", 400, 200, 400, "larger names extend only largest PALAM"},
        {"JUEL,300\nPALAMNAME,400", 200, 400, 400, "larger names extend only largest JUEL"},
        {"PALAM,100\nPALAMNAME,400", 100, 400, 400, "unchanged JUEL can be the largest array"},
        {"JUEL,100\nPALAMNAME,400", 400, 100, 400, "unchanged PALAM can be the largest array"},
        {"PALAM,300\nJUEL,300\nPALAMNAME,400", 400, 400, 400, "numeric tie extends both"},
        {"PALAM,200\nPALAMNAME,400", 400, 400, 400, "tie with unchanged JUEL extends both"},
        {"PALAM,300\nJUEL,100\nPALAMNAME,150", 300, 100, 300, "short names cannot shrink numeric arrays"},
        {"PALAM,100\nJUEL,300\nPALAMNAME,150", 100, 300, 300, "short names follow larger JUEL"},
        {"PALAM,300\nJUEL,100\nPALAMNAME,300", 300, 100, 300, "matching maximum preserves unequal arrays"},
        {"PALAM,100\nJUEL,150\nPALAMNAME,300", 100, 300, 300, "three explicit lengths preserve smaller PALAM"},
        {"PALAM,150\nJUEL,100\nPALAMNAME,300", 300, 100, 300, "three explicit lengths preserve smaller JUEL"},
        {"PALAMNAME,100\nPALAM,invalid\nJUEL,2147483648", 100, 200, 200,
         "invalid numeric rows do not switch name-only semantics"},
        {"PALAM,100\nJUEL,150\nPALAMNAME,invalid", 100, 150, 150,
         "invalid name row does not impose default name capacity"},
    };
    for (const auto& scenario : scenarios) {
        // Reconciliation uses the complete declaration set, not row order.
        const QStringList lines = QString::fromLatin1(scenario.text).split('\n');
        for (bool reverse : {false, true}) {
            QStringList ordered = lines;
            if (reverse) std::reverse(ordered.begin(), ordered.end());
            VariableConfig config;
            check(config.loadFromText(ordered.join('\n')),
                  QStringLiteral("PALAM: load succeeds: ") + scenario.label);
            check(config.getSize1D("PALAM") == scenario.palam
                      && config.getSize1D("JUEL") == scenario.juel
                      && config.getSize1D("PALAMNAME") == scenario.names,
                  QStringLiteral("PALAM: ") + scenario.label + (reverse ? " (reversed)" : ""));
        }
    }

    VariableConfig duplicates;
    duplicates.loadFromText("PALAM,300\nPALAM,100\nPALAM,invalid\nJUEL,150");
    check(duplicates.getSize1D("PALAM") == 100 && duplicates.getSize1D("JUEL") == 150
              && duplicates.getSize1D("PALAMNAME") == 150,
          "PALAM: last valid duplicate wins before reconciliation");

    VariableConfig config;
    config.loadFromText("JUEL,300");
    config.loadFromText("PALAMNAME,100");
    check(config.getSize1D("PALAM") == 100 && config.getSize1D("JUEL") == 300
              && config.getSize1D("PALAMNAME") == 300,
          "PALAM: declaration tracking resets on each load, retaining current JUEL floor");
    config.loadDefaults();
    check(config.getSize1D("PALAM") == 200 && config.getSize1D("JUEL") == 200
              && config.getSize1D("PALAMNAME") == 200,
          "PALAM: defaults reset all group members");
}

void itemSizeGroup()
{
    const struct Scenario {
        const char* text;
        int item;
        int namesAndPrices;
    } scenarios[] = {
        {"", 1000, 1000},
        {"ITEM,100", 100, 1000},
        {"ITEMNAME,100", 1000, 100},
        {"ITEMPRICE,300", 1000, 300},
        {"ITEMNAME,300\nITEMPRICE,100", 1000, 100},
        {"ITEMPRICE,100\nITEMNAME,300", 1000, 300},
        {"ITEM,400\nITEMPRICE,100\nITEMNAME,300", 400, 300},
        {"ITEMNAME,300\nITEMPRICE,100\nITEM,400", 400, 100},
        {"ITEMNAME,100\nITEMPRICE,invalid", 1000, 100},
        {"ITEMPRICE,100\nITEMNAME,2147483648", 1000, 100},
        {"ITEMNAME,300\nITEMPRICE,100\nITEMNAME,invalid", 1000, 100},
        {"ITEM,invalid\nITEMNAME,2147483648\nITEMPRICE,invalid", 1000, 1000},
        {"ITEMPRICE,300\nITEMNAME,100\nITEMPRICE,200", 1000, 200},
    };
    for (const auto& scenario : scenarios) {
        VariableConfig config;
        check(config.loadFromText(QString::fromLatin1(scenario.text)), "ITEM: load succeeds");
        check(config.getSize1D("ITEM") == scenario.item
                  && config.getSize1D("ITEMNAME") == scenario.namesAndPrices
                  && config.getSize1D("ITEMPRICE") == scenario.namesAndPrices,
              QStringLiteral("ITEM: independent inventory, last valid name/price wins: ") + scenario.text);
    }
    VariableConfig config;
    config.loadFromText("ITEMNAME,300");
    config.loadFromText("ITEMPRICE,100");
    check(config.getSize1D("ITEMNAME") == 100 && config.getSize1D("ITEMPRICE") == 100
              && config.getSize1D("ITEM") == 1000,
          "ITEM: alias override works across loads");
    config.loadDefaults();
    check(config.getSize1D("ITEM") == 1000 && config.getSize1D("ITEMNAME") == 1000
              && config.getSize1D("ITEMPRICE") == 1000, "ITEM: defaults reset all members");
}

void cdflagSizeGroup()
{
    const struct Scenario {
        const char* text;
        int first;
        int second;
    } scenarios[] = {
        {"", 1, 1},
        {"CDFLAG,2,3", 2, 3},
        {"CDFLAGNAME1,100", 100, 1},
        {"CDFLAGNAME2,200", 1, 200},
        {"CDFLAGNAME1,100\nCDFLAGNAME2,200", 100, 200},
        {"CDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,200", 100, 200},
        {"CDFLAG,100,1\nCDFLAGNAME1,100", 100, 1},
        {"CDFLAG,1,200\nCDFLAGNAME2,200", 1, 200},
        {"CDFLAG,2,3\nCDFLAGNAME1,invalid\nCDFLAGNAME2,2147483648", 2, 3},
        {"CDFLAG,invalid,7\nCDFLAGNAME1,100", 100, 1},
        {"CDFLAG,2\nCDFLAGNAME2,200", 1, 200},
        {"CDFLAG,2\nCDFLAGNAME1,invalid\nCDFLAGNAME2,2147483648", 1, 1},
        {"CDFLAGNAME1,1000\nCDFLAGNAME2,1000", 1000, 1000},
    };
    for (const auto& scenario : scenarios) {
        QStringList lines = QString::fromLatin1(scenario.text).split('\n');
        for (bool reverse : {false, true}) {
            if (reverse) std::reverse(lines.begin(), lines.end());
            VariableConfig config;
            check(config.loadFromText(lines.join('\n')), "CDFLAG: compatible declarations load");
            check(config.getSize2D("CDFLAG") == qMakePair(scenario.first, scenario.second)
                      && config.getSize1D("CDFLAGNAME1") == scenario.first
                      && config.getSize1D("CDFLAGNAME2") == scenario.second,
                  QStringLiteral("CDFLAG: main/name dimensions agree: ") + scenario.text);
        }
    }

    for (const QString& text : QStringList{
             "CDFLAG,100,200\nCDFLAGNAME1,300\nCDFLAGNAME2,200",
             "CDFLAG,100,200\nCDFLAGNAME1,100\nCDFLAGNAME2,300",
             // Naming either axis also declares the current other axis (1).
             "CDFLAG,100,200\nCDFLAGNAME1,100",
             "CDFLAG,100,200\nCDFLAGNAME2,200",
             "CDFLAGNAME1,1001\nCDFLAGNAME2,1000",
             // A 32-bit product wraps here; reject with widened arithmetic.
             "CDFLAGNAME1,65536\nCDFLAGNAME2,65536",
             "CDFLAGNAME1,2147483647\nCDFLAGNAME2,2147483647"}) {
        QStringList lines = text.split('\n');
        for (bool reverse : {false, true}) {
            if (reverse) std::reverse(lines.begin(), lines.end());
            VariableConfig config;
            config.loadFromText("FLAG,120\nITEMNAME,130\nPALAMNAME,140");
            check(!config.loadFromText("FLAG,300\nITEMPRICE,400\nPALAM,500\n"
                                      + lines.join('\n')),
                  "CDFLAG: inconsistent or oversized names reject load: " + text);
            check(config.getSize2D("CDFLAG") == qMakePair(1, 1)
                      && config.getSize1D("CDFLAGNAME1") == 1
                      && config.getSize1D("CDFLAGNAME2") == 1
                      && config.getSize1D("FLAG") == 120 && config.getSize1D("FLAGNAME") == 120
                      && config.getSize1D("ITEMNAME") == 130 && config.getSize1D("ITEMPRICE") == 130
                      && config.getSize1D("PALAM") == 140 && config.getSize1D("PALAMNAME") == 200,
                  "CDFLAG: failed load preserves all previous reconciled sizes");
            check(config.loadFromText("CDFLAG,2,3"), "CDFLAG: valid load recovers after rejection");
        }
    }

    VariableConfig config;
    config.loadFromText("CDFLAG,2,3");
    check(config.loadFromText("CDFLAGNAME1,100")
              && config.getSize2D("CDFLAG") == qMakePair(100, 3),
          "CDFLAG: name-only reload uses the other current dimension");
    check(config.loadFromText("CDFLAG,4,3\nCDFLAGNAME1,4")
              && config.getSize2D("CDFLAG") == qMakePair(4, 3),
          "CDFLAG: mixed reload compares unnamed axis to current names");
    check(!config.loadFromText("CDFLAG,4,5\nCDFLAGNAME1,4")
              && config.getSize2D("CDFLAG") == qMakePair(4, 3)
              && config.getSize1D("CDFLAGNAME2") == 3,
          "CDFLAG: mixed reload cannot silently update an undeclared name axis");
    check(config.loadFromText("CDFLAGNAME1,300\nCDFLAGNAME1,100\nCDFLAGNAME1,invalid")
              && config.getSize2D("CDFLAG") == qMakePair(100, 3),
          "CDFLAG: last valid duplicate remains effective");
    config.loadDefaults();
    check(config.getSize2D("CDFLAG") == qMakePair(1, 1)
              && config.getSize1D("CDFLAGNAME1") == 1 && config.getSize1D("CDFLAGNAME2") == 1,
          "CDFLAG: defaults reset main and both name dimensions");
}
} // namespace

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    nativeDimensions();
    invalidIntegers();
    simpleSizePairs();
    unknownCompatibility();
    palamSizeGroup();
    itemSizeGroup();
    cdflagSizeGroup();
    std::fprintf(stderr, "VariableSize.csv config: %s\n", failures ? "FAILED" : "PASS");
    return failures ? 1 : 0;
}
