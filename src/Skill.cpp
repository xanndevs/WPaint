#include "Skill.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <functional>

static void wpaintInitSkillResources() {
    Q_INIT_RESOURCE(skills);
}

namespace {

const QStringList kFiles = {
    QStringLiteral("SKILL.md"),
    QStringLiteral("references/tool-catalog.md"),
    QStringLiteral("references/recipes.md"),
    QStringLiteral("references/pitfalls.md"),
    QStringLiteral("references/install-targets.md"),
};

QString absoluteDir(const QString& base, const QString& relative) {
    return QDir::cleanPath(QDir(base).absoluteFilePath(relative));
}

bool writeFileAtomic(const QString& path, const QByteArray& data, QString& error) {
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        error = QStringLiteral("Could not create directory: %1").arg(info.absolutePath());
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        error = QStringLiteral("Could not write %1: %2").arg(path, f.errorString());
        return false;
    }
    if (f.write(data) != data.size()) {
        error = QStringLiteral("Could not write %1: %2").arg(path, f.errorString());
        f.cancelWriting();
        return false;
    }
    if (!f.commit()) {
        error = QStringLiteral("Could not commit %1: %2").arg(path, f.errorString());
        return false;
    }
    return true;
}

bool backupExisting(const QString& path, QString& error) {
    if (!QFileInfo::exists(path)) return true;
    const QString backup = path + QStringLiteral(".wpaint.bak");
    if (QFileInfo::exists(backup) && !QFile::remove(backup)) {
        error = QStringLiteral("Could not replace backup %1").arg(backup);
        return false;
    }
    if (!QFile::copy(path, backup)) {
        error = QStringLiteral("Could not back up %1 to %2").arg(path, backup);
        return false;
    }
    return true;
}

bool readTextFile(const QString& path, QString& out, QString& error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Could not read %1: %2").arg(path, f.errorString());
        return false;
    }
    out = QString::fromUtf8(f.readAll());
    return true;
}

bool mergeJsonFile(const QString& path, const std::function<bool(QJsonObject&)>& mutate,
                   QString& error) {
    QJsonObject root;
    if (QFileInfo::exists(path)) {
        QString text;
        if (!readTextFile(path, text, error)) return false;
        if (!text.trimmed().isEmpty()) {
            QJsonParseError parseError;
            const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &parseError);
            if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
                error = QStringLiteral("%1 is not plain JSON (%2); add the wpaint entry manually.")
                            .arg(path, parseError.errorString());
                return false;
            }
            root = doc.object();
        }
        if (!backupExisting(path, error)) return false;
    }
    if (!mutate(root)) return false;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return writeFileAtomic(path, bytes, error);
}

QJsonObject mcpServerEntry(const QString& mcpBinary, const QString& workspace) {
    QJsonObject o;
    o.insert(QStringLiteral("command"), mcpBinary);
    QJsonArray args;
    if (!workspace.trimmed().isEmpty()) {
        args.append(QStringLiteral("--workspace"));
        args.append(QDir::cleanPath(QFileInfo(workspace).absoluteFilePath()));
    }
    o.insert(QStringLiteral("args"), args);
    return o;
}

QString tomlEscape(const QString& text) {
    QString out;
    out.reserve(text.size() + 4);
    for (const QChar ch : text) {
        if (ch == QLatin1Char('\\')) out += QStringLiteral("\\\\");
        else if (ch == QLatin1Char('"')) out += QStringLiteral("\\\"");
        else if (ch == QLatin1Char('\n')) out += QStringLiteral("\\n");
        else out += ch;
    }
    return out;
}

bool registerOpencode(bool project, const QString& home, const QString& projectDir,
                      const QString& mcpBinary, const QString& workspace, QStringList& written,
                      QString& error) {
    const QString path = project
        ? QDir(projectDir).filePath(QStringLiteral("opencode.json"))
        : QDir(home).filePath(QStringLiteral(".config/opencode/opencode.json"));
    return mergeJsonFile(path, [&](QJsonObject& root) {
        QJsonObject mcp = root.value(QStringLiteral("mcp")).toObject();
        QJsonObject servers = mcp.value(QStringLiteral("servers")).toObject();
        QJsonObject entry;
        entry.insert(QStringLiteral("type"), QStringLiteral("local"));
        QJsonArray command;
        command.append(mcpBinary);
        if (!workspace.trimmed().isEmpty()) {
            command.append(QStringLiteral("--workspace"));
            command.append(QDir::cleanPath(QFileInfo(workspace).absoluteFilePath()));
        }
        entry.insert(QStringLiteral("command"), command);
        servers.insert(QStringLiteral("wpaint"), entry);
        mcp.insert(QStringLiteral("servers"), servers);
        root.insert(QStringLiteral("mcp"), mcp);
        return true;
    }, error) && (written.append(path), true);
}

