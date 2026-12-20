#include "ScreenCapture.h"

#include <windowsx.h>

#include <algorithm>
#include <string>

#include "Geometry.h"
#include "Win32Helper.h"
#include "Window.h"

using namespace Gdiplus;

namespace {

std::unique_ptr<Bitmap> captureVirtualDesktop(RectI& outBounds) {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 0 || vh <= 0) {
        return nullptr;
    }
    outBounds = RectI(vx, vy, vx + vw, vy + vh);

    HDC screenDc = GetDC(nullptr);
    if (screenDc == nullptr) {
        return nullptr;
    }
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP hBmp = CreateCompatibleBitmap(screenDc, vw, vh);
    std::unique_ptr<Bitmap> result;
    if (memDc != nullptr && hBmp != nullptr) {
        HGDIOBJ oldObj = SelectObject(memDc, hBmp);
        if (BitBlt(memDc, 0, 0, vw, vh, screenDc, vx, vy, SRCCOPY | CAPTUREBLT)) {
            std::unique_ptr<Bitmap> raw(Bitmap::FromHBITMAP(hBmp, nullptr));
            if (raw && raw->GetLastStatus() == Ok) {
                auto copy = std::make_unique<Bitmap>(vw, vh, PixelFormat32bppPARGB);
                if (copy->GetLastStatus() == Ok) {
                    Graphics g(copy.get());
                    g.DrawImage(raw.get(), 0, 0, vw, vh);
                    result = std::move(copy);
                }
            }
        }
        SelectObject(memDc, oldObj);
    }
    if (hBmp != nullptr) {
        DeleteObject(hBmp);
    }
    if (memDc != nullptr) {
        DeleteDC(memDc);
    }
    ReleaseDC(nullptr, screenDc);
    return result;
}

class CaptureOverlay : public Window {
public:
    CaptureOverlay(std::unique_ptr<Bitmap> desktop, const RectI& virtualBounds)
        : desktop_(std::move(desktop)), bounds_(virtualBounds) {}

