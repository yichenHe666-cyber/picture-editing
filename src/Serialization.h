// 项目文件读写与反馈 JSON 生成。
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "AnnotationDocument.h"

class ImageResource;

// 项目文件（.ehproj）：保存画布信息与全部批注，可完整还原编辑状态。
class ProjectSerializer {
public:
    static constexpr const char* kFormat = "picture-editing-project-1";

    struct LoadedProject {
        SizeI canvas;
        bool isSample = false;
        std::wstring imagePath;  // 示例画布时为空
        int nextId = 1;
        std::vector<std::unique_ptr<Annotation>> annotations;
    };

    std::string save(const AnnotationDocument& doc, const std::wstring& projectPath = L"") const;
    // 生成项目快照 JSON（不修改 doc 状态）；若剪贴板画布提供了 overrideImagePath，则绑定到该路径。
    std::string saveSnapshot(const AnnotationDocument& doc, const std::wstring& projectPath,
                             const std::wstring& overrideImagePath = L"") const;
    // 保存项目文件；若画布来自剪贴板，会先将图片保存为同目录同名 PNG 并绑定为文件来源。
    void saveToFile(AnnotationDocument& doc, const ImageResource& image, const std::wstring& projectPath) const;
    // 解析并校验项目文件；projectPath 用于解析相对路径及在图片被移动时按同目录查找。
    LoadedProject load(const std::string& json, const std::wstring& projectPath) const;
    // 把解析结果装入文档（替换原有内容）。
    void apply(LoadedProject& project, AnnotationDocument& doc) const;
};

// 生成 feedback-minimal-4 格式的反馈 JSON，交给 AI 按意见修改界面。
class FeedbackExporter {
public:
    static constexpr const char* kSchemaVersion = "feedback-minimal-4";
    static constexpr const char* kToolVersion = "cpp-1.0";

    struct ExportedBundle {
        std::wstring jsonPath;
        std::wstring imagePath;
        std::wstring imageFileName;
        std::string json;
        bool wroteCompanionImage = false;
    };

    static std::wstring companionImageNameForJson(const std::wstring& jsonPath);

    JsonValue build(const AnnotationDocument& doc, const std::wstring& imageFileName) const;
    ExportedBundle exportBundle(const AnnotationDocument& doc, const ImageResource& image,
                                const std::wstring& jsonPath) const;
};
