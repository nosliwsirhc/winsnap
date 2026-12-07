// Read-only Hyprland pointer-button observer for Winsnap.
// Emits custom>>winsnap_btn_down and custom>>winsnap_btn_up on Hyprland's
// event socket (.socket2.sock) without cancelling or interfering with any
// input event, giving Winsnap instant (<1 ms) release detection even when
// omarchy-hyprland-titlebars consumes mouse-up during a titlebar drag.

#include <linux/input-event-codes.h>
#include <stdexcept>
#include <string>

#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>

namespace {
HANDLE g_handle = nullptr;
CHyprSignalListener g_buttonListener;
} // namespace

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle = handle;

    const std::string serverHash = __hyprland_api_get_hash();
    const std::string clientHash = __hyprland_api_get_client_hash();
    if (serverHash != clientHash)
        throw std::runtime_error("[winsnap-hypr] Hyprland ABI mismatch");

    g_buttonListener = Event::bus()->m_events.input.mouse.button.listen(
        [](IPointer::SButtonEvent ev, Event::SCallbackInfo &) {
            if (ev.button != BTN_LEFT)
                return;
            if (auto &sock = IPC::Socket2::sock()) {
                sock->postEvent(IPC::Socket2::SEvent{
                    "custom",
                    ev.state == WL_POINTER_BUTTON_STATE_PRESSED ? "winsnap_btn_down" : "winsnap_btn_up",
                });
            }
        });

    return {"winsnap-hypr", "Read-only pointer button observer for Winsnap", "Winsnap", "0.1.0"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_buttonListener.reset();
    g_handle = nullptr;
}
