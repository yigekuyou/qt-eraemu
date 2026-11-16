#include "project.h"
#include "erb_analyzer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <stdexcept>

namespace ErbBlocks {
namespace {
[[noreturn]] void fail(const QString &message) { throw std::runtime_error(message.toStdString()); }
QString field(const QJsonObject &object, const char *key) { return object.value(QLatin1String(key)).toString(); }
QString line(const QString &value, const QString &description)
{
    if (value.contains('\n') || value.contains('\r') || value.contains(QChar(0)))
        fail(description + QStringLiteral("不能包含换行或空字符"));
    return value;
}
QString name(const QJsonObject &object)
{
    const QString value = field(object, "name");
    static const QRegularExpression identifier(QStringLiteral("^[\\p{L}_][\\p{L}\\p{N}_]*$"));
    if (!identifier.match(value).hasMatch()) fail(QStringLiteral("名称无效：%1（请使用字母、中文、数字和下划线，且不要以数字开头）").arg(value));
    return value;
}
QMap<QString, QJsonObject> objects(const QJsonObject &data, const char *key)
{
    if (!data.value(QLatin1String(key)).isArray()) fail(QStringLiteral("项目缺少数组：%1").arg(QLatin1String(key)));
    QMap<QString, QJsonObject> result;
    for (const auto &value : data.value(QLatin1String(key)).toArray()) {
        if (!value.isObject()) fail(QStringLiteral("项目条目必须是对象"));
        const auto object = value.toObject();
        const QString id = field(object, "id");
        if (id.isEmpty() || result.contains(id)) fail(QStringLiteral("条目 ID 为空或重复：%1").arg(id));
        result.insert(id, object);
    }
    return result;
}
}
Project Project::fromJson(const QByteArray &bytes)
{
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        fail(QStringLiteral("无法读取项目 JSON：%1").arg(error.errorString()));
    Project project;
    project.data = document.object();
    if (project.data["version"].toInt() != 1) fail(QStringLiteral("不支持的项目版本"));
    // Incomplete graphs are valid editable projects; generation validates references.
    objects(project.data, "variables"); objects(project.data, "functions"); objects(project.data, "nodes");
    return project;
}
QByteArray Project::toJson() const { return QJsonDocument(data).toJson(QJsonDocument::Indented); }

QMap<QString, QString> Project::generate() const
{
    if (data["version"].toInt() != 1) fail(QStringLiteral("不支持的项目版本"));
    const auto functions = objects(data, "functions");
    const auto variables = objects(data, "variables");
    const auto nodes = objects(data, "nodes");
    if (functions.isEmpty()) fail(QStringLiteral("请先创建函数"));
    QSet<QString> functionNames, globalNames;
    QMap<QString, QSet<QString>> localNames;
    QMap<QString, QString> declarations;
    // {{variable-id}} tokens are stable bindings inside free-form expressions.
    auto bind = [&](QString expression, const QString &owner) {
        static const QRegularExpression token(QStringLiteral("\\{\\{([^{}]+)\\}\\}"));
        qsizetype offset = 0;
        while (true) {
            const auto match = token.match(expression, offset);
            if (!match.hasMatch()) break;
            const QString id = match.captured(1);
            if (!variables.contains(id)) fail(QStringLiteral("表达式变量绑定不存在：%1").arg(id));
            const auto variable = variables[id];
            if (field(variable, "scope") == "local" && field(variable, "function") != owner)
                fail(QStringLiteral("表达式不能绑定其他函数的局部变量：%1").arg(id));
            const QString symbol = name(variable);
            expression.replace(match.capturedStart(), match.capturedLength(), symbol);
            offset = match.capturedStart() + symbol.size();
        }
        return expression;
    };
    for (const auto &function : functions) {
        const QString symbol = name(function).toUpper();
        if (functionNames.contains(symbol)) fail(QStringLiteral("函数重名：%1").arg(symbol));
        functionNames.insert(symbol);
    }
    for (const auto &variable : variables) {
        const QString symbol = name(variable);
        const QString scope = field(variable, "scope"), owner = field(variable, "function"), type = field(variable, "type");
        if (type != "int" && type != "string") fail(QStringLiteral("变量类型无效：%1").arg(symbol));
        if (scope != "global" && scope != "local") fail(QStringLiteral("变量作用域无效：%1").arg(symbol));
        if (scope == "local" && !functions.contains(owner)) fail(QStringLiteral("局部变量所属函数不存在：%1").arg(symbol));
        auto &names = scope == "global" ? globalNames : localNames[owner];
        if (names.contains(symbol.toUpper())) fail(QStringLiteral("同一作用域变量重名：%1").arg(symbol));
        names.insert(symbol.toUpper());
        QString initial = line(bind(field(variable, "initial"), scope == "local" ? owner : QString()), QStringLiteral("变量初值"));
        if (initial.trimmed().isEmpty()) initial = type == "int" ? QStringLiteral("0") : QStringLiteral("\"\"");
        declarations[scope == "global" ? QString() : owner] +=
            (type == "int" ? QStringLiteral("#DIM ") : QStringLiteral("#DIMS "))
            + (scope == "local" ? QStringLiteral("DYNAMIC ") : QString()) + symbol + QStringLiteral(", 1 = ") + initial + '\n';
    }
    // Reject shadowing: a global binding must still refer to that global at runtime.
    for (const auto &names : localNames)
        for (const auto &symbol : names)
            if (globalNames.contains(symbol)) fail(QStringLiteral("局部变量与全局变量同名，无法明确绑定：%1").arg(symbol));
    QMap<QString, QString> labels;
    int index = 0;
    for (auto it = nodes.cbegin(); it != nodes.cend(); ++it) {
        if (!functions.contains(field(it.value(), "function"))) fail(QStringLiteral("积木所属函数不存在：%1").arg(it.key()));
        labels[it.key()] = QStringLiteral("EB_NODE_%1").arg(++index);
    }
    QString erb;
    for (auto f = functions.cbegin(); f != functions.cend(); ++f) {
        const QString entry = field(f.value(), "entry");
        if (!entry.isEmpty() && (!nodes.contains(entry) || field(nodes[entry], "function") != f.key()))
            fail(QStringLiteral("函数入口无效：%1").arg(name(f.value())));
        QString body;
        auto jump = [&](const QString &target) -> QString {
            if (target.isEmpty()) return QStringLiteral("RETURN\n");
            if (!nodes.contains(target) || field(nodes[target], "function") != f.key())
                fail(QStringLiteral("连线目标不存在或跨越函数：%1").arg(target));
            return QStringLiteral("GOTO ") + labels[target] + '\n';
        };
        body += jump(entry);
        for (auto n = nodes.cbegin(); n != nodes.cend(); ++n) {
            const auto &node = n.value();
            if (field(node, "function") != f.key()) continue;
            const QString kind = field(node, "kind");
            body += '$' + labels[n.key()] + '\n';
            if (kind == "print") {
                QString text = field(node, "text");
                text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
                for (const auto &part : text.split('\n'))
                    body += QStringLiteral("PRINTL ") + line(part, QStringLiteral("输出文本")) + '\n';
            }
            else if (kind == "set") {
                const QString id = field(node, "variable");
                if (!variables.contains(id)) fail(QStringLiteral("设置变量积木未绑定有效变量"));
                const auto variable = variables[id];
                if (field(variable, "scope") == "local" && field(variable, "function") != f.key()) fail(QStringLiteral("不能绑定其他函数的局部变量"));
                const QString value = line(bind(field(node, "value"), f.key()), QStringLiteral("赋值表达式"));
                if (value.trimmed().isEmpty()) fail(QStringLiteral("赋值表达式不能为空"));
                body += name(variable) + (field(variable, "type") == "string" ? QStringLiteral(" '= ") : QStringLiteral(" = ")) + value + '\n';
            } else if (kind == "call") {
                const QString target = field(node, "target");
                if (!functions.contains(target)) fail(QStringLiteral("调用积木未绑定有效函数"));
                body += QStringLiteral("CALL ") + name(functions[target]) + '\n';
            } else if (kind == "if") {
                const QString condition = line(bind(field(node, "condition"), f.key()), QStringLiteral("条件表达式"));
                if (condition.trimmed().isEmpty()) fail(QStringLiteral("分支条件不能为空"));
                body += QStringLiteral("IF ") + condition + '\n' + jump(field(node, "yes")) + QStringLiteral("ELSE\n") + jump(field(node, "no")) + QStringLiteral("ENDIF\n");
            } else if (kind == "return") {
                body += QStringLiteral("RETURN ") + line(bind(field(node, "text"), f.key()), QStringLiteral("返回表达式")) + '\n';
            } else if (kind == "raw") {
                body += bind(field(node, "text"), f.key()) + '\n';
            } else fail(QStringLiteral("未知积木类型：%1").arg(kind));
            if (kind != "if" && kind != "return") body += jump(field(node, "next"));
            for (const auto *port : {"next", "yes", "no"}) {
                const QString target = field(node, port);
                if (target.isEmpty()) continue;
                if ((kind == "if" && QString(port) == "next") || (kind != "if" && QString(port) != "next") || kind == "return")
                    fail(QStringLiteral("积木包含无效输出端口"));
                jump(target);
            }
        }
        erb += '@' + name(f.value()) + '\n' + declarations[f.key()] + body + '\n';
    }
    QMap<QString, QString> sources{{QStringLiteral("library.erh"), declarations[QString()]}, {QStringLiteral("functions.erb"), erb}};
    const auto analyzed = eproto::ErbAnalyzer().analyzeWorkspace(sources);
    QStringList errors;
    for (auto doc = analyzed.cbegin(); doc != analyzed.cend(); ++doc) {
        for (const auto &diagnostic : doc->attributed)
            if (diagnostic.severity == "error") errors << QStringLiteral("%1:%2 %3").arg(doc.key()).arg(diagnostic.line + 1).arg(diagnostic.message);
        errors.append(doc->preprocessWarnings);
    }
    if (!errors.isEmpty()) fail(errors.join('\n'));
    return sources;
}
Project Project::example()
{
    Project p;
    p.data = QJsonObject{{"version", 1}, {"name", QStringLiteral("我的 ERB 库")},
        {"variables", QJsonArray{QJsonObject{{"id", "count"}, {"name", "EB_COUNT"}, {"type", "int"}, {"scope", "global"}, {"initial", "0"}},
            QJsonObject{{"id", "message"}, {"name", "EB_MESSAGE"}, {"type", "string"}, {"scope", "local"}, {"function", "main"}, {"initial", "\"你好，ERB！\""}}}},
        {"functions", QJsonArray{QJsonObject{{"id", "main"}, {"name", "EB_MAIN"}, {"entry", "increment"}}}},
        {"nodes", QJsonArray{QJsonObject{{"id", "increment"}, {"function", "main"}, {"kind", "set"}, {"variable", "count"}, {"value", "{{count}} + 1"}, {"next", "print"}, {"x", 40}, {"y", 80}},
            QJsonObject{{"id", "print"}, {"function", "main"}, {"kind", "print"}, {"text", "你好，ERB！"}, {"next", "end"}, {"x", 360}, {"y", 80}},
            QJsonObject{{"id", "end"}, {"function", "main"}, {"kind", "return"}, {"text", "0"}, {"x", 680}, {"y", 80}}}}};
    return p;
}
}
