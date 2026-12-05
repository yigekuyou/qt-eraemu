#ifndef PRINT_LINES_H
#define PRINT_LINES_H

#include <QString>

// Visit each line body and its terminating break. CRLF is one break. A
// trailing LF terminates the current line without inventing a final empty body.
template<class Visitor>
void forEachPrintLine(const QString& text, const Visitor& visit) {
    qsizetype begin = 0;
    while (begin < text.size()) {
        const qsizetype lf = text.indexOf(QLatin1Char('\n'), begin);
        if (lf < 0) {
            visit(begin == 0 ? text : text.mid(begin), false);
            break;
        }
        const qsizetype end = lf > begin && text.at(lf - 1) == QLatin1Char('\r') ? lf - 1 : lf;
        visit(text.mid(begin, end - begin), true);
        begin = lf + 1;
    }
}

#endif // PRINT_LINES_H
