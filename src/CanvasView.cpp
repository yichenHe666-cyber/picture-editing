#include "CanvasView.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>

#include "Win32Helper.h"

using namespace Gdiplus;

CanvasView::CanvasView(AnnotationDocument& doc, CommandHistory& history, ImageResource& image)
    : doc_(doc), history_(history), image_(image) {}

CanvasView::~CanvasView() = default;

void CanvasView::resetSmartHoverState() {
    hoverBlockIndex_ = -1;
    smartCandidates_.clear();
    smartCandidatePos_ = 0;
    smartSelectedIndices_.clear();
}

void CanvasView::notifyStatus(const std::wstring& msg) const {
    if (listener_ != nullptr) {
        listener_->onStatusMessage(msg);
    }
}

bool CanvasView::createChild(HINSTANCE instance, HWND parent) {
    const wchar_t* className = L"PictureEditingCanvas";
    if (!registerClass(instance, className, nullptr, LoadCursorW(nullptr, IDC_ARROW))) {
        return false;
    }
    if (create(instance, className, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, WS_EX_CLIENTEDGE, 0, 0, 100, 100,
               parent, nullptr) == nullptr) {
        return false;
    }
    dpi_ = DpiHelper::windowDpi(hwnd());
    return true;
}

void CanvasView::setTool(Tool tool) {
    cancelInteraction();
    tool_ = tool;
    resetSmartHoverState();
    if (tool_ == Tool::SmartRegion) {
        ensureSmartBlocks();
    }
    static const wchar_t* hints[] = {
        L"选择：点击批注选中，拖动移动，8向手柄缩放（Shift 等比），贴图顶部圆点旋转（Shift 15°）",
        L"点批注：在图中单击添加一个指向点",
        L"框批注：按住左键拖出要修改的区域",
        L"智能选块：滚轮切换候选层级，单击框选，拖动可直接拉子框，Shift+单击多选",
        L"大爆炸：拖动框批注移到新位置，8向手柄缩放（Shift 等比），重叠处优先小组件",
        L"箭头：按住左键从起点拖到目标位置绘制指示箭头",
        L"画笔：按住左键自由手绘批注轨迹",
        L"马赛克：按住左键拖出敏感区域进行打码脱敏",
    };
    std::wstring msg = hints[static_cast<int>(tool)];
    if (tool_ == Tool::SmartRegion) {
        msg += L"（已识别 " + std::to_wstring(smartBlocks_.size()) + L" 个候选区块）";
    }
    notifyStatus(msg);
    invalidate();
}

void CanvasView::clearSmartBlockCache() {
    smartBlocks_.clear();
    smartBlocksReady_ = false;
    resetSmartHoverState();
    invalidateImageCache();
}

void CanvasView::setSmartSensitivity(BlockDetector::Sensitivity sensitivity) {
    if (smartSensitivity_ == sensitivity) {
        return;
    }
    smartSensitivity_ = sensitivity;
    smartBlocks_.clear();
    smartBlocksReady_ = false;
    resetSmartHoverState();
    if (tool_ == Tool::SmartRegion) {
        ensureSmartBlocks();
        notifyStatus(L"智能选块灵敏度已切换，已识别 " + std::to_wstring(smartBlocks_.size()) + L" 个候选区块");
        invalidate();
    }
}

void CanvasView::invalidateImageCache() {
    scaledCache_.reset();
    scaledCacheRevision_ = 0;
    scaledCacheW_ = 0;
    scaledCacheH_ = 0;
}

void CanvasView::setDpi(UINT dpi) {
    if (dpi > 0 && dpi != dpi_) {
        dpi_ = dpi;
        invalidate();
    }
}

void CanvasView::ensureSmartBlocks() {
    if (smartBlocksReady_ || !image_.isLoaded()) {
        return;
    }
    smartBlocks_ = BlockDetector().detect(image_.bitmap(), smartSensitivity_);
    smartBlocksReady_ = true;
}

void CanvasView::select(int id) {
    if (doc_.findById(id) == nullptr) {
        id = -1;
    }
    if (selectedId_ != id) {
        selectedId_ = id;
        invalidate();
    }
}

void CanvasView::changeSelection(int id) {
    select(id);
    if (listener_ != nullptr) {
        listener_->onSelectionChanged(selectedId_);
    }
}

PointI CanvasView::clientCenter() const {
    RECT rc{};
    GetClientRect(hwnd(), &rc);
    return PointI(rc.right / 2, rc.bottom / 2);
}

void CanvasView::fitToWindow() {
    RECT rc{};
    GetClientRect(hwnd(), &rc);
    const SizeI img = doc_.canvas();
    if (img.isEmpty() || rc.right <= 0 || rc.bottom <= 0) {
        return;
    }
    const double margin = 24.0 * DpiHelper::scaleFactor(dpi_);
    const double sx = (rc.right - margin * 2) / img.width;
    const double sy = (rc.bottom - margin * 2) / img.height;
    view_.scale = std::clamp(std::min(sx, sy), kMinZoom, 1.0);
    view_.offsetX = (rc.right - img.width * view_.scale) / 2.0;
    view_.offsetY = (rc.bottom - img.height * view_.scale) / 2.0;
    invalidate();
}

