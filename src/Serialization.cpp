#include "Serialization.h"

#include <filesystem>
#include <set>
#include <vector>

#include "ImageResource.h"
#include "TextUtil.h"

namespace {

std::wstring resolveProjectAssetPath(const std::wstring& rawPath, const std::wstring& projectPath) {
    if (rawPath.empty()) {
        return {};
    }
    const std::wstring projDir = FileUtil::directoryOf(projectPath);
    std::vector<std::wstring> candidates;
    if (std::filesystem::path(rawPath).is_relative() && !projDir.empty()) {
        candidates.push_back(FileUtil::resolveRelativePath(rawPath, projDir));
    }
    candidates.push_back(rawPath);
    if (!projectPath.empty()) {
        candidates.push_back(FileUtil::siblingPath(projectPath, FileUtil::fileName(rawPath)));
    }
    for (const std::wstring& c : candidates) {
        if (!c.empty() && FileUtil::exists(c)) {
            return std::filesystem::path(c).lexically_normal().wstring();
        }
    }
    return {};
}

}  // namespace

// ================================================================== ProjectSerializer

std::string ProjectSerializer::save(const AnnotationDocument& doc, const std::wstring& projectPath) const {
    return saveSnapshot(doc, projectPath, L"");
}

std::string ProjectSerializer::saveSnapshot(const AnnotationDocument& doc, const std::wstring& projectPath,
                                            const std::wstring& overrideImagePath) const {
    if (!doc.hasCanvas()) {
        throw DocumentError("没有可保存的画布");
    }
    const bool isSample = doc.isSampleCanvas();
    std::wstring effectiveImagePath;
    if (!isSample) {
        if (doc.isClipboardCanvas()) {
            if (overrideImagePath.empty()) {
                throw DocumentError("剪贴板图片尚未保存为文件，无法直接保存项目");
            }
            effectiveImagePath = overrideImagePath;
        } else {
            effectiveImagePath = doc.imagePath();
        }
    }
    std::wstring storedPath;
    if (!isSample) {
        storedPath = projectPath.empty()
                         ? effectiveImagePath
                         : FileUtil::relativePath(effectiveImagePath, FileUtil::directoryOf(projectPath));
    }

    JsonValue root = JsonValue::object();
    root.set("format", kFormat);

    JsonValue image = JsonValue::object();
    image.set("sample", isSample);
    image.set("path", TextUtil::toUtf8(storedPath));
    image.set("width", doc.canvas().width);
    image.set("height", doc.canvas().height);
    root.set("image", image);
    root.set("nextId", doc.peekNextId());

    JsonValue list = JsonValue::array();
    const std::wstring projDir = projectPath.empty() ? L"" : FileUtil::directoryOf(projectPath);
    for (size_t i = 0; i < doc.count(); ++i) {
        JsonValue item = doc.at(i)->toProject();
        if (doc.at(i)->kind() == AnnotationKind::EmbeddedImage && !projDir.empty()) {
            const auto* emb = static_cast<const EmbeddedImageAnnotation*>(doc.at(i));
            if (!emb->imagePath().empty()) {
                item.set("path", TextUtil::toUtf8(FileUtil::relativePath(emb->imagePath(), projDir)));
            }
        }
        list.push(item);
    }
    root.set("annotations", list);
    return root.dump(2);
}

void ProjectSerializer::saveToFile(AnnotationDocument& doc, const ImageResource& image,
                                   const std::wstring& projectPath) const {
    if (!doc.hasCanvas()) {
        throw DocumentError("没有可保存的画布");
    }
    if (doc.isClipboardCanvas()) {
        if (!image.isLoaded()) {
            throw DocumentError("剪贴板图片尚未加载");
        }
        const std::wstring pngPath = FileUtil::siblingPath(projectPath, FileUtil::baseName(projectPath) + L".png");
        image.savePng(pngPath);
        doc.bindImageFile(pngPath);
    }
    const std::string json = save(doc, projectPath);
    FileUtil::writeAll(projectPath, json);
}

ProjectSerializer::LoadedProject ProjectSerializer::load(const std::string& json,
                                                         const std::wstring& projectPath) const {
    const JsonValue root = JsonValue::parse(json);
    if (root.stringOr("format", "") != kFormat) {
        throw JsonError("不是 picture-editing 项目文件");
    }
    const JsonValue& image = root.get("image");
    LoadedProject p;
    p.canvas = SizeI(image.get("width").asInt(), image.get("height").asInt());
    if (p.canvas.isEmpty() || p.canvas.width > AnnotationDocument::kMaxCanvasSide ||
        p.canvas.height > AnnotationDocument::kMaxCanvasSide) {
        throw JsonError("项目中的画布尺寸无效");
    }
    p.isSample = image.boolOr("sample", false);
    if (!p.isSample) {
        const std::wstring rawPath = TextUtil::toWide(image.get("path").asString());
        if (rawPath.empty()) {
            throw JsonError("非示例项目缺少图片路径");
        }
        p.imagePath = resolveProjectAssetPath(rawPath, projectPath);
        if (p.imagePath.empty()) {
            throw DocumentError("找不到项目引用的图片：" + TextUtil::toUtf8(rawPath));
        }
    }

    const JsonValue& list = root.get("annotations");
    if (!list.isArray()) {
        throw JsonError("annotations 必须是数组");
    }
    if (list.size() > static_cast<size_t>(AnnotationDocument::kMaxAnnotations)) {
        throw JsonError("批注数量超过上限");
    }
    std::set<int> ids;
    for (size_t i = 0; i < list.size(); ++i) {
        auto a = Annotation::fromProject(list.at(i), p.canvas);
        if (!ids.insert(a->id()).second) {
            throw JsonError("项目中存在重复的批注 ID");
        }
        if (a->kind() == AnnotationKind::EmbeddedImage) {
            auto* emb = static_cast<EmbeddedImageAnnotation*>(a.get());
            const std::wstring resolved = resolveProjectAssetPath(emb->imagePath(), projectPath);
            if (!resolved.empty()) {
                emb->setImagePath(resolved);
                try {
                    emb->setBitmap(ImageResource::loadBitmapFromFile(resolved));
                } catch (...) {
                    // 贴图文件损坏时保留占位框，允许继续编辑项目
                }
            }
        }
        p.annotations.push_back(std::move(a));
    }
    p.nextId = static_cast<int>(root.numberOr("nextId", 1));
    return p;
}