    std::unique_ptr<Bitmap> run(HINSTANCE instance, HWND owner) {
        if (!desktop_) {
            return nullptr;
        }
        dimmed_ = std::make_unique<Bitmap>(bounds_.width(), bounds_.height(), PixelFormat32bppPARGB);
        if (dimmed_->GetLastStatus() == Ok) {
            Graphics dg(dimmed_.get());
            dg.DrawImage(desktop_.get(), 0, 0, bounds_.width(), bounds_.height());
            SolidBrush shade(Color(115, 0, 0, 0));
            dg.FillRectangle(&shade, 0, 0, bounds_.width(), bounds_.height());
        }

        const wchar_t* className = L"PictureEditingCaptureOverlay";
        if (!registerClass(instance, className, nullptr, LoadCursorW(nullptr, IDC_CROSS))) {
            return nullptr;
        }
        if (create(instance, className, L"", WS_POPUP | WS_VISIBLE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                   bounds_.x1, bounds_.y1, bounds_.width(), bounds_.height(), owner, nullptr) == nullptr) {
            return nullptr;
        }
        SetForegroundWindow(hwnd());
        SetFocus(hwnd());

        MSG msg{};
        while (!done_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (hwnd() != nullptr) {
            DestroyWindow(hwnd());
        }

        if (!accepted_ || selection_.width() < 4 || selection_.height() < 4) {
            return nullptr;
        }
        auto cropped = std::make_unique<Bitmap>(selection_.width(), selection_.height(), PixelFormat32bppPARGB);
        if (cropped->GetLastStatus() != Ok) {
            return nullptr;
        }
        Graphics cg(cropped.get());
        cg.DrawImage(desktop_.get(), 0, 0, selection_.x1, selection_.y1, selection_.width(), selection_.height(),
                     UnitPixel);
        return cropped;
    }

protected:
    LRESULT handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) override {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                paint();
                return 0;
            case WM_LBUTTONDOWN:
                dragging_ = true;
                startPt_ = clampToOverlay(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                curPt_ = startPt_;
                SetCapture(hwnd());
                invalidate();
                return 0;
            case WM_MOUSEMOVE:
                if (dragging_) {
                    curPt_ = clampToOverlay(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                    invalidate();
                }
                return 0;
            case WM_LBUTTONUP:
                if (dragging_) {
                    dragging_ = false;
                    if (GetCapture() == hwnd()) {
                        ReleaseCapture();
                    }
                    curPt_ = clampToOverlay(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
                    selection_ = RectI::fromPoints(startPt_, curPt_);
                    accepted_ = (selection_.width() >= 4 && selection_.height() >= 4);
                    done_ = true;
                }
                return 0;
            case WM_RBUTTONDOWN:
                cancel();
                return 0;
            case WM_KEYDOWN:
                if (wParam == VK_ESCAPE) {
                    cancel();
                }
                return 0;
            case WM_CLOSE:
                cancel();
                return 0;
            default:
                break;
        }
        return Window::handleMessage(msg, wParam, lParam);
    }

private:
    PointI clampToOverlay(int x, int y) const {
        return PointI(clampInt(x, 0, bounds_.width()), clampInt(y, 0, bounds_.height()));
    }

    void cancel() {
        if (GetCapture() == hwnd()) {
            ReleaseCapture();
        }
        dragging_ = false;
        accepted_ = false;
        done_ = true;
    }

    void paint() {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd(), &ps);
        const int w = bounds_.width();
        const int h = bounds_.height();
        if (!backBuffer_ || static_cast<int>(backBuffer_->GetWidth()) != w ||
            static_cast<int>(backBuffer_->GetHeight()) != h) {
            backBuffer_ = std::make_unique<Bitmap>(w, h, PixelFormat32bppPARGB);
        }
        {
            Graphics g(backBuffer_.get());
            g.DrawImage(dimmed_ ? dimmed_.get() : desktop_.get(), 0, 0, w, h);

            const float dpiScale = DpiHelper::scaleFactor(DpiHelper::windowDpi(hwnd()));
            const RectI sel = dragging_ ? RectI::fromPoints(startPt_, curPt_) : RectI();
            if (!sel.isEmpty()) {
                g.DrawImage(desktop_.get(), RectF(static_cast<REAL>(sel.x1), static_cast<REAL>(sel.y1),
                                                  static_cast<REAL>(sel.width()), static_cast<REAL>(sel.height())),
                            static_cast<REAL>(sel.x1), static_cast<REAL>(sel.y1), static_cast<REAL>(sel.width()),
                            static_cast<REAL>(sel.height()), UnitPixel);
                Pen border(Color(255, 37, 99, 235), 2.0f * dpiScale);
                g.DrawRectangle(&border, static_cast<REAL>(sel.x1), static_cast<REAL>(sel.y1),
                                static_cast<REAL>(sel.width()), static_cast<REAL>(sel.height()));

                const std::wstring info = std::to_wstring(sel.width()) + L" × " + std::to_wstring(sel.height());
                FontFamily family(L"Microsoft YaHei UI");
                Font font(&family, 13.0f * dpiScale, FontStyleBold, UnitPixel);
                SolidBrush bg(Color(210, 17, 24, 39));
                SolidBrush fg(Color(255, 255, 255, 255));
                const REAL tagW = 110.0f * dpiScale;
                const REAL tagH = 24.0f * dpiScale;
                const REAL tagX = static_cast<REAL>(sel.x1);
                const REAL tagY = sel.y1 >= static_cast<int>(tagH + 6) ? (sel.y1 - tagH - 4.0f) : (sel.y1 + 4.0f);
                g.FillRectangle(&bg, tagX, tagY, tagW, tagH);
                StringFormat fmt;
                fmt.SetAlignment(StringAlignmentCenter);
                fmt.SetLineAlignment(StringAlignmentCenter);
                g.DrawString(info.c_str(), -1, &font, RectF(tagX, tagY, tagW, tagH), &fmt, &fg);
            } else {
                FontFamily family(L"Microsoft YaHei UI");
                Font font(&family, 15.0f * dpiScale, FontStyleRegular, UnitPixel);
                SolidBrush bg(Color(200, 17, 24, 39));
                SolidBrush fg(Color(255, 255, 255, 255));
                const REAL boxW = 340.0f * dpiScale;
                const REAL boxH = 36.0f * dpiScale;
                const RectF tipRc((w - boxW) / 2.0f, 28.0f * dpiScale, boxW, boxH);
                g.FillRectangle(&bg, tipRc);
                StringFormat fmt;
                fmt.SetAlignment(StringAlignmentCenter);
                fmt.SetLineAlignment(StringAlignmentCenter);
                g.DrawString(L"按住左键拖拽选择截图区域，右键或 Esc 取消", -1, &font, tipRc, &fmt, &fg);
            }
        }
        Graphics screen(hdc);
        screen.DrawImage(backBuffer_.get(), 0, 0, w, h);
        EndPaint(hwnd(), &ps);
    }

    std::unique_ptr<Bitmap> desktop_;
    std::unique_ptr<Bitmap> dimmed_;
    std::unique_ptr<Bitmap> backBuffer_;
    RectI bounds_;
    bool dragging_ = false;
    bool accepted_ = false;
    bool done_ = false;
    PointI startPt_;
    PointI curPt_;
    RectI selection_;
};

}  // namespace

std::unique_ptr<Bitmap> ScreenCapture::captureRegion(HWND owner) {
    RectI bounds;
    std::unique_ptr<Bitmap> desktop = captureVirtualDesktop(bounds);
    if (!desktop) {
        return nullptr;
    }
    CaptureOverlay overlay(std::move(desktop), bounds);
    return overlay.run(GetModuleHandleW(nullptr), owner);
}