void CanvasView::toggleActualSizeAndFit() {
    if (std::abs(view_.scale - 1.0) < 0.02) {
        fitToWindow();
        notifyStatus(L"已适应窗口");
    } else {
        const PointI c = clientCenter();
        zoomAt(1.0, c.x, c.y);
    }
}

void CanvasView::setHideAnnotations(bool hide) {
    if (hideAnnotations_ != hide) {
        hideAnnotations_ = hide;
        notifyStatus(hide ? L"已隐藏批注（保留贴图画面）" : L"已显示批注");
        invalidate();
    }
}

void CanvasView::zoomAt(double newScale, int screenX, int screenY) {
    newScale = std::clamp(newScale, kMinZoom, kMaxZoom);
    // 保持光标下的图像点不动
    const double imgX = (screenX - view_.offsetX) / view_.scale;
    const double imgY = (screenY - view_.offsetY) / view_.scale;
    view_.scale = newScale;
    view_.offsetX = screenX - imgX * newScale;
    view_.offsetY = screenY - imgY * newScale;
    invalidate();
    notifyStatus(L"缩放 " + std::to_wstring(static_cast<int>(std::lround(newScale * 100))) + L"%");
}

void CanvasView::zoomBy(double factor) {
    const PointI c = clientCenter();
    zoomAt(view_.scale * factor, c.x, c.y);
}

void CanvasView::cancelInteraction() {
    if (drag_ == Drag::None) {
        return;
    }
    // 撤回拖动中的未提交修改
    if (before_ && doc_.findById(before_->id()) != nullptr) {
        const int index = doc_.indexOf(before_->id());
        doc_.remove(before_->id());
        doc_.insert(static_cast<size_t>(index), std::move(before_));
    }
    before_.reset();
    brushDraft_.clear();
    drag_ = Drag::None;
    dragChanged_ = false;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    invalidate();
}

int CanvasView::tolerance() const {
    return std::max(2, static_cast<int>(std::ceil(6.0 * DpiHelper::scaleFactor(dpi_) / view_.scale)));
}

// ------------------------------------------------------------------ 绘制

void CanvasView::paint() {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd(), &ps);
    RECT rc{};
    GetClientRect(hwnd(), &rc);
    const int w = std::max(1, static_cast<int>(rc.right));
    const int h = std::max(1, static_cast<int>(rc.bottom));

    if (!backBuffer_ || static_cast<int>(backBuffer_->GetWidth()) != w ||
        static_cast<int>(backBuffer_->GetHeight()) != h) {
        backBuffer_ = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
    }
    {
        Graphics g(backBuffer_.get());
        paintScene(g, w, h);
    }
    Graphics screen(hdc);
    screen.DrawImage(backBuffer_.get(), 0, 0, w, h);
    EndPaint(hwnd(), &ps);
}

void CanvasView::drawBaseImage(Graphics& g, int viewW, int viewH, const RectF& imgRect) {
    const REAL visL = std::max(0.0f, imgRect.X);
    const REAL visT = std::max(0.0f, imgRect.Y);
    const REAL visR = std::min(static_cast<REAL>(viewW), imgRect.X + imgRect.Width);
    const REAL visB = std::min(static_cast<REAL>(viewH), imgRect.Y + imgRect.Height);
    if (visR <= visL || visB <= visT || imgRect.Width <= 0.0f || imgRect.Height <= 0.0f) {
        return;
    }

    const int targetW = std::max(1, static_cast<int>(std::lround(imgRect.Width)));
    const int targetH = std::max(1, static_cast<int>(std::lround(imgRect.Height)));
    const bool useCache = view_.scale < 2.0 && static_cast<long long>(targetW) * targetH <= 16000000LL;

    if (useCache) {
        if (!scaledCache_ || scaledCacheRevision_ != image_.revision() || scaledCacheW_ != targetW ||
            scaledCacheH_ != targetH) {
            auto cache = std::make_unique<Bitmap>(targetW, targetH, PixelFormat32bppPARGB);
            if (cache->GetLastStatus() == Ok) {
                Graphics cg(cache.get());
                cg.SetInterpolationMode(InterpolationModeHighQualityBilinear);
                cg.SetPixelOffsetMode(PixelOffsetModeHalf);
                cg.DrawImage(image_.bitmap(), 0, 0, targetW, targetH);
                scaledCache_ = std::move(cache);
                scaledCacheRevision_ = image_.revision();
                scaledCacheW_ = targetW;
                scaledCacheH_ = targetH;
            }
        }
        if (scaledCache_) {
            const REAL sx1 =
                std::clamp((visL - imgRect.X) * static_cast<REAL>(scaledCacheW_) / imgRect.Width, 0.0f,
                           static_cast<REAL>(scaledCacheW_));
            const REAL sy1 =
                std::clamp((visT - imgRect.Y) * static_cast<REAL>(scaledCacheH_) / imgRect.Height, 0.0f,
                           static_cast<REAL>(scaledCacheH_));
            const REAL sx2 =
                std::clamp((visR - imgRect.X) * static_cast<REAL>(scaledCacheW_) / imgRect.Width, sx1,
                           static_cast<REAL>(scaledCacheW_));
            const REAL sy2 =
                std::clamp((visB - imgRect.Y) * static_cast<REAL>(scaledCacheH_) / imgRect.Height, sy1,
                           static_cast<REAL>(scaledCacheH_));
            g.SetInterpolationMode(InterpolationModeNearestNeighbor);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.DrawImage(scaledCache_.get(), RectF(visL, visT, visR - visL, visB - visT), sx1, sy1, sx2 - sx1,
                        sy2 - sy1, UnitPixel);
            return;
        }
    }

    const int srcW = doc_.canvas().width;
    const int srcH = doc_.canvas().height;
    const int ix1 = std::clamp(static_cast<int>(std::floor((visL - imgRect.X) / view_.scale)), 0, srcW);
    const int iy1 = std::clamp(static_cast<int>(std::floor((visT - imgRect.Y) / view_.scale)), 0, srcH);
    const int ix2 = std::clamp(static_cast<int>(std::ceil((visR - imgRect.X) / view_.scale)), ix1, srcW);
    const int iy2 = std::clamp(static_cast<int>(std::ceil((visB - imgRect.Y) / view_.scale)), iy1, srcH);
    if (ix2 <= ix1 || iy2 <= iy1) {
        return;
    }
    const RectF subDst = view_.toScreen(RectI(ix1, iy1, ix2, iy2));
    g.SetInterpolationMode(view_.scale >= 2.0 ? InterpolationModeNearestNeighbor : InterpolationModeHighQualityBilinear);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(image_.bitmap(), subDst, static_cast<REAL>(ix1), static_cast<REAL>(iy1),
                static_cast<REAL>(ix2 - ix1), static_cast<REAL>(iy2 - iy1), UnitPixel);
}

