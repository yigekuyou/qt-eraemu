#pragma once

#include <QtTypes>

enum class ExtensionGroup : quint8 { Unspecified, EE, EM, SK, Qt };

[[nodiscard]] inline const char* extensionGroupName(ExtensionGroup group) {
    switch (group) {
    case ExtensionGroup::EE: return "EE";
    case ExtensionGroup::EM: return "EM";
    case ExtensionGroup::SK: return "SK";
    case ExtensionGroup::Qt: return "Qt";
    case ExtensionGroup::Unspecified: return "";
    }
    return "";
}

// Per game. Registration metadata and AST signature addresses stay stable
// while different games can independently disable a compatibility group.
class ExtensionSelection {
public:
    [[nodiscard]] bool anyDisabled() const { return m_disabled != 0; }
    [[nodiscard]] bool enabled(ExtensionGroup group) const {
        return !(m_disabled & bit(group));
    }
    bool disable(ExtensionGroup group) {
        if (group == ExtensionGroup::Unspecified || !enabled(group)) return false;
        m_disabled |= bit(group);
        return true;
    }

private:
    static constexpr unsigned bit(ExtensionGroup group) { return 1u << unsigned(group); }
    unsigned m_disabled = 0;
};
