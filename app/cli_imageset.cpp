#include "cli_commands.h"
#include "imageset.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <cstdio>
#include <stdexcept>

namespace h2d {
namespace {

constexpr int kMaxPages = 64;
constexpr qint64 kMaxManifestBytes = 1024 * 1024;
constexpr qint64 kMaxImageBytes = 48 * 1024 * 1024;
constexpr qint64 kMaxBundleBytes = 95 * 1024 * 1024;
constexpr qint64 kMaxTotalPixels = 128000000;
constexpr qint64 kMaxPagePixels = 32000000;

QString sha256Hex(const QByteArray &data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

void validatePageId(const QString &id) {
    static const QRegularExpression re(QStringLiteral("^[a-zA-Z0-9][a-zA-Z0-9._-]{0,127}$"));
    if (!re.match(id).hasMatch())
        throw std::runtime_error("Page id must contain 1-128 letters, digits, dots, underscores or hyphens.");
}

QString imageMimeSubtype(const QString &path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == QLatin1String("png")) return QStringLiteral("png");
    if (ext == QLatin1String("jpg") || ext == QLatin1String("jpeg")) return QStringLiteral("jpeg");
    if (ext == QLatin1String("webp")) return QStringLiteral("webp");
    if (ext == QLatin1String("gif")) return QStringLiteral("gif");
    if (ext == QLatin1String("bmp")) return QStringLiteral("bmp");
    return {};
}

QSize inspectImageSize(const QByteArray &bytes, const QString &path) {
    QBuffer buf;
    buf.setData(bytes);
    buf.open(QIODevice::ReadOnly);
    const QString ext = QFileInfo(path).suffix().toLower();
    QImageReader reader(&buf, ext.toLatin1());
    const QSize size = reader.size();
    if (!size.isValid() || size.width() < 1 || size.height() < 1 ||
        size.width() > 32767 || size.height() > 32767 ||
        qint64(size.width()) * qint64(size.height()) > kMaxPagePixels) {
        throw std::runtime_error("Unsupported or oversized image dimensions.");
    }
    return size;
}

QJsonObject validateManifest(const QJsonObject &value) {
    if (value.value(QStringLiteral("schemaVersion")).toString() != QLatin1String(ImageSetVersion))
        throw std::runtime_error("Invalid picture-editing image set manifest.");
    const QString name = value.value(QStringLiteral("name")).toString();
    if (name.trimmed().isEmpty() || name.size() > 200)
        throw std::runtime_error("Invalid picture-editing image set manifest.");
    if (!value.value(QStringLiteral("pages")).isArray())
        throw std::runtime_error("Invalid picture-editing image set manifest.");
    const QJsonArray pages = value.value(QStringLiteral("pages")).toArray();
    if (pages.size() > kMaxPages)
        throw std::runtime_error("Invalid picture-editing image set manifest.");
    static const QRegularExpression shaRe(QStringLiteral("^[a-f0-9]{64}$"));
    QSet<QString> ids;
    for (const auto &entry : pages) {
        if (!entry.isObject())
            throw std::runtime_error("Invalid or duplicate image set page.");
        const QJsonObject page = entry.toObject();
        const QString id = page.value(QStringLiteral("id")).toString();
        validatePageId(id);
        const QString pageName = page.value(QStringLiteral("name")).toString();
        const QString pagePath = page.value(QStringLiteral("path")).toString();
        if (ids.contains(id) || pageName.trimmed().isEmpty() || pageName.size() > 200 ||
            pagePath.isEmpty() || pagePath.contains(QChar(0))) {
            throw std::runtime_error("Invalid or duplicate image set page.");
        }
        if (page.contains(QStringLiteral("sha256"))) {
            const QString digest = page.value(QStringLiteral("sha256")).toString();
            if (!shaRe.match(digest).hasMatch())
                throw std::runtime_error("Invalid page SHA-256.");
        }
        ids.insert(id);
    }
    return value;
}

QJsonObject readManifest(const QString &filePath) {
    const QFileInfo info(filePath);
    if (!info.isFile() || info.size() > kMaxManifestBytes)
        throw std::runtime_error("An image set manifest must be a JSON file smaller than 1 MiB.");
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("Unable to open image set manifest.");
    QByteArray raw = file.readAll();
    if (raw.startsWith("\xEF\xBB\xBF"))
        raw.remove(0, 3);
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        throw std::runtime_error("Invalid JSON in image set manifest.");
    return validateManifest(doc.object());
}

QJsonObject writeManifest(const QString &filePath, const QJsonObject &value, bool createOnly) {
    validateManifest(value);
    const QString output = QFileInfo(filePath).absoluteFilePath();
    const QDir parent = QFileInfo(output).dir();
    if (!parent.exists() && !QDir().mkpath(parent.absolutePath()))
        throw std::runtime_error("Unable to create parent directory for manifest.");
    const QByteArray bytes = QJsonDocument(value).toJson(QJsonDocument::Indented);
    if (createOnly) {
        if (QFileInfo::exists(output))
            throw std::runtime_error("Manifest file already exists.");
        QFile file(output);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            throw std::runtime_error("Unable to create manifest file.");
        if (file.write(bytes) != bytes.size())
            throw std::runtime_error("Unable to write manifest file.");
    } else {
        QSaveFile file(output);
        if (!file.open(QIODevice::WriteOnly))
            throw std::runtime_error("Unable to open manifest file for writing.");
        if (file.write(bytes) != bytes.size() || !file.commit())
            throw std::runtime_error("Unable to save manifest file.");
    }
    return value;
}

QJsonObject upsertPage(const QString &filePath, const QString &id, const QString &nameOpt, const QString &imagePath) {
    validatePageId(id);
    QJsonObject manifest = readManifest(filePath);
    const QString absImage = QFileInfo(imagePath).absoluteFilePath();
    const QFileInfo imgInfo(absImage);
    if (!imgInfo.isFile() || imgInfo.size() > kMaxImageBytes)
        throw std::runtime_error("Invalid page image.");
    if (imageMimeSubtype(absImage).isEmpty())
        throw std::runtime_error("Unsupported page image type.");
    QFile imgFile(absImage);
    if (!imgFile.open(QIODevice::ReadOnly))
        throw std::runtime_error("Unable to read page image.");
    const QByteArray bytes = imgFile.readAll();
    inspectImageSize(bytes, absImage);

    QJsonArray pages = manifest.value(QStringLiteral("pages")).toArray();
    int existingIndex = -1;
    QString existingName;
    for (int i = 0; i < pages.size(); ++i) {
        const QJsonObject p = pages.at(i).toObject();
        if (p.value(QStringLiteral("id")).toString() == id) {
            existingIndex = i;
            existingName = p.value(QStringLiteral("name")).toString();
            break;
        }
    }
    const QDir manifestDir = QFileInfo(QFileInfo(filePath).absoluteFilePath()).dir();
    const QString relPath = QDir::fromNativeSeparators(manifestDir.relativeFilePath(absImage));
    const QString resolvedName = !nameOpt.isEmpty() ? nameOpt : (!existingName.isEmpty() ? existingName : imgInfo.fileName());
    QJsonObject page{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), resolvedName},
        {QStringLiteral("path"), relPath},
        {QStringLiteral("sha256"), sha256Hex(bytes)},
    };
    if (existingIndex < 0)
        pages.append(page);
    else
        pages.replace(existingIndex, page);
    manifest.insert(QStringLiteral("pages"), pages);
    return writeManifest(filePath, manifest, false);
}

