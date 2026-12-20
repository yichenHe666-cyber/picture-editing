#include "Window.h"

#include <exception>
#include <string>

#include "TextUtil.h"

Window::~Window() {
    if (hwnd_ != nullptr) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
        DestroyWindow(hwnd_);
    }
}

void Window::invalidate() const {
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

bool Window::registerClass(HINSTANCE instance, const wchar_t* className, HBRUSH background, HCURSOR cursor) {
    WNDCLASSEXW wc{};
    if (GetClassInfoExW(instance, className, &wc)) {
        return true;  // 已注册
    }
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = &Window::staticWndProc;
    wc.hInstance = instance;
    wc.hCursor = cursor;
    wc.hbrBackground = background;
    wc.lpszClassName = className;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    return RegisterClassExW(&wc) != 0;
}

HWND Window::create(HINSTANCE instance, const wchar_t* className, const wchar_t* title, DWORD style, DWORD exStyle,
                    int x, int y, int width, int height, HWND parent, HMENU menu) {
    return CreateWindowExW(exStyle, className, title, style, x, y, width, height, parent, menu, instance, this);
}

LRESULT Window::handleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd_, msg, wParam, lParam);
}

void Window::onUnhandledException(const char* what) {
    const std::wstring message = L"操作失败：" + TextUtil::toWide(what ? what : "unknown error");
    MessageBoxW(hwnd_, message.c_str(), L"picture-editing", MB_OK | MB_ICONWARNING);
}

LRESULT CALLBACK Window::staticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Window* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<Window*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self == nullptr) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        self->hwnd_ = nullptr;
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    // 异常不能穿过 Win32 回调边界，在这里统一拦截。
    try {
        return self->handleMessage(msg, wParam, lParam);
    } catch (const std::exception& e) {
        self->onUnhandledException(e.what());
    } catch (...) {
        self->onUnhandledException(nullptr);
    }
    return 0;
}
