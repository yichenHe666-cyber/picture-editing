#include "MainWindow.h"

#include <commctrl.h>
#include <shellapi.h>

#include <exception>
#include <sstream>
#include <string>
#include <vector>

#include "CliRunner.h"
#include "TextUtil.h"
#include "Win32Helper.h"

class GdiplusSession {
public:
    GdiplusSession() {
        Gdiplus::GdiplusStartupInput input;
        ok_ = (Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok);
    }
    ~GdiplusSession() {
        if (ok_) {
            Gdiplus::GdiplusShutdown(token_);
        }
    }
    GdiplusSession(const GdiplusSession&) = delete;
    GdiplusSession& operator=(const GdiplusSession&) = delete;

    bool ok() const { return ok_; }

private:
    ULONG_PTR token_ = 0;
    bool ok_ = false;
};

class CommandLineArgs {
public:
    CommandLineArgs() { argv_ = CommandLineToArgvW(GetCommandLineW(), &argc_); }
    ~CommandLineArgs() {
        if (argv_ != nullptr) {
            LocalFree(argv_);
        }
    }
    CommandLineArgs(const CommandLineArgs&) = delete;
    CommandLineArgs& operator=(const CommandLineArgs&) = delete;

    int count() const { return argc_; }
    const wchar_t* at(int index) const { return (argv_ != nullptr && index >= 0 && index < argc_) ? argv_[index] : nullptr; }
    std::vector<std::wstring> toVector() const {
        std::vector<std::wstring> out;
        for (int i = 0; i < argc_; ++i) {
            if (argv_[i] != nullptr) {
                out.emplace_back(argv_[i]);
            }
        }
        return out;
    }

private:
    int argc_ = 0;
    LPWSTR* argv_ = nullptr;
};

static void writeCliStream(DWORD stdHandleId, const std::string& text) {
    if (text.empty()) {
        return;
    }
    HANDLE h = GetStdHandle(stdHandleId);
    if (h == nullptr || h == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        h = GetStdHandle(stdHandleId);
    }
    if (h == nullptr || h == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

class Application {
public:
    int run(HINSTANCE instance, int cmdShow) {
        DpiHelper::enablePerMonitorDpiAwareness();

        CommandLineArgs args;
        const std::vector<std::wstring> argList = args.toVector();
        if (CliRunner::isCliInvocation(argList)) {
            GdiplusSession gdiplus;
            if (!gdiplus.ok()) {
                writeCliStream(STD_ERROR_HANDLE, "初始化 GDI+ 图形引擎失败。\n");
                return 1;
            }
            std::ostringstream out;
            std::ostringstream err;
            const int code = CliRunner::run(argList, out, err);
            writeCliStream(STD_OUTPUT_HANDLE, out.str());
            writeCliStream(STD_ERROR_HANDLE, err.str());
            return code;
        }

        INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&icc);

        GdiplusSession gdiplus;
        if (!gdiplus.ok()) {
            MessageBoxW(nullptr, L"初始化 GDI+ 图形引擎失败。", L"picture-editing", MB_OK | MB_ICONERROR);
            return 1;
        }

        if (!mainWindow_.createMain(instance, cmdShow)) {
            MessageBoxW(nullptr, L"创建主窗口失败。", L"picture-editing", MB_OK | MB_ICONERROR);
            return 1;
        }

        mainWindow_.enableSessionPersistence(FileUtil::joinPath(FileUtil::localAppDataDir(), L"picture-editing"));
        mainWindow_.enableGlobalHotKey();
        if (argList.size() >= 2) {
            openStartupFile(argList[1].c_str());
        } else {
            mainWindow_.promptRecoveryIfAvailable();
        }

        MSG msg{};
        const HACCEL accel = mainWindow_.acceleratorTable();
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            const bool inCommentEdit = (GetFocus() == mainWindow_.commentEditHwnd());
            if (!inCommentEdit && handleToolHotkey(msg)) {
                continue;
            }
            if (accel != nullptr && !(inCommentEdit && isEditControlKey(msg)) &&
                TranslateAcceleratorW(mainWindow_.hwnd(), accel, &msg)) {
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return static_cast<int>(msg.wParam);
    }

private:
    void openStartupFile(const wchar_t* path) {
        if (path == nullptr || path[0] == L'\0') {
            return;
        }
        try {
            mainWindow_.openFileByPath(path);
        } catch (const std::exception& e) {
            const std::wstring msg = L"无法打开启动参数指定的文件：\r\n" + TextUtil::toWide(e.what());
            MessageBoxW(mainWindow_.hwnd(), msg.c_str(), L"picture-editing", MB_OK | MB_ICONWARNING);
        }
    }

    bool handleToolHotkey(const MSG& msg) {
        if (msg.message != WM_KEYDOWN) {
            return false;
        }
        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool altDown = (GetKeyState(VK_MENU) & 0x8000) != 0;
        if (!ctrlDown && !altDown && msg.wParam >= '1' && msg.wParam <= '8') {
            mainWindow_.setTool(static_cast<Tool>(msg.wParam - '1'));
            return true;
        }
        return false;
    }

    static bool isEditControlKey(const MSG& msg) {
        if (msg.message != WM_KEYDOWN) {
            return false;
        }
        if (msg.wParam == VK_DELETE) {
            return true;
        }
        const bool ctrlDown = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        return ctrlDown && (msg.wParam == 'Z' || msg.wParam == 'Y' || msg.wParam == 'C' ||
                            msg.wParam == 'X' || msg.wParam == 'V' || msg.wParam == 'A');
    }

    MainWindow mainWindow_;
};

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int cmdShow) {
    Application app;
    return app.run(instance, cmdShow);
}
