#include "AgentApi.h"

#include "RasterOps.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonValue>
#include <QSet>
#include <cmath>

namespace {

QString colorHex(const QColor& color) {
    if (!color.isValid()) return QString();
    return color.alpha() == 255 ? color.name(QColor::HexRgb)
                                : color.name(QColor::HexArgb);
}

QString normalizeEnum(const QString& value) {
    return value.trimmed().toLower().replace(QLatin1Char(' '), QLatin1Char('_'))
        .replace(QLatin1Char('-'), QLatin1Char('_'));
}

bool parseColorString(const QString& text, QColor& color) {
    const QString s = text.trimmed();
    if (s.isEmpty()) return false;
    if (s.compare(QLatin1String("transparent"), Qt::CaseInsensitive) == 0 ||
        s.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0) {
        color = QColor(0, 0, 0, 0);
        return true;
    }
    color = QColor(s);
    return color.isValid();
}

bool parsePointValue(const QJsonValue& value, QPointF& out, QString& error) {
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        if (arr.size() != 2 || !arr.at(0).isDouble() || !arr.at(1).isDouble()) {
            error = QStringLiteral("Point arrays must be [x, y].");
            return false;
        }
        out = QPointF(arr.at(0).toDouble(), arr.at(1).toDouble());
        return true;
    }
    if (value.isObject()) {
        const QJsonObject o = value.toObject();
        if (!o.value(QStringLiteral("x")).isDouble() ||
            !o.value(QStringLiteral("y")).isDouble()) {
            error = QStringLiteral("Point objects must have numeric x and y.");
            return false;
        }
        out = QPointF(o.value(QStringLiteral("x")).toDouble(),
                      o.value(QStringLiteral("y")).toDouble());
        return true;
    }
    error = QStringLiteral("Point must be [x, y] or {x, y}.");
    return false;
}

bool parseRectValue(const QJsonValue& value, QRectF& out, QString& error) {
    if (value.isArray()) {
        const QJsonArray arr = value.toArray();
        if (arr.size() != 4 || !arr.at(0).isDouble() || !arr.at(1).isDouble() ||
            !arr.at(2).isDouble() || !arr.at(3).isDouble()) {
            error = QStringLiteral("Rectangle arrays must be [x, y, width, height].");
            return false;
        }
        out = QRectF(arr.at(0).toDouble(), arr.at(1).toDouble(),
                     arr.at(2).toDouble(), arr.at(3).toDouble());
        return true;
    }
    if (value.isObject()) {
        const QJsonObject o = value.toObject();
        const QStringList keys = {QStringLiteral("x"), QStringLiteral("y"),
                                  QStringLiteral("width"), QStringLiteral("height")};
        for (const QString& k : keys) {
            if (!o.value(k).isDouble()) {
                error = QStringLiteral("Rectangle objects must have numeric x, y, width, height.");
                return false;
            }
        }
        out = QRectF(o.value(QStringLiteral("x")).toDouble(),
                     o.value(QStringLiteral("y")).toDouble(),
                     o.value(QStringLiteral("width")).toDouble(),
                     o.value(QStringLiteral("height")).toDouble());
        return true;
    }
    error = QStringLiteral("Rectangle must be [x, y, width, height] or {x, y, width, height}.");
    return false;
}

class ArgReader {
public:
    explicit ArgReader(const QJsonObject& args) : m_args(args) {}

    bool ok() const { return m_error.isEmpty(); }
    QString error() const { return m_error; }
    bool has(const QString& key) const {
        return m_args.contains(key) && !m_args.value(key).isNull();
    }
    QJsonValue value(const QString& key) const { return m_args.value(key); }

    void fail(const QString& message) {
        if (m_error.isEmpty()) m_error = message;
    }

    QString string(const QString& key, const QString& def = QString(),
                   bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required string: %1").arg(key));
            return def;
        }
        if (!m_args.value(key).isString()) {
            fail(QStringLiteral("%1 must be a string.").arg(key));
            return def;
        }
        return m_args.value(key).toString();
    }

    int integer(const QString& key, int def = 0, bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required integer: %1").arg(key));
            return def;
        }
        if (!m_args.value(key).isDouble()) {
            fail(QStringLiteral("%1 must be a number.").arg(key));
            return def;
        }
        const double d = m_args.value(key).toDouble();
        if (!std::isfinite(d) || std::floor(d) != d) {
            fail(QStringLiteral("%1 must be an integer.").arg(key));
            return def;
        }
        return int(d);
    }

    double number(const QString& key, double def = 0.0, bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required number: %1").arg(key));
            return def;
        }
        if (!m_args.value(key).isDouble()) {
            fail(QStringLiteral("%1 must be a number.").arg(key));
            return def;
        }
        return m_args.value(key).toDouble();
    }

    bool boolean(const QString& key, bool def = false, bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required boolean: %1").arg(key));
            return def;
        }
        if (!m_args.value(key).isBool()) {
            fail(QStringLiteral("%1 must be a boolean.").arg(key));
            return def;
        }
        return m_args.value(key).toBool();
    }

    QPointF point(const QString& key, bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required point: %1").arg(key));
            return QPointF();
        }
        QPointF p;
        QString err;
        if (!parsePointValue(value(key), p, err)) {
            fail(QStringLiteral("%1: %2").arg(key, err));
            return QPointF();
        }
        return p;
    }

    QRectF rect(const QString& key, bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required rectangle: %1").arg(key));
            return QRectF();
        }
        QRectF r;
        QString err;
        if (!parseRectValue(value(key), r, err)) {
            fail(QStringLiteral("%1: %2").arg(key, err));
            return QRectF();
        }
        return r;
    }

    QColor color(const QString& key, const QColor& def = QColor(), bool required = false) {
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required color: %1").arg(key));
            return def;
        }
        if (!value(key).isString()) {
            fail(QStringLiteral("%1 must be a color string.").arg(key));
            return def;
        }
        QColor c;
        if (!parseColorString(value(key).toString(), c)) {
            fail(QStringLiteral("%1 is not a valid color.").arg(key));
            return def;
        }
        return c;
    }

    QList<int> intList(const QString& key, bool required = false) {
        QList<int> out;
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required integer array: %1").arg(key));
            return out;
        }
        if (!value(key).isArray()) {
            fail(QStringLiteral("%1 must be an array of integers.").arg(key));
            return out;
        }
        const QJsonArray arr = value(key).toArray();
        for (const QJsonValue& v : arr) {
            if (!v.isDouble() || std::floor(v.toDouble()) != v.toDouble()) {
                fail(QStringLiteral("%1 must contain only integers.").arg(key));
                return QList<int>();
            }
            out.append(int(v.toDouble()));
        }
        return out;
    }

    QVector<QPointF> points(const QString& key, bool required = false) {
        QVector<QPointF> out;
        if (!has(key)) {
            if (required) fail(QStringLiteral("Missing required points array: %1").arg(key));
            return out;
        }
        if (!value(key).isArray()) {
            fail(QStringLiteral("%1 must be an array of points.").arg(key));
            return out;
        }
        const QJsonArray arr = value(key).toArray();
        for (const QJsonValue& v : arr) {
            QPointF p;
            QString err;
            if (!parsePointValue(v, p, err)) {
                fail(QStringLiteral("%1: %2").arg(key, err));
                return QVector<QPointF>();
            }
            out.append(p);
        }
        return out;
    }

    QRectF rectFromTopLevelOrKey(const QString& key, bool required = false) {
        if (has(key)) return rect(key, required);
        if (has(QStringLiteral("x")) || has(QStringLiteral("y")) ||
            has(QStringLiteral("width")) || has(QStringLiteral("height"))) {
            const double x = number(QStringLiteral("x"), 0.0, true);
            const double y = number(QStringLiteral("y"), 0.0, true);
            const double w = number(QStringLiteral("width"), 0.0, true);
            const double h = number(QStringLiteral("height"), 0.0, true);
            return QRectF(x, y, w, h);
        }
        if (required) fail(QStringLiteral("Missing rectangle: %1 (or x/y/width/height).").arg(key));
        return QRectF();
    }

    QPointF pointFromTopLevelOrKey(const QString& key, bool required = false) {
        if (has(key)) return point(key, required);
        if (has(QStringLiteral("x")) || has(QStringLiteral("y"))) {
            const double x = number(QStringLiteral("x"), 0.0, true);
            const double y = number(QStringLiteral("y"), 0.0, true);
            return QPointF(x, y);
        }
        if (required) fail(QStringLiteral("Missing point: %1 (or x/y).").arg(key));
        return QPointF();
    }

private:
    QJsonObject m_args;
    QString m_error;
};

bool parseStrokeTool(const QString& text, ToolId& out) {
    const QString s = normalizeEnum(text);
    if (s == QLatin1String("pencil")) out = ToolId::Pencil;
    else if (s == QLatin1String("brush")) out = ToolId::Brush;
    else if (s == QLatin1String("eraser")) out = ToolId::Eraser;
    else return false;
    return true;
}

