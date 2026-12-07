import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 980
    height: 680
    minimumWidth: 740
    minimumHeight: 540
    visible: true
    title: "Winsnap"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color surfaceColor: theme.colors.lighter_background || theme.background
    readonly property color borderColor: theme.colors.selection || theme.foreground
    readonly property color mutedColor: theme.colors.muted || theme.colors.dark_foreground || theme.foreground
    readonly property color dangerColor: theme.colors.red || theme.accent

    function formatNumber(n) {
        // Read translator.language so QML re-evaluates localized digits on switch.
        const _lang = translator.language
        return Number(n).toLocaleString(Qt.locale(), 'f', 0)
    }

    function zoneLabel(id) {
        switch (id) {
        case "left": return qsTr("Left Half")
        case "right": return qsTr("Right Half")
        case "top": return qsTr("Top Half")
        case "bottom": return qsTr("Bottom Half")
        case "maximize": return qsTr("Maximize")
        case "top-left": return qsTr("Top Left")
        case "top-right": return qsTr("Top Right")
        case "bottom-left": return qsTr("Bottom Left")
        case "bottom-right": return qsTr("Bottom Right")
        case "center": return qsTr("Center")
        case "left-third": return qsTr("Left Third")
        case "center-third": return qsTr("Center Third")
        case "right-third": return qsTr("Right Third")
        case "left-two-thirds": return qsTr("Left 2/3")
        case "right-two-thirds": return qsTr("Right 2/3")
        default: return id
        }
    }

    function statusText() {
        if (backend.errorKey === "hyprctl_missing")
            return qsTr("hyprctl was not found on PATH")
        if (backend.errorKey === "hyprland_unavailable")
            return backend.errorDetail.length > 0
                ? qsTr("Hyprland unavailable: %1").arg(backend.errorDetail)
                : qsTr("Hyprland is not running")
        if (backend.errorKey === "command_failed")
            return backend.errorDetail.length > 0
                ? qsTr("Snap failed: %1").arg(backend.errorDetail)
                : qsTr("Snap failed")
        if (backend.errorKey === "service_failed")
            return backend.errorDetail.length > 0
                ? qsTr("Background service error: %1").arg(backend.errorDetail)
                : qsTr("Background service error")

        switch (backend.statusKey) {
        case "snapped": return qsTr("Snapped to %1").arg(win.zoneLabel(backend.statusZone))
        case "restored": return qsTr("Restored previous position")
        case "redone": return qsTr("Reapplied snap")
        case "magnetic_on": return qsTr("Magnetic drag snap enabled")
        case "magnetic_off": return qsTr("Magnetic drag snap disabled")
        case "service_on": return qsTr("Drag-to-edge background service started")
        case "service_off": return qsTr("Drag-to-edge background service stopped")
        case "no_window": return qsTr("Select a window to snap")
        default: return qsTr("Drag any floating window to a screen edge, or pick a zone")
        }
    }

    // Window-scoped shortcuts (never Qt.ApplicationShortcut).
    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; enabled: !help.opened; onActivated: backend.snapPreviewZone() }
    Shortcut { sequence: "Up"; enabled: !help.opened; onActivated: backend.selectPreviousWindow() }
    Shortcut { sequence: "Down"; enabled: !help.opened; onActivated: backend.selectNextWindow() }
    Shortcut { sequence: "H"; enabled: !help.opened; onActivated: backend.snap("left") }
    Shortcut { sequence: "L"; enabled: !help.opened; onActivated: backend.snap("right") }
    Shortcut { sequence: "K"; enabled: !help.opened; onActivated: backend.snap("top") }
    Shortcut { sequence: "J"; enabled: !help.opened; onActivated: backend.snap("bottom") }
    Shortcut { sequence: "1"; enabled: !help.opened; onActivated: backend.snap("top-left") }
    Shortcut { sequence: "2"; enabled: !help.opened; onActivated: backend.snap("top-right") }
    Shortcut { sequence: "3"; enabled: !help.opened; onActivated: backend.snap("bottom-left") }
    Shortcut { sequence: "4"; enabled: !help.opened; onActivated: backend.snap("bottom-right") }
    Shortcut { sequence: "5"; enabled: !help.opened; onActivated: backend.snap("left-third") }
    Shortcut { sequence: "6"; enabled: !help.opened; onActivated: backend.snap("center-third") }
    Shortcut { sequence: "7"; enabled: !help.opened; onActivated: backend.snap("right-third") }
    Shortcut { sequence: "8"; enabled: !help.opened; onActivated: backend.snap("left-two-thirds") }
    Shortcut { sequence: "9"; enabled: !help.opened; onActivated: backend.snap("right-two-thirds") }
    Shortcut { sequence: "C"; enabled: !help.opened; onActivated: backend.snap("center") }
    Shortcut { sequence: "M"; enabled: !help.opened; onActivated: backend.snap("maximize") }
    Shortcut { sequence: "G"; enabled: !help.opened; onActivated: backend.toggleMagneticSnap() }
    Shortcut { sequence: "D"; enabled: !help.opened; onActivated: backend.toggleDragService() }
    Shortcut { sequence: "W"; enabled: !help.opened; onActivated: backend.toggleAllWorkspaces() }
    Shortcut { sequence: "R"; enabled: !help.opened; onActivated: backend.refresh() }
    Shortcut { sequences: [StandardKey.Undo]; enabled: !help.opened; onActivated: backend.undo() }
    Shortcut { sequences: [StandardKey.Redo]; enabled: !help.opened; onActivated: backend.redo() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // Left pane: open windows to target.
            Rectangle {
                Layout.preferredWidth: 276
                Layout.fillHeight: true
                color: win.surfaceColor

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: backend.allWorkspaces
                                ? qsTr("All workspaces")
                                : qsTr("Workspace %1").arg(win.formatNumber(backend.activeWorkspaceId))
                            font.pixelSize: 14
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        Button {
                            id: scopeButton
                            objectName: "scopeButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            implicitHeight: 30
                            leftPadding: 10
                            rightPadding: 10
                            text: backend.allWorkspaces ? qsTr("Current") : qsTr("All")
                            onClicked: backend.toggleAllWorkspaces()
                        }
                    }

                    Label {
                        objectName: "windowCount"
                        Layout.fillWidth: true
                        text: qsTr("%Ln windows", "", backend.windows.length)
                        font.pixelSize: 12
                        color: win.mutedColor
                        elide: Text.ElideRight
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: windowList
                            objectName: "windowList"
                            anchors.fill: parent
                            clip: true
                            spacing: 4
                            model: backend.windows
                            currentIndex: backend.selectedIndex

                            delegate: Rectangle {
                                required property int index
                                required property var modelData
                                readonly property bool selected: index === backend.selectedIndex
                                width: ListView.view.width
                                height: 56
                                radius: Math.min(6, theme.radius)
                                color: selected ? theme.colors.selection : "transparent"
                                border.color: selected ? theme.accent : "transparent"
                                border.width: selected ? 1 : 0

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10
                                    anchors.rightMargin: 10
                                    anchors.topMargin: 6
                                    anchors.bottomMargin: 6
                                    spacing: 2

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        Label {
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignLeft
                                            text: modelData.title
                                            font.pixelSize: 13
                                            font.bold: selected
                                            elide: Text.ElideRight
                                        }

                                        Label {
                                            visible: !modelData.floating
                                            text: qsTr("Tiled")
                                            font.pixelSize: 10
                                            color: win.mutedColor
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignLeft
                                        text: "%1 · %2 × %3"
                                            .arg(modelData.windowClass)
                                            .arg(win.formatNumber(modelData.width))
                                            .arg(win.formatNumber(modelData.height))
                                        font.pixelSize: 11
                                        color: win.mutedColor
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.selectedIndex = index
                                    onDoubleClicked: backend.focusSelectedWindow()
                                }
                            }
                        }

                        Label {
                            objectName: "emptyState"
                            anchors.centerIn: parent
                            width: parent.width - 24
                            visible: backend.windows.length === 0
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: win.mutedColor
                            text: backend.hyprlandAvailable
                                ? qsTr("No windows on this workspace")
                                : qsTr("Hyprland is not running")
                        }
                    }
                }
            }

            // Vertical divider between panes.
            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.borderColor
                opacity: 0.6
            }

            // Right pane: preview, snap zones, magnetic edge snap controls.
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 14

                    // Header row: selected window & quick actions.
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            Label {
                                objectName: "selectedTitle"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                text: backend.selectedWindow.title || qsTr("No window selected")
                                font.pixelSize: 20
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Label {
                                objectName: "monitorMeta"
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignLeft
                                text: "%1 · %2 × %3"
                                    .arg(backend.monitorName)
                                    .arg(win.formatNumber(backend.monitorWidth))
                                    .arg(win.formatNumber(backend.monitorHeight))
                                font.pixelSize: 12
                                color: win.mutedColor
                                elide: Text.ElideRight
                            }
                        }

                        Button {
                            id: undoButton
                            objectName: "undoButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            enabled: backend.canUndo
                            text: qsTr("Undo")
                            onClicked: backend.undo()
                        }

                        Button {
                            id: redoButton
                            objectName: "redoButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            enabled: backend.canRedo
                            text: qsTr("Redo")
                            onClicked: backend.redo()
                        }

                        Button {
                            objectName: "helpButton"
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            implicitWidth: 36
                            text: "?"
                            onClicked: help.open()
                        }
                    }

                    // Interactive monitor preview.
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 160
                        radius: theme.radius
                        color: win.surfaceColor
                        border.color: win.borderColor

                        // Physical monitor coordinates stay left-to-right even in RTL locales.
                        Item {
                            id: monitorCanvas
                            objectName: "monitorCanvas"
                            LayoutMirroring.enabled: false
                            LayoutMirroring.childrenInherit: true
                            readonly property real aspect: backend.monitorWidth / Math.max(1, backend.monitorHeight)
                            readonly property real maxW: Math.max(80, parent.width - 32)
                            readonly property real maxH: Math.max(60, parent.height - 28)
                            width: (maxW / maxH > aspect) ? (maxH * aspect) : maxW
                            height: (maxW / maxH > aspect) ? maxH : (maxW / aspect)
                            anchors.centerIn: parent

                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: theme.background
                                border.color: win.borderColor
                                border.width: 1
                                clip: true

                                // Existing windows on the selected window's monitor and workspace.
                                Repeater {
                                    model: backend.windows
                                    delegate: Rectangle {
                                        required property int index
                                        required property var modelData
                                        readonly property bool isCurrent: index === backend.selectedIndex
                                        visible: backend.selectedWindow.address === undefined
                                                 || (modelData.workspaceId === backend.selectedWindow.workspaceId
                                                     && modelData.monitorId === backend.selectedWindow.monitorId)
                                        x: modelData.relX * monitorCanvas.width
                                        y: modelData.relY * monitorCanvas.height
                                        width: Math.max(12, modelData.relW * monitorCanvas.width)
                                        height: Math.max(10, modelData.relH * monitorCanvas.height)
                                        radius: Math.min(3, theme.radius)
                                        color: isCurrent ? theme.colors.selection : win.surfaceColor
                                        opacity: isCurrent ? 0.9 : 0.45
                                        border.color: isCurrent ? theme.foreground : win.borderColor
                                        border.width: 1
                                    }
                                }

                                // Highlighted target snap zone.
                                Rectangle {
                                    id: previewOverlay
                                    objectName: "previewOverlay"
                                    visible: backend.previewRect.rw !== undefined
                                    x: (backend.previewRect.rx || 0) * monitorCanvas.width
                                    y: (backend.previewRect.ry || 0) * monitorCanvas.height
                                    width: Math.max(16, (backend.previewRect.rw || 0) * monitorCanvas.width)
                                    height: Math.max(16, (backend.previewRect.rh || 0) * monitorCanvas.height)
                                    radius: Math.min(4, theme.radius)
                                    color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.28)
                                    border.color: theme.accent
                                    border.width: 2

                                    Column {
                                        anchors.centerIn: parent
                                        width: parent.width - 12
                                        spacing: 2

                                        Label {
                                            width: parent.width
                                            horizontalAlignment: Text.AlignHCenter
                                            text: win.zoneLabel(backend.previewZone)
                                            font.pixelSize: 13
                                            font.bold: true
                                            elide: Text.ElideRight
                                        }

                                        Label {
                                            width: parent.width
                                            horizontalAlignment: Text.AlignHCenter
                                            visible: backend.previewRect.width !== undefined
                                            text: "%1 × %2"
                                                .arg(win.formatNumber(backend.previewRect.width || 0))
                                                .arg(win.formatNumber(backend.previewRect.height || 0))
                                            font.pixelSize: 11
                                            color: theme.foreground
                                            opacity: 0.85
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onPositionChanged: function(mouse) {
                                        backend.hoverPreviewPoint(mouse.x / width, mouse.y / height)
                                    }
                                    onClicked: function(mouse) {
                                        backend.snapAtPreviewPoint(mouse.x / width, mouse.y / height)
                                    }
                                }
                            }
                        }
                    }

                    // 3x5 snap zone selector grid.
                    GridLayout {
                        Layout.fillWidth: true
                        columns: 5
                        rowSpacing: 8
                        columnSpacing: 8

                        Repeater {
                            model: backend.zones
                            delegate: Rectangle {
                                id: zoneTile
                                required property var modelData
                                readonly property bool active: backend.previewZone === modelData.id
                                objectName: "zone_" + modelData.id
                                Layout.fillWidth: true
                                Layout.preferredHeight: 68
                                radius: theme.radius
                                color: active ? theme.accent : win.surfaceColor
                                border.color: active ? theme.accent : win.borderColor
                                border.width: 1

                                // Key hint badge.
                                Label {
                                    anchors.top: parent.top
                                    anchors.right: parent.right
                                    anchors.topMargin: 5
                                    anchors.rightMargin: 7
                                    text: modelData.shortcut
                                    font.pixelSize: 10
                                    font.bold: true
                                    color: zoneTile.active ? theme.accentForeground : win.mutedColor
                                }

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    spacing: 6

                                    // Mini zone diagram stays left-to-right to match screen geometry.
                                    Rectangle {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.preferredWidth: 38
                                        Layout.preferredHeight: 24
                                        LayoutMirroring.enabled: false
                                        LayoutMirroring.childrenInherit: true
                                        radius: Math.min(2, theme.radius)
                                        color: "transparent"
                                        border.color: zoneTile.active ? theme.accentForeground : win.mutedColor
                                        border.width: 1

                                        Rectangle {
                                            x: 2 + modelData.rx * (parent.width - 4)
                                            y: 2 + modelData.ry * (parent.height - 4)
                                            width: Math.max(4, modelData.rw * (parent.width - 4))
                                            height: Math.max(4, modelData.rh * (parent.height - 4))
                                            radius: Math.min(2, theme.radius)
                                            color: zoneTile.active ? theme.accentForeground : theme.accent
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        text: win.zoneLabel(modelData.id)
                                        font.pixelSize: 11
                                        font.bold: zoneTile.active
                                        color: zoneTile.active ? theme.accentForeground : theme.foreground
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onEntered: backend.previewZone = modelData.id
                                    onClicked: backend.snap(modelData.id)
                                }
                            }
                        }
                    }

                    // Bottom card: background drag-to-edge service, zone gap, and magnetic snap.
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: controlsCol.implicitHeight + 16
                        radius: theme.radius
                        color: win.surfaceColor
                        border.color: win.borderColor

                        ColumnLayout {
                            id: controlsCol
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            anchors.topMargin: 8
                            anchors.bottomMargin: 8
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12

                                Switch {
                                    id: dragServiceSwitch
                                    objectName: "dragServiceSwitch"
                                    focusPolicy: Qt.NoFocus
                                    checked: backend.dragServiceRunning
                                    text: qsTr("Drag-to-edge snap service")
                                    onToggled: backend.setDragServiceEnabled(checked)
                                }

                                Item { Layout.fillWidth: true }

                                Label {
                                    text: qsTr("Zone gap")
                                    font.pixelSize: 13
                                }

                                Button {
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    Layout.preferredWidth: 30
                                    Layout.preferredHeight: 30
                                    topInset: 0
                                    bottomInset: 0
                                    leftInset: 0
                                    rightInset: 0
                                    padding: 0
                                    text: "−"
                                    onClicked: backend.adjustGap(-2)
                                }

                                Label {
                                    objectName: "gapLabel"
                                    Layout.minimumWidth: 44
                                    horizontalAlignment: Text.AlignHCenter
                                    text: qsTr("%1 px").arg(win.formatNumber(backend.gap))
                                    font.pixelSize: 13
                                    font.bold: true
                                }

                                Button {
                                    flat: true
                                    focusPolicy: Qt.NoFocus
                                    Material.roundedScale: theme.radius
                                    Layout.preferredWidth: 30
                                    Layout.preferredHeight: 30
                                    topInset: 0
                                    bottomInset: 0
                                    leftInset: 0
                                    rightInset: 0
                                    padding: 0
                                    text: "+"
                                    onClicked: backend.adjustGap(2)
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                color: win.borderColor
                                opacity: 0.4
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12

                                Switch {
                                    id: magneticSwitch
                                    objectName: "magneticSwitch"
                                    focusPolicy: Qt.NoFocus
                                    checked: backend.magneticSnap
                                    text: qsTr("Magnetic drag snap")
                                    onToggled: backend.setMagneticSnapEnabled(checked)
                                }

                                Item { Layout.fillWidth: true }

                                RowLayout {
                                    visible: backend.magneticSnap
                                    spacing: 4

                                    Button {
                                        flat: true
                                        focusPolicy: Qt.NoFocus
                                        Material.roundedScale: theme.radius
                                        Layout.preferredWidth: 30
                                        Layout.preferredHeight: 30
                                        topInset: 0
                                        bottomInset: 0
                                        leftInset: 0
                                        rightInset: 0
                                        leftPadding: 0
                                        rightPadding: 0
                                        topPadding: 0
                                        bottomPadding: 0
                                        text: "−"
                                        onClicked: backend.adjustMagneticGap(-2)
                                        contentItem: Label {
                                            text: "−"
                                            color: theme.foreground
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    Label {
                                        objectName: "magneticGapLabel"
                                        Layout.minimumWidth: 42
                                        horizontalAlignment: Text.AlignHCenter
                                        text: qsTr("%1 px").arg(win.formatNumber(backend.magneticGap))
                                        font.pixelSize: 12
                                        font.bold: true
                                    }

                                    Button {
                                        flat: true
                                        focusPolicy: Qt.NoFocus
                                        Material.roundedScale: theme.radius
                                        Layout.preferredWidth: 30
                                        Layout.preferredHeight: 30
                                        topInset: 0
                                        bottomInset: 0
                                        leftInset: 0
                                        rightInset: 0
                                        leftPadding: 0
                                        rightPadding: 0
                                        topPadding: 0
                                        bottomPadding: 0
                                        text: "+"
                                        onClicked: backend.adjustMagneticGap(2)
                                        contentItem: Label {
                                            text: "+"
                                            color: theme.foreground
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Footer: status line and primary Snap button.
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Label {
                            objectName: "statusLabel"
                            Layout.fillWidth: true
                            text: win.statusText()
                            font.pixelSize: 12
                            color: backend.errorKey.length > 0 ? win.dangerColor : win.mutedColor
                            elide: Text.ElideRight
                        }

                        Button {
                            id: snapButton
                            objectName: "snapButton"
                            text: qsTr("Snap")
                            highlighted: true
                            enabled: backend.windows.length > 0
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.snapPreviewZone()
                            contentItem: Label {
                                text: snapButton.text
                                font: snapButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: win.borderColor
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard shortcuts")
                font.pixelSize: 16
                font.bold: true
            }

            GridLayout {
                columns: 2
                columnSpacing: 28
                rowSpacing: 8

                Repeater {
                    model: [
                        { keys: "Space", action: qsTr("Snap to selected zone") },
                        { keys: "H / L / K / J", action: qsTr("Snap to half") },
                        { keys: "1 – 4", action: qsTr("Snap to quarter") },
                        { keys: "5 – 9", action: qsTr("Snap to thirds") },
                        { keys: "C / M", action: qsTr("Center or maximize") },
                        { keys: "Up / Down", action: qsTr("Select window") },
                        { keys: "Ctrl+Z", action: qsTr("Undo last snap") },
                        { keys: "Ctrl+Shift+Z", action: qsTr("Redo snap") },
                        { keys: "D", action: qsTr("Toggle drag-to-edge service") },
                        { keys: "G", action: qsTr("Toggle magnetic drag snap") },
                        { keys: "W", action: qsTr("Switch workspace scope") },
                        { keys: "R", action: qsTr("Refresh windows") },
                        { keys: "? / Q", action: qsTr("Shortcuts or quit") }
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: 14

                        Label {
                            Layout.preferredWidth: 108
                            text: modelData.keys
                            color: theme.accent
                            font.bold: true
                        }
                        Label {
                            text: modelData.action
                        }
                    }
                }
            }
        }
    }
}