void CanvasView::paintScene(Graphics& g, int width, int height) {
    g.Clear(Color(255, 60, 63, 70));
    const float dpiScale = DpiHelper::scaleFactor(dpi_);
    if (!doc_.hasCanvas() || !image_.isLoaded()) {
        FontFamily family(L"Microsoft YaHei");
        Font font(&family, 16.0f * dpiScale, FontStyleRegular, UnitPixel);
        SolidBrush brush(Color(255, 200, 200, 200));
        StringFormat format;
        format.SetAlignment(StringAlignmentCenter);
        format.SetLineAlignment(StringAlignmentCenter);
        g.DrawString(L"文件 → 打开图片（Ctrl+O），或 文件 → 新建示例画布（Ctrl+N）", -1, &font,
                     RectF(0, 0, static_cast<REAL>(width), static_cast<REAL>(height)), &format, &brush);
        return;
    }

    const RectF imgRect = view_.toScreen(RectI(0, 0, doc_.canvas().width, doc_.canvas().height));
    const REAL shadowOff = 4.0f * dpiScale;
    SolidBrush shadow(Color(90, 0, 0, 0));
    g.FillRectangle(&shadow, imgRect.X + shadowOff, imgRect.Y + shadowOff, imgRect.Width, imgRect.Height);
    drawBaseImage(g, width, height, imgRect);

    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);

    doc_.render(g, view_, image_.bitmap(), selectedId_, dpiScale, hideAnnotations_);

    if (drag_ == Drag::CreateRegion || drag_ == Drag::CreateMosaic) {
        const RectF rc = view_.toScreen(RectI::fromPoints(dragImage_, lastImage_));
        const bool isMosaic = (drag_ == Drag::CreateMosaic);
        Pen pen(isMosaic ? Color(235, 71, 85, 105) : Color(255, 37, 99, 235), 1.5f * dpiScale);
        pen.SetDashStyle(DashStyleDash);
        SolidBrush fill(isMosaic ? Color(55, 71, 85, 105) : Color(40, 37, 99, 235));
        g.FillRectangle(&fill, rc);
        g.DrawRectangle(&pen, rc);
    } else if (drag_ == Drag::CreateArrow) {
        Pen pen(Color(240, 239, 68, 68), 3.0f * dpiScale);
        pen.SetStartCap(LineCapRound);
        AdjustableArrowCap cap(6.0f, 5.0f, TRUE);
        pen.SetCustomEndCap(&cap);
        g.DrawLine(&pen, view_.toScreen(dragImage_), view_.toScreen(lastImage_));
    } else if (drag_ == Drag::CreateBrush && brushDraft_.size() >= 2) {
        std::vector<PointF> pts;
        pts.reserve(brushDraft_.size());
        for (const PointI& pt : brushDraft_) {
            pts.push_back(view_.toScreen(pt));
        }
        Pen pen(Color(235, 168, 85, 247), 3.0f * dpiScale);
        pen.SetLineJoin(LineJoinRound);
        pen.SetStartCap(LineCapRound);
        pen.SetEndCap(LineCapRound);
        g.DrawLines(&pen, pts.data(), static_cast<INT>(pts.size()));
    } else if (tool_ == Tool::SmartRegion) {
        if (!smartSelectedIndices_.empty()) {
            std::vector<RectI> selectedRects;
            selectedRects.reserve(smartSelectedIndices_.size());
            Pen selPen(Color(255, 16, 185, 129), 2.0f * dpiScale);
            SolidBrush selFill(Color(65, 16, 185, 129));
            for (int idx : smartSelectedIndices_) {
                if (idx >= 0 && static_cast<size_t>(idx) < smartBlocks_.size()) {
                    const RectI& r = smartBlocks_[static_cast<size_t>(idx)];
                    selectedRects.push_back(r);
                    const RectF rc = view_.toScreen(r);
                    g.FillRectangle(&selFill, rc);
                    g.DrawRectangle(&selPen, rc);
                }
            }
            if (selectedRects.size() >= 2) {
                const RectF mergedRc = view_.toScreen(BlockDetector::mergeRects(selectedRects));
                Pen unionPen(Color(255, 245, 158, 11), 2.0f * dpiScale);
                unionPen.SetDashStyle(DashStyleDash);
                g.DrawRectangle(&unionPen, mergedRc);
            }
        }
        if (hoverBlockIndex_ >= 0 && static_cast<size_t>(hoverBlockIndex_) < smartBlocks_.size()) {
            const RectF rc = view_.toScreen(smartBlocks_[static_cast<size_t>(hoverBlockIndex_)]);
            Pen pen(Color(255, 16, 185, 129), 2.0f * dpiScale);
            pen.SetDashStyle(DashStyleDash);
            SolidBrush fill(Color(45, 16, 185, 129));
            g.FillRectangle(&fill, rc);
            g.DrawRectangle(&pen, rc);
        }
    }
}