QJsonObject buildBundledProject(const QString &filePath) {
    const QString absManifest = QFileInfo(filePath).absoluteFilePath();
    const QJsonObject manifest = readManifest(absManifest);
    const QJsonArray manifestPages = manifest.value(QStringLiteral("pages")).toArray();
    if (manifestPages.isEmpty())
        throw std::runtime_error("Add at least one page before starting a review.");
    const QDir baseDir = QFileInfo(absManifest).dir();
    QJsonArray bundledPages;
    qint64 totalBytes = 0;
    qint64 totalPixels = 0;
    int firstWidth = 0;
    int firstHeight = 0;

    for (const auto &entry : manifestPages) {
        const QJsonObject page = entry.toObject();
        const QString id = page.value(QStringLiteral("id")).toString();
        const QString name = page.value(QStringLiteral("name")).toString();
        const QString absImage = QFileInfo(baseDir.filePath(page.value(QStringLiteral("path")).toString())).absoluteFilePath();
        const QFileInfo imgInfo(absImage);
        if (!imgInfo.isFile() || imgInfo.size() > kMaxImageBytes)
            throw std::runtime_error(("Page image must be a file smaller than 48 MiB: " + name).toStdString());
        const QString mime = imageMimeSubtype(absImage);
        if (mime.isEmpty())
            throw std::runtime_error(("Unsupported page image: " + absImage).toStdString());
        QFile imgFile(absImage);
        if (!imgFile.open(QIODevice::ReadOnly))
            throw std::runtime_error(("Unable to read page image: " + absImage).toStdString());
        const QByteArray bytes = imgFile.readAll();
        const QString digest = sha256Hex(bytes);
        const QSize dim = inspectImageSize(bytes, absImage);
        totalPixels += qint64(dim.width()) * qint64(dim.height());
        if (totalPixels > kMaxTotalPixels)
            throw std::runtime_error("Image set exceeds 128 million pixels.");
        const QString expectedSha = page.value(QStringLiteral("sha256")).toString();
        if (!expectedSha.isEmpty() && expectedSha != digest)
            throw std::runtime_error(("Page image changed; run upsert to update its manifest: " + id).toStdString());
        const QString dataUrl = QStringLiteral("data:image/%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()));
        totalBytes += dataUrl.size();
        if (totalBytes > kMaxBundleBytes)
            throw std::runtime_error("Review images exceed 95 MiB; resize the screenshots.");
        if (bundledPages.isEmpty()) {
            firstWidth = dim.width();
            firstHeight = dim.height();
        }
        bundledPages.append(QJsonObject{
            {QStringLiteral("id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("image"), dataUrl},
            {QStringLiteral("width"), dim.width()},
            {QStringLiteral("height"), dim.height()},
            {QStringLiteral("timestampUs"), QJsonValue(QJsonValue::Null)},
            {QStringLiteral("notes"), QJsonArray{}},
            {QStringLiteral("layout"), QJsonValue(QJsonValue::Null)},
        });
    }

    return QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("edithere-web-project-1")},
        {QStringLiteral("tool"), QStringLiteral("picture-editing Web")},
        {QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {QStringLiteral("kind"), QStringLiteral("set")},
        {QStringLiteral("name"), manifest.value(QStringLiteral("name")).toString()},
        {QStringLiteral("width"), firstWidth},
        {QStringLiteral("height"), firstHeight},
        {QStringLiteral("pages"), bundledPages},
        {QStringLiteral("groupNotes"), QJsonArray{}},
    };
}

void printJsonLine(FILE *stream, const QJsonObject &obj) {
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
    std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stream);
    std::fflush(stream);
}

} // namespace