bool registerJsonMcpServers(const QString& path, const QString& mcpBinary,
                            const QString& workspace, QStringList& written, QString& error) {
    return mergeJsonFile(path, [&](QJsonObject& root) {
        QJsonObject servers = root.value(QStringLiteral("mcpServers")).toObject();
        servers.insert(QStringLiteral("wpaint"), mcpServerEntry(mcpBinary, workspace));
        root.insert(QStringLiteral("mcpServers"), servers);
        return true;
    }, error) && (written.append(path), true);
}

bool registerCodex(bool project, const QString& home, const QString& projectDir,
                   const QString& mcpBinary, const QString& workspace, QStringList& written,
                   QString& error) {
    const QString path = project
        ? QDir(projectDir).filePath(QStringLiteral(".codex/config.toml"))
        : QDir(home).filePath(QStringLiteral(".codex/config.toml"));
    QString args;
    if (!workspace.trimmed().isEmpty()) {
        args = QStringLiteral("[\"--workspace\", \"%1\"]")
                   .arg(tomlEscape(QDir::cleanPath(QFileInfo(workspace).absoluteFilePath())));
    } else {
        args = QStringLiteral("[]");
    }
    const QString block = QStringLiteral("[mcp_servers.wpaint]\ncommand = \"%1\"\nargs = %2\n")
                              .arg(tomlEscape(mcpBinary), args);
    QString existing;
    if (QFileInfo::exists(path)) {
        if (!readTextFile(path, existing, error)) return false;
        const QStringList lines = existing.split(QLatin1Char('\n'));
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() != QLatin1String("[mcp_servers.wpaint]"))
                continue;
            int end = i + 1;
            while (end < lines.size() && !lines.at(end).trimmed().startsWith(QLatin1Char('[')))
                ++end;
            const QString section = lines.mid(i, end - i).join(QLatin1Char('\n')).trimmed();
            if (section == block.trimmed()) {
                written.append(path);
                return true;
            }
            error = QStringLiteral("%1 already contains a different [mcp_servers.wpaint] section; edit it manually.")
                        .arg(path);
            return false;
        }
        if (!backupExisting(path, error)) return false;
    }
    if (!existing.isEmpty() && !existing.endsWith(QLatin1Char('\n')))
        existing += QLatin1Char('\n');
    if (!existing.isEmpty())
        existing += QLatin1Char('\n');
    existing += block;
    if (!writeFileAtomic(path, existing.toUtf8(), error)) return false;
    written.append(path);
    return true;
}

const QList<Skill::Target>& targetList() {
    static const QList<Skill::Target> kTargets = {
        {QStringLiteral("agents"), QStringLiteral("Universal Agent Skills (.agents)"),
         QStringLiteral("Portable .agents/skills directory used by Codex, Cursor, Gemini, Copilot, OpenCode, Grok and Devin"),
         QStringLiteral(".agents/skills/wpaint"), QStringLiteral(".agents/skills/wpaint")},
        {QStringLiteral("codex"), QStringLiteral("OpenAI Codex"),
         QStringLiteral("Codex CLI skills via .agents/skills"),
         QStringLiteral(".agents/skills/wpaint"), QStringLiteral(".agents/skills/wpaint")},
        {QStringLiteral("opencode"), QStringLiteral("OpenCode"),
         QStringLiteral("OpenCode global (~/.config/opencode/skills) or project (.opencode/skills)"),
         QStringLiteral(".config/opencode/skills/wpaint"), QStringLiteral(".opencode/skills/wpaint")},
        {QStringLiteral("claude"), QStringLiteral("Claude Code"),
         QStringLiteral("Personal ~/.claude/skills or project .claude/skills"),
         QStringLiteral(".claude/skills/wpaint"), QStringLiteral(".claude/skills/wpaint")},
        {QStringLiteral("cursor"), QStringLiteral("Cursor"),
         QStringLiteral("Cursor agent skills (user ~/.cursor/skills or project .cursor/skills)"),
         QStringLiteral(".cursor/skills/wpaint"), QStringLiteral(".cursor/skills/wpaint")},
        {QStringLiteral("copilot"), QStringLiteral("GitHub Copilot"),
         QStringLiteral("Copilot personal ~/.copilot/skills or project .github/skills"),
         QStringLiteral(".copilot/skills/wpaint"), QStringLiteral(".github/skills/wpaint")},
        {QStringLiteral("gemini"), QStringLiteral("Gemini CLI"),
         QStringLiteral("User ~/.gemini/skills or workspace .gemini/skills"),
         QStringLiteral(".gemini/skills/wpaint"), QStringLiteral(".gemini/skills/wpaint")},
        {QStringLiteral("devin"), QStringLiteral("Devin / Windsurf"),
         QStringLiteral("Devin local/Windsurf skills (~/.config/devin or .devin)"),
         QStringLiteral(".config/devin/skills/wpaint"), QStringLiteral(".devin/skills/wpaint")},
        {QStringLiteral("windsurf"), QStringLiteral("Windsurf (legacy paths)"),
         QStringLiteral("Cascade skills (~/.codeium/windsurf or .windsurf)"),
         QStringLiteral(".codeium/windsurf/skills/wpaint"), QStringLiteral(".windsurf/skills/wpaint")},
        {QStringLiteral("grok"), QStringLiteral("Grok Build"),
         QStringLiteral("Grok Build terminal skills (~/.grok/skills or .grok/skills)"),
         QStringLiteral(".grok/skills/wpaint"), QStringLiteral(".grok/skills/wpaint")},
    };
    return kTargets;
}

} // namespace