// ------------------------------------------------------------------ 交互

void CanvasView::addNewAnnotation(std::unique_ptr<Annotation> annotation) {
    const int id = annotation->id();
    history_.execute(std::make_unique<AddAnnotationCommand>(std::move(annotation)), doc_);
    changeSelection(id);
    if (listener_ != nullptr) {
        listener_->onAnnotationCreated(id);
    }
}

void CanvasView::createPointAt(PointI p) {
    addNewAnnotation(std::make_unique<PointAnnotation>(doc_.allocateId(), p));
}

void CanvasView::createSmartRegionAt(PointI imgPt, bool shiftDown) {
    ensureSmartBlocks();
    const RectI* hitBlock = nullptr;
    if (hoverBlockIndex_ >= 0 && static_cast<size_t>(hoverBlockIndex_) < smartBlocks_.size() &&
        smartBlocks_[static_cast<size_t>(hoverBlockIndex_)].contains(imgPt)) {
        hitBlock = &smartBlocks_[static_cast<size_t>(hoverBlockIndex_)];
    } else {
        hitBlock = BlockDetector::hitSmallest(smartBlocks_, imgPt);
    }
    const int hitIdx = hitBlock != nullptr ? static_cast<int>(hitBlock - smartBlocks_.data()) : -1;

    if (shiftDown) {
        if (hitIdx < 0) {
            notifyStatus(L"光标下未检测到界面区块");
            return;
        }
        auto it = std::find(smartSelectedIndices_.begin(), smartSelectedIndices_.end(), hitIdx);
        if (it != smartSelectedIndices_.end()) {
            smartSelectedIndices_.erase(it);
        } else {
            smartSelectedIndices_.push_back(hitIdx);
        }
        notifyStatus(L"已多选 " + std::to_wstring(smartSelectedIndices_.size()) +
                     L" 个区块（按 Enter 或松开 Shift 单击合并生成框批注，Esc 取消）");
        invalidate();
        return;
    }

    if (!smartSelectedIndices_.empty()) {
        if (hitIdx >= 0 &&
            std::find(smartSelectedIndices_.begin(), smartSelectedIndices_.end(), hitIdx) == smartSelectedIndices_.end()) {
            smartSelectedIndices_.push_back(hitIdx);
        }
        commitSmartSelection();
        return;
    }

    if (hitBlock != nullptr) {
        const RectI clamped = hitBlock->clamped(doc_.canvas());
        if (clamped.width() >= RegionAnnotation::kMinSize && clamped.height() >= RegionAnnotation::kMinSize) {
            addNewAnnotation(std::make_unique<RegionAnnotation>(doc_.allocateId(), clamped));
            return;
        }
    }
    notifyStatus(L"光标下未检测到界面区块，可改用“框批注”手动框选");
}

bool CanvasView::commitSmartSelection() {
    if (smartSelectedIndices_.empty()) {
        return false;
    }
    std::vector<RectI> rects;
    rects.reserve(smartSelectedIndices_.size());
    for (int idx : smartSelectedIndices_) {
        if (idx >= 0 && static_cast<size_t>(idx) < smartBlocks_.size()) {
            rects.push_back(smartBlocks_[static_cast<size_t>(idx)]);
        }
    }
    smartSelectedIndices_.clear();
    const RectI merged = BlockDetector::mergeRects(rects).clamped(doc_.canvas());
    if (merged.width() < RegionAnnotation::kMinSize || merged.height() < RegionAnnotation::kMinSize) {
        invalidate();
        return false;
    }
    addNewAnnotation(std::make_unique<RegionAnnotation>(doc_.allocateId(), merged));
    return true;
}

