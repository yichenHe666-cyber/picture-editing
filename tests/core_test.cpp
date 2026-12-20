// 业务层单元测试（无需界面）：JSON、文档、命令、校验、导出、统计。
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "../src/AnnotationDocument.h"
#include "../src/AnnotationStatistics.h"
#include "../src/AppState.h"
#include "../src/BlockDetector.h"
#include "../src/CliRunner.h"
#include "../src/Commands.h"
#include "../src/FeedbackValidator.h"
#include "../src/ImageResource.h"
#include "../src/Json.h"
#include "../src/Serialization.h"
#include "../src/TextUtil.h"

static int g_failed = 0;
static int g_passed = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            ++g_passed;                                                      \
        } else {                                                             \
            ++g_failed;                                                      \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

template <typename F>
static bool throws(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

static void testJson() {
    const JsonValue v = JsonValue::parse(R"({"a":[1,2.5,true,null],"s":"\u4e2d\ud83d\ude00\n","o":{}})");
    CHECK(v.get("a").size() == 4);
    CHECK(v.get("a").at(1).asNumber() == 2.5);
    CHECK(v.get("a").at(2).asBool());
    CHECK(v.get("a").at(3).isNull());
    CHECK(v.get("s").asString() == "\xE4\xB8\xAD\xF0\x9F\x98\x80\n");
    CHECK(v.get("o").isObject());
    const JsonValue round = JsonValue::parse(v.dump());
    CHECK(round.dump(0) == v.dump(0));
    CHECK(throws([] { JsonValue::parse("{\"a\":}"); }));
    CHECK(throws([] { JsonValue::parse("[1,2"); }));
    CHECK(throws([] { JsonValue::parse("\"\\ud800\""); }));
    CHECK(throws([] { JsonValue::parse(std::string(1000, '[')); }));
    CHECK(JsonValue(3.0).dump() == "3");
}

static void testDocumentAndCommands() {
    AnnotationDocument doc;
    CHECK(throws([&] { doc.insert(0, std::make_unique<GlobalAnnotation>(1)); }));  // 无画布
    doc.reset(SizeI{800, 600}, L"");
    CommandHistory history;

    history.execute(std::make_unique<AddAnnotationCommand>(
                        std::make_unique<PointAnnotation>(doc.allocateId(), PointI{10, 20}, L"按钮颜色改深")),
                    doc);
    history.execute(std::make_unique<AddAnnotationCommand>(
                        std::make_unique<RegionAnnotation>(doc.allocateId(), RectI{100, 100, 200, 150}, L"标题放大")),
                    doc);
    CHECK(doc.count() == 2);
    CHECK(doc.at(1)->number() == 2);
    CHECK(doc.hitTest(PointI{150, 120}, 0) == doc.at(1));
    CHECK(doc.hitTest(PointI{12, 22}, 0) == doc.at(0));

    // 大爆炸：移动目标位置
    auto* region = static_cast<RegionAnnotation*>(doc.at(1));
    auto before = region->clone();
    region->moveTarget(50, 30, doc.canvas());
    CHECK(region->isMoved());
    history.record(std::make_unique<ModifyAnnotationCommand>(std::move(before), region->clone(), L"移动"));
    history.undo(doc);
    CHECK(!static_cast<RegionAnnotation*>(doc.at(1))->isMoved());
    history.redo(doc);
    CHECK(static_cast<RegionAnnotation*>(doc.at(1))->target().x1 == 150);

    // 移动不能越过画布
    region = static_cast<RegionAnnotation*>(doc.at(1));
    region->moveTarget(5000, 5000, doc.canvas());
    CHECK(region->target().x2 == 800 && region->target().y2 == 600);

    // 缩放保持最小尺寸
    region->resizeTarget(RegionAnnotation::Handle::BottomRight, PointI{0, 0}, doc.canvas());
    CHECK(region->target().width() == RegionAnnotation::kMinSize);

    // 删除并撤销回到原位置
    const int firstId = doc.at(0)->id();
    history.execute(std::make_unique<DeleteAnnotationCommand>(firstId), doc);
    CHECK(doc.count() == 1);
    history.undo(doc);
    CHECK(doc.count() == 2 && doc.at(0)->id() == firstId);

    history.execute(std::make_unique<ClearAllCommand>(), doc);
    CHECK(doc.empty());
    history.undo(doc);
    CHECK(doc.count() == 2);

    // 历史深度有上限
    for (int i = 0; i < 400; ++i) {
        history.execute(std::make_unique<AddAnnotationCommand>(std::make_unique<GlobalAnnotation>(doc.allocateId())),
                        doc);
    }
    CHECK(history.undoDepth() == CommandHistory::kMaxDepth);

    // 数量上限
    while (doc.count() < static_cast<size_t>(AnnotationDocument::kMaxAnnotations)) {
        doc.insert(doc.count(), std::make_unique<GlobalAnnotation>(doc.allocateId(), L"x"));
    }
    CHECK(throws([&] { doc.insert(0, std::make_unique<GlobalAnnotation>(doc.allocateId())); }));
}

static void testValidatorAndExport() {
    AnnotationDocument doc;
    doc.reset(SizeI{400, 300}, L"");
    FeedbackValidator validator;
    CHECK(FeedbackValidator::hasErrors(validator.validate(doc)));  // 没有批注

    doc.insert(0, std::make_unique<PointAnnotation>(doc.allocateId(), PointI{5, 5}, L"   "));
    CHECK(FeedbackValidator::hasErrors(validator.validate(doc)));  // 空意见
    doc.at(0)->setComment(L"把这里改成圆角");
    CHECK(!FeedbackValidator::hasErrors(validator.validate(doc)));

    doc.insert(1, std::make_unique<RegionAnnotation>(doc.allocateId(), RectI{10, 10, 110, 110}, L"卡片"));
    doc.insert(2, std::make_unique<RegionAnnotation>(doc.allocateId(), RectI{12, 12, 110, 110}, L"卡片2"));
    doc.insert(3, std::make_unique<GlobalAnnotation>(doc.allocateId(), L"整体配色更柔和"));
    const auto issues = validator.validate(doc);
    CHECK(!FeedbackValidator::hasErrors(issues));
    CHECK(issues.size() == 1);  // 重复框选警告

    auto* r = static_cast<RegionAnnotation*>(doc.at(1));
    r->setGeometry(r->source(), RectI{200, 100, 400, 300});
    const JsonValue fb = FeedbackExporter().build(doc, L"shot.png");
    CHECK(fb.get("schemaVersion").asString() == "feedback-minimal-4");
    CHECK(fb.get("objects").size() == 4);
    CHECK(fb.get("objects").at(0).get("kind").asString() == "global");
    const JsonValue& moved = fb.get("objects").at(2);
    CHECK(moved.get("movement").get("dx").asInt() == 190);
    CHECK(moved.get("movement").get("scaleX").asNumber() == 2.0);
    CHECK(!fb.get("objects").at(3).has("movement"));

    // 项目往返
    ProjectSerializer ser;
    const std::string saved = ser.save(doc);
    auto loaded = ser.load(saved, L"");
    AnnotationDocument doc2;
    ser.apply(loaded, doc2);
    CHECK(doc2.count() == doc.count());
    CHECK(!doc2.isDirty());
    CHECK(static_cast<RegionAnnotation*>(doc2.at(1))->target() == RectI(200, 100, 400, 300));
    CHECK(doc2.at(0)->comment() == L"把这里改成圆角");
    CHECK(throws([&] { ser.load("{\"format\":\"other\"}", L""); }));
}

static void testStatistics() {
    CHECK(AnnotationStatistics::unionArea({RectI{0, 0, 10, 10}, RectI{5, 5, 15, 15}}) == 175);
    CHECK(AnnotationStatistics::unionArea({RectI{0, 0, 10, 10}, RectI{0, 0, 10, 10}}) == 100);
    CHECK(AnnotationStatistics::unionArea({}) == 0);
    AnnotationDocument doc;
    doc.reset(SizeI{100, 100}, L"");
    doc.insert(0, std::make_unique<RegionAnnotation>(doc.allocateId(), RectI{0, 0, 50, 50}, L"a"));
    doc.insert(1, std::make_unique<PointAnnotation>(doc.allocateId(), PointI{1, 1}));
    AnnotationStatistics stats(doc);
    CHECK(stats.regionCount() == 1 && stats.pointCount() == 1 && stats.emptyCommentCount() == 1);
    CHECK(stats.coverageRatio() == 0.25);
}

static void testBlockDetectorAndPreview() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    {
        ImageResource img;
        img.createSample(SizeI{1120, 760});
        CHECK(img.isLoaded());
        CHECK(img.size().width == 1120 && img.size().height == 760);

        const auto blocks = BlockDetector().detect(img.bitmap());
        CHECK(!blocks.empty());
        // 示例图横幅位于 (220, 85) - (1100, 245)，点击其内部应能识别出包含该点的区块
        const RectI* hitBanner = BlockDetector::hitSmallest(blocks, PointI{400, 160});
        CHECK(hitBanner != nullptr);

        AnnotationDocument doc;
        doc.reset(img.size(), L"");
        doc.insert(0, std::make_unique<PointAnnotation>(doc.allocateId(), PointI{100, 40}, L"点批注"));
        auto region = std::make_unique<RegionAnnotation>(doc.allocateId(), RectI{220, 85, 500, 245}, L"横幅右移");
        region->moveTarget(80, 30, doc.canvas());
        doc.insert(1, std::move(region));

        const std::wstring tmpPng = L"build/test_preview_out.png";
        img.saveAnnotatedPreviewPng(tmpPng, doc);
        CHECK(std::filesystem::exists(tmpPng));
        ImageResource reloaded;
        reloaded.loadFromFile(tmpPng);
        CHECK(reloaded.size().width == 1120 && reloaded.size().height == 760);
        std::error_code ec;
        std::filesystem::remove(tmpPng, ec);
    }
    Gdiplus::GdiplusShutdown(token);
}

static void testStressOperations() {
    AnnotationDocument doc;
    doc.reset(SizeI{1200, 900}, L"");
    CommandHistory history;
    std::mt19937 rng(20261116);

    for (int step = 0; step < 3000; ++step) {
        const int op = rng() % 10;
        if (op <= 2 && doc.count() < 200) {
            const int x = static_cast<int>(rng() % 1150);
            const int y = static_cast<int>(rng() % 850);
            if (op == 0) {
                history.execute(std::make_unique<AddAnnotationCommand>(
                                    std::make_unique<PointAnnotation>(doc.allocateId(), PointI{x, y}, L"测试意见")),
                                doc);
            } else if (op == 1) {
                const int w = 10 + static_cast<int>(rng() % 150);
                const int h = 10 + static_cast<int>(rng() % 120);
                history.execute(std::make_unique<AddAnnotationCommand>(std::make_unique<RegionAnnotation>(
                                    doc.allocateId(), RectI{x, y, std::min(1200, x + w), std::min(900, y + h)}, L"框")),
                                doc);
            } else {
                history.execute(std::make_unique<AddAnnotationCommand>(
                                    std::make_unique<GlobalAnnotation>(doc.allocateId(), L"全局")),
                                doc);
            }
        } else if (op <= 4 && !doc.empty()) {
            const size_t idx = rng() % doc.count();
            Annotation* a = doc.at(idx);
            auto before = a->clone();
            a->translate(static_cast<int>(rng() % 41) - 20, static_cast<int>(rng() % 41) - 20, doc.canvas());
            history.record(std::make_unique<ModifyAnnotationCommand>(std::move(before), a->clone(), L"移动"));
            doc.notifyChanged();
        } else if (op == 5 && !doc.empty()) {
            const size_t idx = rng() % doc.count();
            history.execute(std::make_unique<DeleteAnnotationCommand>(doc.at(idx)->id()), doc);
        } else if (op == 6) {
            history.undo(doc);
        } else if (op == 7) {
            history.redo(doc);
        } else if (op == 8) {
            FeedbackValidator().validate(doc);
            AnnotationStatistics stats(doc);
            (void)stats.coverageRatio();
        } else if (!doc.empty()) {
            const JsonValue fb = FeedbackExporter().build(doc, L"s.png");
            CHECK(fb.get("objects").size() == doc.count());
        }
    }
    CHECK(history.undoDepth() <= CommandHistory::kMaxDepth);
}

static void testOopRefactors() {
    class CountingObserver : public DocumentObserver {
    public:
        int count = 0;
        void onDocumentChanged() override { ++count; }
    };

    CountingObserver observer;
    AnnotationDocument doc;
    doc.setObserver(&observer);
    doc.reset(SizeI(200, 100), L"");
    CHECK(observer.count == 1);

    auto p = std::make_unique<PointAnnotation>(doc.allocateId(), PointI(10, 20), L"点");
    const int pointId = p->id();
    doc.insert(0, std::move(p));
    CHECK(observer.count == 2);
    CHECK(doc.at(0)->detailText().find(L"(10, 20)") != std::wstring::npos);
    CHECK(!doc.at(0)->canResetMovement());
    CHECK(doc.at(0)->displacement() == 0.0);

    auto r = std::make_unique<RegionAnnotation>(doc.allocateId(), RectI(10, 10, 50, 50), L"框");
    r->moveTarget(30, 40, doc.canvas());
    CHECK(r->isMoved());
    CHECK(r->canResetMovement());
    CHECK(r->displacement() > 49.0 && r->displacement() < 51.0);
    CHECK(r->detailText().find(L"位移(+30,+40)") != std::wstring::npos);
    r->resetMovement();
    CHECK(!r->isMoved());
    CHECK(!r->canResetMovement());

    doc.remove(pointId);
    CHECK(observer.count == 3);

    CHECK(PointI(-5, 150).clamped(SizeI(200, 100)) == PointI(0, 99));
    CHECK(RectI(-10, -10, 30, 30).keptInside(SizeI(200, 100)) == RectI(0, 0, 40, 40));
    CHECK(RectI(-10, 20, 250, 120).clamped(SizeI(200, 100)) == RectI(0, 20, 200, 100));

    CHECK(TextUtil::trim(L" \u3000abc\t\n") == L"abc");
    CHECK(TextUtil::toLower(L"AbC.EHPROJ") == L"abc.ehproj");
    CHECK(FileUtil::extensionOf(L"C:\\dir\\demo.EHProj") == L".ehproj");
}

static void testP0PersistenceAndExport() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);

    const std::filesystem::path tmpRoot = std::filesystem::path(L"build") / L"test_p0_tmp";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    {
        // 1. 构造一张带特征像素的自定义图片，模拟从剪贴板粘贴的画布。
        const std::filesystem::path seedPng = tmpRoot / L"seed_custom.png";
        {
            Gdiplus::Bitmap custom(64, 48, PixelFormat32bppPARGB);
            Gdiplus::Graphics g(&custom);
            g.Clear(Gdiplus::Color(255, 17, 136, 221));
            CLSID pngClsid{};
            UINT cnt = 0;
            UINT bytes = 0;
            Gdiplus::GetImageEncodersSize(&cnt, &bytes);
            std::vector<BYTE> buf(bytes);
            auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
            Gdiplus::GetImageEncoders(cnt, bytes, codecs);
            for (UINT i = 0; i < cnt; ++i) {
                if (wcscmp(codecs[i].MimeType, L"image/png") == 0) {
                    pngClsid = codecs[i].Clsid;
                    break;
                }
            }
            CHECK(custom.Save(seedPng.c_str(), &pngClsid, nullptr) == Gdiplus::Ok);
        }

        ImageResource clipImg;
        clipImg.loadFromFile(seedPng.wstring());
        AnnotationDocument clipDoc;
        clipDoc.reset(clipImg.size(), L"", CanvasSource::Clipboard);
        clipDoc.insert(0, std::make_unique<PointAnnotation>(clipDoc.allocateId(), PointI{5, 5}, L"保留特征像素"));

        CHECK(clipDoc.isClipboardCanvas());
        CHECK(!clipDoc.isSampleCanvas());
        CHECK(clipDoc.imagePath().empty());

        ProjectSerializer ser;
        const std::filesystem::path clipProj = tmpRoot / L"clip.ehproj";
        CHECK(throws([&] { ser.save(clipDoc, clipProj.wstring()); }));

        ser.saveToFile(clipDoc, clipImg, clipProj.wstring());
        const std::filesystem::path expectedClipPng = tmpRoot / L"clip.png";
        CHECK(std::filesystem::exists(expectedClipPng));
        CHECK(clipDoc.source() == CanvasSource::File);
        CHECK(!clipDoc.isClipboardCanvas());
        CHECK(FileUtil::fileName(clipDoc.imagePath()) == L"clip.png");

        const JsonValue savedJson = JsonValue::parse(FileUtil::readAll(clipProj.wstring()));
        CHECK(!savedJson.get("image").get("sample").asBool());
        CHECK(savedJson.get("image").get("path").asString() == "clip.png");

        auto loadedClip = ser.load(FileUtil::readAll(clipProj.wstring()), clipProj.wstring());
        CHECK(!loadedClip.isSample);
        AnnotationDocument reopenedDoc;
        ser.apply(loadedClip, reopenedDoc);
        CHECK(reopenedDoc.source() == CanvasSource::File);
        CHECK(reopenedDoc.count() == 1);
        ImageResource reopenedImg;
        reopenedImg.loadFromFile(loadedClip.imagePath);
        Gdiplus::Color px;
        CHECK(reopenedImg.bitmap()->GetPixel(5, 5, &px) == Gdiplus::Ok);
        CHECK(px.GetR() == 17 && px.GetG() == 136 && px.GetB() == 221);

        // 2. 相对路径保存、整个文件夹移动后重开、以及旧版绝对路径兜底。
        CHECK(FileUtil::relativePath(L"E:\\dir\\a.png", L"E:\\dir") == L"a.png");
        CHECK(FileUtil::relativePath(L"E:\\dir\\imgs\\a.png", L"E:\\dir") == L"imgs/a.png");
        CHECK(FileUtil::relativePath(L"E:\\assets\\a.png", L"E:\\dir\\sub") == L"../../assets/a.png");
        CHECK(FileUtil::relativePath(L"e:\\dir\\imgs\\a.png", L"E:\\dir") == L"imgs/a.png");
        CHECK(FileUtil::relativePath(L"C:\\dir\\a.png", L"D:\\dir") == L"C:\\dir\\a.png");

        const std::filesystem::path rootA = tmpRoot / L"proj_a";
        const std::filesystem::path rootB = tmpRoot / L"proj_b";
        std::filesystem::create_directories(rootA / L"imgs", ec);
        const std::filesystem::path shotPath = rootA / L"imgs" / L"shot.png";
        clipImg.savePng(shotPath.wstring());

        ImageResource shotImg;
        shotImg.loadFromFile(shotPath.wstring());
        AnnotationDocument fileDoc;
        fileDoc.reset(shotImg.size(), shotPath.wstring(), CanvasSource::File);
        fileDoc.insert(0, std::make_unique<PointAnnotation>(fileDoc.allocateId(), PointI{10, 10}, L"相对路径批注"));
        const std::filesystem::path demoProjA = rootA / L"demo.ehproj";
        ser.saveToFile(fileDoc, shotImg, demoProjA.wstring());

        const JsonValue relJson = JsonValue::parse(FileUtil::readAll(demoProjA.wstring()));
        CHECK(relJson.get("image").get("path").asString() == "imgs/shot.png");

        std::filesystem::rename(rootA, rootB, ec);
        CHECK(!ec);
        const std::filesystem::path demoProjB = rootB / L"demo.ehproj";
        auto movedLoaded = ser.load(FileUtil::readAll(demoProjB.wstring()), demoProjB.wstring());
        CHECK(!movedLoaded.isSample);
        CHECK(std::filesystem::exists(movedLoaded.imagePath));
        CHECK(FileUtil::fileName(movedLoaded.imagePath) == L"shot.png");

        // 兼容旧版：绝对路径失效时回退同目录同名图片
        const std::filesystem::path legacyProj = rootB / L"imgs" / L"legacy.ehproj";
        JsonValue legacy = JsonValue::parse(FileUtil::readAll(demoProjB.wstring()));
        JsonValue legacyImage = legacy.get("image");
        legacyImage.set("path", "Z:\\missing_folder\\shot.png");
        legacy.set("image", legacyImage);
        FileUtil::writeAll(legacyProj.wstring(), legacy.dump(2));
        auto legacyLoaded = ser.load(FileUtil::readAll(legacyProj.wstring()), legacyProj.wstring());
        CHECK(FileUtil::fileName(legacyLoaded.imagePath) == L"shot.png");
        CHECK(std::filesystem::exists(legacyLoaded.imagePath));

        // 3. 反馈导出包：剪贴板/示例/跨目录文件/同目录文件。
        const std::filesystem::path outDir = tmpRoot / L"export_out";
        std::filesystem::create_directories(outDir, ec);
        FeedbackExporter exporter;

        AnnotationDocument clipExportDoc;
        clipExportDoc.reset(clipImg.size(), L"", CanvasSource::Clipboard);
        clipExportDoc.insert(0, std::make_unique<GlobalAnnotation>(clipExportDoc.allocateId(), L"剪贴板导出"));
        const auto clipBundle =
            exporter.exportBundle(clipExportDoc, clipImg, (outDir / L"bug1.feedback.json").wstring());
        CHECK(clipBundle.wroteCompanionImage);
        CHECK(clipBundle.imageFileName == L"bug1.png");
        CHECK(std::filesystem::exists(outDir / L"bug1.png"));
        CHECK(std::filesystem::exists(outDir / L"bug1.feedback.json"));
        CHECK(JsonValue::parse(clipBundle.json).get("image").asString() == "bug1.png");

        ImageResource sampleImg;
        sampleImg.createSample(SizeI{320, 200});
        AnnotationDocument sampleDoc;
        sampleDoc.reset(sampleImg.size(), L"", CanvasSource::Sample);
        sampleDoc.insert(0, std::make_unique<GlobalAnnotation>(sampleDoc.allocateId(), L"示例导出"));
        const auto sampleBundle = exporter.exportBundle(sampleDoc, sampleImg, (outDir / L"demo.json").wstring());
        CHECK(sampleBundle.wroteCompanionImage);
        CHECK(sampleBundle.imageFileName == L"demo.png");
        CHECK(std::filesystem::exists(outDir / L"demo.png"));
        CHECK(JsonValue::parse(sampleBundle.json).get("image").asString() == "demo.png");

        const std::filesystem::path movedShotPath = rootB / L"imgs" / L"shot.png";
        ImageResource movedShotImg;
        movedShotImg.loadFromFile(movedShotPath.wstring());
        AnnotationDocument movedFileDoc;
        movedFileDoc.reset(movedShotImg.size(), movedShotPath.wstring(), CanvasSource::File);
        movedFileDoc.insert(0, std::make_unique<GlobalAnnotation>(movedFileDoc.allocateId(), L"文件导出"));

        const auto diffDirBundle =
            exporter.exportBundle(movedFileDoc, movedShotImg, (outDir / L"other.feedback.json").wstring());
        CHECK(diffDirBundle.wroteCompanionImage);
        CHECK(diffDirBundle.imageFileName == L"other.png");
        CHECK(std::filesystem::exists(outDir / L"other.png"));
        CHECK(JsonValue::parse(diffDirBundle.json).get("image").asString() == "other.png");

        const auto sameDirBundle =
            exporter.exportBundle(movedFileDoc, movedShotImg, (rootB / L"imgs" / L"same.feedback.json").wstring());
        CHECK(!sameDirBundle.wroteCompanionImage);
        CHECK(sameDirBundle.imageFileName == L"shot.png");
        CHECK(!std::filesystem::exists(rootB / L"imgs" / L"same.png"));
        CHECK(JsonValue::parse(sameDirBundle.json).get("image").asString() == "shot.png");
    }

    std::filesystem::remove_all(tmpRoot, ec);
    Gdiplus::GdiplusShutdown(token);
}

