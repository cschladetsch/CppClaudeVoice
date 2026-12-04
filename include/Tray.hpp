#pragma once

#include <functional>
#include <memory>
#include <string>

namespace hc {

/// What the notification-area icon's menu does.
struct TrayActions {
    std::function<void(bool muted)> setMuted;  // "Mute the microphone" (ticked while muted)
    std::function<void()> openPage;            // "Open the web page"; empty: no such item
    std::function<void()> quit;                // "Quit"
};

/// An icon in the Windows notification area (the system tray): a green dot
/// while listening, grey while muted. Right-click for the menu; a
/// double-click opens the web page. Elsewhere Start returns nullptr.
class Tray {
public:
    static std::unique_ptr<Tray> Start(std::string name, TrayActions actions);
    virtual ~Tray() = default;
    /// Shows the microphone as muted or not (e.g. muted from the web page).
    virtual void ShowMuted(bool muted) = 0;
};

}  // namespace hc
