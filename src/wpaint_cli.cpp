#include "AgentApi.h"
#include "Skill.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QTextStream>
#include <QUuid>
#include <cstdio>

namespace {

struct CliOptions {
    bool human = false;
    bool pretty = false;
    bool overwrite = false;
    bool transparent = false;
    bool hasWidth = false;
    bool hasHeight = false;
    bool hasLayer = false;
    bool hasBackground = false;
    int width = 400;
    int height = 400;
    int layer = -1;
    QString background = QStringLiteral("#ffffff");
    QString output;
    QString allowDirs;
    QStringList allowDirList;
    QString opsSpec;
    QString argsJson;
    QString target;
    QString home;
    QString projectDir;
    QString mcpBinary;
    QString mcpWorkspace;
    bool projectScope = false;
    bool flatSkill = false;
    bool rawSkill = false;
    bool registerMcp = false;
    QStringList positional;
};

void printUsage() {
    std::printf(
        "Usage: wpaint-cli [options] <command> [arguments]\n"
        "\n"
        "Commands:\n"
        "  tools                                  List supported operations\n"
        "  new [-o OUT]                           Create a new document (default 400x400)\n"
        "  info FILE                              Print document/layer state as JSON\n"
        "  render FILE [-o OUT] [--width N --height N --layer N]\n"
        "                                         Render a PNG preview (temp file if no -o)\n"
        "  export FILE -o OUT [--overwrite]       Export flattened PNG/JPEG/BMP/GIF\n"
        "  op FILE OPERATION [key=value ...]      Run one operation, optionally save with -o\n"
        "  batch FILE --ops FILE|JSON|-           Run operations atomically, optionally save with -o\n"
        "  skill list                             List skill install targets and paths\n"
        "  skill show [--raw]                     Show the embedded WPaint MCP skill\n"
        "  skill export --output PATH [--flat]    Export the skill bundle (or SKILL.md with --flat)\n"
        "  skill install --target ID|all          Install skill (opencode, claude, codex, cursor,\n"
        "              [--project] [--register-mcp]  copilot, gemini, devin, windsurf, grok, agents)\n"
        "  help, version\n"
        "\n"
        "Options:\n"
        "  --json (default)   machine-readable JSON on stdout\n"
        "  --human            readable summary\n"
        "  --pretty           pretty-print JSON\n"
        "  -o, --output PATH  output file for new/render/export/op/batch/skill export\n"
        "  --overwrite, -f    replace existing output files\n"
        "  --workspace DIR    add an allowed workspace root (repeatable)\n"
        "  --allow-dir DIR    add an allowed directory (repeatable)\n"
        "  --width N --height N --background COLOR --transparent\n"
        "  --ops FILE|JSON|-  operations for batch\n"
        "  --args JSON        extra JSON arguments for op\n"
        "  --layer N          layer for render\n"
        "  --target ID        skill target id (or all) for skill install\n"
        "  --project          use project scope for skill install / MCP registration\n"
        "  --home DIR         override home directory for skill commands\n"
        "  --project-dir DIR  override project directory for project-scope skill commands\n"
        "  --flat             export only SKILL.md for skill export\n"
        "  --register-mcp     opt-in: also register the WPaint MCP server for OpenCode,\n"
        "                     Claude Code, Cursor, Gemini CLI, or Codex\n"
        "  --mcp-binary PATH  path to wpaint-mcp used by --register-mcp\n"
        "  --mcp-workspace DIR  workspace argument baked into the MCP server registration\n");
}

QJsonObject errorJson(const QString& message) {
    QJsonObject o;
    o.insert(QStringLiteral("ok"), false);
    o.insert(QStringLiteral("error"), message);
    return o;
}

QJsonObject finalize(const QJsonObject& data) {
    QJsonObject o = data;
    o.insert(QStringLiteral("ok"), true);
    return o;
}

void printJson(const QJsonObject& obj, bool pretty) {
    const QByteArray bytes = QJsonDocument(obj).toJson(
        pretty ? QJsonDocument::Indented : QJsonDocument::Compact);
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout);
    std::fflush(stdout);
}

