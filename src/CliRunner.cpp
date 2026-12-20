#include "CliRunner.h"

#include <stdexcept>

#include "AnnotationDocument.h"
#include "AnnotationStatistics.h"
#include "FeedbackValidator.h"
#include "ImageResource.h"
#include "Json.h"
#include "Serialization.h"
#include "TextUtil.h"

namespace {

void loadProjectForCli(const std::wstring& projPath, AnnotationDocument& doc, ImageResource& img,
                       ProjectSerializer::LoadedProject& loaded) {
    const std::string bytes = FileUtil::readAll(projPath);
    ProjectSerializer ser;
    loaded = ser.load(bytes, projPath);
    if (loaded.isSample) {
        img.createSample(loaded.canvas);
    } else {
        img.loadFromFile(loaded.imagePath);
    }
    ser.apply(loaded, doc);
}

void printUsage(std::ostream& out) {
    out << "picture-editing CLI\n"
        << "用法:\n"
        << "  picture-editing.exe --export <project.ehproj> [--out <feedback.json>] [--preview <annotated.png>] [--force]\n"
        << "  picture-editing.exe --validate <project.ehproj>\n"
        << "  picture-editing.exe --stats <project.ehproj>\n"
        << "  picture-editing.exe --version | -v\n"
        << "  picture-editing.exe --help | -h\n";
}

}  // namespace

bool CliRunner::isCliInvocation(const std::vector<std::wstring>& args) {
    return args.size() >= 2 && !args[1].empty() && args[1][0] == L'-';
}

int CliRunner::run(const std::vector<std::wstring>& args, std::ostream& out, std::ostream& err) {
    if (args.size() < 2) {
        printUsage(out);
        return 1;
    }

    const std::wstring& cmd = args[1];
    if (cmd == L"--help" || cmd == L"-h") {
        printUsage(out);
        return 0;
    }
    if (cmd == L"--version" || cmd == L"-v") {
        out << "picture-editing 1.0 (schema: " << FeedbackExporter::kSchemaVersion << ")\n";
        return 0;
    }

    try {
        if (cmd == L"--export") {
            if (args.size() < 3 || args[2].empty() || args[2][0] == L'-') {
                err << "错误：--export 需要指定 .ehproj 文件路径\n";
                return 1;
            }
            const std::wstring projPath = args[2];
            std::wstring outPath;
            std::wstring previewPath;
            bool force = false;

            for (size_t i = 3; i < args.size(); ++i) {
                if (args[i] == L"--out") {
                    if (i + 1 >= args.size()) {
                        err << "错误：--out 缺少文件路径参数\n";
                        return 1;
                    }
                    outPath = args[++i];
                } else if (args[i] == L"--preview") {
                    if (i + 1 >= args.size()) {
                        err << "错误：--preview 缺少文件路径参数\n";
                        return 1;
                    }
                    previewPath = args[++i];
                } else if (args[i] == L"--force") {
                    force = true;
                } else {
                    err << "错误：未知参数 " << TextUtil::toUtf8(args[i]) << "\n";
                    return 1;
                }
            }

            AnnotationDocument doc;
            ImageResource img;
            ProjectSerializer::LoadedProject loaded;
            loadProjectForCli(projPath, doc, img, loaded);

            const auto issues = FeedbackValidator().validate(doc);
            if (FeedbackValidator::hasErrors(issues) && !force) {
                err << TextUtil::toUtf8(FeedbackValidator::format(issues, doc)) << "\n";
                return 2;
            }

            if (!previewPath.empty()) {
                img.saveAnnotatedPreviewPng(previewPath, doc);
            }

            if (!outPath.empty()) {
                const auto bundle = FeedbackExporter().exportBundle(doc, img, outPath);
                JsonValue summary = JsonValue::object();
                summary.set("json", TextUtil::toUtf8(bundle.jsonPath));
                summary.set("image", TextUtil::toUtf8(bundle.imagePath));
                summary.set("imageFileName", TextUtil::toUtf8(bundle.imageFileName));
                summary.set("objects", static_cast<int>(doc.count()));
                out << summary.dump(2) << "\n";
            } else {
                const std::wstring imgName = loaded.isSample ? L"sample.png" : FileUtil::fileName(loaded.imagePath);
                out << FeedbackExporter().build(doc, imgName).dump(2) << "\n";
            }
            return 0;
        }

        if (cmd == L"--validate") {
            if (args.size() != 3 || args[2].empty() || args[2][0] == L'-') {
                err << "错误：--validate 需要且仅需要一个 .ehproj 文件路径\n";
                return 1;
            }
            AnnotationDocument doc;
            ImageResource img;
            ProjectSerializer::LoadedProject loaded;
            loadProjectForCli(args[2], doc, img, loaded);

            const auto issues = FeedbackValidator().validate(doc);
            const bool hasErr = FeedbackValidator::hasErrors(issues);
            int errCount = 0;
            int warnCount = 0;
            JsonValue list = JsonValue::array();
            for (const ValidationIssue& issue : issues) {
                if (issue.severity == Severity::Error) {
                    ++errCount;
                } else {
                    ++warnCount;
                }
                JsonValue item = JsonValue::object();
                item.set("severity", issue.severity == Severity::Error ? "error" : "warning");
                int number = 0;
                if (issue.annotationId > 0) {
                    if (const Annotation* a = doc.findById(issue.annotationId)) {
                        number = a->number();
                    }
                }
                item.set("number", number);
                item.set("message", TextUtil::toUtf8(issue.message));
                list.push(item);
            }

            JsonValue report = JsonValue::object();
            report.set("valid", !hasErr);
            report.set("errors", errCount);
            report.set("warnings", warnCount);
            report.set("issues", list);
            out << report.dump(2) << "\n";
            return hasErr ? 2 : 0;
        }

        if (cmd == L"--stats") {
            if (args.size() != 3 || args[2].empty() || args[2][0] == L'-') {
                err << "错误：--stats 需要且仅需要一个 .ehproj 文件路径\n";
                return 1;
            }
            AnnotationDocument doc;
            ImageResource img;
            ProjectSerializer::LoadedProject loaded;
            loadProjectForCli(args[2], doc, img, loaded);

            const AnnotationStatistics s(doc);
            JsonValue obj = JsonValue::object();
            obj.set("total", static_cast<int>(doc.count()));
            obj.set("points", s.pointCount());
            obj.set("regions", s.regionCount());
            obj.set("moved", s.movedCount());
            obj.set("globals", s.globalCount());
            obj.set("arrows", s.arrowCount());
            obj.set("brushes", s.brushCount());
            obj.set("mosaics", s.mosaicCount());
            obj.set("embeddedImages", s.embeddedImageCount());
            obj.set("emptyComments", s.emptyCommentCount());
            obj.set("averageCommentLength", s.averageCommentLength());
            obj.set("coverageRatio", s.coverageRatio());
            obj.set("maxDisplacement", s.maxDisplacement());
            out << obj.dump(2) << "\n";
            return 0;
        }

        err << "错误：未知命令 " << TextUtil::toUtf8(cmd) << "（使用 --help 查看用法）\n";
        return 1;
    } catch (const std::exception& e) {
        err << "错误：" << e.what() << "\n";
        return 1;
    }
}
