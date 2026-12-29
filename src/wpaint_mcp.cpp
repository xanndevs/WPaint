#include "AgentApi.h"
#include "Skill.h"

#include <QBuffer>
#include <QByteArray>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>
#include <cctype>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <string>

namespace {

QByteArray compactJson(const QJsonObject& obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

QString pngBase64(const QImage& img) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    buffer.close();
    return QString::fromLatin1(bytes.toBase64());
}

void sendMessage(const QJsonObject& msg) {
    const QByteArray bytes = compactJson(msg);
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void sendResult(const QJsonValue& id, const QJsonValue& result) {
    QJsonObject msg;
    msg.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    msg.insert(QStringLiteral("id"), id);
    msg.insert(QStringLiteral("result"), result);
    sendMessage(msg);
}

void sendError(const QJsonValue& id, int code, const QString& message) {
    QJsonObject err;
    err.insert(QStringLiteral("code"), code);
    err.insert(QStringLiteral("message"), message);
    QJsonObject msg;
    msg.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
    msg.insert(QStringLiteral("id"), id.isUndefined() ? QJsonValue() : id);
    msg.insert(QStringLiteral("error"), err);
    sendMessage(msg);
}

QJsonObject toolErrorText(const QString& message) {
    QJsonObject o;
    o.insert(QStringLiteral("ok"), false);
    o.insert(QStringLiteral("error"), message);
    return o;
}

void printUsage() {
    std::printf(
        "WPaint MCP server (stdio JSON-RPC)\n"
        "\n"
        "Usage: wpaint-mcp [--workspace DIR] [--allow-dir DIR] [--version] [--help]\n"
        "\n"
        "The server keeps documents open in memory. File access is limited to the\n"
        "current directory plus directories passed with --workspace/--allow-dir.\n"
        "Resources include wpaint://documents, previews, and the embedded WPaint\n"
        "skill at wpaint://skill (references under wpaint://skill/references/).\n"
        "Install the same skill for local agents with: wpaint-cli skill install\n");
}

QJsonObject resourceForDocument(const EditorDocument* doc) {
    QJsonObject r;
    r.insert(QStringLiteral("uri"), QStringLiteral("wpaint://documents/%1").arg(doc->id()));
    r.insert(QStringLiteral("name"), QStringLiteral("Document state: %1").arg(doc->id()));
    r.insert(QStringLiteral("description"),
             QStringLiteral("JSON state of %1").arg(doc->id()));
    r.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
    return r;
}

QJsonObject previewResourceForDocument(const EditorDocument* doc) {
    QJsonObject r;
    r.insert(QStringLiteral("uri"),
             QStringLiteral("wpaint://documents/%1/preview.png").arg(doc->id()));
    r.insert(QStringLiteral("name"), QStringLiteral("Preview: %1").arg(doc->id()));
    r.insert(QStringLiteral("description"),
             QStringLiteral("PNG preview of %1").arg(doc->id()));
    r.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
    return r;
}

QJsonObject handleResourcesRead(AgentApi& api, const QJsonObject& params, bool& okEnergy) {
    okEnergy = true;
    const QString uri = params.value(QStringLiteral("uri")).toString();
    QJsonArray contents;
    if (uri == QLatin1String("wpaint://skill") ||
        uri.startsWith(QLatin1String("wpaint://skill/"))) {
        const QString rel = uri == QLatin1String("wpaint://skill")
                                ? QStringLiteral("SKILL.md")
                                : uri.mid(int(QStringLiteral("wpaint://skill/").size()));
        bool ok = false;
        const QByteArray bytes = Skill::fileData(rel, &ok);
        if (!ok) {
            okEnergy = false;
            return {};
        }
        QJsonObject c;
        c.insert(QStringLiteral("uri"), uri);
        c.insert(QStringLiteral("mimeType"), QStringLiteral("text/markdown"));
        c.insert(QStringLiteral("text"), QString::fromUtf8(bytes));
        contents.append(c);
        QJsonObject out;
        out.insert(QStringLiteral("contents"), contents);
        return out;
    }
    if (uri == QLatin1String("wpaint://documents")) {
        QJsonObject data;
        data.insert(QStringLiteral("documents"), api.store().listState());
        QJsonObject c;
        c.insert(QStringLiteral("uri"), uri);
        c.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
        c.insert(QStringLiteral("text"), QString::fromUtf8(compactJson(data)));
        contents.append(c);
        QJsonObject out;
        out.insert(QStringLiteral("contents"), contents);
        return out;
    }
    const QString prefix = QStringLiteral("wpaint://documents/");
    if (uri.startsWith(prefix)) {
        const QString rest = uri.mid(prefix.size());
        if (rest.endsWith(QLatin1String("/preview.png"))) {
            const QString id = rest.left(rest.size() - int(QStringLiteral("/preview.png").size()));
            const EditorDocument* doc = api.store().findById(id);
            if (!doc) {
                okEnergy = false;
                return {};
            }
            QJsonObject c;
            c.insert(QStringLiteral("uri"), uri);
            c.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
            c.insert(QStringLiteral("blob"), pngBase64(doc->renderPreview(1600, 1600, -1)));
            contents.append(c);
            QJsonObject out;
            out.insert(QStringLiteral("contents"), contents);
            return out;
        }
        const EditorDocument* doc = api.store().findById(rest);
        if (!doc) {
            okEnergy = false;
            return {};
        }
        QJsonObject c;
        c.insert(QStringLiteral("uri"), uri);
        c.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
        c.insert(QStringLiteral("text"), QString::fromUtf8(compactJson(doc->state())));
        contents.append(c);
        QJsonObject out;
        out.insert(QStringLiteral("contents"), contents);
        return out;
    }
    okEnergy = false;
    return {};
}

QJsonObject handleToolsCall(AgentApi& api, const QJsonObject& params, bool& protocolError,
                            int& errorCode, QString& errorMessage) {
    protocolError = false;
    errorCode = 0;
    const QString name = params.value(QStringLiteral("name")).toString();
    if (name.isEmpty()) {
        protocolError = true;
        errorCode = -32602;
        errorMessage = QStringLiteral("tools/call requires params.name.");
        return {};
    }
    if (!AgentApi::operationNames().contains(name)) {
        protocolError = true;
        errorCode = -32602;
        errorMessage = QStringLiteral("Unknown tool: %1").arg(name);
        return {};
    }
    QJsonObject args;
    if (params.contains(QStringLiteral("arguments"))) {
        if (!params.value(QStringLiteral("arguments")).isObject()) {
            protocolError = true;
            errorCode = -32602;
            errorMessage = QStringLiteral("tools/call arguments must be an object.");
            return {};
        }
        args = params.value(QStringLiteral("arguments")).toObject();
    }
    const OperationResult res = api.execute(name, args);
    QJsonArray content;
    QJsonObject textBlock;
    textBlock.insert(QStringLiteral("type"), QStringLiteral("text"));
    if (res.ok) {
        textBlock.insert(QStringLiteral("text"), QString::fromUtf8(compactJson(res.data)));
        content.append(textBlock);
        if (!res.image.isNull()) {
            QJsonObject imageBlock;
            imageBlock.insert(QStringLiteral("type"), QStringLiteral("image"));
            imageBlock.insert(QStringLiteral("data"), pngBase64(res.image));
            imageBlock.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
            content.append(imageBlock);
        }
    } else {
        textBlock.insert(QStringLiteral("text"),
                         QString::fromUtf8(compactJson(toolErrorText(res.error))));
        content.append(textBlock);
    }
    QJsonObject result;
    result.insert(QStringLiteral("content"), content);
    result.insert(QStringLiteral("isError"), !res.ok);
    return result;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN);
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("WPaint"));
    QGuiApplication::setOrganizationName(QStringLiteral("WPaint"));
    QGuiApplication::setApplicationVersion(QStringLiteral(WP_VERSION));