void printHuman(const QJsonObject& obj) {
    if (obj.contains(QStringLiteral("layers")) && obj.value(QStringLiteral("layers")).isArray()) {
        std::printf("Document: %s\n", qPrintable(obj.value(QStringLiteral("document")).toString()));
        if (obj.value(QStringLiteral("path")).isString())
            std::printf("Path: %s\n", qPrintable(obj.value(QStringLiteral("path")).toString()));
        std::printf("Size: %d x %d, dirty=%s, active_layer=%d\n",
                    obj.value(QStringLiteral("width")).toInt(),
                    obj.value(QStringLiteral("height")).toInt(),
                    obj.value(QStringLiteral("dirty")).toBool() ? "yes" : "no",
                    obj.value(QStringLiteral("active_layer")).toInt(-1));
        std::printf("Layers (%d):\n", int(obj.value(QStringLiteral("layers")).toArray().size()));
        for (const QJsonValue& v : obj.value(QStringLiteral("layers")).toArray()) {
            const QJsonObject l = v.toObject();
            std::printf("  [%d] %-10s %s%s%s drawable=%s effective_visible=%s",
                        l.value(QStringLiteral("index")).toInt(),
                        qPrintable(l.value(QStringLiteral("type")).toString()),
                        qPrintable(l.value(QStringLiteral("name")).toString()),
                        l.value(QStringLiteral("active")).toBool() ? " *" : "",
                        l.value(QStringLiteral("folded")).toBool() ? " (folded)" : "",
                        l.value(QStringLiteral("drawable")).toBool() ? "yes" : "no",
                        l.value(QStringLiteral("effective_visible")).toBool() ? "yes" : "no");
            if (l.value(QStringLiteral("type")).toString() == QLatin1String("background"))
                std::printf(" color=%s", qPrintable(l.value(QStringLiteral("background_color")).toString()));
            std::printf("\n");
        }
        if (obj.value(QStringLiteral("selection")).isObject()) {
            const QJsonObject s = obj.value(QStringLiteral("selection")).toObject();
            std::printf("Selection: x=%g y=%g w=%g h=%g\n",
                        s.value(QStringLiteral("x")).toDouble(),
                        s.value(QStringLiteral("y")).toDouble(),
                        s.value(QStringLiteral("width")).toDouble(),
                        s.value(QStringLiteral("height")).toDouble());
        }
        const QJsonObject undo = obj.value(QStringLiteral("undo")).toObject();
        std::printf("Undo: index=%d count=%d can_undo=%s can_redo=%s\n",
                    undo.value(QStringLiteral("index")).toInt(),
                    undo.value(QStringLiteral("count")).toInt(),
                    undo.value(QStringLiteral("can_undo")).toBool() ? "yes" : "no",
                    undo.value(QStringLiteral("can_redo")).toBool() ? "yes" : "no");
        return;
    }
    if (obj.contains(QStringLiteral("tools")) && obj.value(QStringLiteral("tools")).isArray()) {
        for (const QJsonValue& v : obj.value(QStringLiteral("tools")).toArray()) {
            const QJsonObject t = v.toObject();
            std::printf("%s - %s\n",
                        qPrintable(t.value(QStringLiteral("name")).toString()),
                        qPrintable(t.value(QStringLiteral("description")).toString()));
        }
        return;
    }
    if (obj.contains(QStringLiteral("targets")) && obj.value(QStringLiteral("targets")).isArray()) {
        for (const QJsonValue& v : obj.value(QStringLiteral("targets")).toArray()) {
            const QJsonObject t = v.toObject();
            std::printf("%s (%s)\n  user:    %s\n  project: %s\n",
                        qPrintable(t.value(QStringLiteral("id")).toString()),
                        qPrintable(t.value(QStringLiteral("label")).toString()),
                        qPrintable(t.value(QStringLiteral("user_dir")).toString()),
                        qPrintable(t.value(QStringLiteral("project_dir")).toString()));
        }
        return;
    }
    if (obj.contains(QStringLiteral("installed")) || obj.contains(QStringLiteral("exported"))) {
        const QString key = obj.contains(QStringLiteral("installed"))
                                ? QStringLiteral("installed") : QStringLiteral("exported");
        for (const QJsonValue& v : obj.value(key).toArray())
            std::printf("%s\n", qPrintable(v.toString()));
        for (const QJsonValue& v : obj.value(QStringLiteral("mcp_configs")).toArray())
            std::printf("MCP config: %s\n", qPrintable(v.toString()));
        return;
    }
    if (obj.contains(QStringLiteral("path")) && obj.contains(QStringLiteral("width"))) {
        std::printf("Rendered %dx%d -> %s\n",
                    obj.value(QStringLiteral("width")).toInt(),
                    obj.value(QStringLiteral("height")).toInt(),
                    qPrintable(obj.value(QStringLiteral("path")).toString()));
        return;
    }
    printJson(obj, true);
}

