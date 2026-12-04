/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef AST_STRING_COMPARE_H
#define AST_STRING_COMPARE_H

#include "expression_lexer.h"

#include <QStringView>
#include <optional>

namespace erastring {

// Case-sensitive UTF-16 ordering. QString's shared buffers often make equality
// a pointer check, and Qt handles distinct buffers with its length-aware routines.
inline bool equal(QStringView left, QStringView right) noexcept {
    return left.size() == right.size() && (left.data() == right.data() || left == right);
}

inline int compare(QStringView left, QStringView right) noexcept {
    if (left.data() == right.data())
        return left.size() < right.size() ? -1 : left.size() > right.size() ? 1 : 0;
    return left.compare(right);
}

inline std::optional<bool> test(TokenType op, QStringView left, QStringView right) noexcept {
    switch (op) {
    case TokenType::EQUALS: return equal(left, right);
    case TokenType::NOT_EQUALS: return !equal(left, right);
    case TokenType::LESS_THAN: return compare(left, right) < 0;
    case TokenType::LESS_EQUAL: return compare(left, right) <= 0;
    case TokenType::GREATER_THAN: return compare(left, right) > 0;
    case TokenType::GREATER_EQUAL: return compare(left, right) >= 0;
    default: return std::nullopt;
    }
}

} // namespace erastring

#endif // AST_STRING_COMPARE_H