bool parseBrushStyle(const QString& text, BrushStyle& out) {
    const QString s = normalizeEnum(text);
    if (s == QLatin1String("round")) out = BrushStyle::Round;
    else if (s == QLatin1String("square")) out = BrushStyle::Square;
    else if (s == QLatin1String("spray")) out = BrushStyle::Spray;
    else if (s == QLatin1String("calligraphy")) out = BrushStyle::Calligraphy;
    else return false;
    return true;
}

bool parseShapeStyle(const QString& text, ShapeStyle& out) {
    const QString s = normalizeEnum(text);
    if (s == QLatin1String("outline")) out = ShapeStyle::Outline;
    else if (s == QLatin1String("fill")) out = ShapeStyle::Fill;
    else if (s == QLatin1String("outline_fill") || s == QLatin1String("both")) out = ShapeStyle::OutlineFill;
    else return false;
    return true;
}

bool parseShape(const QString& text, ToolId& out) {
    const QString s = normalizeEnum(text);
    if (s == QLatin1String("line")) out = ToolId::ShapeLine;
    else if (s == QLatin1String("curve")) out = ToolId::ShapeCurve;
    else if (s == QLatin1String("rect") || s == QLatin1String("rectangle")) out = ToolId::ShapeRect;
    else if (s == QLatin1String("rounded") || s == QLatin1String("rounded_rect") ||
             s == QLatin1String("rounded_rectangle")) out = ToolId::ShapeRounded;
    else if (s == QLatin1String("ellipse") || s == QLatin1String("oval")) out = ToolId::ShapeEllipse;
    else if (s == QLatin1String("triangle")) out = ToolId::ShapeTriangle;
    else if (s == QLatin1String("right_triangle") || s == QLatin1String("rtriangle"))
        out = ToolId::ShapeRightTriangle;
    else if (s == QLatin1String("diamond")) out = ToolId::ShapeDiamond;
    else if (s == QLatin1String("pentagon")) out = ToolId::ShapePentagon;
    else if (s == QLatin1String("arrow")) out = ToolId::ShapeArrow;
    else if (s == QLatin1String("pointing_arrow") || s == QLatin1String("pointer_arrow"))
        out = ToolId::ShapePointingArrow;
    else return false;
    return true;
}

bool loadQImageFile(const QString& path, QImage& out, QString& error) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QImage img = reader.read();
    if (img.isNull()) {
        error = QStringLiteral("Could not load image %1: %2").arg(path, reader.errorString());
        return false;
    }
    out = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return true;
}

bool decodeBase64Image(const QString& text, QImage& out, QString& error) {
    QString b64 = text;
    if (b64.startsWith(QLatin1String("data:"))) {
        const int comma = b64.indexOf(QLatin1Char(','));
        if (comma >= 0) b64 = b64.mid(comma + 1);
    }
    const QByteArray raw = QByteArray::fromBase64(b64.toLatin1());
    QImage img;
    if (raw.isEmpty() || !img.loadFromData(raw)) {
        error = QStringLiteral("Could not decode image_base64 as an image.");
        return false;
    }
    out = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return true;
}

QJsonObject prop(const QString& type, const QString& description) {
    QJsonObject o;
    o.insert(QStringLiteral("type"), type);
    o.insert(QStringLiteral("description"), description);
    return o;
}

QJsonObject intProp(const QString& description) { return prop(QStringLiteral("integer"), description); }
QJsonObject numProp(const QString& description) { return prop(QStringLiteral("number"), description); }
QJsonObject strProp(const QString& description) { return prop(QStringLiteral("string"), description); }
QJsonObject boolProp(const QString& description) { return prop(QStringLiteral("boolean"), description); }

QJsonObject colorProp(const QString& description) {
    return strProp(description + QStringLiteral(" (color name, #RRGGBB, or #AARRGGBB)."));
}

QJsonObject enumProp(const QStringList& values, const QString& description) {
    QJsonObject o = strProp(description);
    QJsonArray arr;
    for (const QString& v : values) arr.append(v);
    o.insert(QStringLiteral("enum"), arr);
    return o;
}

QJsonObject pointProp(const QString& description) {
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), QStringLiteral("object"));
    obj.insert(QStringLiteral("description"), description);
    QJsonObject props;
    props.insert(QStringLiteral("x"), numProp(QStringLiteral("X coordinate.")));
    props.insert(QStringLiteral("y"), numProp(QStringLiteral("Y coordinate.")));
    obj.insert(QStringLiteral("properties"), props);
    QJsonArray req;
    req.append(QStringLiteral("x"));
    req.append(QStringLiteral("y"));
    obj.insert(QStringLiteral("required"), req);

    QJsonObject arr;
    arr.insert(QStringLiteral("type"), QStringLiteral("array"));
    arr.insert(QStringLiteral("description"), description);
    arr.insert(QStringLiteral("items"), numProp(QStringLiteral("Coordinate.")));
    arr.insert(QStringLiteral("minItems"), 2);
    arr.insert(QStringLiteral("maxItems"), 2);

    QJsonObject p;
    p.insert(QStringLiteral("description"), description + QStringLiteral(" Accepts {x, y} or [x, y]."));
    QJsonArray any;
    any.append(obj);
    any.append(arr);
    p.insert(QStringLiteral("anyOf"), any);
    return p;
}

QJsonObject rectProp(const QString& description) {
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), QStringLiteral("object"));
    obj.insert(QStringLiteral("description"), description);
    QJsonObject props;
    props.insert(QStringLiteral("x"), numProp(QStringLiteral("Left coordinate.")));
    props.insert(QStringLiteral("y"), numProp(QStringLiteral("Top coordinate.")));
    props.insert(QStringLiteral("width"), numProp(QStringLiteral("Width.")));
    props.insert(QStringLiteral("height"), numProp(QStringLiteral("Height.")));
    obj.insert(QStringLiteral("properties"), props);
    QJsonArray req;
    req.append(QStringLiteral("x"));
    req.append(QStringLiteral("y"));
    req.append(QStringLiteral("width"));
    req.append(QStringLiteral("height"));
    obj.insert(QStringLiteral("required"), req);

    QJsonObject arr;
    arr.insert(QStringLiteral("type"), QStringLiteral("array"));
    arr.insert(QStringLiteral("description"), description);
    arr.insert(QStringLiteral("items"), numProp(QStringLiteral("Coordinate or dimension.")));
    arr.insert(QStringLiteral("minItems"), 4);
    arr.insert(QStringLiteral("maxItems"), 4);

    QJsonObject p;
    p.insert(QStringLiteral("description"), description + QStringLiteral(" Accepts {x, y, width, height} or [x, y, width, height]."));
    QJsonArray any;
    any.append(obj);
    any.append(arr);
    p.insert(QStringLiteral("anyOf"), any);
    return p;
}

QJsonObject intArrayProp(const QString& description) {
    QJsonObject o = prop(QStringLiteral("array"), description);
    QJsonObject items;
    items.insert(QStringLiteral("type"), QStringLiteral("integer"));
    o.insert(QStringLiteral("items"), items);
    return o;
}

QJsonObject pointsProp(const QString& description) {
    QJsonObject o = prop(QStringLiteral("array"), description + QStringLiteral(" Each point is [x, y] or {x, y}."));
    o.insert(QStringLiteral("items"), pointProp(QStringLiteral("Point.")));
    return o;
}

QJsonObject docProps(QJsonObject props) {
    props.insert(QStringLiteral("document"),
                 strProp(QStringLiteral("Open document id. Optional when only one document is open.")));
    return props;
}

QJsonObject opsProp() {
    QJsonObject o = prop(QStringLiteral("array"), QStringLiteral("Operations to run atomically; each is {op, args}."));
    QJsonObject items;
    items.insert(QStringLiteral("type"), QStringLiteral("object"));
    QJsonObject ip;
    ip.insert(QStringLiteral("op"), strProp(QStringLiteral("Operation/tool name.")));
    ip.insert(QStringLiteral("args"), prop(QStringLiteral("object"), QStringLiteral("Operation arguments.")));
    items.insert(QStringLiteral("properties"), ip);
    QJsonArray req;
    req.append(QStringLiteral("op"));
    items.insert(QStringLiteral("required"), req);
    o.insert(QStringLiteral("items"), items);
    return o;
}

QJsonObject toolSchema(QJsonObject props, const QStringList& required) {
    QJsonObject schema;
    schema.insert(QStringLiteral("type"), QStringLiteral("object"));
    schema.insert(QStringLiteral("properties"), props);
    if (!required.isEmpty()) {
        QJsonArray req;
        for (const QString& r : required) req.append(r);
        schema.insert(QStringLiteral("required"), req);
    }
    return schema;
}

QJsonObject makeTool(const QString& name, const QString& description,
                     QJsonObject props, const QStringList& required = {}) {
    QJsonObject o;
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("description"), description);
    o.insert(QStringLiteral("inputSchema"), toolSchema(props, required));
    return o;
}

OperationResult failure(const QString& message) {
    OperationResult r;
    r.ok = false;
    r.error = message;
    return r;
}

OperationResult success(const QJsonObject& data) {
    OperationResult r;
    r.ok = true;
    r.data = data;
    return r;
}

} // namespace

PathPolicy::PathPolicy() {
    addRoot(QDir::currentPath());
}