void ProjectSerializer::apply(LoadedProject& project, AnnotationDocument& doc) const {
    doc.reset(project.canvas, project.imagePath, project.isSample ? CanvasSource::Sample : CanvasSource::File);
    for (size_t i = 0; i < project.annotations.size(); ++i) {
        doc.insert(doc.count(), std::move(project.annotations[i]));
    }
    project.annotations.clear();
    doc.setNextId(project.nextId);
    doc.markClean();
}

// ================================================================== FeedbackExporter

std::wstring FeedbackExporter::companionImageNameForJson(const std::wstring& jsonPath) {
    std::wstring stem = FileUtil::baseName(jsonPath);
    constexpr size_t kSuffixLen = 9;  // ".feedback"
    if (stem.size() > kSuffixLen && TextUtil::toLower(stem.substr(stem.size() - kSuffixLen)) == L".feedback") {
        stem.resize(stem.size() - kSuffixLen);
    }
    return stem + L".png";
}

JsonValue FeedbackExporter::build(const AnnotationDocument& doc, const std::wstring& imageFileName) const {
    JsonValue root = JsonValue::object();
    root.set("schemaVersion", kSchemaVersion);
    JsonValue tool = JsonValue::object();
    tool.set("name", "picture-editing");
    tool.set("version", kToolVersion);
    root.set("tool", tool);
    root.set("annotationSpace", "result");
    if (!imageFileName.empty()) {
        root.set("image", TextUtil::toUtf8(imageFileName));
    }

    // 全局意见放在最前面，其余按添加顺序排列。
    JsonValue objects = JsonValue::array();
    for (size_t i = 0; i < doc.count(); ++i) {
        if (doc.at(i)->kind() == AnnotationKind::Global) {
            objects.push(doc.at(i)->toFeedback(doc.canvas()));
        }
    }
    for (size_t i = 0; i < doc.count(); ++i) {
        if (doc.at(i)->kind() != AnnotationKind::Global) {
            objects.push(doc.at(i)->toFeedback(doc.canvas()));
        }
    }
    root.set("objects", objects);
    return root;
}

FeedbackExporter::ExportedBundle FeedbackExporter::exportBundle(const AnnotationDocument& doc,
                                                                const ImageResource& image,
                                                                const std::wstring& jsonPath) const {
    if (!doc.hasCanvas() || !image.isLoaded()) {
        throw DocumentError("当前没有可导出的画布");
    }
    ExportedBundle bundle;
    bundle.jsonPath = jsonPath;

    const std::wstring jsonDir = FileUtil::directoryOf(jsonPath);
    const bool hasMosaic = doc.hasMosaic();
    const bool canReuseOriginal = !hasMosaic && doc.source() == CanvasSource::File && !doc.imagePath().empty() &&
                                  FileUtil::exists(doc.imagePath()) &&
                                  FileUtil::isSameDirectory(FileUtil::directoryOf(doc.imagePath()), jsonDir);
    if (canReuseOriginal) {
        bundle.imagePath = doc.imagePath();
        bundle.imageFileName = FileUtil::fileName(doc.imagePath());
        bundle.wroteCompanionImage = false;
    } else {
        bundle.imageFileName = companionImageNameForJson(jsonPath);
        bundle.imagePath = FileUtil::siblingPath(jsonPath, bundle.imageFileName);
        if (hasMosaic && !doc.imagePath().empty() &&
            TextUtil::toLower(std::filesystem::path(bundle.imagePath).lexically_normal().wstring()) ==
                TextUtil::toLower(std::filesystem::path(doc.imagePath()).lexically_normal().wstring())) {
            const std::wstring stem = FileUtil::baseName(bundle.imageFileName);
            bundle.imageFileName = stem + L"_redacted.png";
            bundle.imagePath = FileUtil::siblingPath(jsonPath, bundle.imageFileName);
        }
        image.saveRedactedPng(bundle.imagePath, doc);
        bundle.wroteCompanionImage = true;
    }

    bundle.json = build(doc, bundle.imageFileName).dump(2);
    FileUtil::writeAll(jsonPath, bundle.json);
    return bundle;
}