static void testP1ExperienceAndPerformance() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);

    const std::filesystem::path tmpRoot = std::filesystem::path(L"build") / L"test_p1_tmp";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    {
        // 1. 图片修订版本号、PNG 字节流解码与 Alpha 保留
        const std::filesystem::path alphaPngPath = tmpRoot / L"alpha.png";
        {
            Gdiplus::Bitmap bmp(32, 24, PixelFormat32bppARGB);
            Gdiplus::Graphics g(&bmp);
            g.Clear(Gdiplus::Color(255, 10, 20, 30));
            bmp.SetPixel(3, 4, Gdiplus::Color(128, 40, 120, 200));

            CLSID pngClsid{};
            UINT cnt = 0;
            UINT bytes = 0;
            Gdiplus::GetImageEncodersSize(&cnt, &bytes);
            std::vector<BYTE> buf(bytes);
            auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
            Gdiplus::GetImageEncoders(cnt, bytes, codecs);
            for (UINT i = 0; i < cnt; ++i) {
                if (wcscmp(codecs[i].MimeType, L"image/png") == 0) {
                    pngClsid = codecs[i].Clsid;
                    break;
                }
            }
            CHECK(bmp.Save(alphaPngPath.c_str(), &pngClsid, nullptr) == Gdiplus::Ok);
        }

        const std::string pngBytes = FileUtil::readAll(alphaPngPath.wstring());
        ImageResource img;
        CHECK(img.revision() == 0);
        img.loadFromEncodedBytes(pngBytes.data(), pngBytes.size());
        CHECK(img.revision() == 1);
        CHECK(img.size().width == 32 && img.size().height == 24);
        Gdiplus::Color px;
        CHECK(img.bitmap()->GetPixel(3, 4, &px) == Gdiplus::Ok);
        CHECK(px.GetA() == 128);
        CHECK(std::abs(static_cast<int>(px.GetR()) - 40) <= 2);
        CHECK(std::abs(static_cast<int>(px.GetG()) - 120) <= 2);
        CHECK(std::abs(static_cast<int>(px.GetB()) - 200) <= 2);

        // 2. 32bpp BITMAPV5HEADER DIB：保留半透明 Alpha
        {
            const int w = 4;
            const int h = 4;
            std::vector<BYTE> dib(sizeof(BITMAPV5HEADER) + static_cast<size_t>(w * h * 4), 0);
            BITMAPV5HEADER v5{};
            v5.bV5Size = sizeof(BITMAPV5HEADER);
            v5.bV5Width = w;
            v5.bV5Height = h;  // bottom-up
            v5.bV5Planes = 1;
            v5.bV5BitCount = 32;
            v5.bV5Compression = BI_RGB;
            v5.bV5RedMask = 0x00FF0000u;
            v5.bV5GreenMask = 0x0000FF00u;
            v5.bV5BlueMask = 0x000000FFu;
            v5.bV5AlphaMask = 0xFF000000u;
            std::memcpy(dib.data(), &v5, sizeof(v5));
            auto* pixels = reinterpret_cast<DWORD*>(dib.data() + sizeof(BITMAPV5HEADER));
            for (int i = 0; i < w * h; ++i) {
                pixels[i] = 0xFF0A141Eu;
            }
            // top-down (1, 1) -> bottom-up row (h - 1 - 1) = 2
            pixels[2 * w + 1] = (128u << 24) | (50u << 16) | (100u << 8) | 200u;

            img.loadFromDibBytes(dib.data(), dib.size());
            CHECK(img.revision() == 2);
            CHECK(img.bitmap()->GetPixel(1, 1, &px) == Gdiplus::Ok);
            CHECK(px.GetA() == 128);
            CHECK(std::abs(static_cast<int>(px.GetR()) - 50) <= 2);
            CHECK(std::abs(static_cast<int>(px.GetG()) - 100) <= 2);
            CHECK(std::abs(static_cast<int>(px.GetB()) - 200) <= 2);

            // 全 0 Alpha 旧式 32bpp DIB 应按不透明处理
            for (int i = 0; i < w * h; ++i) {
                pixels[i] = (0x1Eu << 16) | (0x5Au << 8) | 0x96u;
            }
            img.loadFromDibBytes(dib.data(), dib.size());
            CHECK(img.revision() == 3);
            CHECK(img.bitmap()->GetPixel(2, 2, &px) == Gdiplus::Ok);
            CHECK(px.GetA() == 255 && px.GetR() == 0x1E && px.GetG() == 0x5A && px.GetB() == 0x96);
        }

        // 3. 24bpp CF_DIB (4 字节对齐行步长) 解码与异常保护
        {
            const int w = 3;
            const int h = 2;
            const size_t stride = 12;  // ((3 * 3 + 3) / 4) * 4
            std::vector<BYTE> dib24(sizeof(BITMAPINFOHEADER) + stride * h, 0);
            BITMAPINFOHEADER bih{};
            bih.biSize = sizeof(BITMAPINFOHEADER);
            bih.biWidth = w;
            bih.biHeight = h;  // bottom-up
            bih.biPlanes = 1;
            bih.biBitCount = 24;
            bih.biCompression = BI_RGB;
            std::memcpy(dib24.data(), &bih, sizeof(bih));
            // bottom-up row 1 对应 top-down y=0
            BYTE* topRow = dib24.data() + sizeof(BITMAPINFOHEADER) + stride;
            topRow[0] = 33;  // B
            topRow[1] = 22;  // G
            topRow[2] = 11;  // R

            img.loadFromDibBytes(dib24.data(), dib24.size());
            CHECK(img.revision() == 4);
            CHECK(img.bitmap()->GetPixel(0, 0, &px) == Gdiplus::Ok);
            CHECK(px.GetA() == 255 && px.GetR() == 11 && px.GetG() == 22 && px.GetB() == 33);

            const BYTE badDib[8] = {1, 2, 3, 4, 5, 6, 7, 8};
            CHECK(throws([&] { img.loadFromDibBytes(badDib, sizeof(badDib)); }));
        }

        // 4. RecentFiles 持久化、去重与上限
        const std::wstring appDir = (tmpRoot / L"appdata").wstring();
        {
            RecentFiles recent(appDir);
            for (int i = 0; i < 10; ++i) {
                recent.add(L"E:\\dir\\file_" + std::to_wstring(i) + L".png");
            }
            CHECK(recent.items().size() == RecentFiles::kMaxEntries);
            CHECK(recent.items().front() == L"E:\\dir\\file_9.png");

            recent.add(L"e:\\dir\\file_5.png");
            CHECK(recent.items().size() == RecentFiles::kMaxEntries);
            CHECK(recent.items().front() == L"e:\\dir\\file_5.png");

            RecentFiles reloaded(appDir);
            reloaded.load();
            CHECK(reloaded.items().size() == RecentFiles::kMaxEntries);
            CHECK(reloaded.items().front() == L"e:\\dir\\file_5.png");

            reloaded.remove(L"E:\\dir\\file_5.png");
            CHECK(reloaded.items().size() == RecentFiles::kMaxEntries - 1);
            reloaded.clear();
            CHECK(reloaded.items().empty());

            RecentFiles reloadedEmpty(appDir);
            reloadedEmpty.load();
            CHECK(reloadedEmpty.items().empty());

            FileUtil::writeAll(FileUtil::joinPath(appDir, L"recent.json"), "{broken json");
            reloadedEmpty.load();
            CHECK(reloadedEmpty.items().empty());
        }

        // 5. AutoSaveStore 崩溃自动恢复（剪贴板画布 & 文件画布）
        {
            AutoSaveStore store(appDir);
            CHECK(!store.hasRecovery());

            ImageResource clipSrc;
            {
                Gdiplus::Bitmap bmp(20, 20, PixelFormat32bppPARGB);
                Gdiplus::Graphics g(&bmp);
                g.Clear(Gdiplus::Color(255, 77, 88, 99));
                const std::filesystem::path seed = tmpRoot / L"autosave_seed.png";
                CLSID pngClsid{};
                UINT cnt = 0;
                UINT bytes = 0;
                Gdiplus::GetImageEncodersSize(&cnt, &bytes);
                std::vector<BYTE> buf(bytes);
                auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
                Gdiplus::GetImageEncoders(cnt, bytes, codecs);
                for (UINT i = 0; i < cnt; ++i) {
                    if (wcscmp(codecs[i].MimeType, L"image/png") == 0) {
                        pngClsid = codecs[i].Clsid;
                        break;
                    }
                }
                CHECK(bmp.Save(seed.c_str(), &pngClsid, nullptr) == Gdiplus::Ok);
                clipSrc.loadFromFile(seed.wstring());
            }

            AnnotationDocument clipDoc;
            clipDoc.reset(clipSrc.size(), L"", CanvasSource::Clipboard);
            store.saveSnapshot(clipDoc, clipSrc, L"");  // 无批注且未修改，不应写入
            CHECK(!store.hasRecovery());

            clipDoc.insert(0, std::make_unique<PointAnnotation>(clipDoc.allocateId(), PointI{2, 3}, L"崩溃前批注"));
            store.saveSnapshot(clipDoc, clipSrc, L"");
            CHECK(clipDoc.isClipboardCanvas());  // 不改变内存中的画布来源
            CHECK(store.hasRecovery());

            auto rec = store.loadRecovery();
            CHECK(rec.wasClipboard);
            CHECK(rec.originalProjectPath.empty());
            CHECK(rec.project.annotations.size() == 1);
            CHECK(rec.project.annotations[0]->comment() == L"崩溃前批注");
            ImageResource recImg;
            recImg.loadFromFile(rec.project.imagePath);
            CHECK(recImg.bitmap()->GetPixel(2, 3, &px) == Gdiplus::Ok);
            CHECK(px.GetR() == 77 && px.GetG() == 88 && px.GetB() == 99);

            const std::filesystem::path origImgPath = tmpRoot / L"orig_file.png";
            clipSrc.savePng(origImgPath.wstring());
            AnnotationDocument fileDoc;
            fileDoc.reset(clipSrc.size(), origImgPath.wstring(), CanvasSource::File);
            fileDoc.insert(0, std::make_unique<GlobalAnnotation>(fileDoc.allocateId(), L"文件恢复"));
            store.saveSnapshot(fileDoc, clipSrc, L"E:\\proj\\demo.ehproj");
            auto rec2 = store.loadRecovery();
            CHECK(!rec2.wasClipboard);
            CHECK(rec2.originalProjectPath == L"E:\\proj\\demo.ehproj");
            CHECK(rec2.project.annotations.size() == 1);

            store.clear();
            CHECK(!store.hasRecovery());
        }
    }

    std::filesystem::remove_all(tmpRoot, ec);
    Gdiplus::GdiplusShutdown(token);
}