namespace Skill {

QList<Target> targets() {
    return targetList();
}

const Target* findTarget(const QString& id) {
    const QString key = id.trimmed().toLower();
    for (const Target& t : targetList())
        if (t.id == key) return &t;
    return nullptr;
}

QString version() {
#ifdef WP_VERSION
    return QStringLiteral(WP_VERSION);
#else
    return QStringLiteral("unknown");
#endif
}

QString defaultHome() {
    return QDir::homePath();
}

QString defaultMcpBinary() {
    QString suffix;
#ifdef Q_OS_WIN
    suffix = QStringLiteral(".exe");
#endif
    const QString beside = QDir(QCoreApplication::applicationDirPath())
                               .filePath(QStringLiteral("wpaint-mcp") + suffix);
    if (QFileInfo::exists(beside))
        return QFileInfo(beside).absoluteFilePath();
    const QString found = QStandardPaths::findExecutable(QStringLiteral("wpaint-mcp"));
    if (!found.isEmpty())
        return QFileInfo(found).absoluteFilePath();
    return QFileInfo(beside).absoluteFilePath();
}

QStringList filePaths() {
    return kFiles;
}

QByteArray fileData(const QString& relPath, bool* ok) {
    wpaintInitSkillResources();
    if (ok) *ok = false;
    const QString clean = QDir::cleanPath(relPath);
    if (!kFiles.contains(clean)) return QByteArray();
    QFile f(QStringLiteral(":/assets/skills/wpaint/") + clean);
    if (!f.open(QIODevice::ReadOnly)) return QByteArray();
    if (ok) *ok = true;
    return f.readAll();
}

QString resolveTargetDir(const QString& targetId, bool project, const QString& home,
                         const QString& projectDir) {
    const Target* t = findTarget(targetId);
    if (!t) return QString();
    const QString relative = project ? t->projectPath : t->userPath;
    const QString base = project
        ? (projectDir.trimmed().isEmpty() ? QDir::currentPath() : projectDir)
        : (home.trimmed().isEmpty() ? defaultHome() : home);
    const QString result = absoluteDir(base, relative);
    return result;
}

QJsonArray targetsJson(const QString& home, const QString& projectDir) {
    QJsonArray arr;
    const QList<Target> all = targets();
    for (const Target& t : all) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), t.id);
        o.insert(QStringLiteral("label"), t.label);
        o.insert(QStringLiteral("description"), t.description);
        o.insert(QStringLiteral("user_dir"), resolveTargetDir(t.id, false, home, projectDir));
        o.insert(QStringLiteral("project_dir"), resolveTargetDir(t.id, true, home, projectDir));
        arr.append(o);
    }
    return arr;
}

bool exportSkill(const QString& outputPath, bool flat, bool overwrite,
                 QStringList& written, QString& error) {
    written.clear();
    if (outputPath.trimmed().isEmpty()) {
        error = QStringLiteral("An export path is required.");
        return false;
    }
    if (flat) {
        const QString dest = QFileInfo(outputPath).absoluteFilePath();
        if (QFileInfo::exists(dest) && !overwrite) {
            error = QStringLiteral("File already exists (use overwrite): %1").arg(dest);
            return false;
        }
        bool ok = false;
        const QByteArray data = fileData(QStringLiteral("SKILL.md"), &ok);
        if (!ok) {
            error = QStringLiteral("Embedded skill data is missing.");
            return false;
        }
        if (!writeFileAtomic(dest, data, error)) return false;
        written.append(dest);
        return true;
    }
    const QString root = QDir(outputPath).absoluteFilePath(QStringLiteral("wpaint"));
    QStringList planned;
    for (const QString& rel : kFiles) {
        const QString path = QDir(root).filePath(rel);
        planned.append(path);
        if (QFileInfo::exists(path) && !overwrite) {
            error = QStringLiteral("Skill file already exists (use overwrite): %1").arg(path);
            return false;
        }
    }
    for (int i = 0; i < kFiles.size(); ++i) {
        bool ok = false;
        const QByteArray data = fileData(kFiles.at(i), &ok);
        if (!ok) {
            error = QStringLiteral("Embedded skill data is missing: %1").arg(kFiles.at(i));
            return false;
        }
        if (!writeFileAtomic(planned.at(i), data, error)) return false;
        written.append(planned.at(i));
    }
    return true;
}

