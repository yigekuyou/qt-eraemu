#ifndef STRING_LITERAL_H
#define STRING_LITERAL_H

#include <QString>
#include <QStringView>

// C# LexicalAnalyzer.ReadString escape semantics. Input excludes delimiters.
// A dangling escape is a lexical error, never a literal backslash.
inline bool decodeStringLiteral(QStringView source, QString& value) {
    value.clear();
    value.reserve(source.size());
    for (qsizetype i = 0; i < source.size(); ++i) {
        QChar c = source.at(i);
        if (c == QLatin1Char('\\')) {
            if (++i == source.size()) return false;
            c = source.at(i);
            switch (c.unicode()) {
            case '\n': continue;
            case 's': c = QLatin1Char(' '); break;
            case 'S': c = QChar(0x3000); break;
            case 't': c = QLatin1Char('\t'); break;
            case 'n': c = QLatin1Char('\n'); break;
            case 'e': value += QLatin1Char('\\'); break; // SK input skip marker
            default: break;
            }
        }
        value += c;
    }
    return true;
}

#endif // STRING_LITERAL_H
