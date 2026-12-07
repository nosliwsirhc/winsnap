import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

// Transparent fullscreen Wayland layer-shell overlay shown while dragging a
// floating window into a screen snap zone. Configured click-through in C++.
Window {
    id: overlayWin
    visible: false
    color: "transparent"
    flags: Qt.FramelessWindowHint | Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus

    function formatNumber(n) {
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

    Rectangle {
        id: zonePreview
        x: daemon.previewX
        y: daemon.previewY
        width: Math.max(0, daemon.previewWidth)
        height: Math.max(0, daemon.previewHeight)
        opacity: daemon.previewVisible ? 1.0 : 0.0
        radius: theme.radius
        color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.24)
        border.color: theme.accent
        border.width: 2

        Behavior on x { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
        Behavior on y { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
        Behavior on width { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
        Behavior on height { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 100; easing.type: Easing.OutQuad } }

        Rectangle {
            anchors.centerIn: parent
            radius: Math.min(8, theme.radius)
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.92)
            border.color: theme.accent
            border.width: 1
            implicitWidth: badgeContent.implicitWidth + 28
            implicitHeight: badgeContent.implicitHeight + 16

            Column {
                id: badgeContent
                anchors.centerIn: parent
                spacing: 2

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: overlayWin.zoneLabel(daemon.previewZone)
                    color: theme.foreground
                    font.pixelSize: 15
                    font.bold: true
                }

                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: daemon.targetWidth > 0
                    text: "%1 × %2"
                        .arg(overlayWin.formatNumber(daemon.targetWidth))
                        .arg(overlayWin.formatNumber(daemon.targetHeight))
                    color: theme.colors.muted || theme.foreground
                    font.pixelSize: 12
                }
            }
        }
    }
}