void CanvasView::createRegion(const RectI& rect) {
    const RectI r = rect.clamped(doc_.canvas());
    if (r.width() < RegionAnnotation::kMinSize || r.height() < RegionAnnotation::kMinSize) {
        notifyStatus(L"框选区域过小（边长至少 4 像素），已忽略");
        invalidate();
        return;
    }
    addNewAnnotation(std::make_unique<RegionAnnotation>(doc_.allocateId(), r));
}

void CanvasView::createArrow(PointI start, PointI end) {
    const SizeI canvas = doc_.canvas();
    const PointI s = start.clamped(canvas);
    const PointI e = end.clamped(canvas);
    const long long dx = static_cast<long long>(e.x) - s.x;
    const long long dy = static_cast<long long>(e.y) - s.y;
    if (dx * dx + dy * dy < static_cast<long long>(ArrowAnnotation::kMinLength) * ArrowAnnotation::kMinLength) {
        notifyStatus(L"箭头长度过短，已忽略");
        invalidate();
        return;
    }
    addNewAnnotation(std::make_unique<ArrowAnnotation>(doc_.allocateId(), s, e));
}

void CanvasView::createBrush(std::vector<PointI> points) {
    if (points.size() < 2) {
        notifyStatus(L"画笔轨迹过短，已忽略");
        invalidate();
        return;
    }
    addNewAnnotation(std::make_unique<BrushAnnotation>(doc_.allocateId(), std::move(points)));
}

void CanvasView::createMosaic(const RectI& rect) {
    const RectI r = rect.clamped(doc_.canvas());
    if (r.width() < MosaicAnnotation::kMinSize || r.height() < MosaicAnnotation::kMinSize) {
        notifyStatus(L"马赛克区域过小（边长至少 4 像素），已忽略");
        invalidate();
        return;
    }
    addNewAnnotation(
        std::make_unique<MosaicAnnotation>(doc_.allocateId(), r, MosaicAnnotation::kDefaultBlockSize));
}

void CanvasView::startSelectOrExplodeDrag(PointI imgPt) {
    // 先检查选中框/贴图的旋转和 8 向缩放手柄
    Annotation* selected = doc_.findById(selectedId_);
    if (selected != nullptr && selected->kind() == AnnotationKind::EmbeddedImage) {
        auto* emb = static_cast<EmbeddedImageAnnotation*>(selected);
        if (emb->hitRotateHandle(imgPt, tolerance(), view_.scale, DpiHelper::scaleFactor(dpi_))) {
            beginEdit(emb, Drag::RotateEmbedded);
            SetCapture(hwnd());
            return;
        }
        handle_ = emb->hitHandle(imgPt, tolerance());
        if (handle_ != RegionAnnotation::Handle::None) {
            beginEdit(emb, Drag::ResizeEmbedded);
            SetCapture(hwnd());
            return;
        }
    } else if (selected != nullptr && selected->kind() == AnnotationKind::Region) {
        auto* selRegion = static_cast<RegionAnnotation*>(selected);
        handle_ = selRegion->hitHandle(imgPt, tolerance());
        if (handle_ != RegionAnnotation::Handle::None) {
            beginEdit(selRegion, Drag::ResizeRegion);
            SetCapture(hwnd());
            return;
        }
    }

    Annotation* hit = doc_.hitTest(imgPt, tolerance());
    if (hit == nullptr) {
        changeSelection(-1);
        drag_ = Drag::Pan;  // 空白处拖动 = 平移
        SetCapture(hwnd());
        return;
    }
    changeSelection(hit->id());
    if (hit->kind() == AnnotationKind::Region) {
        beginEdit(hit, Drag::MoveRegion);
        SetCapture(hwnd());
    } else if ((tool_ == Tool::Select || hit->kind() == AnnotationKind::EmbeddedImage) && hit->hasGeometry()) {
        beginEdit(hit, Drag::MoveAnnotation);
        SetCapture(hwnd());
    } else {
        drag_ = Drag::None;
    }
}

void CanvasView::updateSmartHover(int x, int y, bool resetLevel) {
    if (tool_ != Tool::SmartRegion || !doc_.hasCanvas()) {
        return;
    }
    const PointI p = view_.toImage(x, y);
    std::vector<int> candidates = BlockDetector::hitAll(smartBlocks_, p);
    const bool listChanged = (candidates != smartCandidates_);
    smartCandidates_ = std::move(candidates);
    if (smartCandidates_.empty()) {
        smartCandidatePos_ = 0;
        if (hoverBlockIndex_ != -1) {
            hoverBlockIndex_ = -1;
            invalidate();
        }
        return;
    }
    if (resetLevel && listChanged) {
        smartCandidatePos_ = 0;
    } else if (smartCandidatePos_ >= static_cast<int>(smartCandidates_.size())) {
        smartCandidatePos_ = 0;
    }
    const int nextIdx = smartCandidates_[static_cast<size_t>(smartCandidatePos_)];
    if (nextIdx != hoverBlockIndex_) {
        hoverBlockIndex_ = nextIdx;
        invalidate();
    }
}