int runImageSetCommand(const QStringList &args) {
    try {
        if (args.isEmpty() || args.first() == QLatin1String("--help") || args.first() == QLatin1String("-h")) {
            std::puts("picture-editing project image sets\n"
                      "  picture-editing-cli image-set create <set.json> --name <project>\n"
                      "  picture-editing-cli image-set upsert <set.json> --id <page-id> --image <screenshot> [--name <page-name>]\n"
                      "  picture-editing-cli image-set remove <set.json> --id <page-id>\n"
                      "  picture-editing-cli image-set list <set.json>\n"
                      "  picture-editing-cli image-set bundle <set.json> --output <new-web-project.json>");
            return 0;
        }
        const QString subcommand = args.at(0);
        if (args.size() < 2)
            throw std::runtime_error("A manifest path is required.");
        const QString manifestPath = args.at(1);
        QHash<QString, QString> options;
        for (int i = 2; i < args.size(); i += 2) {
            const QString key = args.at(i);
            const bool known = key == QLatin1String("--name") || key == QLatin1String("--id") ||
                               key == QLatin1String("--image") || key == QLatin1String("--output");
            if (!known || i + 1 >= args.size() || options.contains(key))
                throw std::runtime_error(("Unknown, duplicate or missing option: " + key).toStdString());
            options.insert(key, args.at(i + 1));
        }

        QJsonObject result;
        if (subcommand == QLatin1String("create")) {
            const QString name = options.value(QStringLiteral("--name"), QFileInfo(manifestPath).fileName());
            result = writeManifest(manifestPath, QJsonObject{
                {QStringLiteral("schemaVersion"), QLatin1String(ImageSetVersion)},
                {QStringLiteral("name"), name},
                {QStringLiteral("pages"), QJsonArray{}},
            }, true);
        } else if (subcommand == QLatin1String("upsert")) {
            if (!options.contains(QStringLiteral("--image")))
                throw std::runtime_error("--image is required.");
            result = upsertPage(manifestPath, options.value(QStringLiteral("--id")),
                                options.value(QStringLiteral("--name")), options.value(QStringLiteral("--image")));
        } else if (subcommand == QLatin1String("remove")) {
            QJsonObject manifest = readManifest(manifestPath);
            QJsonArray pages = manifest.value(QStringLiteral("pages")).toArray();
            const QString targetId = options.value(QStringLiteral("--id"));
            int found = -1;
            for (int i = 0; i < pages.size(); ++i) {
                if (pages.at(i).toObject().value(QStringLiteral("id")).toString() == targetId) {
                    found = i;
                    break;
                }
            }
            if (found < 0)
                throw std::runtime_error("Page ID not found.");
            pages.removeAt(found);
            manifest.insert(QStringLiteral("pages"), pages);
            result = writeManifest(manifestPath, manifest, false);
        } else if (subcommand == QLatin1String("bundle")) {
            if (!options.contains(QStringLiteral("--output")))
                throw std::runtime_error("--output is required for bundle.");
            const QString output = QFileInfo(options.value(QStringLiteral("--output"))).absoluteFilePath();
            const QJsonObject bundled = buildBundledProject(manifestPath);
            const QDir outDir = QFileInfo(output).dir();
            if (!outDir.exists() && !QDir().mkpath(outDir.absolutePath()))
                throw std::runtime_error("Unable to create output directory.");
            if (QFileInfo::exists(output))
                throw std::runtime_error("Output file already exists.");
            QFile outFile(output);
            if (!outFile.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                throw std::runtime_error("Unable to write bundled project.");
            const QByteArray payload = QJsonDocument(bundled).toJson(QJsonDocument::Compact);
            if (outFile.write(payload) != payload.size())
                throw std::runtime_error("Unable to write bundled project.");
            result = QJsonObject{
                {QStringLiteral("output"), output},
                {QStringLiteral("pageCount"), bundled.value(QStringLiteral("pages")).toArray().size()},
            };
        } else if (subcommand == QLatin1String("list")) {
            result = readManifest(manifestPath);
        } else {
            throw std::runtime_error(("Unknown command: " + subcommand).toStdString());
        }

        result.insert(QStringLiteral("ok"), true);
        result.insert(QStringLiteral("manifest"), QFileInfo(manifestPath).absoluteFilePath());
        printJsonLine(stdout, result);
        return 0;
    } catch (const std::exception &error) {
        printJsonLine(stderr, QJsonObject{
            {QStringLiteral("ok"), false},
            {QStringLiteral("error"), QString::fromUtf8(error.what())},
        });
        return 1;
    }
}

} // namespace h2d