    PathPolicy policy;
    const QStringList args = app.arguments().mid(1);
    for (int i = 0; i < args.size(); ++i) {
        const QString a = args.at(i);
        if (a == QLatin1String("--help") || a == QLatin1String("-h")) {
            printUsage();
            return 0;
        }
        if (a == QLatin1String("--version") || a == QLatin1String("-V")) {
            std::printf("%s %s\n", WP_APP_NAME, WP_VERSION);
            return 0;
        }
        if (a == QLatin1String("--workspace") || a == QLatin1String("--allow-dir")) {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "error: %s requires a directory.\n", qPrintable(a));
                return 2;
            }
            policy.addRoot(args.at(++i));
            continue;
        }
        std::fprintf(stderr, "error: unknown option: %s\n", qPrintable(a));
        return 2;
    }

    AgentApi api(policy);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        bool onlyWhitespace = true;
        for (char ch : line) {
            if (!std::isspace(static_cast<unsigned char>(ch))) {
                onlyWhitespace = false;
                break;
            }
        }
        if (onlyWhitespace) continue;

        QJsonParseError parseError;
        const QJsonDocument doc = QJsonDocument::fromJson(
            QByteArray::fromStdString(line), &parseError);
        if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
            sendError(QJsonValue(), -32700, QStringLiteral("Parse error: %1").arg(parseError.errorString()));
            continue;
        }
        const QJsonObject request = doc.object();
        const bool hasId = request.contains(QStringLiteral("id"));
        const QJsonValue id = request.value(QStringLiteral("id"));
        const QString method = request.value(QStringLiteral("method")).toString();
        const QJsonObject params = request.value(QStringLiteral("params")).toObject();
        if (method.isEmpty()) {
            if (hasId) sendError(id, -32600, QStringLiteral("Invalid Request"));
            continue;
        }

        if (method == QLatin1String("notifications/initialized") ||
            method == QLatin1String("notifications/cancelled") ||
            method.startsWith(QLatin1String("notifications/"))) {
            if (hasId) sendResult(id, QJsonObject());
            continue;
        }

        if (method == QLatin1String("initialize")) {
            const QString requestedVersion = params.value(QStringLiteral("protocolVersion")).toString();
            QJsonObject capabilities;
            QJsonObject toolsCap;
            toolsCap.insert(QStringLiteral("listChanged"), false);
            capabilities.insert(QStringLiteral("tools"), toolsCap);
            QJsonObject resourcesCap;
            resourcesCap.insert(QStringLiteral("subscribe"), false);
            resourcesCap.insert(QStringLiteral("listChanged"), false);
            capabilities.insert(QStringLiteral("resources"), resourcesCap);
            QJsonObject serverInfo;
            serverInfo.insert(QStringLiteral("name"), QStringLiteral("wpaint"));
            serverInfo.insert(QStringLiteral("version"), QStringLiteral(WP_VERSION));
            QJsonObject result;
            result.insert(QStringLiteral("protocolVersion"),
                          requestedVersion.isEmpty() ? QStringLiteral("2025-06-18")
                                                     : requestedVersion);
            result.insert(QStringLiteral("capabilities"), capabilities);
            result.insert(QStringLiteral("serverInfo"), serverInfo);
            result.insert(QStringLiteral("instructions"),
                          QStringLiteral("WPaint layered image editor. Create with new_document or open with open_document; keep the returned document id. All geometry accepts objects or arrays: rect {x,y,width,height} or [x,y,width,height], point {x,y} or [x,y]. Layer index 0 is topmost; folders are not paint targets; background is a separate strip. Selection/colors/brush defaults/clipboards are session state and not saved in .wpa. Every mutation is undoable; batch runs document operations atomically as one undo entry and rolls back on any error. For multi-step edits use batch; separate tool calls are not transactional. render_preview and copy_selection return PNG image content blocks — inspect previews visually. Paths are limited to the workspace/--workspace/--allow-dir roots; existing files require overwrite=true. Read wpaint://skill for the full WPaint workflow guide and references."));
            if (hasId) sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("ping")) {
            if (hasId) sendResult(id, QJsonObject());
            continue;
        }
        if (method == QLatin1String("tools/list")) {
            QJsonObject result;
            result.insert(QStringLiteral("tools"), api.toolsList());
            if (hasId) sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("tools/call")) {
            bool protocolError = false;
            int errorCode = 0;
            QString errorMessage;
            const QJsonObject result = handleToolsCall(api, params, protocolError, errorCode, errorMessage);
            if (!hasId) continue;
            if (protocolError) sendError(id, errorCode, errorMessage);
            else sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("resources/list")) {
            QJsonArray resources;
            QJsonObject listRes;
            listRes.insert(QStringLiteral("uri"), QStringLiteral("wpaint://documents"));
            listRes.insert(QStringLiteral("name"), QStringLiteral("Open documents"));
            listRes.insert(QStringLiteral("description"), QStringLiteral("List of open documents"));
            listRes.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
            resources.append(listRes);
            {
                QJsonObject skillRes;
                skillRes.insert(QStringLiteral("uri"), QStringLiteral("wpaint://skill"));
                skillRes.insert(QStringLiteral("name"), QStringLiteral("WPaint MCP skill"));
                skillRes.insert(QStringLiteral("description"),
                                QStringLiteral("How to use WPaint MCP tools, recipes, and pitfalls"));
                skillRes.insert(QStringLiteral("mimeType"), QStringLiteral("text/markdown"));
                resources.append(skillRes);
                for (const QString& rel : Skill::filePaths()) {
                    if (rel == QLatin1String("SKILL.md")) continue;
                    QJsonObject ref;
                    ref.insert(QStringLiteral("uri"), QStringLiteral("wpaint://skill/%1").arg(rel));
                    ref.insert(QStringLiteral("name"), rel);
                    ref.insert(QStringLiteral("description"),
                               QStringLiteral("WPaint skill reference: %1").arg(rel));
                    ref.insert(QStringLiteral("mimeType"), QStringLiteral("text/markdown"));
                    resources.append(ref);
                }
            }
            for (const EditorDocument* doc : api.store().documents()) {
                resources.append(resourceForDocument(doc));
                resources.append(previewResourceForDocument(doc));
            }
            QJsonObject result;
            result.insert(QStringLiteral("resources"), resources);
            if (hasId) sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("resources/templates/list")) {
            QJsonArray templates;
            QJsonObject stateTemplate;
            stateTemplate.insert(QStringLiteral("uriTemplate"), QStringLiteral("wpaint://documents/{document}"));
            stateTemplate.insert(QStringLiteral("name"), QStringLiteral("Document state"));
            stateTemplate.insert(QStringLiteral("mimeType"), QStringLiteral("application/json"));
            templates.append(stateTemplate);
            QJsonObject previewTemplate;
            previewTemplate.insert(QStringLiteral("uriTemplate"), QStringLiteral("wpaint://documents/{document}/preview.png"));
            previewTemplate.insert(QStringLiteral("name"), QStringLiteral("Document preview"));
            previewTemplate.insert(QStringLiteral("mimeType"), QStringLiteral("image/png"));
            templates.append(previewTemplate);
            QJsonObject result;
            result.insert(QStringLiteral("resourceTemplates"), templates);
            if (hasId) sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("resources/read")) {
            if (!hasId) continue;
            bool okResource = false;
            const QJsonObject result = handleResourcesRead(api, params, okResource);
            if (!okResource) sendError(id, -32002, QStringLiteral("Resource not found."));
            else sendResult(id, result);
            continue;
        }
        if (method == QLatin1String("logging/setLevel")) {
            if (hasId) sendResult(id, QJsonObject());
            continue;
        }
        if (hasId) sendError(id, -32601, QStringLiteral("Method not found: %1").arg(method));
    }
    return 0;
}
