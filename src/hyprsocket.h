#pragma once

#include <QByteArray>
#include <QPoint>
#include <QString>

#include "snaplayout.h"

struct DragSample {
    bool ok = false;
    bool hasWindow = false;
    WindowInfo window;
    QPoint cursorPos;
};

// Direct UNIX socket IPC with Hyprland (.socket.sock) for sub-millisecond
// queries during window drags without spawning hyprctl processes.
namespace HyprSocket {

QString defaultCommandSocket();
QString defaultEventSocket();

QByteArray request(const QString &socketPath, const QByteArray &command, int timeoutMs = 400);
DragSample queryDragSample(const QString &socketPath, bool hyprbarsEnabled);
DragSample parseDragSample(const QByteArray &batchOutput, bool hyprbarsEnabled);

// Registers and removes in-memory, non-consuming left-mouse press/release
// event hooks in Hyprland so the daemon sleeps at 0% CPU until a drag occurs
// and snaps the instant the mouse button is released. Never edits config files.
bool installMouseHooks(const QString &socketPath);
void removeMouseHooks(const QString &socketPath);
bool snapWindow(const QString &socketPath, const QString &address, const SnapRect &rect, bool wasFloating,
                int fullscreenMode);

} // namespace HyprSocket
