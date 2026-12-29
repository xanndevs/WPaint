#pragma once

#include "EditorDocument.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <memory>
#include <vector>

class PathPolicy {
public:
    PathPolicy();
    void addRoot(const QString& dir);
    QStringList roots() const { return m_roots; }
    bool resolveInput(const QString& path, QString& absolute, QString& error) const;
    bool resolveOutput(const QString& path, QString& absolute, QString& error) const;

private:
    bool allowed(const QString& absolute) const;
    QStringList m_roots;
};

class DocumentStore {
public:
    explicit DocumentStore(PathPolicy policy);

    PathPolicy& policy() { return m_policy; }
    const PathPolicy& policy() const { return m_policy; }

    EditorDocument* openDocument(const QString& path, bool hideBackground, QString& error);
    EditorDocument* newDocument(const QSize& size, const QColor& background,
                                QString& error);
    EditorDocument* resolve(const QString& id, QString& error);
    const EditorDocument* resolveConst(const QString& id, QString& error) const;
    EditorDocument* findById(const QString& id) const;
    bool close(const QString& id, QString& error);
    QList<EditorDocument*> documents() const;
    QJsonArray listState() const;

private:
    QString nextId();
    PathPolicy m_policy;
    std::vector<std::unique_ptr<EditorDocument>> m_docs;
    int m_nextId = 1;
};

struct OperationResult {
    bool ok = false;
    QJsonObject data;
    QImage image;
    QString error;
};

class AgentApi {
public:
    explicit AgentApi(PathPolicy policy);

    DocumentStore& store() { return m_store; }
    const DocumentStore& store() const { return m_store; }

    QJsonArray toolsList() const;
    OperationResult execute(const QString& operation, const QJsonObject& args);
    static QStringList operationNames();

    static QImage decodeImage(const QJsonObject& args, const PathPolicy& policy,
                              QString& error, bool* provided = nullptr);

private:
    OperationResult executeDocumentOp(EditorDocument* doc, const QString& operation,
                                      const QJsonObject& args);
    bool isDocumentOp(const QString& operation) const;

    DocumentStore m_store;
};
