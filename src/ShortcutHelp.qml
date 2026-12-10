import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Popup {
    id: help

    required property bool rightToLeft

    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    padding: 24
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle {
        color: Qt.rgba(0, 0, 0, 0.56)
    }

    background: Rectangle {
        color: theme.background
        border.color: theme.colors.selection || theme.accent
        border.width: 1
        radius: theme.radius
    }

    ColumnLayout {
        spacing: 10
        LayoutMirroring.enabled: help.rightToLeft
        LayoutMirroring.childrenInherit: true

        Label {
            text: qsTr("Keyboard Shortcuts")
            font.pixelSize: 16
            font.bold: true
            color: theme.foreground
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Qt.alpha(theme.foreground, 0.14)
        }

        Repeater {
            model: [
                { keys: "↑ ↓ ← →", action: qsTr("Move selection") },
                { keys: "Enter", action: qsTr("Share selected item") },
                { keys: "Tab / Shift+Tab", action: qsTr("Switch category tabs") },
                { keys: "Ctrl+1–4", action: qsTr("Jump to Windows, Screens, Workspaces, or Region") },
                { keys: "Ctrl+F", action: qsTr("Focus window search") },
                { keys: "Ctrl+G", action: qsTr("Toggle grouped windows filter") },
                { keys: "Ctrl+R", action: qsTr("Refresh windows and previews") },
                { keys: "F1", action: qsTr("Show or hide shortcuts") },
                { keys: "Esc / Ctrl+Q", action: qsTr("Clear search or cancel") }
            ]
            delegate: RowLayout {
                required property var modelData
                spacing: 24

                Label {
                    Layout.preferredWidth: 120
                    text: modelData.keys
                    color: theme.accent
                    font.bold: true
                    font.pixelSize: 12
                }
                Label {
                    Layout.fillWidth: true
                    text: modelData.action
                    font.pixelSize: 12
                    color: theme.foreground
                }
            }
        }
    }
}
