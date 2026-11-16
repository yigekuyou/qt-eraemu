#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>

namespace ErbBlocks {
// IDs, rather than displayed names, preserve bindings when symbols are renamed.
class Project {
public:
    QJsonObject data;
    static Project example();
    static Project fromJson(const QByteArray &bytes);
    QByteArray toJson() const;
    // Validates the graph and the generated sources with the engine frontend.
    // Throws std::runtime_error on invalid graphs or ERB diagnostics.
    QMap<QString, QString> generate() const;
};
}
