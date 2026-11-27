#ifndef ERAENGINE_ARRAY_OPERATIONS_H
#define ERAENGINE_ARRAY_OPERATIONS_H

#include "GameProc/expression_ir.h"
#include "print_template.h"
#include <algorithm>
#include <functional>
#include <stdexcept>

// Array identities retain their binding; only element indices change. Never mutate
// the cached variable reference returned by runtimeVariableReference.
namespace eraarray {
inline execution::Variable element(const execution::Variable& array, const QList<int>& indices) {
    execution::Variable result(array);
    QList<execution::ExprPtr> terms;
    for (int index : indices)
        terms.append(QSharedPointer<execution::Literal>::create(qint64(index)));
    result.setIndices(std::move(terms));
    return result;
}
using Read = std::function<QVariant(const execution::Variable&)>;
using Write = std::function<void(const execution::Variable&, const QVariant&)>;

inline void requireArray(const execution::Variable& var, bool oneDimensional = false) {
    if (var.readOnly || var.characterData || var.lengths.isEmpty()
        || var.lengths.size() > 3 || (oneDimensional && var.lengths.size() != 1))
        throw std::runtime_error("需要可写非角色数组变量（基准须为一维数组）");
}

// C# ArrayMultiSort{Ex}Method, Creator.Method.cs:380 / 4103.
// EX only writes the explicitly named targets; the base is not implicit.
inline qint64 multiSort(const execution::Variable& base, const QList<execution::Variable>& targets,
                        bool ascending, qint64 fixedLength, bool extended,
                        const Read& read, const Write& write) {
    requireArray(base, true);
    if (fixedLength == 0) return 0;
    const int length = fixedLength > 0
        ? int(qMin(fixedLength, qint64(base.lengths.first()))) : base.lengths.first();
    QList<QVariant> keys;
    QList<int> order;
    for (int i = 0; i < length; ++i) {
        const QVariant key = read(element(base, {i}));
        if (fixedLength == -1) {
            if (base.isString() && stringText(key).isEmpty()) {
                if (extended) return 0;
                break;
            }
            if (!base.isString() && key.toLongLong() == 0) break;
        }
        keys.append(key);
        order.append(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (base.isString()) {
            const int cmp = QString::localeAwareCompare(stringText(keys[a]), stringText(keys[b]));
            return ascending ? cmp < 0 : cmp > 0;
        }
        return ascending ? keys[a].toLongLong() < keys[b].toLongLong()
                         : keys[a].toLongLong() > keys[b].toLongLong();
    });
    for (const execution::Variable& target : targets) {
        requireArray(target);
        if (target.lengths.first() < order.size()) return 0;
        const int rows = order.size();
        const int cols = target.lengths.value(1, 1);
        const int depth = target.lengths.value(2, 1);
        const auto indices = [&](int row, int col, int z) {
            QList<int> ids{row};
            if (target.lengths.size() > 1) ids.append(col);
            if (target.lengths.size() > 2) ids.append(z);
            return ids;
        };
        QList<QVariant> copy;
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < cols; ++col)
                for (int z = 0; z < depth; ++z)
                    copy.append(read(element(target, indices(row, col, z))));
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < cols; ++col)
                for (int z = 0; z < depth; ++z)
                    write(element(target, indices(row, col, z)), copy[(order[row] * cols + col) * depth + z]);
    }
    return 1;
}
} // namespace eraarray
#endif