void CanvasView::cycleSmartCandidate(int step) {
    if (smartCandidates_.size() <= 1) {
        return;
    }
    const int n = static_cast<int>(smartCandidates_.size());
    smartCandidatePos_ = ((smartCandidatePos_ + step) % n + n) % n;
    hoverBlockIndex_ = smartCandidates_[static_cast<size_t>(smartCandidatePos_)];
    notifyStatus(L"智能选块候选层级 " + std::to_wstring(smartCandidatePos_ + 1) + L"/" + std::to_wstring(n) +
                 L"（滚轮循环切换，单击确认，拖动拉子框）");
    invalidate();
}

void CanvasView::beginEdit(Annotation* a, Drag drag) {
    before_ = a->clone();
    drag_ = drag;
    dragChanged_ = false;
}

void CanvasView::commitEdit(const wchar_t* description) {
    Annotation* current = before_ ? doc_.findById(before_->id()) : nullptr;
    if (current != nullptr && dragChanged_) {
        history_.record(std::make_unique<ModifyAnnotationCommand>(std::move(before_), current->clone(), description));
        doc_.notifyChanged();
    }
    before_.reset();
}

void CanvasView::onButtonDown(int x, int y, bool middle, bool shiftDown) {
    SetFocus(hwnd());
    if (!doc_.hasCanvas()) {
        return;
    }
    dragScreen_ = POINT{x, y};
    dragImage_ = view_.toImage(x, y);
    lastImage_ = dragImage_;

    if (middle || spaceDown_) {
        drag_ = Drag::Pan;
        SetCapture(hwnd());
        return;
    }

    switch (tool_) {
        case Tool::Point:
            createPointAt(dragImage_.clamped(doc_.canvas()));
            return;
        case Tool::Region:
            drag_ = Drag::CreateRegion;
            lastImage_ = dragImage_ = dragImage_.clamped(doc_.canvas());
            SetCapture(hwnd());
            return;
        case Tool::SmartRegion:
            drag_ = Drag::SmartPress;
            smartShiftDown_ = shiftDown;
            SetCapture(hwnd());
            return;
        case Tool::Arrow:
            drag_ = Drag::CreateArrow;
            lastImage_ = dragImage_ = dragImage_.clamped(doc_.canvas());
            SetCapture(hwnd());
            return;
        case Tool::Brush:
            drag_ = Drag::CreateBrush;
            dragImage_ = dragImage_.clamped(doc_.canvas());
            lastImage_ = dragImage_;
            brushDraft_.clear();
            brushDraft_.push_back(dragImage_);
            SetCapture(hwnd());
            return;
        case Tool::Mosaic:
            drag_ = Drag::CreateMosaic;
            lastImage_ = dragImage_ = dragImage_.clamped(doc_.canvas());
            SetCapture(hwnd());
            return;
        case Tool::Select:
        case Tool::Explode:
            startSelectOrExplodeDrag(dragImage_);
            return;
    }
}

