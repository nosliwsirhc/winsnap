// Read-only Hyprland pointer & drag observer for Winsnap.
// Emits custom events on Hyprland's event socket (.socket2.sock) without
// cancelling or interfering with any input or layout behavior:
//   - winsnap_btn_down / winsnap_btn_up: hardware BTN_LEFT press/release
//   - winsnap_drag_move,<0|1>: Hyprland CDragStateController move tick (1 = tiled)
//   - winsnap_drag_end: Hyprland CDragStateController drag finished

#include <chrono>
#include <linux/input-event-codes.h>
#include <stdexcept>
#include <string>

#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/ipc/s2/S2.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/supplementary/DragController.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>

namespace {
HANDLE g_handle = nullptr;
CHyprSignalListener g_buttonListener;
CHyprSignalListener g_dragMotionListener;
CHyprSignalListener g_dragEndListener;
std::chrono::steady_clock::time_point g_lastMotionEmit{};
bool g_notifiedDragMove = false;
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

    if (auto &bus = Event::bus()) {
        g_buttonListener = bus->m_events.input.mouse.button.listen(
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
    }

    if (g_layoutManager && g_layoutManager->dragController()) {
        auto &dc = g_layoutManager->dragController();
        g_dragMotionListener = dc->m_events.motion.listen([]() {
            if (!g_layoutManager || !g_layoutManager->dragController())
                return;
            const auto &ctrl = g_layoutManager->dragController();
            if (ctrl->mode() != MBIND_MOVE)
                return;
            const auto now = std::chrono::steady_clock::now();
            if (g_notifiedDragMove && (now - g_lastMotionEmit) < std::chrono::milliseconds(20))
                return;
            g_lastMotionEmit = now;
            g_notifiedDragMove = true;
            if (auto &sock = IPC::Socket2::sock()) {
                sock->postEvent(IPC::Socket2::SEvent{
                    "custom",
                    ctrl->draggingTiled() ? "winsnap_drag_move,1" : "winsnap_drag_move,0",
                });
            }
        });

        g_dragEndListener = dc->m_events.ended.listen([]() {
            if (!g_notifiedDragMove)
                return;
            g_notifiedDragMove = false;
            if (auto &sock = IPC::Socket2::sock())
                sock->postEvent(IPC::Socket2::SEvent{"custom", "winsnap_drag_end"});
        });
    }

    return {"winsnap-hypr", "Read-only pointer and drag observer for Winsnap", "Winsnap", "0.2.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_dragEndListener.reset();
    g_dragMotionListener.reset();
    g_buttonListener.reset();
    g_notifiedDragMove = false;
    g_handle = nullptr;
}