int fail(const CliOptions& o, const QString& message, int code = 1) {
    if (o.human) {
        std::fprintf(stderr, "error: %s\n", qPrintable(message));
    } else {
        printJson(errorJson(message), o.pretty);
    }
    return code;
}

int emitResult(const CliOptions& o, const QJsonObject& data) {
    const QJsonObject out = finalize(data);
    if (o.human) printHuman(out);
    else printJson(out, o.pretty);
    return 0;
}

bool readFileText(const QString& path, QString& out, QString& error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Could not read %1: %2").arg(path, f.errorString());
        return false;
    }
    out = QString::fromUtf8(f.readAll());
    return true;
}

bool parseJsonValue(const QString& text, QJsonValue& out) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson("[" + text.toUtf8() + "]", &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray() || doc.array().size() != 1)
        return false;
    out = doc.array().at(0);
    return true;
}

QJsonObject parseOpArgs(const QStringList& pairs, const QString& extraJson, QString& error) {
    QJsonObject args;
    if (!extraJson.trimmed().isEmpty()) {
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(extraJson.toUtf8(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            error = QStringLiteral("--args must be a JSON object.");
            return {};
        }
        args = doc.object();
    }
    for (const QString& pair : pairs) {
        const int eq = pair.indexOf(QLatin1Char('='));
        if (eq <= 0) {
            error = QStringLiteral("Arguments for op must be key=value: %1").arg(pair);
            return {};
        }
        const QString key = pair.left(eq);
        const QString raw = pair.mid(eq + 1);
        QJsonValue value;
        if (parseJsonValue(raw, value))
            args.insert(key, value);
        else
            args.insert(key, raw);
    }
    return args;
}

QJsonObject openDocument(AgentApi& api, const QString& path, QString& error, QString* idOut) {
    QJsonObject a;
    a.insert(QStringLiteral("path"), path);
    const OperationResult res = api.execute(QStringLiteral("open_document"), a);
    if (!res.ok) {
        error = res.error;
        return {};
    }
    if (idOut) *idOut = res.data.value(QStringLiteral("document")).toString();
    return res.data;
}

bool resolveCliPath(PathPolicy& policy, const QString& path, bool output, QString& absolute,
                    QString& error) {
    if (path.isEmpty()) {
        error = QStringLiteral("An output path is required.");
        return false;
    }
    return output ? policy.resolveOutput(path, absolute, error)
                  : policy.resolveInput(path, absolute, error);
}

bool writeImageFile(CliOptions& options, PathPolicy& policy, const QImage& img,
                    QString& pathOut, QString& error) {
    QString target;
    if (options.output.isEmpty()) {
        const QString name = QStringLiteral("wpaint-preview-%1.png")
                                 .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        target = QDir(QDir::tempPath()).filePath(name);
    } else {
        if (!resolveCliPath(policy, options.output, true, target, error))
            return false;
        if (QFileInfo::exists(target) && !options.overwrite) {
            error = QStringLiteral("File already exists (use --overwrite): %1").arg(target);
            return false;
        }
    }
    QImageWriter writer(target);
    if (!writer.write(img)) {
        error = QStringLiteral("Could not write image %1: %2").arg(target, writer.errorString());
        return false;
    }
    pathOut = target;
    return true;
}

bool saveDocument(AgentApi& api, const QString& docId, const QString& path, bool overwrite,
                  QJsonObject& stateOut, QString& error) {
    QJsonObject a;
    a.insert(QStringLiteral("document"), docId);
    a.insert(QStringLiteral("path"), path);
    a.insert(QStringLiteral("overwrite"), overwrite);
    const OperationResult res = api.execute(QStringLiteral("save_document"), a);
    if (!res.ok) {
        error = res.error;
        return false;
    }
    stateOut = res.data;
    return true;
}

bool isReadOnlyOp(const QString& op) {
    static const QStringList readOnly = {
        QStringLiteral("get_state"), QStringLiteral("list_documents"),
        QStringLiteral("render_preview"), QStringLiteral("copy_selection"),
        QStringLiteral("pick_color")
    };
    return readOnly.contains(op);
}

} // namespace