void PathPolicy::addRoot(const QString& dir) {
    if (dir.isEmpty()) return;
    const QString abs = QFileInfo(dir).absoluteFilePath();
    const QString canonical = QFileInfo(abs).canonicalFilePath();
    const QString normalized = QDir::cleanPath(canonical.isEmpty() ? abs : canonical);
    if (!m_roots.contains(normalized))
        m_roots.append(normalized);
}

bool PathPolicy::allowed(const QString& absolute) const {
    for (const QString& root : m_roots) {
        if (root == QLatin1String("/")) return true;
        if (absolute == root) return true;
        if (absolute.startsWith(root + QLatin1Char('/')))
            return true;
    }
    return false;
}

bool PathPolicy::resolveInput(const QString& path, QString& absolute, QString& error) const {
    if (path.trimmed().isEmpty()) {
        error = QStringLiteral("A file path is required.");
        return false;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        error = QStringLiteral("File does not exist: %1").arg(path);
        return false;
    }
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        error = QStringLiteral("Could not resolve path: %1").arg(path);
        return false;
    }
    if (!allowed(canonical)) {
        error = QStringLiteral("Path is outside the allowed workspace: %1").arg(path);
        return false;
    }
    absolute = canonical;
    return true;
}

bool PathPolicy::resolveOutput(const QString& path, QString& absolute, QString& error) const {
    if (path.trimmed().isEmpty()) {
        error = QStringLiteral("A file path is required.");
        return false;
    }
    const QFileInfo info(path);
    const QString absolutePath = info.absoluteFilePath();
    QString candidate;
    if (info.exists()) {
        candidate = info.canonicalFilePath();
    } else {
        const QFileInfo parentInfo(info.absolutePath());
        if (!parentInfo.exists() || !parentInfo.isDir()) {
            error = QStringLiteral("Output directory does not exist: %1").arg(info.absolutePath());
            return false;
        }
        const QString parentCanon = parentInfo.canonicalFilePath();
        candidate = QDir(parentCanon).filePath(info.fileName());
    }
    if (candidate.isEmpty()) {
        error = QStringLiteral("Could not resolve output path: %1").arg(path);
        return false;
    }
    if (!allowed(candidate)) {
        error = QStringLiteral("Output path is outside the allowed workspace: %1").arg(path);
        return false;
    }
    absolute = candidate;
    return true;
}

DocumentStore::DocumentStore(PathPolicy policy) : m_policy(std::move(policy)) {}

QString DocumentStore::nextId() {
    return QStringLiteral("doc-%1").arg(m_nextId++);
}

EditorDocument* DocumentStore::newDocument(const QSize& size, const QColor& background,
                                           QString& error) {
    auto doc = std::make_unique<EditorDocument>();
    const QString id = nextId();
    doc->setId(id);
    if (!doc->createNew(size, background, error))
        return nullptr;
    m_docs.push_back(std::move(doc));
    return m_docs.back().get();
}

EditorDocument* DocumentStore::openDocument(const QString& path, bool hideBackground,
                                            QString& error) {
    QString absolute;
    if (!m_policy.resolveInput(path, absolute, error))
        return nullptr;
    auto doc = std::make_unique<EditorDocument>();
    const QString id = nextId();
    doc->setId(id);
    if (!doc->openFile(absolute, hideBackground, error))
        return nullptr;
    m_docs.push_back(std::move(doc));
    return m_docs.back().get();
}

EditorDocument* DocumentStore::findById(const QString& id) const {
    for (const auto& doc : m_docs)
        if (doc->id() == id) return doc.get();
    return nullptr;
}

EditorDocument* DocumentStore::resolve(const QString& id, QString& error) {
    if (id.isEmpty()) {
        if (m_docs.size() == 1) return m_docs.front().get();
        if (m_docs.empty()) {
            error = QStringLiteral("No document is open.");
            return nullptr;
        }
        error = QStringLiteral("Multiple documents are open; specify document.");
        return nullptr;
    }
    EditorDocument* doc = findById(id);
    if (!doc) error = QStringLiteral("Document not found: %1").arg(id);
    return doc;
}

const EditorDocument* DocumentStore::resolveConst(const QString& id, QString& error) const {
    if (id.isEmpty()) {
        if (m_docs.size() == 1) return m_docs.front().get();
        if (m_docs.empty()) {
            error = QStringLiteral("No document is open.");
            return nullptr;
        }
        error = QStringLiteral("Multiple documents are open; specify document.");
        return nullptr;
    }
    for (const auto& doc : m_docs)
        if (doc->id() == id) return doc.get();
    error = QStringLiteral("Document not found: %1").arg(id);
    return nullptr;
}

bool DocumentStore::close(const QString& id, QString& error) {
    EditorDocument* doc = resolve(id, error);
    if (!doc) return false;
    for (size_t i = 0; i < m_docs.size(); ++i) {
        if (m_docs.at(i).get() == doc) {
            m_docs.erase(m_docs.begin() + std::ptrdiff_t(i));
            return true;
        }
    }
    error = QStringLiteral("Document not found: %1").arg(id);
    return false;
}

QList<EditorDocument*> DocumentStore::documents() const {
    QList<EditorDocument*> out;
    for (const auto& doc : m_docs) out.append(doc.get());
    return out;
}

QJsonArray DocumentStore::listState() const {
    QJsonArray arr;
    for (const auto& doc : m_docs) {
        QJsonObject o;
        o.insert(QStringLiteral("document"), doc->id());
        o.insert(QStringLiteral("path"), doc->path().isEmpty() ? QJsonValue() : QJsonValue(doc->path()));
        o.insert(QStringLiteral("width"), doc->stack().size().width());
        o.insert(QStringLiteral("height"), doc->stack().size().height());
        o.insert(QStringLiteral("dirty"), doc->isDirty());
        o.insert(QStringLiteral("active_layer"), doc->stack().activeIndex());
        o.insert(QStringLiteral("layer_count"), doc->stack().count());
        arr.append(o);
    }
    return arr;
}

QImage AgentApi::decodeImage(const QJsonObject& args, const PathPolicy& policy,
                             QString& error, bool* provided) {
    if (provided) *provided = false;
    QString path;
    QString b64;
    if (args.value(QStringLiteral("image_path")).isString())
        path = args.value(QStringLiteral("image_path")).toString();
    if (args.value(QStringLiteral("image_base64")).isString())
        b64 = args.value(QStringLiteral("image_base64")).toString();
    if (path.isEmpty() && b64.isEmpty() && args.value(QStringLiteral("image")).isString()) {
        const QString image = args.value(QStringLiteral("image")).toString();
        if (image.startsWith(QLatin1String("data:")))
            b64 = image;
        else
            path = image;
    }
    if (path.isEmpty() && b64.isEmpty()) return QImage();
    if (provided) *provided = true;
    QImage out;
    if (!path.isEmpty()) {
        QString absolute;
        if (!policy.resolveInput(path, absolute, error))
            return QImage();
        if (!loadQImageFile(absolute, out, error))
            return QImage();
        return out;
    }
    if (!decodeBase64Image(b64, out, error))
        return QImage();
    return out;
}

AgentApi::AgentApi(PathPolicy policy) : m_store(std::move(policy)) {}