bool installSkill(const QString& targetId, bool project, const QString& home,
                  const QString& projectDir, bool overwrite, QStringList& written,
                  QString& error) {
    written.clear();
    QStringList ids;
    const QString requested = targetId.trimmed().toLower();
    if (requested.isEmpty() || requested == QLatin1String("all")) {
        for (const Target& t : targets()) ids.append(t.id);
    } else {
        for (const QString& part : requested.split(QLatin1Char(','), Qt::SkipEmptyParts))
            ids.append(part.trimmed().toLower());
    }
    if (ids.isEmpty()) {
        error = QStringLiteral("No skill target was selected.");
        return false;
    }
    QStringList dirs;
    QSet<QString> seen;
    for (const QString& id : ids) {
        const QString dir = resolveTargetDir(id, project, home, projectDir);
        if (dir.isEmpty()) {
            error = QStringLiteral("Unknown skill target: %1").arg(id);
            return false;
        }
        if (!seen.contains(dir)) {
            seen.insert(dir);
            dirs.append(dir);
        }
    }
    // Preflight every target before writing anything.
    for (const QString& dir : dirs) {
        for (const QString& rel : kFiles) {
            const QString path = QDir(dir).filePath(rel);
            if (QFileInfo::exists(path) && !overwrite) {
                error = QStringLiteral("Skill file already exists (use overwrite): %1").arg(path);
                return false;
            }
        }
    }
    for (const QString& dir : dirs) {
        for (const QString& rel : kFiles) {
            bool ok = false;
            const QByteArray data = fileData(rel, &ok);
            if (!ok) {
                error = QStringLiteral("Embedded skill data is missing: %1").arg(rel);
                return false;
            }
            const QString path = QDir(dir).filePath(rel);
            if (!writeFileAtomic(path, data, error)) return false;
            written.append(path);
        }
    }
    return true;
}

bool mcpRegistrationSupported(const QString& targetId) {
    const QString id = targetId.trimmed().toLower();
    return id == QLatin1String("opencode") || id == QLatin1String("claude") ||
           id == QLatin1String("cursor") || id == QLatin1String("gemini") ||
           id == QLatin1String("codex");
}

bool registerMcp(const QString& targetId, bool project, const QString& home,
                 const QString& projectDir, const QString& mcpBinary,
                 const QString& workspace, QStringList& written, QString& error) {
    const QString id = targetId.trimmed().toLower();
    if (mcpBinary.trimmed().isEmpty()) {
        error = QStringLiteral("The wpaint-mcp executable path is required.");
        return false;
    }
    const QString bin = QFileInfo(mcpBinary).absoluteFilePath();
    if (id == QLatin1String("opencode"))
        return registerOpencode(project, home, projectDir, bin, workspace, written, error);
    if (id == QLatin1String("claude")) {
        const QString path = project
            ? QDir(projectDir).filePath(QStringLiteral(".mcp.json"))
            : QDir(home).filePath(QStringLiteral(".claude.json"));
        return registerJsonMcpServers(path, bin, workspace, written, error);
    }
    if (id == QLatin1String("cursor")) {
        const QString path = project
            ? QDir(projectDir).filePath(QStringLiteral(".cursor/mcp.json"))
            : QDir(home).filePath(QStringLiteral(".cursor/mcp.json"));
        return registerJsonMcpServers(path, bin, workspace, written, error);
    }
    if (id == QLatin1String("gemini")) {
        const QString path = project
            ? QDir(projectDir).filePath(QStringLiteral(".gemini/settings.json"))
            : QDir(home).filePath(QStringLiteral(".gemini/settings.json"));
        return registerJsonMcpServers(path, bin, workspace, written, error);
    }
    if (id == QLatin1String("codex"))
        return registerCodex(project, home, projectDir, bin, workspace, written, error);
    error = QStringLiteral("Automatic MCP registration is supported for opencode, claude, cursor, gemini, and codex; configure %1 manually.")
                .arg(id);
    return false;
}

} // namespace Skill