void CanvasView::onMouseMove(int x, int y) {
    reportPosition(x, y);
    if (drag_ == Drag::None) {
        updateSmartHover(x, y);
        return;
    }
    if (drag_ == Drag::Pan) {
        view_.offsetX += x - dragScreen_.x;
        view_.offsetY += y - dragScreen_.y;
        dragScreen_ = POINT{x, y};
        invalidate();
        return;
    }

    const PointI p = view_.toImage(x, y);
    const int dx = p.x - lastImage_.x;
    const int dy = p.y - lastImage_.y;
    const SizeI canvas = doc_.canvas();

    if (drag_ == Drag::SmartPress) {
        if (!smartShiftDown_ && (std::abs(x - dragScreen_.x) >= 5 || std::abs(y - dragScreen_.y) >= 5)) {
            drag_ = Drag::CreateRegion;
            dragImage_ = dragImage_.clamped(canvas);
            lastImage_ = p.clamped(SizeI(canvas.width + 1, canvas.height + 1));
            invalidate();
        }
        return;
    }
    if (drag_ == Drag::CreateRegion || drag_ == Drag::CreateMosaic) {
        lastImage_ = p.clamped(SizeI(canvas.width + 1, canvas.height + 1));
        invalidate();
        return;
    }
    if (drag_ == Drag::CreateArrow) {
        lastImage_ = p.clamped(canvas);
        invalidate();
        return;
    }
    if (drag_ == Drag::CreateBrush) {
        const PointI clampedPt = p.clamped(canvas);
        const PointI prev = brushDraft_.empty() ? clampedPt : brushDraft_.back();
        const int distSq = (clampedPt.x - prev.x) * (clampedPt.x - prev.x) +
                           (clampedPt.y - prev.y) * (clampedPt.y - prev.y);
        if (brushDraft_.empty() || (distSq >= 9 && brushDraft_.size() < BrushAnnotation::kMaxPoints)) {
            brushDraft_.push_back(clampedPt);
            invalidate();
        }
        lastImage_ = clampedPt;
        return;
    }

    Annotation* a = before_ ? doc_.findById(before_->id()) : nullptr;
    if (a == nullptr) {
        cancelInteraction();
        return;
    }
    const bool shiftDown = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (drag_ == Drag::ResizeRegion) {
        auto* r = static_cast<RegionAnnotation*>(a);
        const RectI baseRect = static_cast<const RegionAnnotation*>(before_.get())->target();
        const RectI resized =
            RegionAnnotation::resizeRect(baseRect, handle_, p, canvas, RegionAnnotation::kMinSize, shiftDown);
        const bool editSource = (tool_ == Tool::Select && !before_->isMoved());
        r->setGeometry(editSource ? resized : r->source(), resized);
        dragChanged_ = true;
    } else if (drag_ == Drag::ResizeEmbedded) {
        auto* emb = static_cast<EmbeddedImageAnnotation*>(a);
        const auto* baseEmb = static_cast<const EmbeddedImageAnnotation*>(before_.get());
        const RectI resized = RegionAnnotation::resizeRect(baseEmb->rect(), handle_, baseEmb->mapPointToLocal(p),
                                                           canvas, EmbeddedImageAnnotation::kMinSize, shiftDown);
        emb->setRect(resized, canvas);
        dragChanged_ = true;
    } else if (drag_ == Drag::RotateEmbedded) {
        auto* emb = static_cast<EmbeddedImageAnnotation*>(a);
        const PointI center = emb->rect().center();
        constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;
        const double deg = std::atan2(static_cast<double>(p.y - center.y), static_cast<double>(p.x - center.x)) *
                               kRadToDeg +
                           90.0;
        emb->setRotationDeg(deg, shiftDown);
        dragChanged_ = true;
    } else if (dx != 0 || dy != 0) {
        if (drag_ == Drag::MoveRegion && tool_ == Tool::Explode) {
            static_cast<RegionAnnotation*>(a)->moveTarget(dx, dy, canvas);
        } else {
            a->translate(dx, dy, canvas);
        }
        dragChanged_ = true;
    }
    lastImage_ = p;
    invalidate();
}

void CanvasView::onButtonUp(int, int) {
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    const Drag finished = drag_;
    drag_ = Drag::None;
    switch (finished) {
        case Drag::CreateRegion:
            createRegion(RectI::fromPoints(dragImage_, lastImage_));
            return;
        case Drag::SmartPress:
            createSmartRegionAt(dragImage_, smartShiftDown_);
            return;
        case Drag::CreateArrow:
            createArrow(dragImage_, lastImage_);
            return;
        case Drag::CreateBrush: {
            std::vector<PointI> pts = std::move(brushDraft_);
            brushDraft_.clear();
            createBrush(std::move(pts));
            return;
        }
        case Drag::CreateMosaic:
            createMosaic(RectI::fromPoints(dragImage_, lastImage_));
            return;
        case Drag::MoveAnnotation:
            commitEdit(L"移动批注");
            break;
        case Drag::MoveRegion:
            commitEdit(tool_ == Tool::Explode ? L"大爆炸移动" : L"移动框批注");
            break;
        case Drag::ResizeRegion:
            commitEdit(tool_ == Tool::Explode ? L"大爆炸缩放" : L"调整框大小");
            break;
        case Drag::ResizeEmbedded:
            commitEdit(L"调整贴图大小");
            break;
        case Drag::RotateEmbedded:
            commitEdit(L"旋转贴图");
            break;
        case Drag::Pan:
        case Drag::None:
            break;
    }
    invalidate();
}

void CanvasView::nudgeSelected(int dx, int dy) {
    Annotation* a = doc_.findById(selectedId_);
    if (a == nullptr || !a->hasGeometry()) {
        return;
    }
    auto before = a->clone();
    if (tool_ == Tool::Explode && a->kind() == AnnotationKind::Region) {
        static_cast<RegionAnnotation*>(a)->moveTarget(dx, dy, doc_.canvas());
    } else {
        a->translate(dx, dy, doc_.canvas());
    }
    if (a->bounds() != before->bounds()) {
        history_.record(std::make_unique<ModifyAnnotationCommand>(std::move(before), a->clone(), L"微调位置"));
        doc_.notifyChanged();
    }
}

void CanvasView::onKeyDown(WPARAM key) {
    const int step = (GetKeyState(VK_SHIFT) & 0x8000) ? 10 : 1;
    switch (key) {
        case VK_ESCAPE:
            if (drag_ != Drag::None) {
                cancelInteraction();
            } else if (!smartSelectedIndices_.empty()) {
                smartSelectedIndices_.clear();
                notifyStatus(L"已取消智能选块多选");
                invalidate();
            } else {
                changeSelection(-1);
            }
            break;
        case VK_RETURN:
            if (tool_ == Tool::SmartRegion && !smartSelectedIndices_.empty()) {
                commitSmartSelection();
            }
            break;
        case VK_SPACE: spaceDown_ = true; break;
        case VK_LEFT: nudgeSelected(-step, 0); break;
        case VK_RIGHT: nudgeSelected(step, 0); break;
        case VK_UP: nudgeSelected(0, -step); break;
        case VK_DOWN: nudgeSelected(0, step); break;
        default: break;
    }
}

