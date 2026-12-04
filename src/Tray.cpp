#include "Tray.hpp"

#if !defined(_WIN32)

namespace hc {

std::unique_ptr<Tray> Tray::Start(std::string, TrayActions) { return nullptr; }

}  // namespace hc

#else

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>

#include <windows.h>
#include <shellapi.h>

namespace hc {
namespace {

constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kShowMuted = WM_APP + 2;
constexpr UINT kIdMute = 1;
constexpr UINT kIdOpen = 2;
constexpr UINT kIdQuit = 3;

/// A 16x16 filled circle in one colour, for the tray.
HICON DotIcon(COLORREF colour) {
    constexpr int kSize = 16;
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = kSize;
    bi.bV5Height = -kSize;  // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP colour32 = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!colour32 || !bits) return LoadIcon(nullptr, IDI_APPLICATION);
    auto* px = static_cast<std::uint32_t*>(bits);
    const double c = (kSize - 1) / 2.0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const double d = std::hypot(x - c, y - c);
            // Soft edge: full inside r=6, fading to nothing at r=7.5.
            const double a = std::clamp(7.5 - d, 0.0, 1.0);
            const auto alpha = static_cast<std::uint32_t>(a * 255.0);
            const auto mul = [&](std::uint32_t ch) { return ch * alpha / 255; };
            px[y * kSize + x] = (alpha << 24) | (mul(GetRValue(colour)) << 16) | (mul(GetGValue(colour)) << 8) |
                                mul(GetBValue(colour));
        }
    }
    HBITMAP mask = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = colour32;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(colour32);
    DeleteObject(mask);
    return icon ? icon : LoadIcon(nullptr, IDI_APPLICATION);
}

class WinTray final : public Tray {
public:
    WinTray(std::string name, TrayActions actions) : name_(std::move(name)), actions_(std::move(actions)) {
        thread_ = std::jthread([this] { Loop(); });
    }
    ~WinTray() override {
        // The window is made on the tray thread: wait for it (or for its failure) first.
        for (int i = 0; i < 200 && !started_.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds{10});
        if (HWND w = hwnd_.load()) PostMessageW(w, WM_CLOSE, 0, 0);
        thread_ = {};  // joins
    }
    void ShowMuted(bool muted) override {
        if (HWND w = hwnd_.load()) PostMessageW(w, kShowMuted, muted ? 1 : 0, 0);
    }

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<WinTray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<WinTray*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self) {
            if (auto r = self->Handle(hwnd, msg, wp, lp)) return *r;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    std::optional<LRESULT> Handle(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
            case kTrayMessage:
                if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
                    Menu(hwnd);
                } else if (LOWORD(lp) == WM_LBUTTONDBLCLK && actions_.openPage) {
                    actions_.openPage();
                }
                return 0;
            case kShowMuted:
                muted_ = wp != 0;
                Update(NIM_MODIFY);
                return 0;
            case WM_COMMAND:
                switch (LOWORD(wp)) {
                    case kIdMute:
                        muted_ = !muted_;
                        Update(NIM_MODIFY);
                        if (actions_.setMuted) actions_.setMuted(muted_);
                        break;
                    case kIdOpen:
                        if (actions_.openPage) actions_.openPage();
                        break;
                    case kIdQuit:
                        if (actions_.quit) actions_.quit();
                        break;
                    default: break;
                }
                return 0;
            case WM_CLOSE:
                DestroyWindow(hwnd);
                return 0;
            case WM_DESTROY:
                Update(NIM_DELETE);
                PostQuitMessage(0);
                return 0;
            default:
                if (msg == taskbarCreated_) Update(NIM_ADD);  // Explorer restarted: put the icon back
                return std::nullopt;
        }
    }

    void Menu(HWND hwnd) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING | (muted_ ? MF_CHECKED : 0), kIdMute, L"Mute the microphone");
        if (actions_.openPage) AppendMenuW(menu, MF_STRING, kIdOpen, L"Open the web page");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kIdQuit, L"Quit");
        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);  // or the menu won't close when you click away
        TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void Update(DWORD what) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_.load();
        nid.uID = 1;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = kTrayMessage;
        nid.hIcon = muted_ ? mutedIcon_ : listeningIcon_;
        const std::string tip = name_ + (muted_ ? ": microphone muted" : ": listening");
        MultiByteToWideChar(CP_UTF8, 0, tip.c_str(), -1, nid.szTip, static_cast<int>(std::size(nid.szTip)) - 1);
        if (!Shell_NotifyIconW(what, &nid) && what == NIM_ADD) spdlog::debug("tray: Shell_NotifyIcon failed");
    }

    void Loop() {
        listeningIcon_ = DotIcon(RGB(46, 157, 91));
        mutedIcon_ = DotIcon(RGB(140, 140, 140));
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        WNDCLASSW wc{};
        wc.lpfnWndProc = &WinTray::Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"HeyComputerTray";
        RegisterClassW(&wc);
        // A hidden top-level window rather than a message-only one, so it also
        // hears "TaskbarCreated" when Explorer restarts.
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"Hey Computer", WS_OVERLAPPED, 0, 0, 0, 0,
                                    nullptr, nullptr, wc.hInstance, this);
        if (!hwnd) {
            spdlog::warn("tray: cannot create its window");
            started_ = true;
            return;
        }
        hwnd_ = hwnd;
        started_ = true;
        Update(NIM_ADD);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        hwnd_ = nullptr;
        DestroyIcon(listeningIcon_);
        DestroyIcon(mutedIcon_);
    }

    std::string name_;
    TrayActions actions_;
    std::atomic<HWND> hwnd_{nullptr};
    std::atomic<bool> started_{false};
    bool muted_ = false;  // only touched on the tray thread
    UINT taskbarCreated_ = 0;
    HICON listeningIcon_ = nullptr;
    HICON mutedIcon_ = nullptr;
    std::jthread thread_;
};

}  // namespace

std::unique_ptr<Tray> Tray::Start(std::string name, TrayActions actions) {
    return std::make_unique<WinTray>(std::move(name), std::move(actions));
}

}  // namespace hc

#endif
