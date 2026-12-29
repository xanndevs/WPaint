#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace Skill {

struct Target {
    QString id;
    QString label;
    QString description;
    QString userPath;    // relative to home
    QString projectPath; // relative to project directory
};

QList<Target> targets();
const Target* findTarget(const QString& id);
QString version();
QString defaultHome();
QString defaultMcpBinary();
QStringList filePaths();
QByteArray fileData(const QString& relPath, bool* ok = nullptr);

QString resolveTargetDir(const QString& targetId, bool project, const QString& home,
                         const QString& projectDir);
QJsonArray targetsJson(const QString& home, const QString& projectDir);

bool exportSkill(const QString& outputPath, bool flat, bool overwrite,
                 QStringList& written, QString& error);
bool installSkill(const QString& targetId, bool project, const QString& home,
                  const QString& projectDir, bool overwrite, QStringList& written,
                  QString& error);
bool mcpRegistrationSupported(const QString& targetId);
bool registerMcp(const QString& targetId, bool project, const QString& home,
                 const QString& projectDir, const QString& mcpBinary,
                 const QString& workspace, QStringList& written, QString& error);

} // namespace Skill
