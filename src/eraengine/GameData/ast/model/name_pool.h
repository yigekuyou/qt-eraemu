// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <memory>

namespace eravar {
// An interpreter owns one name space. Loader jobs borrow it explicitly; thread
// pool reuse must never make another engine's integer identifiers visible.
struct NamePool;
using NamePoolHandle = std::shared_ptr<NamePool>;
[[nodiscard]] NamePoolHandle makeNamePool();
[[nodiscard]] NamePoolHandle currentNamePool();
void setCurrentNamePool(NamePoolHandle pool);

class NamePoolScope {
public:
    explicit NamePoolScope(NamePoolHandle pool);
    ~NamePoolScope();
    NamePoolScope(const NamePoolScope&) = delete;
    NamePoolScope& operator=(const NamePoolScope&) = delete;
private:
    NamePoolHandle m_previous;
};
}