static void testP2Features() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);

    const std::filesystem::path tmpRoot = std::filesystem::path(L"build") / L"test_p2_tmp";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    {
        // 1. 构造带高对比棋盘格区域的源图，测试马赛克打码与脱敏导出
        const std::filesystem::path srcPng = tmpRoot / L"shot.png";
        {
            Gdiplus::Bitmap bmp(120, 80, PixelFormat32bppARGB);
            Gdiplus::Graphics g(&bmp);
            g.Clear(Gdiplus::Color(255, 20, 40, 60));
            for (int y = 10; y < 34; ++y) {
                for (int x = 10; x < 34; ++x) {
                    const bool white = ((x + y) % 2) == 0;
                    bmp.SetPixel(x, y,
                                 white ? Gdiplus::Color(255, 240, 240, 240) : Gdiplus::Color(255, 16, 16, 16));
                }
            }
            // 同时绘制低对比度小控件用于高灵敏度识别测试
            Gdiplus::SolidBrush subtle(Gdiplus::Color(255, 42, 62, 82));
            g.FillRectangle(&subtle, 60, 20, 24, 16);

            CLSID pngClsid{};
            UINT cnt = 0;
            UINT bytes = 0;
            Gdiplus::GetImageEncodersSize(&cnt, &bytes);
            std::vector<BYTE> buf(bytes);
            auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
            Gdiplus::GetImageEncoders(cnt, bytes, codecs);
            for (UINT i = 0; i < cnt; ++i) {
                if (wcscmp(codecs[i].MimeType, L"image/png") == 0) {
                    pngClsid = codecs[i].Clsid;
                    break;
                }
            }
            CHECK(bmp.Save(srcPng.c_str(), &pngClsid, nullptr) == Gdiplus::Ok);
        }

        ImageResource img;
        img.loadFromFile(srcPng.wstring());

        AnnotationDocument doc;
        doc.reset(img.size(), srcPng.wstring(), CanvasSource::File);

        auto arrow = std::make_unique<ArrowAnnotation>(doc.allocateId(), PointI{10, 10}, PointI{60, 40});
        CHECK(arrow->hitTest(PointI{35, 25}, 2));
        CHECK(!arrow->hitTest(PointI{100, 70}, 2));
        arrow->translate(500, 500, doc.canvas());
        CHECK(arrow->end().x == 119 && arrow->end().y == 79);
        CHECK(arrow->start().x == 69 && arrow->start().y == 49);
        arrow->setEndpoints(PointI{10, 10}, PointI{50, 30}, doc.canvas());

        auto brush = std::make_unique<BrushAnnotation>(
            doc.allocateId(), std::vector<PointI>{PointI{15, 50}, PointI{35, 55}, PointI{55, 65}});
        CHECK(brush->hitTest(PointI{25, 52}, 2));
        CHECK(!brush->hitTest(PointI{100, 10}, 2));
        brush->translate(-10, -5, doc.canvas());
        CHECK(brush->points()[0] == PointI(5, 45));

        auto mosaic = std::make_unique<MosaicAnnotation>(doc.allocateId(), RectI{10, 10, 34, 34}, 12);
        CHECK(mosaic->hitTest(PointI{20, 20}, 0));

        doc.insert(0, std::move(arrow));
        doc.insert(1, std::move(brush));
        doc.insert(2, std::move(mosaic));
        CHECK(doc.hasMosaic());

        // 马赛克无需意见即可通过；箭头与画笔缺少意见应报 Error
        FeedbackValidator validator;
        CHECK(FeedbackValidator::hasErrors(validator.validate(doc)));
        doc.at(0)->setComment(L"箭头指向此处修改");
        doc.at(1)->setComment(L"圈出需要对齐的文字");
        CHECK(!FeedbackValidator::hasErrors(validator.validate(doc)));

        // 统计计数校验（且不会把箭头/画笔/马赛克误强转为 Region）
        AnnotationStatistics stats(doc);
        CHECK(stats.arrowCount() == 1 && stats.brushCount() == 1 && stats.mosaicCount() == 1);
        CHECK(stats.regionCount() == 0 && stats.pointCount() == 0 && stats.globalCount() == 0);

        // 项目保存与往返还原
        const std::filesystem::path projPath = tmpRoot / L"p2.ehproj";
        ProjectSerializer ser;
        ser.saveToFile(doc, img, projPath.wstring());
        auto loaded = ser.load(FileUtil::readAll(projPath.wstring()), projPath.wstring());
        AnnotationDocument doc2;
        ser.apply(loaded, doc2);
        CHECK(doc2.count() == 3);
        CHECK(doc2.at(0)->kind() == AnnotationKind::Arrow);
        CHECK(static_cast<ArrowAnnotation*>(doc2.at(0))->end() == PointI(50, 30));
        CHECK(doc2.at(1)->kind() == AnnotationKind::Brush);
        CHECK(static_cast<BrushAnnotation*>(doc2.at(1))->points().size() == 3);
        CHECK(doc2.at(2)->kind() == AnnotationKind::Mosaic);
        CHECK(static_cast<MosaicAnnotation*>(doc2.at(2))->rect() == RectI(10, 10, 34, 34));

        // 含马赛克导出包：同目录导出不能覆盖原图 shot.png，应写出 shot_redacted.png 并实际打码
        const auto sameDirBundle =
            FeedbackExporter().exportBundle(doc2, img, (tmpRoot / L"shot.feedback.json").wstring());
        CHECK(sameDirBundle.wroteCompanionImage);
        CHECK(sameDirBundle.imageFileName == L"shot_redacted.png");
        CHECK(JsonValue::parse(sameDirBundle.json).get("image").asString() == "shot_redacted.png");

        ImageResource origCheck;
        origCheck.loadFromFile(srcPng.wstring());
        Gdiplus::Color origPx;
        CHECK(origCheck.bitmap()->GetPixel(10, 10, &origPx) == Gdiplus::Ok);
        CHECK(origPx.GetR() == 240);  // 原图未被改写

        ImageResource redactedCheck;
        redactedCheck.loadFromFile(sameDirBundle.imagePath);
        Gdiplus::Color redPx0, redPx1, outsidePx;
        CHECK(redactedCheck.bitmap()->GetPixel(10, 10, &redPx0) == Gdiplus::Ok);
        CHECK(redactedCheck.bitmap()->GetPixel(11, 10, &redPx1) == Gdiplus::Ok);
        CHECK(redactedCheck.bitmap()->GetPixel(5, 5, &outsidePx) == Gdiplus::Ok);
        // 棋盘格(240, 16)经均值马赛克后应接近中间灰度且相邻像素一致
        CHECK(redPx0.GetR() == redPx1.GetR());
        CHECK(redPx0.GetR() > 80 && redPx0.GetR() < 180);
        CHECK(outsidePx.GetR() == 20 && outsidePx.GetG() == 40 && outsidePx.GetB() == 60);

        // 2. 智能选块灵敏度与矩形合并
        ImageResource sampleImg;
        sampleImg.createSample(SizeI{640, 420});
        const auto lowBlocks = BlockDetector().detect(sampleImg.bitmap(), BlockDetector::Sensitivity::Low);
        const auto medBlocks = BlockDetector().detect(sampleImg.bitmap(), BlockDetector::Sensitivity::Medium);
        const auto highBlocks = BlockDetector().detect(sampleImg.bitmap(), BlockDetector::Sensitivity::High);
        CHECK(!lowBlocks.empty() && !medBlocks.empty() && !highBlocks.empty());
        CHECK(BlockDetector::mergeRects({RectI{10, 20, 40, 50}, RectI{30, 10, 80, 60}}) == RectI(10, 10, 80, 60));
        CHECK(BlockDetector::mergeRects({}).isEmpty());

        // 3. CliRunner 脚本化接口
        CHECK(CliRunner::isCliInvocation({L"picture-editing.exe", L"--version"}));
        CHECK(!CliRunner::isCliInvocation({L"picture-editing.exe", L"demo.ehproj"}));

        std::ostringstream out, err;
        CHECK(CliRunner::run({L"picture-editing.exe", L"--help"}, out, err) == 0);
        CHECK(out.str().find("--export") != std::string::npos);

        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--version"}, out, err) == 0);
        CHECK(out.str().find("feedback-minimal-4") != std::string::npos);

        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--validate", projPath.wstring()}, out, err) == 0);
        CHECK(JsonValue::parse(out.str()).get("valid").asBool());

        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--stats", projPath.wstring()}, out, err) == 0);
        const JsonValue cliStats = JsonValue::parse(out.str());
        CHECK(cliStats.get("arrows").asInt() == 1);
        CHECK(cliStats.get("brushes").asInt() == 1);
        CHECK(cliStats.get("mosaics").asInt() == 1);

        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--export", projPath.wstring()}, out, err) == 0);
        CHECK(JsonValue::parse(out.str()).get("schemaVersion").asString() == "feedback-minimal-4");

        const std::filesystem::path cliJsonOut = tmpRoot / L"cli_out" / L"result.feedback.json";
        const std::filesystem::path cliPreviewOut = tmpRoot / L"cli_out" / L"preview.png";
        std::filesystem::create_directories(cliJsonOut.parent_path(), ec);
        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--export", projPath.wstring(), L"--out", cliJsonOut.wstring(),
                              L"--preview", cliPreviewOut.wstring()},
                             out, err) == 0);
        CHECK(std::filesystem::exists(cliJsonOut));
        CHECK(std::filesystem::exists(tmpRoot / L"cli_out" / L"result.png"));
        CHECK(std::filesystem::exists(cliPreviewOut));

        // 含空意见箭头时 --validate 应返回退出码 2
        doc2.at(0)->setComment(L"");
        const std::filesystem::path badProj = tmpRoot / L"bad.ehproj";
        ser.saveToFile(doc2, img, badProj.wstring());
        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--validate", badProj.wstring()}, out, err) == 2);
        CHECK(!JsonValue::parse(out.str()).get("valid").asBool());

        out.str("");
        err.str("");
        CHECK(CliRunner::run({L"picture-editing.exe", L"--unknown"}, out, err) == 1);
    }

    std::filesystem::remove_all(tmpRoot, ec);
    Gdiplus::GdiplusShutdown(token);
}