int main(int argc, char** argv) {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("WPaint"));
    QGuiApplication::setOrganizationName(QStringLiteral("WPaint"));
    QGuiApplication::setApplicationVersion(QStringLiteral(WP_VERSION));

    CliOptions options;
    QStringList args = app.arguments().mid(1);
    for (int i = 0; i < args.size(); ++i) {
        const QString a = args.at(i);
        auto nextValue = [&](QString& out) -> bool {
            if (i + 1 >= args.size()) return false;
            out = args.at(++i);
            return true;
        };
        if (a == QLatin1String("--help") || a == QLatin1String("-h")) {
            printUsage();
            return 0;
        }
        if (a == QLatin1String("--version") || a == QLatin1String("-V")) {
            std::printf("%s %s\n", WP_APP_NAME, WP_VERSION);
            return 0;
        }
        if (a == QLatin1String("--json")) { options.human = false; continue; }
        if (a == QLatin1String("--human")) { options.human = true; continue; }
        if (a == QLatin1String("--pretty")) { options.pretty = true; continue; }
        if (a == QLatin1String("--overwrite") || a == QLatin1String("-f") ||
            a == QLatin1String("--force")) { options.overwrite = true; continue; }
        if (a == QLatin1String("--transparent")) { options.transparent = true; continue; }
        if (a == QLatin1String("--output") || a == QLatin1String("-o")) {
            if (!nextValue(options.output)) return fail(options, QStringLiteral("%1 requires a path.").arg(a), 2);
            continue;
        }
        if (a == QLatin1String("--workspace") || a == QLatin1String("--allow-dir")) {
            QString dir;
            if (!nextValue(dir)) return fail(options, QStringLiteral("%1 requires a directory.").arg(a), 2);
            options.allowDirList.append(dir);
            continue;
        }
        if (a == QLatin1String("--ops")) {
            if (!nextValue(options.opsSpec)) return fail(options, QStringLiteral("--ops requires a value."), 2);
            continue;
        }
        if (a == QLatin1String("--args")) {
            if (!nextValue(options.argsJson)) return fail(options, QStringLiteral("--args requires JSON."), 2);
            continue;
        }
        if (a == QLatin1String("--width")) {
            QString v;
            if (!nextValue(v)) return fail(options, QStringLiteral("--width requires a number."), 2);
            bool ok = false;
            options.width = v.toInt(&ok);
            if (!ok) return fail(options, QStringLiteral("--width must be an integer."), 2);
            options.hasWidth = true;
            continue;
        }
        if (a == QLatin1String("--height")) {
            QString v;
            if (!nextValue(v)) return fail(options, QStringLiteral("--height requires a number."), 2);
            bool ok = false;
            options.height = v.toInt(&ok);
            if (!ok) return fail(options, QStringLiteral("--height must be an integer."), 2);
            options.hasHeight = true;
            continue;
        }
        if (a == QLatin1String("--background")) {
            if (!nextValue(options.background)) return fail(options, QStringLiteral("--background requires a color."), 2);
            options.hasBackground = true;
            continue;
        }
        if (a == QLatin1String("--layer")) {
            QString v;
            if (!nextValue(v)) return fail(options, QStringLiteral("--layer requires an integer."), 2);
            bool ok = false;
            options.layer = v.toInt(&ok);
            if (!ok) return fail(options, QStringLiteral("--layer must be an integer."), 2);
            options.hasLayer = true;
            continue;
        }
        if (a == QLatin1String("--target")) {
            if (!nextValue(options.target)) return fail(options, QStringLiteral("--target requires a value."), 2);
            continue;
        }
        if (a == QLatin1String("--home")) {
            if (!nextValue(options.home)) return fail(options, QStringLiteral("--home requires a path."), 2);
            continue;
        }
        if (a == QLatin1String("--project-dir")) {
            if (!nextValue(options.projectDir)) return fail(options, QStringLiteral("--project-dir requires a path."), 2);
            continue;
        }
        if (a == QLatin1String("--mcp-binary")) {
            if (!nextValue(options.mcpBinary)) return fail(options, QStringLiteral("--mcp-binary requires a path."), 2);
            continue;
        }
        if (a == QLatin1String("--mcp-workspace")) {
            if (!nextValue(options.mcpWorkspace)) return fail(options, QStringLiteral("--mcp-workspace requires a path."), 2);
            continue;
        }
        if (a == QLatin1String("--project")) { options.projectScope = true; continue; }
        if (a == QLatin1String("--flat")) { options.flatSkill = true; continue; }
        if (a == QLatin1String("--raw")) { options.rawSkill = true; continue; }
        if (a == QLatin1String("--register-mcp")) { options.registerMcp = true; continue; }
        if (a.startsWith(QLatin1Char('-')) && a != QLatin1String("-")) {
            return fail(options, QStringLiteral("Unknown option: %1").arg(a), 2);
        }
        options.positional.append(a);
    }
    if (options.positional.isEmpty()) {
        printUsage();
        return 2;
    }

    const QString command = options.positional.takeFirst();
    if (command == QLatin1String("help") || command == QLatin1String("--help")) {
        printUsage();
        return 0;
    }
    if (command == QLatin1String("version")) {
        std::printf("%s %s\n", WP_APP_NAME, WP_VERSION);
        return 0;
    }

    PathPolicy policy;
    for (const QString& dir : options.allowDirList) policy.addRoot(dir);
    if (command == QLatin1String("op") || command == QLatin1String("batch") ||
        command == QLatin1String("info") || command == QLatin1String("render") ||
        command == QLatin1String("export")) {
        if (!options.positional.isEmpty())
            policy.addRoot(QFileInfo(options.positional.first()).absolutePath());
    }
    if (!options.output.isEmpty())
        policy.addRoot(QFileInfo(options.output).absolutePath());

    AgentApi api(policy);

    if (command == QLatin1String("tools")) {
        QJsonObject data;
        data.insert(QStringLiteral("tools"), api.toolsList());
        return emitResult(options, data);
    }

    if (command == QLatin1String("new")) {
        const int width = options.hasWidth ? options.width : 400;
        const int height = options.hasHeight ? options.height : 400;
        QJsonObject a;
        a.insert(QStringLiteral("width"), width);
        a.insert(QStringLiteral("height"), height);
        a.insert(QStringLiteral("background"), options.background);
        a.insert(QStringLiteral("transparent"), options.transparent);
        OperationResult res = api.execute(QStringLiteral("new_document"), a);
        if (!res.ok) return fail(options, res.error);
        const QString docId = res.data.value(QStringLiteral("document")).toString();
        if (!options.output.isEmpty()) {
            QJsonObject state;
            QString error;
            if (!saveDocument(api, docId, options.output, options.overwrite, state, error))
                return fail(options, error);
            return emitResult(options, state);
        }
        return emitResult(options, res.data);
    }

    if (command == QLatin1String("info")) {
        if (options.positional.size() != 1)
            return fail(options, QStringLiteral("info requires FILE."), 2);
        QString error;
        const QJsonObject state = openDocument(api, options.positional.first(), error, nullptr);
        if (!error.isEmpty()) return fail(options, error);
        return emitResult(options, state);
    }

    if (command == QLatin1String("render")) {
        if (options.positional.size() != 1)
            return fail(options, QStringLiteral("render requires FILE."), 2);
        QString error;
        QString docId;
        const QJsonObject state = openDocument(api, options.positional.first(), error, &docId);
        Q_UNUSED(state);
        if (!error.isEmpty()) return fail(options, error);
        QJsonObject a;
        a.insert(QStringLiteral("document"), docId);
        if (options.hasWidth) a.insert(QStringLiteral("width"), options.width);
        if (options.hasHeight) a.insert(QStringLiteral("height"), options.height);
        if (options.hasLayer) a.insert(QStringLiteral("layer"), options.layer);
        OperationResult res = api.execute(QStringLiteral("render_preview"), a);
        if (!res.ok) return fail(options, res.error);
        QString outPath;
        if (!writeImageFile(options, api.store().policy(), res.image, outPath, error))
            return fail(options, error);
        QJsonObject data = res.data;
        data.insert(QStringLiteral("path"), outPath);
        return emitResult(options, data);
    }

    if (command == QLatin1String("export")) {
        if (options.positional.size() != 1)
            return fail(options, QStringLiteral("export requires FILE."), 2);
        if (options.output.isEmpty())
            return fail(options, QStringLiteral("export requires --output PATH."), 2);
        QString error;
        QString docId;
        const QJsonObject state = openDocument(api, options.positional.first(), error, &docId);
        Q_UNUSED(state);
        if (!error.isEmpty()) return fail(options, error);
        QJsonObject a;
        a.insert(QStringLiteral("document"), docId);
        a.insert(QStringLiteral("path"), options.output);
        a.insert(QStringLiteral("overwrite"), options.overwrite);
        OperationResult res = api.execute(QStringLiteral("export_image"), a);
        if (!res.ok) return fail(options, res.error);
        return emitResult(options, res.data);
    }

    if (command == QLatin1String("op")) {
        if (options.positional.size() < 2)
            return fail(options, QStringLiteral("op requires FILE OPERATION [key=value ...]."), 2);
        const QString file = options.positional.takeFirst();
        const QString op = options.positional.takeFirst();
        QString error;
        QString docId;
        const QJsonObject state = openDocument(api, file, error, &docId);
        Q_UNUSED(state);
        if (!error.isEmpty()) return fail(options, error);
        QJsonObject opArgs = parseOpArgs(options.positional, options.argsJson, error);
        if (!error.isEmpty()) return fail(options, error);
        opArgs.insert(QStringLiteral("document"), docId);
        OperationResult res = api.execute(op, opArgs);
        if (!res.ok) return fail(options, res.error);
        if (!res.image.isNull()) {
            QString outPath;
            if (!writeImageFile(options, api.store().policy(), res.image, outPath, error))
                return fail(options, error);
            QJsonObject data = res.data;
            data.insert(QStringLiteral("path"), outPath);
            return emitResult(options, data);
        }
        if (!options.output.isEmpty() && !isReadOnlyOp(op)) {
            QJsonObject saved;
            if (!saveDocument(api, docId, options.output, options.overwrite, saved, error))
                return fail(options, error);
            return emitResult(options, saved);
        }
        return emitResult(options, res.data);
    }

    if (command == QLatin1String("batch")) {
        if (options.positional.size() != 1)
            return fail(options, QStringLiteral("batch requires FILE."), 2);
        if (options.opsSpec.isEmpty())
            return fail(options, QStringLiteral("batch requires --ops FILE|JSON|-."), 2);
        QString opsText;
        QString error;
        if (options.opsSpec == QLatin1String("-")) {
            QTextStream in(stdin);
            opsText = in.readAll();
        } else if (QFileInfo::exists(options.opsSpec)) {
            if (!readFileText(options.opsSpec, opsText, error))
                return fail(options, error);
        } else {
            opsText = options.opsSpec;
        }
        QJsonParseError parseError;
        const QJsonDocument opsDoc = QJsonDocument::fromJson(opsText.toUtf8(), &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            return fail(options, QStringLiteral("Invalid JSON for --ops: %1").arg(parseError.errorString()));
        }
        QJsonArray ops;
        if (opsDoc.isArray()) ops = opsDoc.array();
        else if (opsDoc.isObject() && opsDoc.object().value(QStringLiteral("operations")).isArray())
            ops = opsDoc.object().value(QStringLiteral("operations")).toArray();
        else return fail(options, QStringLiteral("--ops must be a JSON array of operations."));
        QString docId;
        const QJsonObject state = openDocument(api, options.positional.first(), error, &docId);
        Q_UNUSED(state);
        if (!error.isEmpty()) return fail(options, error);
        QJsonObject a;
        a.insert(QStringLiteral("document"), docId);
        a.insert(QStringLiteral("operations"), ops);
        OperationResult res = api.execute(QStringLiteral("batch"), a);
        if (!res.ok) return fail(options, res.error);
        if (!options.output.isEmpty()) {
            QJsonObject saved;
            if (!saveDocument(api, docId, options.output, options.overwrite, saved, error))
                return fail(options, error);
            return emitResult(options, saved);
        }
        return emitResult(options, res.data);
    }

    if (command == QLatin1String("skill")) {
        if (options.positional.isEmpty())
            return fail(options, QStringLiteral("skill requires list, show, export, or install."), 2);
        const QString sub = options.positional.takeFirst();
        const QString home = options.home.isEmpty()
                                 ? Skill::defaultHome()
                                 : QFileInfo(options.home).absoluteFilePath();
        const QString projectDir = options.projectDir.isEmpty()
                                       ? QDir::currentPath()
                                       : QFileInfo(options.projectDir).absoluteFilePath();
        if (sub == QLatin1String("list") || sub == QLatin1String("targets")) {
            QJsonObject data;
            data.insert(QStringLiteral("version"), Skill::version());
            data.insert(QStringLiteral("targets"), Skill::targetsJson(home, projectDir));
            QJsonArray supported;
            for (const Skill::Target& t : Skill::targets())
                if (Skill::mcpRegistrationSupported(t.id))
                    supported.append(t.id);
            data.insert(QStringLiteral("mcp_registration_targets"), supported);
            return emitResult(options, data);
        }
        if (sub == QLatin1String("show")) {
            bool ok = false;
            const QByteArray skillText = Skill::fileData(QStringLiteral("SKILL.md"), &ok);
            if (!ok) return fail(options, QStringLiteral("Embedded skill is missing."));
            if (options.rawSkill) {
                std::fwrite(skillText.constData(), 1, size_t(skillText.size()), stdout);
                return 0;
            }
            QJsonObject data;
            data.insert(QStringLiteral("name"), QStringLiteral("wpaint"));
            data.insert(QStringLiteral("version"), Skill::version());
            QJsonArray files;
            for (const QString& rel : Skill::filePaths()) {
                bool fok = false;
                const QByteArray bytes = Skill::fileData(rel, &fok);
                QJsonObject f;
                f.insert(QStringLiteral("path"), rel);
                f.insert(QStringLiteral("bytes"), bytes.size());
                f.insert(QStringLiteral("available"), fok);
                files.append(f);
            }
            data.insert(QStringLiteral("files"), files);
            data.insert(QStringLiteral("content"), QString::fromUtf8(skillText));
            return emitResult(options, data);
        }
        if (sub == QLatin1String("export")) {
            if (options.output.isEmpty())
                return fail(options, QStringLiteral("skill export requires --output PATH."), 2);
            QStringList written;
            QString error;
            if (!Skill::exportSkill(options.output, options.flatSkill, options.overwrite,
                                    written, error))
                return fail(options, error);
            QJsonObject data;
            QJsonArray arr;
            for (const QString& p : written) arr.append(p);
            data.insert(QStringLiteral("exported"), arr);
            data.insert(QStringLiteral("directory"),
                        QFileInfo(options.output).absoluteFilePath());
            return emitResult(options, data);
        }
        if (sub == QLatin1String("install")) {
            if (options.target.trimmed().isEmpty())
                return fail(options, QStringLiteral("skill install requires --target ID or --target all."), 2);
            const QString target = options.target.trimmed().toLower();
            QStringList registrationTargets;
            if (options.registerMcp) {
                if (target == QLatin1String("all")) {
                    for (const Skill::Target& t : Skill::targets())
                        if (Skill::mcpRegistrationSupported(t.id))
                            registrationTargets.append(t.id);
                    // agents/codex share a path, but only codex has an MCP adapter.
                    // Keep the list to real config adapters in stable order.
                } else {
                    for (const QString& part : target.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
                        const QString id = part.trimmed().toLower();
                        if (!Skill::mcpRegistrationSupported(id))
                            return fail(options, QStringLiteral("Automatic MCP registration is not supported for %1 (supported: opencode, claude, cursor, gemini, codex).").arg(id));
                        registrationTargets.append(id);
                    }
                }
                registrationTargets.removeDuplicates();
            }
            QStringList installed;
            QString error;
            if (!Skill::installSkill(target, options.projectScope, home, projectDir,
                                     options.overwrite, installed, error))
                return fail(options, error);
            QJsonArray mcpConfigs;
            if (options.registerMcp) {
                const QString binary = options.mcpBinary.isEmpty()
                                           ? Skill::defaultMcpBinary()
                                           : QFileInfo(options.mcpBinary).absoluteFilePath();
                for (const QString& id : registrationTargets) {
                    QStringList configWritten;
                    if (!Skill::registerMcp(id, options.projectScope, home, projectDir,
                                            binary, options.mcpWorkspace, configWritten, error)) {
                        return fail(options, QStringLiteral("Skill installed, but MCP registration for %1 failed: %2").arg(id, error));
                    }
                    for (const QString& p : configWritten) mcpConfigs.append(p);
                }
            }
            QJsonObject data;
            QJsonArray arr;
            for (const QString& p : installed) arr.append(p);
            data.insert(QStringLiteral("installed"), arr);
            data.insert(QStringLiteral("mcp_configs"), mcpConfigs);
            return emitResult(options, data);
        }
        return fail(options, QStringLiteral("Unknown skill subcommand: %1").arg(sub), 2);
    }

    return fail(options, QStringLiteral("Unknown command: %1").arg(command), 2);
}
