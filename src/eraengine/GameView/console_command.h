// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringView>

namespace console_command {

enum class Action { Empty, Config, Quit, Reboot, Output, Debug, Unknown };

// Accept a leading backslash from the textbox and bare commands from C++.
inline Action action(QStringView text)
{
    text = text.trimmed();
    if (text.startsWith(u'\\')) text = text.sliced(1).trimmed();
    if (text.isEmpty()) return Action::Empty;

    qsizetype end = 0;
    while (end < text.size() && !text.at(end).isSpace()) ++end;
    const auto op = text.first(end);
    const auto matches = [op](QLatin1StringView name) {
        return op.compare(name, Qt::CaseInsensitive) == 0;
    };
    if (matches(QLatin1StringView("CONFIG"))) return Action::Config;
    if (matches(QLatin1StringView("QUIT")) || matches(QLatin1StringView("EXIT"))) return Action::Quit;
    if (matches(QLatin1StringView("REBOOT"))) return Action::Reboot;
    if (matches(QLatin1StringView("OUTPUT")) || matches(QLatin1StringView("OUTPUTLOG"))) return Action::Output;
    if (matches(QLatin1StringView("DEBUG"))) return Action::Debug;
    return Action::Unknown;
}

} // namespace console_command