static void testOfficial014Sync() {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    CHECK(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    if (token == 0) {
        return;
    }

    const std::filesystem::path tmpRoot =
        std::filesystem::temp_directory_path() / L"PictureEditing_014_Test";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);

    {
        // 1. 8向拉伸、Shift等比缩放与边界停止
        RegionAnnotation r(1, RectI(100, 100, 200, 150), L"测试框");
        CHECK(r.hitHandle(PointI(150, 100), 3) == RegionAnnotation::Handle::Top);
        CHECK(r.hitHandle(PointI(200, 125), 3) == RegionAnnotation::Handle::Right);
        r.resizeTarget(RegionAnnotation::Handle::Right, PointI(260, 125), SizeI(400, 300), false);
        CHECK(r.target().width() == 160 && r.target().height() == 50);

        RegionAnnotation rAspect(2, RectI(100, 100, 200, 150), L"等比");
        rAspect.resizeTarget(RegionAnnotation::Handle::BottomRight, PointI(300, 200), SizeI(400, 300), true);
        CHECK(rAspect.target().width() == 200 && rAspect.target().height() == 100);
        // 超出画布边界时按等比停在边界内
        rAspect.resizeTarget(RegionAnnotation::Handle::BottomRight, PointI(900, 900), SizeI(400, 300), true);
        CHECK(rAspect.target().x2 <= 400 && rAspect.target().y2 <= 300);
        CHECK(std::abs(static_cast<double>(rAspect.target().width()) / rAspect.target().height() - 2.0) < 0.05);

        // 2. 可撤销的全部复原位移 + 重叠优先小组件命中
        AnnotationDocument doc;
        doc.reset(SizeI(600, 400), L"", CanvasSource::Sample);
        auto outer = std::make_unique<RegionAnnotation>(doc.allocateId(), RectI(50, 50, 350, 300), L"外框");
        outer->moveTarget(30, 20, doc.canvas());
        auto inner = std::make_unique<RegionAnnotation>(doc.allocateId(), RectI(100, 100, 180, 160), L"内框");
        inner->moveTarget(15, 10, doc.canvas());
        const int innerId = inner->id();
        doc.insert(0, std::move(outer));
        doc.insert(1, std::move(inner));
        CHECK(doc.hitTest(PointI(140, 130), 2)->id() == innerId);

        CommandHistory history;
        CHECK(doc.hasMovedRegions());
        history.execute(std::make_unique<ResetAllMovementsCommand>(), doc);
        CHECK(!doc.hasMovedRegions());
        CHECK(history.undo(doc));
        CHECK(doc.hasMovedRegions());
        CHECK(history.redo(doc));
        CHECK(!doc.hasMovedRegions());

        // 3. 智能选块嵌套候选列表按面积升序
        const std::vector<RectI> blocks = {RectI(0, 0, 300, 300), RectI(20, 20, 120, 120), RectI(40, 40, 80, 80)};
        const std::vector<int> hits = BlockDetector::hitAll(blocks, PointI(60, 60));
        CHECK(hits.size() == 3 && hits[0] == 2 && hits[1] == 1 && hits[2] == 0);

        // 4. 贴图批注：旋转 15° 吸附、空意见通过校验、feedback-minimal-4 导出、.ehproj 往返与 32 张上限
        ImageResource baseImg;
        baseImg.createSample(SizeI(600, 400));
        const std::filesystem::path stickerPath = tmpRoot / L"sticker.png";
        {
            ImageResource stickerImg;
            stickerImg.createSample(SizeI(120, 80));
            stickerImg.savePng(stickerPath.wstring());
        }
        auto stickerBmp = ImageResource::loadBitmapFromFile(stickerPath.wstring());
        CHECK(stickerBmp != nullptr && stickerBmp->GetWidth() == 120 && stickerBmp->GetHeight() == 80);

        AnnotationDocument embDoc;
        embDoc.reset(SizeI(600, 400), L"", CanvasSource::Sample);
        auto emb = std::make_unique<EmbeddedImageAnnotation>(embDoc.allocateId(), stickerPath.wstring(), L"sticker.png",
                                                             SizeI(120, 80), RectI(100, 80, 220, 160), 0.0, stickerBmp);
        emb->setRotationDeg(23.0, true);  // Shift 15° 吸附 -> 30°
        CHECK(std::abs(emb->rotationDeg() - 30.0) < 0.01);
        embDoc.insert(0, std::move(emb));

        // 贴图文字说明可留空（官方 0.14.20）
        const auto embIssues = FeedbackValidator().validate(embDoc);
        CHECK(!FeedbackValidator::hasErrors(embIssues));

        const JsonValue fb = FeedbackExporter().build(embDoc, L"sample.png");
        CHECK(fb.get("objects").size() == 1);
        const JsonValue& fbObj = fb.get("objects").at(0);
        CHECK(fbObj.get("kind").asString() == "region");
        CHECK(fbObj.has("embeddedImage"));
        CHECK(fbObj.get("embeddedImage").get("name").asString() == "sticker.png");
        CHECK(fbObj.get("embeddedImage").get("naturalWidth").asInt() == 120);
        CHECK(std::abs(fbObj.get("embeddedImage").get("rotation").asNumber() - 30.0) < 0.01);
        CHECK(fbObj.get("embeddedImage").get("relativeRect").has("x1"));

        // .ehproj 往返保留旋转角度与贴图位图
        const std::filesystem::path projPath = tmpRoot / L"emb.ehproj";
        ProjectSerializer ser;
        ser.saveToFile(embDoc, baseImg, projPath.wstring());
        auto loaded = ser.load(FileUtil::readAll(projPath.wstring()), projPath.wstring());
        AnnotationDocument embDoc2;
        ser.apply(loaded, embDoc2);
        CHECK(embDoc2.embeddedImageCount() == 1);
        const auto* emb2 = static_cast<const EmbeddedImageAnnotation*>(embDoc2.at(0));
        CHECK(std::abs(emb2->rotationDeg() - 30.0) < 0.01);
        CHECK(emb2->bitmap() != nullptr);

        // 渲染带批注图 & 隐藏批注模式 & 无损 PNG 编码
        auto annotated = baseImg.renderAnnotatedBitmap(embDoc2);
        CHECK(annotated != nullptr && annotated->GetWidth() == 600);
        CHECK(!ImageResource::encodePngBytes(annotated.get()).empty());
        {
            Gdiplus::Bitmap hiddenOut(600, 400, PixelFormat32bppPARGB);
            Gdiplus::Graphics g(&hiddenOut);
            embDoc2.render(g, ViewTransform{1.0, 0.0, 0.0}, baseImg.bitmap(), -1, 1.0f, true);
            CHECK(hiddenOut.GetLastStatus() == Gdiplus::Ok);
        }

        // 32 张贴图上限检查
        for (int i = 1; i < EmbeddedImageAnnotation::kMaxPerDocument; ++i) {
            embDoc2.insert(embDoc2.count(), std::make_unique<EmbeddedImageAnnotation>(
                                                embDoc2.allocateId(), stickerPath.wstring(), L"s.png", SizeI(120, 80),
                                                RectI(10, 10, 50, 50), 0.0, stickerBmp));
        }
        bool threwLimit = false;
        try {
            embDoc2.insert(embDoc2.count(), std::make_unique<EmbeddedImageAnnotation>(
                                                embDoc2.allocateId(), stickerPath.wstring(), L"s.png", SizeI(120, 80),
                                                RectI(10, 10, 50, 50), 0.0, stickerBmp));
        } catch (const DocumentError&) {
            threwLimit = true;
        }
        CHECK(threwLimit);

        // 5. 图片格式错误细分（官方 0.14.11）
        const std::filesystem::path badFmtPath = tmpRoot / L"fake.png";
        FileUtil::writeAll(badFmtPath.wstring(), "not a real image payload");
        bool threwUnknownFmt = false;
        try {
            ImageResource::loadBitmapFromFile(badFmtPath.wstring());
        } catch (const std::runtime_error& e) {
            threwUnknownFmt = std::string(e.what()).find("格式") != std::string::npos;
        }
        CHECK(threwUnknownFmt);
    }

    std::filesystem::remove_all(tmpRoot, ec);
    Gdiplus::GdiplusShutdown(token);
}

int main() {
    testJson();
    testDocumentAndCommands();
    testValidatorAndExport();
    testStatistics();
    testBlockDetectorAndPreview();
    testStressOperations();
    testOopRefactors();
    testP0PersistenceAndExport();
    testP1ExperienceAndPerformance();
    testP2Features();
    testOfficial014Sync();
    std::printf("%d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