QJsonArray AgentApi::toolsList() const {
    QJsonArray tools;

    tools.append(makeTool(QStringLiteral("new_document"),
        QStringLiteral("Create a new blank layered document in memory."),
        docProps({
            {QStringLiteral("width"), intProp(QStringLiteral("Canvas width in pixels."))},
            {QStringLiteral("height"), intProp(QStringLiteral("Canvas height in pixels."))},
            {QStringLiteral("background"), colorProp(QStringLiteral("Background color (default #ffffff)."))},
            {QStringLiteral("transparent"), boolProp(QStringLiteral("Hide the background layer so the canvas starts transparent."))}
        }),
        {QStringLiteral("width"), QStringLiteral("height")}));

    tools.append(makeTool(QStringLiteral("open_document"),
        QStringLiteral("Open an image or .wpa project from the allowed workspace into memory."),
        {{QStringLiteral("path"), strProp(QStringLiteral("File path to open."))},
         {QStringLiteral("hide_background"), boolProp(QStringLiteral("Hide the white backdrop for transparent images."))}},
        {QStringLiteral("path")}));

    tools.append(makeTool(QStringLiteral("close_document"),
        QStringLiteral("Close an open document and discard its undo history."),
        {{QStringLiteral("document"), strProp(QStringLiteral("Document id (optional when one document is open)."))}},
        {}));

    tools.append(makeTool(QStringLiteral("list_documents"),
        QStringLiteral("List open documents and their basic state."), {}, {}));

    tools.append(makeTool(QStringLiteral("get_state"),
        QStringLiteral("Return full document state: size, layers, selection, colors, undo/redo, clipboard."),
        {{QStringLiteral("document"), strProp(QStringLiteral("Document id."))}}, {}));

    tools.append(makeTool(QStringLiteral("save_document"),
        QStringLiteral("Save the document as a .wpa project or image, writing only inside the workspace."),
        docProps({{QStringLiteral("path"), strProp(QStringLiteral("Destination path; defaults to the current document path."))},
                  {QStringLiteral("overwrite"), boolProp(QStringLiteral("Allow replacing an existing file."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("export_image"),
        QStringLiteral("Export a flattened PNG, JPEG, BMP, or GIF image."),
        docProps({{QStringLiteral("path"), strProp(QStringLiteral("Destination image path."))},
                  {QStringLiteral("overwrite"), boolProp(QStringLiteral("Allow replacing an existing file."))}}),
        {QStringLiteral("path")}));

    tools.append(makeTool(QStringLiteral("render_preview"),
        QStringLiteral("Render a PNG preview of the document or one layer and return it as MCP image content."),
        docProps({{QStringLiteral("width"), intProp(QStringLiteral("Maximum preview width."))},
                  {QStringLiteral("height"), intProp(QStringLiteral("Maximum preview height."))},
                  {QStringLiteral("layer"), intProp(QStringLiteral("Layer index to render instead of the composite."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("undo"),
        QStringLiteral("Undo one or more edit steps."),
        docProps({{QStringLiteral("steps"), intProp(QStringLiteral("Number of steps to undo (default 1)."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("redo"),
        QStringLiteral("Redo one or more edit steps."),
        docProps({{QStringLiteral("steps"), intProp(QStringLiteral("Number of steps to redo (default 1)."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("batch"),
        QStringLiteral("Run multiple edit operations atomically. All changes become one undo entry; any failure rolls everything back."),
        docProps({{QStringLiteral("operations"), opsProp()},
                  {QStringLiteral("label"), strProp(QStringLiteral("Undo label for the batch."))}}),
        {QStringLiteral("operations")}));

    tools.append(makeTool(QStringLiteral("add_layer"),
        QStringLiteral("Add a paint layer at an index or above the active layer."),
        docProps({{QStringLiteral("name"), strProp(QStringLiteral("Layer name."))},
                  {QStringLiteral("index"), intProp(QStringLiteral("Insertion index (0 = topmost); optional."))},
                  {QStringLiteral("image_path"), strProp(QStringLiteral("Optional image file for the layer."))},
                  {QStringLiteral("image_base64"), strProp(QStringLiteral("Optional base64-encoded image for the layer."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("add_folder"),
        QStringLiteral("Add an empty layer folder."),
        docProps({{QStringLiteral("name"), strProp(QStringLiteral("Folder name."))},
                  {QStringLiteral("index"), intProp(QStringLiteral("Insertion index; optional."))},
                  {QStringLiteral("folded"), boolProp(QStringLiteral("Start folded (default false)."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("remove_layers"),
        QStringLiteral("Remove selected layers or folders (with their contents) as one undoable edit."),
        docProps({{QStringLiteral("indices"), intArrayProp(QStringLiteral("Layer indices to remove."))}}),
        {QStringLiteral("indices")}));

    tools.append(makeTool(QStringLiteral("duplicate_layer"),
        QStringLiteral("Duplicate a layer or folder above itself."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Layer index; defaults to the active layer."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("copy_layers"),
        QStringLiteral("Copy layer pixels to the layer clipboard, optionally cutting them."),
        docProps({{QStringLiteral("indices"), intArrayProp(QStringLiteral("Layer indices to copy."))},
                  {QStringLiteral("cut"), boolProp(QStringLiteral("Remove the layers after copying."))}}),
        {QStringLiteral("indices")}));

    tools.append(makeTool(QStringLiteral("paste_layers"),
        QStringLiteral("Paste copied layers above or below a layer."),
        docProps({{QStringLiteral("above"), boolProp(QStringLiteral("Paste above the anchor (default true)."))},
                  {QStringLiteral("anchor"), intProp(QStringLiteral("Anchor layer index; defaults to active layer."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("rename_layer"),
        QStringLiteral("Rename a layer or folder."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Layer index; defaults to active."))},
                  {QStringLiteral("name"), strProp(QStringLiteral("New name."))}}),
        {QStringLiteral("name")}));

    tools.append(makeTool(QStringLiteral("set_layer_visibility"),
        QStringLiteral("Show or hide a layer/folder. Hiding a folder hides its descendants visually without changing their own visible flags."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Layer index; defaults to active."))},
                  {QStringLiteral("visible"), boolProp(QStringLiteral("Visibility state."))}}),
        {QStringLiteral("visible")}));

    tools.append(makeTool(QStringLiteral("set_layer_folded"),
        QStringLiteral("Fold or unfold a folder."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Folder index."))},
                  {QStringLiteral("folded"), boolProp(QStringLiteral("Folded state."))}}),
        {QStringLiteral("index"), QStringLiteral("folded")}));

    tools.append(makeTool(QStringLiteral("set_active_layer"),
        QStringLiteral("Select the active layer for subsequent operations."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Layer index."))}}),
        {QStringLiteral("index")}));

    tools.append(makeTool(QStringLiteral("move_layer"),
        QStringLiteral("Move a layer or folder span before a destination index or into a folder."),
        docProps({{QStringLiteral("from"), intProp(QStringLiteral("Source index."))},
                  {QStringLiteral("to"), intProp(QStringLiteral("Destination index in the pre-move list."))},
                  {QStringLiteral("count"), intProp(QStringLiteral("Number of entries to move; defaults to the folder span/1."))},
                  {QStringLiteral("into_folder"), boolProp(QStringLiteral("Insert at the top of the folder at `to`."))}}),
        {QStringLiteral("from"), QStringLiteral("to")}));

    tools.append(makeTool(QStringLiteral("group_layers"),
        QStringLiteral("Wrap a contiguous layer selection in a folder."),
        docProps({{QStringLiteral("indices"), intArrayProp(QStringLiteral("Layer indices to group."))},
                  {QStringLiteral("folded"), boolProp(QStringLiteral("Start folded (default false)."))}}),
        {QStringLiteral("indices")}));

    tools.append(makeTool(QStringLiteral("ungroup_layer"),
        QStringLiteral("Remove a folder header and promote its children."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Folder index."))}}),
        {QStringLiteral("index")}));

    tools.append(makeTool(QStringLiteral("merge_down"),
        QStringLiteral("Merge a layer or folder down into the entry below it."),
        docProps({{QStringLiteral("index"), intProp(QStringLiteral("Layer index; defaults to active."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("merge_layers"),
        QStringLiteral("Merge a contiguous selection of layers into one."),
        docProps({{QStringLiteral("indices"), intArrayProp(QStringLiteral("Layer indices to merge."))}}),
        {QStringLiteral("indices")}));

    tools.append(makeTool(QStringLiteral("set_background_color"),
        QStringLiteral("Set the document background color."),
        docProps({{QStringLiteral("color"), colorProp(QStringLiteral("New background color."))}}),
        {QStringLiteral("color")}));

    tools.append(makeTool(QStringLiteral("set_colors"),
        QStringLiteral("Set the active primary and/or secondary working colors."),
        docProps({{QStringLiteral("primary"), colorProp(QStringLiteral("Primary color."))},
                  {QStringLiteral("secondary"), colorProp(QStringLiteral("Secondary color."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("set_brush"),
        QStringLiteral("Set default brush size, brush style, and/or shape style."),
        docProps({{QStringLiteral("size"), intProp(QStringLiteral("Brush size 1-1000."))},
                  {QStringLiteral("style"), enumProp({QStringLiteral("round"), QStringLiteral("square"), QStringLiteral("spray"), QStringLiteral("calligraphy")}, QStringLiteral("Brush style."))},
                  {QStringLiteral("shape_style"), enumProp({QStringLiteral("outline"), QStringLiteral("fill"), QStringLiteral("outline_fill")}, QStringLiteral("Shape fill style."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("draw_stroke"),
        QStringLiteral("Draw a freehand stroke of pencil, brush, or eraser on a layer."),
        docProps({{QStringLiteral("points"), pointsProp(QStringLiteral("Stroke points in image pixels."))},
                  {QStringLiteral("tool"), enumProp({QStringLiteral("pencil"), QStringLiteral("brush"), QStringLiteral("eraser")}, QStringLiteral("Stroke tool (default brush)."))},
                  {QStringLiteral("size"), intProp(QStringLiteral("Brush width in pixels."))},
                  {QStringLiteral("brush_style"), enumProp({QStringLiteral("round"), QStringLiteral("square"), QStringLiteral("spray"), QStringLiteral("calligraphy")}, QStringLiteral("Brush style."))},
                  {QStringLiteral("color"), colorProp(QStringLiteral("Stroke color; defaults to primary."))},
                  {QStringLiteral("layer"), intProp(QStringLiteral("Target layer; defaults to active."))}}),
        {QStringLiteral("points")}));

    tools.append(makeTool(QStringLiteral("fill"),
        QStringLiteral("Flood-fill a connected region on the active layer."),
        docProps({{QStringLiteral("point"), pointProp(QStringLiteral("Seed point."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("Seed X (alternative to point)."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Seed Y (alternative to point)."))},
                  {QStringLiteral("color"), colorProp(QStringLiteral("Fill color; defaults to primary."))},
                  {QStringLiteral("tolerance"), intProp(QStringLiteral("Color tolerance 0-255 (default 32)."))},
                  {QStringLiteral("layer"), intProp(QStringLiteral("Target layer; defaults to active."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("draw_shape"),
        QStringLiteral("Draw a line, curve, rectangle, ellipse, triangle, diamond, pentagon, or arrow. Use rect (object or [x,y,w,h]) or from/to points."),
        docProps({{QStringLiteral("shape"), enumProp({QStringLiteral("line"), QStringLiteral("curve"), QStringLiteral("rectangle"), QStringLiteral("rounded_rectangle"), QStringLiteral("ellipse"), QStringLiteral("triangle"), QStringLiteral("right_triangle"), QStringLiteral("diamond"), QStringLiteral("pentagon"), QStringLiteral("arrow"), QStringLiteral("pointing_arrow")}, QStringLiteral("Shape kind."))},
                  {QStringLiteral("rect"), rectProp(QStringLiteral("Bounding rectangle."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("Alternative to rect: left coordinate."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Alternative to rect: top coordinate."))},
                  {QStringLiteral("width"), numProp(QStringLiteral("Alternative to rect: width."))},
                  {QStringLiteral("height"), numProp(QStringLiteral("Alternative to rect: height."))},
                  {QStringLiteral("from"), pointProp(QStringLiteral("Start point for line/curve/arrow."))},
                  {QStringLiteral("to"), pointProp(QStringLiteral("End point for line/curve/arrow."))},
                  {QStringLiteral("bend1"), pointProp(QStringLiteral("First curve anchor."))},
                  {QStringLiteral("bend2"), pointProp(QStringLiteral("Second curve anchor."))},
                  {QStringLiteral("style"), enumProp({QStringLiteral("outline"), QStringLiteral("fill"), QStringLiteral("outline_fill")}, QStringLiteral("Fill style."))},
                  {QStringLiteral("pen_width"), numProp(QStringLiteral("Outline width."))},
                  {QStringLiteral("pen_color"), colorProp(QStringLiteral("Outline color; defaults to primary."))},
                  {QStringLiteral("fill_color"), colorProp(QStringLiteral("Fill color; defaults to secondary."))},
                  {QStringLiteral("layer"), intProp(QStringLiteral("Target layer; defaults to active."))}}),
        {QStringLiteral("shape")}));

    tools.append(makeTool(QStringLiteral("draw_text"),
        QStringLiteral("Render text into a rectangle on a layer. Provide rect as {x,y,width,height}, [x,y,width,height], or x/y/width/height."),
        docProps({{QStringLiteral("rect"), rectProp(QStringLiteral("Text box."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("Alternative to rect: left coordinate."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Alternative to rect: top coordinate."))},
                  {QStringLiteral("width"), numProp(QStringLiteral("Alternative to rect: width."))},
                  {QStringLiteral("height"), numProp(QStringLiteral("Alternative to rect: height."))},
                  {QStringLiteral("text"), strProp(QStringLiteral("Text or HTML content."))},
                  {QStringLiteral("font_family"), strProp(QStringLiteral("Font family."))},
                  {QStringLiteral("font_size"), intProp(QStringLiteral("Font point size."))},
                  {QStringLiteral("bold"), boolProp(QStringLiteral("Bold."))},
                  {QStringLiteral("italic"), boolProp(QStringLiteral("Italic."))},
                  {QStringLiteral("underline"), boolProp(QStringLiteral("Underline."))},
                  {QStringLiteral("color"), colorProp(QStringLiteral("Text color; defaults to primary."))},
                  {QStringLiteral("html"), boolProp(QStringLiteral("Treat text as HTML."))},
                  {QStringLiteral("align"), enumProp({QStringLiteral("left"), QStringLiteral("center"), QStringLiteral("right")}, QStringLiteral("Horizontal alignment."))},
                  {QStringLiteral("layer"), intProp(QStringLiteral("Target layer; defaults to active."))}}),
        {QStringLiteral("text")}));

    tools.append(makeTool(QStringLiteral("pick_color"),
        QStringLiteral("Sample the visible composite color at a pixel (over white for transparency)."),
        docProps({{QStringLiteral("point"), pointProp(QStringLiteral("Pixel to sample."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("X (alternative to point)."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Y (alternative to point)."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("set_selection"),
        QStringLiteral("Set the active selection. Use rect/x/y/width/height for a rectangle, or points (3+ vertices, e.g. freeform/lasso or magnetic/polygon selection) for a polygon. Coordinates may lie outside the canvas; the polygon is clipped to it."),
        docProps({{QStringLiteral("rect"), rectProp(QStringLiteral("Selection rectangle."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("X (or rect)."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Y (or rect)."))},
                  {QStringLiteral("width"), numProp(QStringLiteral("Width (or rect)."))},
                  {QStringLiteral("height"), numProp(QStringLiteral("Height (or rect)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Polygon vertices in image coordinates (3 or more). Connects each point to the next and closes the shape."))},
                  {QStringLiteral("mode"), enumProp({QStringLiteral("rectangle"), QStringLiteral("rectangular"), QStringLiteral("freeform"), QStringLiteral("lasso"), QStringLiteral("magnetic"), QStringLiteral("polygon")}, QStringLiteral("Optional selection mode label; points implies a polygon."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("clear_selection"),
        QStringLiteral("Clear the active selection."),
        docProps({}), {}));

    tools.append(makeTool(QStringLiteral("select_all"),
        QStringLiteral("Select the whole canvas."),
        docProps({}), {}));

    tools.append(makeTool(QStringLiteral("copy_selection"),
        QStringLiteral("Copy the selection's visible pixels and return them as PNG image content (transparent outside a polygon selection)."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))}}), {}));

    tools.append(makeTool(QStringLiteral("cut_selection"),
        QStringLiteral("Copy the selection and erase it from the active layer."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))}}), {}));

    tools.append(makeTool(QStringLiteral("delete_selection"),
        QStringLiteral("Erase the selected region on the active layer."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))}}), {}));

    tools.append(makeTool(QStringLiteral("fill_selection"),
        QStringLiteral("Fill the active selection (rectangle or polygon) on the active layer."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))},
                  {QStringLiteral("color"), colorProp(QStringLiteral("Fill color; defaults to primary."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("move_selection"),
        QStringLiteral("Move the selected pixels on the active layer and update the selection."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))},
                  {QStringLiteral("dx"), numProp(QStringLiteral("Horizontal offset."))},
                  {QStringLiteral("dy"), numProp(QStringLiteral("Vertical offset."))}}),
        {QStringLiteral("dx"), QStringLiteral("dy")}));

    tools.append(makeTool(QStringLiteral("transform_selection"),
        QStringLiteral("Resize, rotate, flip, and/or invert the selected pixels."),
        docProps({{QStringLiteral("selection"), rectProp(QStringLiteral("Optional selection rectangle override (useful in one-shot CLI)."))},
                  {QStringLiteral("points"), pointsProp(QStringLiteral("Optional selection polygon override (3+ points)."))},
                  {QStringLiteral("width"), intProp(QStringLiteral("Target width; requires height."))},
                  {QStringLiteral("height"), intProp(QStringLiteral("Target height; requires width."))},
                  {QStringLiteral("rotate"), numProp(QStringLiteral("Rotation degrees."))},
                  {QStringLiteral("flip"), enumProp({QStringLiteral("horizontal"), QStringLiteral("vertical")}, QStringLiteral("Flip axis."))},
                  {QStringLiteral("invert"), boolProp(QStringLiteral("Invert RGB channels."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("paste_image"),
        QStringLiteral("Paste or place an external image onto the active layer or as a new layer."),
        docProps({{QStringLiteral("image_path"), strProp(QStringLiteral("Image file path."))},
                  {QStringLiteral("image_base64"), strProp(QStringLiteral("Base64 image data (PNG/JPEG/etc)."))},
                  {QStringLiteral("image"), strProp(QStringLiteral("Image path or data URL."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("Left position."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Top position."))},
                  {QStringLiteral("new_layer"), boolProp(QStringLiteral("Place on a new layer."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("paste_clipboard"),
        QStringLiteral("Paste the document's image clipboard onto the active layer or as a new layer."),
        docProps({{QStringLiteral("x"), numProp(QStringLiteral("Left position."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Top position."))},
                  {QStringLiteral("new_layer"), boolProp(QStringLiteral("Place on a new layer."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("crop"),
        QStringLiteral("Crop the canvas to a rectangle, or to the active selection when omitted."),
        docProps({{QStringLiteral("rect"), rectProp(QStringLiteral("Crop rectangle."))},
                  {QStringLiteral("x"), numProp(QStringLiteral("X."))},
                  {QStringLiteral("y"), numProp(QStringLiteral("Y."))},
                  {QStringLiteral("width"), numProp(QStringLiteral("Width."))},
                  {QStringLiteral("height"), numProp(QStringLiteral("Height."))}}),
        {}));

    tools.append(makeTool(QStringLiteral("resize_canvas"),
        QStringLiteral("Resize the canvas, optionally shifting existing art by offset_x/offset_y."),
        docProps({{QStringLiteral("width"), intProp(QStringLiteral("New width."))},
                  {QStringLiteral("height"), intProp(QStringLiteral("New height."))},
                  {QStringLiteral("offset_x"), intProp(QStringLiteral("Canvas left offset."))},
                  {QStringLiteral("offset_y"), intProp(QStringLiteral("Canvas top offset."))}}),
        {QStringLiteral("width"), QStringLiteral("height")}));

    tools.append(makeTool(QStringLiteral("rotate_canvas"),
        QStringLiteral("Rotate every layer of the document."),
        docProps({{QStringLiteral("degrees"), numProp(QStringLiteral("Clockwise degrees."))}}),
        {QStringLiteral("degrees")}));

    tools.append(makeTool(QStringLiteral("flip_canvas"),
        QStringLiteral("Flip the whole document horizontally or vertically."),
        docProps({{QStringLiteral("orientation"), enumProp({QStringLiteral("horizontal"), QStringLiteral("vertical")}, QStringLiteral("Flip axis."))}}),
        {QStringLiteral("orientation")}));

    tools.append(makeTool(QStringLiteral("invert_canvas"),
        QStringLiteral("Invert all layer colors and the background color."),
        docProps({}), {}));

    return tools;
}

QStringList AgentApi::operationNames() {
    QStringList names;
    const QJsonArray tools = AgentApi(PathPolicy()).toolsList();
    for (const QJsonValue& v : tools)
        names.append(v.toObject().value(QStringLiteral("name")).toString());
    return names;
}

bool AgentApi::isDocumentOp(const QString& operation) const {
    static const QSet<QString> ops = {
        QStringLiteral("add_layer"), QStringLiteral("add_folder"),
        QStringLiteral("remove_layers"), QStringLiteral("duplicate_layer"),
        QStringLiteral("copy_layers"), QStringLiteral("paste_layers"),
        QStringLiteral("rename_layer"), QStringLiteral("set_layer_visibility"),
        QStringLiteral("set_layer_folded"), QStringLiteral("set_active_layer"),
        QStringLiteral("move_layer"), QStringLiteral("group_layers"),
        QStringLiteral("ungroup_layer"), QStringLiteral("merge_down"),
        QStringLiteral("merge_layers"), QStringLiteral("set_background_color"),
        QStringLiteral("set_colors"), QStringLiteral("set_brush"),
        QStringLiteral("draw_stroke"), QStringLiteral("fill"),
        QStringLiteral("draw_shape"), QStringLiteral("draw_text"),
        QStringLiteral("pick_color"), QStringLiteral("set_selection"),
        QStringLiteral("clear_selection"), QStringLiteral("select_all"),
        QStringLiteral("copy_selection"), QStringLiteral("cut_selection"),
        QStringLiteral("delete_selection"), QStringLiteral("fill_selection"),
        QStringLiteral("move_selection"), QStringLiteral("transform_selection"),
        QStringLiteral("paste_image"), QStringLiteral("paste_clipboard"), QStringLiteral("crop"),
        QStringLiteral("resize_canvas"), QStringLiteral("rotate_canvas"),
        QStringLiteral("flip_canvas"), QStringLiteral("invert_canvas")
    };
    return ops.contains(operation);
}

OperationResult AgentApi::execute(const QString& operation, const QJsonObject& args) {
    ArgReader r(args);
    if (operation == QLatin1String("new_document")) {
        const int width = r.integer(QStringLiteral("width"), 0, true);
        const int height = r.integer(QStringLiteral("height"), 0, true);
        const QColor background = r.color(QStringLiteral("background"), QColor(Qt::white));
        const bool transparent = r.boolean(QStringLiteral("transparent"), false);
        if (!r.ok()) return failure(r.error());
        QString error;
        EditorDocument* doc = m_store.newDocument(QSize(width, height), background, error);
        if (!doc) return failure(error);
        if (transparent) {
            const int bg = doc->stack().backgroundIndex();
            if (bg >= 0) doc->stack().setLayerVisible(bg, false);
        }
        return success(doc->state());
    }
    if (operation == QLatin1String("open_document")) {
        const QString path = r.string(QStringLiteral("path"), QString(), true);
        const bool hide = r.boolean(QStringLiteral("hide_background"), false);
        if (!r.ok()) return failure(r.error());
        QString error;
        EditorDocument* doc = m_store.openDocument(path, hide, error);
        if (!doc) return failure(error);
        return success(doc->state());
    }
    if (operation == QLatin1String("close_document")) {
        const QString id = r.string(QStringLiteral("document"));
        if (!r.ok()) return failure(r.error());
        QString error;
        EditorDocument* doc = m_store.resolve(id, error);
        if (!doc) return failure(error);
        const QString closed = doc->id();
        if (!m_store.close(closed, error)) return failure(error);
        QJsonObject data;
        data.insert(QStringLiteral("closed"), closed);
        return success(data);
    }
    if (operation == QLatin1String("list_documents")) {
        QJsonObject data;
        data.insert(QStringLiteral("documents"), m_store.listState());
        return success(data);
    }

    if (operation == QLatin1String("get_state") ||
        operation == QLatin1String("save_document") ||
        operation == QLatin1String("export_image") ||
        operation == QLatin1String("render_preview") ||
        operation == QLatin1String("undo") ||
        operation == QLatin1String("redo") ||
        operation == QLatin1String("batch")) {
        const QString id = r.string(QStringLiteral("document"));
        if (!r.ok()) return failure(r.error());
        QString error;
        EditorDocument* doc = m_store.resolve(id, error);
        if (!doc) return failure(error);

        if (operation == QLatin1String("get_state"))
            return success(doc->state());

        if (operation == QLatin1String("save_document")) {
            QString path = r.string(QStringLiteral("path"));
            const bool overwrite = r.boolean(QStringLiteral("overwrite"), false);
            if (!r.ok()) return failure(r.error());
            bool explicitPath = !path.isEmpty();
            if (!explicitPath) {
                path = doc->path();
                if (path.isEmpty()) return failure(QStringLiteral("path is required for a new document."));
            } else {
                QString absolute;
                if (!m_store.policy().resolveOutput(path, absolute, error))
                    return failure(error);
                path = absolute;
            }
            if (!doc->saveAs(path, explicitPath ? overwrite : true, error))
                return failure(error);
            return success(doc->state());
        }

        if (operation == QLatin1String("export_image")) {
            const QString pathArg = r.string(QStringLiteral("path"), QString(), true);
            const bool overwrite = r.boolean(QStringLiteral("overwrite"), false);
            if (!r.ok()) return failure(r.error());
            QString absolute;
            if (!m_store.policy().resolveOutput(pathArg, absolute, error))
                return failure(error);
            if (!doc->exportImage(absolute, overwrite, error))
                return failure(error);
            QJsonObject data;
            data.insert(QStringLiteral("document"), doc->id());
            data.insert(QStringLiteral("path"), absolute);
            return success(data);
        }

        if (operation == QLatin1String("render_preview")) {
            const int width = r.integer(QStringLiteral("width"), 0);
            const int height = r.integer(QStringLiteral("height"), 0);
            const int layer = r.integer(QStringLiteral("layer"), -1);
            if (!r.ok()) return failure(r.error());
            const QImage img = doc->renderPreview(width, height, layer);
            if (img.isNull()) return failure(QStringLiteral("Could not render preview."));
            OperationResult out;
            out.ok = true;
            out.image = img;
            QJsonObject data;
            data.insert(QStringLiteral("document"), doc->id());
            data.insert(QStringLiteral("width"), img.width());
            data.insert(QStringLiteral("height"), img.height());
            data.insert(QStringLiteral("mime_type"), QStringLiteral("image/png"));
            out.data = data;
            return out;
        }

        if (operation == QLatin1String("undo") || operation == QLatin1String("redo")) {
            const int steps = r.integer(QStringLiteral("steps"), 1);
            if (!r.ok()) return failure(r.error());
            const bool ok = operation == QLatin1String("undo")
                                ? doc->undo(steps, error)
                                : doc->redo(steps, error);
            if (!ok) return failure(error);
            return success(doc->state());
        }

        if (operation == QLatin1String("batch")) {
            if (!args.value(QStringLiteral("operations")).isArray())
                return failure(QStringLiteral("operations must be an array."));
            const QJsonArray ops = args.value(QStringLiteral("operations")).toArray();
            if (ops.isEmpty()) return failure(QStringLiteral("operations must not be empty."));
            const QString label = r.string(QStringLiteral("label"), QStringLiteral("Batch edit"));
            if (!r.ok()) return failure(r.error());
            if (!doc->beginBatch(error)) return failure(error);
            for (int i = 0; i < ops.size(); ++i) {
                if (!ops.at(i).isObject()) {
                    doc->rollbackBatch();
                    return failure(QStringLiteral("Operation %1 must be an object.").arg(i + 1));
                }
                const QJsonObject entry = ops.at(i).toObject();
                const QString op = entry.value(QStringLiteral("op")).toString();
                const QJsonObject opArgs = entry.value(QStringLiteral("args")).toObject();
                if (op.isEmpty()) {
                    doc->rollbackBatch();
                    return failure(QStringLiteral("Operation %1 has no op.").arg(i + 1));
                }
                if (!isDocumentOp(op)) {
                    doc->rollbackBatch();
                    return failure(QStringLiteral("Operation %1 (%2) is not allowed inside a batch.")
                                       .arg(i + 1).arg(op));
                }
                OperationResult res = executeDocumentOp(doc, op, opArgs);
                if (!res.ok) {
                    const QString why = res.error;
                    doc->rollbackBatch();
                    return failure(QStringLiteral("Operation %1 (%2): %3")
                                       .arg(i + 1).arg(op, why));
                }
            }
            if (!doc->commitBatch(label, error)) {
                doc->rollbackBatch();
                return failure(error);
            }
            return success(doc->state());
        }
    }

    if (isDocumentOp(operation)) {
        const QString id = r.string(QStringLiteral("document"));
        if (!r.ok()) return failure(r.error());
        QString error;
        EditorDocument* doc = m_store.resolve(id, error);
        if (!doc) return failure(error);
        return executeDocumentOp(doc, operation, args);
    }
    return failure(QStringLiteral("Unknown operation: %1").arg(operation));
}

OperationResult AgentApi::executeDocumentOp(EditorDocument* doc, const QString& operation,
                                            const QJsonObject& args) {
    ArgReader r(args);
    auto stateResult = [&]() { return success(doc->state()); };
    QString error;
    auto applySelectionArg = [&]() -> bool {
        if (args.contains(QStringLiteral("points")) &&
            !args.value(QStringLiteral("points")).isNull()) {
            const QVector<QPointF> points = r.points(QStringLiteral("points"), true);
            if (!r.ok()) return false;
            if (points.size() < 3) {
                r.fail(QStringLiteral("points must contain at least 3 vertices."));
                return false;
            }
            doc->setSelectionPolygon(points);
            return true;
        }
        QString key;
        if (args.contains(QStringLiteral("selection"))) key = QStringLiteral("selection");
        else if (args.contains(QStringLiteral("rect")) &&
                 operation != QLatin1String("crop") &&
                 operation != QLatin1String("draw_text"))
            key = QStringLiteral("rect");
        if (key.isEmpty()) return true;
        const QRectF selection = r.rect(key, true);
        if (!r.ok()) return false;
        doc->setSelection(selection);
        return true;
    };

    if (operation == QLatin1String("set_colors")) {
        const QColor p = r.color(QStringLiteral("primary"), doc->primary());
        const QColor s = r.color(QStringLiteral("secondary"), doc->secondary());
        if (!r.ok()) return failure(r.error());
        doc->setColors(p, s);
        return stateResult();
    }
    if (operation == QLatin1String("set_brush")) {
        const int size = r.integer(QStringLiteral("size"), doc->brushSize());
        BrushStyle style = doc->brushStyle();
        if (r.has(QStringLiteral("style"))) {
            if (!parseBrushStyle(r.string(QStringLiteral("style"), QString(), true), style))
                r.fail(QStringLiteral("Invalid brush style."));
        }
        ShapeStyle shapeStyle = doc->shapeStyle();
        if (r.has(QStringLiteral("shape_style"))) {
            if (!parseShapeStyle(r.string(QStringLiteral("shape_style"), QString(), true), shapeStyle))
                r.fail(QStringLiteral("Invalid shape style."));
        }
        if (!r.ok()) return failure(r.error());
        doc->setBrushSize(size);
        doc->setBrushStyle(style);
        doc->setShapeStyle(shapeStyle);
        return stateResult();
    }

    if (operation == QLatin1String("add_layer")) {
        const QString name = r.string(QStringLiteral("name"));
        const int index = r.integer(QStringLiteral("index"), -1);
        if (!r.ok()) return failure(r.error());
        bool provided = false;
        const QImage image = decodeImage(args, m_store.policy(), error, &provided);
        if (provided && image.isNull()) return failure(error);
        if (!doc->addLayer(name, index, image, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("add_folder")) {
        const QString name = r.string(QStringLiteral("name"));
        const int index = r.integer(QStringLiteral("index"), -1);
        const bool folded = r.boolean(QStringLiteral("folded"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->addFolder(name, index, folded, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("remove_layers")) {
        const QList<int> indices = r.intList(QStringLiteral("indices"), true);
        if (!r.ok()) return failure(r.error());
        if (!doc->removeLayers(indices, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("duplicate_layer")) {
        int index = r.integer(QStringLiteral("index"), -1);
        if (!r.ok()) return failure(r.error());
        if (index < 0) index = doc->stack().activeIndex();
        if (!doc->duplicateLayer(index, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("copy_layers")) {
        const QList<int> indices = r.intList(QStringLiteral("indices"), true);
        const bool cut = r.boolean(QStringLiteral("cut"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->copyLayers(indices, cut, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("paste_layers")) {
        const bool above = r.boolean(QStringLiteral("above"), true);
        const int anchor = r.integer(QStringLiteral("anchor"), -1);
        if (!r.ok()) return failure(r.error());
        if (!doc->pasteLayers(above, anchor, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("rename_layer")) {
        int index = r.integer(QStringLiteral("index"), -1);
        const QString name = r.string(QStringLiteral("name"), QString(), true);
        if (!r.ok()) return failure(r.error());
        if (index < 0) index = doc->stack().activeIndex();
        if (!doc->renameLayer(index, name, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("set_layer_visibility")) {
        int index = r.integer(QStringLiteral("index"), -1);
        const bool visible = r.boolean(QStringLiteral("visible"), false, true);
        if (!r.ok()) return failure(r.error());
        if (index < 0) index = doc->stack().activeIndex();
        if (!doc->setLayerVisible(index, visible, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("set_layer_folded")) {
        const int index = r.integer(QStringLiteral("index"), 0, true);
        const bool folded = r.boolean(QStringLiteral("folded"), false, true);
        if (!r.ok()) return failure(r.error());
        if (!doc->setLayerFolded(index, folded, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("set_active_layer")) {
        const int index = r.integer(QStringLiteral("index"), 0, true);
        if (!r.ok()) return failure(r.error());
        if (!doc->setActiveLayer(index, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("move_layer")) {
        const int from = r.integer(QStringLiteral("from"), 0, true);
        const int to = r.integer(QStringLiteral("to"), 0, true);
        const int count = r.integer(QStringLiteral("count"), 0);
        const bool intoFolder = r.boolean(QStringLiteral("into_folder"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->moveLayer(from, count, to, intoFolder, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("group_layers")) {
        const QList<int> indices = r.intList(QStringLiteral("indices"), true);
        const bool folded = r.boolean(QStringLiteral("folded"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->groupLayers(indices, folded, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("ungroup_layer")) {
        const int index = r.integer(QStringLiteral("index"), 0, true);
        if (!r.ok()) return failure(r.error());
        if (!doc->ungroupLayer(index, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("merge_down")) {
        int index = r.integer(QStringLiteral("index"), -1);
        if (!r.ok()) return failure(r.error());
        if (index < 0) index = doc->stack().activeIndex();
        if (!doc->mergeDown(index, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("merge_layers")) {
        const QList<int> indices = r.intList(QStringLiteral("indices"), true);
        if (!r.ok()) return failure(r.error());
        if (!doc->mergeSelected(indices, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("set_background_color")) {
        const QColor color = r.color(QStringLiteral("color"), QColor(), true);
        if (!r.ok()) return failure(r.error());
        if (!doc->setBackgroundColor(color, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("draw_stroke")) {
        const QVector<QPointF> points = r.points(QStringLiteral("points"), true);
        ToolId tool = ToolId::Brush;
        if (r.has(QStringLiteral("tool"))) {
            if (!parseStrokeTool(r.string(QStringLiteral("tool"), QString(), true), tool))
                r.fail(QStringLiteral("tool must be pencil, brush, or eraser."));
        }
        const int size = r.integer(QStringLiteral("size"), doc->brushSize());
        BrushStyle style = doc->brushStyle();
        if (r.has(QStringLiteral("brush_style"))) {
            if (!parseBrushStyle(r.string(QStringLiteral("brush_style"), QString(), true), style))
                r.fail(QStringLiteral("Invalid brush_style."));
        }
        const QColor color = r.color(QStringLiteral("color"), doc->primary());
        const int layer = r.integer(QStringLiteral("layer"), -1);
        if (!r.ok()) return failure(r.error());
        if (!doc->drawStroke(points, tool, style, size, color, layer, error))
            return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("fill")) {
        const QPointF point = r.pointFromTopLevelOrKey(QStringLiteral("point"), true);
        const QColor color = r.color(QStringLiteral("color"), doc->primary());
        const int tolerance = r.integer(QStringLiteral("tolerance"), 32);
        const int layer = r.integer(QStringLiteral("layer"), -1);
        if (!r.ok()) return failure(r.error());
        if (!doc->fillAt(point, color, tolerance, layer, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("draw_shape")) {
        ToolId shape = ToolId::ShapeRect;
        if (!parseShape(r.string(QStringLiteral("shape"), QString(), true), shape))
            r.fail(QStringLiteral("Invalid shape."));
        RasterOps::ShapeSpec spec;
        spec.shape = shape;
        spec.style = doc->shapeStyle();
        if (r.has(QStringLiteral("style"))) {
            if (!parseShapeStyle(r.string(QStringLiteral("style"), QString(), true), spec.style))
                r.fail(QStringLiteral("Invalid style."));
        }
        spec.penWidth = r.number(QStringLiteral("pen_width"), doc->brushSize());
        spec.penColor = r.color(QStringLiteral("pen_color"), doc->primary());
        spec.fillColor = r.color(QStringLiteral("fill_color"), doc->secondary());
        if (r.has(QStringLiteral("rect"))) spec.rect = r.rect(QStringLiteral("rect"), true);
        else if (r.has(QStringLiteral("x")) || r.has(QStringLiteral("y")) ||
                 r.has(QStringLiteral("width")) || r.has(QStringLiteral("height")))
            spec.rect = r.rectFromTopLevelOrKey(QStringLiteral("rect"), false);
        if (r.has(QStringLiteral("from"))) spec.from = r.point(QStringLiteral("from"), true);
        if (r.has(QStringLiteral("to"))) spec.to = r.point(QStringLiteral("to"), true);
        if (r.has(QStringLiteral("bend1"))) {
            spec.hasBend1 = true;
            spec.bend1 = r.point(QStringLiteral("bend1"), true);
        }
        if (r.has(QStringLiteral("bend2"))) {
            spec.hasBend2 = true;
            spec.bend2 = r.point(QStringLiteral("bend2"), true);
        }
        const int layer = r.integer(QStringLiteral("layer"), -1);
        if (!r.ok()) return failure(r.error());
        if (!doc->drawShape(spec, layer, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("draw_text")) {
        RasterOps::TextSpec spec;
        spec.rect = r.rectFromTopLevelOrKey(QStringLiteral("rect"), true);
        spec.text = r.string(QStringLiteral("text"), QString(), true);
        spec.fontFamily = r.string(QStringLiteral("font_family"), QStringLiteral("Sans Serif"));
        spec.pointSize = r.integer(QStringLiteral("font_size"), 12);
        spec.bold = r.boolean(QStringLiteral("bold"), false);
        spec.italic = r.boolean(QStringLiteral("italic"), false);
        spec.underline = r.boolean(QStringLiteral("underline"), false);
        spec.color = r.color(QStringLiteral("color"), doc->primary());
        spec.html = r.boolean(QStringLiteral("html"), false);
        spec.align = r.string(QStringLiteral("align"), QStringLiteral("left"));
        const int layer = r.integer(QStringLiteral("layer"), -1);
        if (!r.ok()) return failure(r.error());
        if (!doc->drawText(spec, layer, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("pick_color")) {
        const QPointF point = r.pointFromTopLevelOrKey(QStringLiteral("point"), true);
        if (!r.ok()) return failure(r.error());
        QColor color;
        if (!doc->pickColor(point, color, error)) return failure(error);
        QJsonObject data;
        data.insert(QStringLiteral("document"), doc->id());
        data.insert(QStringLiteral("color"), colorHex(color));
        return success(data);
    }
    if (operation == QLatin1String("set_selection")) {
        if (r.has(QStringLiteral("mode"))) {
            const QString mode = normalizeEnum(r.string(QStringLiteral("mode"), QString(), true));
            if (mode != QLatin1String("rectangle") && mode != QLatin1String("rect") &&
                mode != QLatin1String("rectangular") && mode != QLatin1String("freeform") &&
                mode != QLatin1String("lasso") && mode != QLatin1String("magnetic") &&
                mode != QLatin1String("polygon")) {
                r.fail(QStringLiteral("mode must be rectangle, rectangular, freeform, magnetic, or polygon."));
            }
        }
        if (!r.ok()) return failure(r.error());
        if (r.has(QStringLiteral("points"))) {
            const QVector<QPointF> points = r.points(QStringLiteral("points"), true);
            if (!r.ok()) return failure(r.error());
            if (points.size() < 3)
                return failure(QStringLiteral("points must contain at least 3 vertices."));
            doc->setSelectionPolygon(points);
            return stateResult();
        }
        if (r.has(QStringLiteral("rect")) || r.has(QStringLiteral("x")) ||
            r.has(QStringLiteral("y")) || r.has(QStringLiteral("width")) ||
            r.has(QStringLiteral("height"))) {
            const QRectF rect = r.rectFromTopLevelOrKey(QStringLiteral("rect"), true);
            if (!r.ok()) return failure(r.error());
            doc->setSelection(rect);
            return stateResult();
        }
        return failure(QStringLiteral("set_selection requires rect (or x/y/width/height) "
                                      "or points ([x,y], ...)."));
    }
    if (operation == QLatin1String("clear_selection")) {
        doc->clearSelection();
        return stateResult();
    }
    if (operation == QLatin1String("select_all")) {
        doc->setSelection(QRectF(QPointF(0, 0), QSizeF(doc->stack().size())));
        return stateResult();
    }
    if (operation == QLatin1String("copy_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        QImage img;
        if (!doc->copySelectionImage(img, error)) return failure(error);
        OperationResult out;
        out.ok = true;
        out.image = img;
        QJsonObject data;
        data.insert(QStringLiteral("document"), doc->id());
        data.insert(QStringLiteral("width"), img.width());
        data.insert(QStringLiteral("height"), img.height());
        data.insert(QStringLiteral("mime_type"), QStringLiteral("image/png"));
        out.data = data;
        return out;
    }
    if (operation == QLatin1String("cut_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        if (!doc->cutSelection(error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("delete_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        if (!doc->deleteSelection(error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("fill_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        const QColor color = r.color(QStringLiteral("color"), doc->primary());
        if (!r.ok()) return failure(r.error());
        if (!doc->fillSelection(color, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("move_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        const double dx = r.number(QStringLiteral("dx"), 0.0, true);
        const double dy = r.number(QStringLiteral("dy"), 0.0, true);
        if (!r.ok()) return failure(r.error());
        if (!doc->moveSelection(QPointF(dx, dy), error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("transform_selection")) {
        if (!applySelectionArg()) return failure(r.error());
        const int width = r.integer(QStringLiteral("width"), 0);
        const int height = r.integer(QStringLiteral("height"), 0);
        if ((width > 0) != (height > 0))
            r.fail(QStringLiteral("width and height must be provided together."));
        const int rotate = r.integer(QStringLiteral("rotate"), 0);
        const QString flip = r.string(QStringLiteral("flip"));
        const bool invert = r.boolean(QStringLiteral("invert"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->transformSelection(QSize(width, height), rotate, flip, invert, error))
            return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("paste_image")) {
        bool provided = false;
        const QImage image = decodeImage(args, m_store.policy(), error, &provided);
        if (!provided) return failure(QStringLiteral("image_path, image_base64, or image is required."));
        if (image.isNull()) return failure(error);
        const double x = r.number(QStringLiteral("x"), 0.0);
        const double y = r.number(QStringLiteral("y"), 0.0);
        const bool newLayer = r.boolean(QStringLiteral("new_layer"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->pasteImage(image, QPointF(x, y), newLayer, error))
            return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("paste_clipboard")) {
        const double x = r.number(QStringLiteral("x"), 0.0);
        const double y = r.number(QStringLiteral("y"), 0.0);
        const bool newLayer = r.boolean(QStringLiteral("new_layer"), false);
        if (!r.ok()) return failure(r.error());
        if (!doc->pasteClipboard(QPointF(x, y), newLayer, error))
            return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("crop")) {
        QRectF rect;
        if (r.has(QStringLiteral("rect")) || r.has(QStringLiteral("x")) ||
            r.has(QStringLiteral("y")) || r.has(QStringLiteral("width")) ||
            r.has(QStringLiteral("height"))) {
            rect = r.rectFromTopLevelOrKey(QStringLiteral("rect"), true);
        } else if (doc->hasSelection()) {
            rect = doc->selection();
        } else {
            return failure(QStringLiteral("Crop requires a rect or an active selection."));
        }
        if (!r.ok()) return failure(r.error());
        if (!doc->cropCanvas(rect, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("resize_canvas")) {
        const int width = r.integer(QStringLiteral("width"), 0, true);
        const int height = r.integer(QStringLiteral("height"), 0, true);
        const int ox = r.integer(QStringLiteral("offset_x"), 0);
        const int oy = r.integer(QStringLiteral("offset_y"), 0);
        if (!r.ok()) return failure(r.error());
        if (!doc->resizeCanvas(QSize(width, height), ox, oy, error))
            return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("rotate_canvas")) {
        const double degrees = r.number(QStringLiteral("degrees"), 0.0, true);
        if (!r.ok()) return failure(r.error());
        if (!doc->rotateCanvas(degrees, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("flip_canvas")) {
        const QString orientation = r.string(QStringLiteral("orientation"), QString(), true);
        if (!r.ok()) return failure(r.error());
        if (!doc->flipCanvas(orientation, error)) return failure(error);
        return stateResult();
    }
    if (operation == QLatin1String("invert_canvas")) {
        if (!doc->invertCanvas(error)) return failure(error);
        return stateResult();
    }
    return failure(QStringLiteral("Unknown document operation: %1").arg(operation));
}
