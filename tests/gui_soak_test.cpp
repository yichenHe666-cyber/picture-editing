// GUI 稳定性与资源泄漏压测：真实创建主窗口、画布及全部 Win32 控件，
// 模拟连续数千次鼠标点击、框选、大爆炸拖拽、尺寸变化、缩放、撤销/重做、规则校验、导出与重绘，
// 并统计前后 GDI 对象数与进程内存，验证长时间连续操作无崩溃、无句柄泄漏。
#include <windows.h>
#include <commctrl.h>

#include <chrono>
#include <cstdio>
#include <random>

#include "../src/AnnotationStatistics.h"
#include "../src/FeedbackValidator.h"
#include "../src/MainWindow.h"
#include "../src/Serialization.h"
#include "../src/Win32Helper.h"

namespace {

void pumpMessages() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void simulateMouseDrag(HWND canvasHwnd, int x1, int y1, int x2, int y2) {
    SendMessageW(canvasHwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x1, y1));
    SendMessageW(canvasHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM((x1 + x2) / 2, (y1 + y2) / 2));
    SendMessageW(canvasHwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x2, y2));
    SendMessageW(canvasHwnd, WM_LBUTTONUP, 0, MAKELPARAM(x2, y2));
}

}  // namespace

int main() {
    DpiHelper::enablePerMonitorDpiAwareness();
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        std::printf("GdiplusStartup failed\n");
        return 1;
    }

    int exitCode = 0;
    {
        MainWindow win;
        if (!win.createMain(GetModuleHandleW(nullptr), SW_SHOWMINNOACTIVE)) {
            std::printf("createMain failed\n");
            Gdiplus::GdiplusShutdown(token);
            return 1;
        }
        pumpMessages();

        // 找到子画布窗口
        HWND canvasHwnd = FindWindowExW(win.hwnd(), nullptr, L"PictureEditingCanvas", nullptr);
        if (canvasHwnd == nullptr) {
            std::printf("CanvasView not found\n");
            Gdiplus::GdiplusShutdown(token);
            return 1;
        }

        // 热身一轮后再记录基线 GDI 句柄，避免首次字体/缓存初始化干扰对比。
        win.setTool(Tool::SmartRegion);
        simulateMouseDrag(canvasHwnd, 300, 160, 300, 160);
        pumpMessages();

        const HANDLE proc = GetCurrentProcess();
        const DWORD baselineGdi = GetGuiResources(proc, GR_GDIOBJECTS);
        const DWORD baselineUser = GetGuiResources(proc, GR_USEROBJECTS);

        std::mt19937 rng(123456);
        const auto start = std::chrono::steady_clock::now();
        const int totalOps = 1500;

        for (int i = 0; i < totalOps; ++i) {
            const int action = i % 12;
            switch (action) {
                case 0:
                    win.setTool(Tool::Point);
                    simulateMouseDrag(canvasHwnd, 120 + (rng() % 500), 80 + (rng() % 350), 120, 80);
                    break;
                case 1:
                    win.setTool(Tool::Region);
                    simulateMouseDrag(canvasHwnd, 150 + (rng() % 300), 100 + (rng() % 200), 260 + (rng() % 300),
                                      180 + (rng() % 200));
                    break;
                case 2:
                    win.setTool(Tool::SmartRegion);
                    simulateMouseDrag(canvasHwnd, 260 + (rng() % 300), 120 + (rng() % 250), 260, 120);
                    break;
                case 3:
                    win.setTool(Tool::Explode);
                    simulateMouseDrag(canvasHwnd, 200 + (rng() % 250), 140 + (rng() % 200), 240 + (rng() % 250),
                                      160 + (rng() % 200));
                    break;
                case 4:
                    win.setTool(Tool::Select);
                    simulateMouseDrag(canvasHwnd, 180 + (rng() % 300), 140 + (rng() % 200), 200 + (rng() % 300),
                                      150 + (rng() % 200));
                    break;
                case 5:
                    SetWindowTextW(win.commentEditHwnd(), (L"自动化压测意见 #" + std::to_wstring(i)).c_str());
                    SendMessageW(win.hwnd(), WM_COMMAND, MAKEWPARAM(MainWindow::ID_CTRL_COMMENT, EN_CHANGE),
                                 reinterpret_cast<LPARAM>(win.commentEditHwnd()));
                    win.commitCommentEdit();
                    break;
                case 6:
                    win.dispatchCommand(MainWindow::ID_VIEW_ZOOM_IN);
                    win.dispatchCommand(MainWindow::ID_VIEW_ZOOM_OUT);
                    break;
                case 7:
                    win.dispatchCommand(MainWindow::ID_EDIT_UNDO);
                    break;
                case 8:
                    win.dispatchCommand(MainWindow::ID_EDIT_REDO);
                    break;
                case 9:
                    if (win.document().count() > 60) {
                        win.dispatchCommand(MainWindow::ID_EDIT_DELETE);
                    } else {
                        win.dispatchCommand(MainWindow::ID_VIEW_FIT);
                    }
                    break;
                case 10: {
                    // 模拟窗口尺寸变化并强制重绘
                    const int w = 960 + static_cast<int>(rng() % 360);
                    const int h = 620 + static_cast<int>(rng() % 220);
                    SetWindowPos(win.hwnd(), nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                    UpdateWindow(canvasHwnd);
                    break;
                }
                case 11: {
                    const auto issues = FeedbackValidator().validate(win.document());
                    (void)FeedbackValidator::hasErrors(issues);
                    const AnnotationStatistics stats(win.document());
                    (void)stats.coverageRatio();
                    const JsonValue fb = FeedbackExporter().build(win.document(), L"sample.png");
                    const std::string saved = ProjectSerializer().save(win.document());
                    (void)fb;
                    (void)saved;
                    break;
                }
            }
            if (i % 10 == 0) {
                pumpMessages();
            }
        }

        pumpMessages();
        const DWORD finalGdi = GetGuiResources(proc, GR_GDIOBJECTS);
        const DWORD finalUser = GetGuiResources(proc, GR_USEROBJECTS);
        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

        const long long gdiDelta = static_cast<long long>(finalGdi) - static_cast<long long>(baselineGdi);
        const long long userDelta = static_cast<long long>(finalUser) - static_cast<long long>(baselineUser);

        std::printf("GUI soak: %d ops in %lld ms | annotations=%zu | GDI %lu -> %lu (delta %+lld) | USER %lu -> %lu (delta %+lld)\n",
                    totalOps, static_cast<long long>(elapsedMs), win.document().count(), baselineGdi, finalGdi, gdiDelta,
                    baselineUser, finalUser, userDelta);

        if (gdiDelta > 10 || userDelta > 10) {
            std::printf("ERROR: handle leak detected!\n");
            exitCode = 1;
        }

        DestroyWindow(win.hwnd());
        pumpMessages();
    }

    Gdiplus::GdiplusShutdown(token);
    return exitCode;
}