bool CanvasView::onSetCursor() {
    LPCWSTR cursor = IDC_ARROW;
    if (spaceDown_ || drag_ == Drag::Pan) {
        cursor = IDC_SIZEALL;
    } else if (tool_ == Tool::Point || tool_ == Tool::Region || tool_ == Tool::Arrow ||
               tool_ == Tool::Brush || tool_ == Tool::Mosaic) {
        cursor = IDC_CROSS;
    } else if (tool_ == Tool::SmartRegion) {
        cursor = hoverBlockIndex_ >= 0 ? IDC_HAND : IDC_CROSS;
    } else {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(hwnd(), &pt);
        const PointI p = view_.toImage(pt.x, pt.y);
        Annotation* selected = doc_.findById(selectedId_);
        RegionAnnotation::Handle h = RegionAnnotation::Handle::None;
        bool onRotate = false;
        if (selected != nullptr && selected->kind() == AnnotationKind::EmbeddedImage) {
            auto* emb = static_cast<EmbeddedImageAnnotation*>(selected);
            onRotate = emb->hitRotateHandle(p, tolerance(), view_.scale, DpiHelper::scaleFactor(dpi_));
            if (!onRotate) {
                h = emb->hitHandle(p, tolerance());
            }
        } else if (selected != nullptr && selected->kind() == AnnotationKind::Region) {
            h = static_cast<RegionAnnotation*>(selected)->hitHandle(p, tolerance());
        }
        if (onRotate) {
            cursor = IDC_HAND;
        } else if (h == RegionAnnotation::Handle::TopLeft || h == RegionAnnotation::Handle::BottomRight) {
            cursor = IDC_SIZENWSE;
        } else if (h == RegionAnnotation::Handle::TopRight || h == RegionAnnotation::Handle::BottomLeft) {
            cursor = IDC_SIZENESW;
        } else if (h == RegionAnnotation::Handle::Top || h == RegionAnnotation::Handle::Bottom) {
            cursor = IDC_SIZENS;
        } else if (h == RegionAnnotation::Handle::Left || h == RegionAnnotation::Handle::Right) {
            cursor = IDC_SIZEWE;
        } else if (doc_.hitTest(p, tolerance()) != nullptr) {
            cursor = IDC_HAND;
        }
    }
    SetCursor(LoadCursorW(nullptr, cursor));
    return true;
}

void CanvasView::reportPosition(int x, int y) {
    if (listener_ == nullptr || !doc_.hasCanvas() || drag_ == Drag::Pan) {
        return;
    }
    const PointI p = view_.toImage(x, y);
    std::wstring s = L"坐标 (" + std::to_wstring(p.x) + L", " + std::to_wstring(p.y) + L")  缩放 " +
                     std::to_wstring(static_cast<int>(std::lround(view_.scale * 100))) + L"%";
    if (drag_ == Drag::CreateRegion || drag_ == Drag::CreateMosaic) {
        const RectI r = RectI::fromPoints(dragImage_, lastImage_);
        s += L"  选区 " + std::to_wstring(r.width()) + L"×" + std::to_wstring(r.height());
    }
    notifyStatus(s);
}

LRESULT CanvasView::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_LBUTTONDOWN:
            onButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), false, (wParam & MK_SHIFT) != 0);
            return 0;
        case WM_MBUTTONDOWN:
            onButtonDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), true, false);
            return 0;
        case WM_MOUSEMOVE: onMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)); return 0;
        case WM_LBUTTONUP:
        case WM_MBUTTONUP: onButtonUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)); return 0;
        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lParam) != hwnd() && drag_ != Drag::None) {
                onButtonUp(0, 0);  // 捕获被系统夺走时按正常结束处理，避免状态卡住
            }
            return 0;
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd(), &pt);
            if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) {
                zoomAt(view_.scale * (delta > 0 ? 1.15 : 1.0 / 1.15), pt.x, pt.y);
            } else if (tool_ == Tool::SmartRegion && !(GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) &&
                       smartCandidates_.size() > 1) {
                cycleSmartCandidate(delta > 0 ? 1 : -1);
            } else if (GET_KEYSTATE_WPARAM(wParam) & MK_SHIFT) {
                view_.offsetX += delta / 2.0;
                invalidate();
            } else {
                view_.offsetY += delta / 2.0;
                invalidate();
            }
            return 0;
        }
        case WM_KEYDOWN: onKeyDown(wParam); return 0;
        case WM_KEYUP:
            if (wParam == VK_SPACE) {
                spaceDown_ = false;
            }
            return 0;
        case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                return onSetCursor();
            }
            break;
        case WM_KILLFOCUS:
            spaceDown_ = false;
            if (drag_ == Drag::Pan) {
                onButtonUp(0, 0);
            }
            return 0;
        default: break;
    }
    return Window::handleMessage(msg, wParam, lParam);
}
