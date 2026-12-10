import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Spatial monitor layout map positioned by each output's real Hyprland
// geometry. Stays left-to-right because physical screen coordinates are spatial.
Rectangle {
    id: map

    required property var outputs
    required property int selectedIndex
    required property color cardBackground
    required property color subtleBorder
    required property color mutedText

    signal outputActivated(string outputName)
    signal outputHovered(int index)

    implicitHeight: 116
    radius: theme.radius
    color: cardBackground
    border.width: 1
    border.color: subtleBorder

    Item {
        id: canvas
        anchors.fill: parent
        anchors.margins: 12
        LayoutMirroring.enabled: false
        LayoutMirroring.childrenInherit: true

        readonly property real totalSpanW: map.outputs.length > 0 ? Math.max(1, map.outputs[0].spanW || 1) : 1
        readonly property real totalSpanH: map.outputs.length > 0 ? Math.max(1, map.outputs[0].spanH || 1) : 1
        readonly property real uniformScale: Math.min(width / totalSpanW, height / totalSpanH)
        readonly property real originX: Math.round((width - totalSpanW * uniformScale) / 2)
        readonly property real originY: Math.round((height - totalSpanH * uniformScale) / 2)

        Repeater {
            model: map.outputs
            delegate: Rectangle {
                id: monRect
                required property var modelData
                required property int index

                readonly property bool isSelected: index === map.selectedIndex
                readonly property real inset: 3

                x: Math.round(canvas.originX + (modelData.offsetX || 0) * canvas.uniformScale + inset)
                y: Math.round(canvas.originY + (modelData.offsetY || 0) * canvas.uniformScale + inset)
                width: Math.max(64, Math.round((modelData.width || 1) * canvas.uniformScale - inset * 2))
                height: Math.max(40, Math.round((modelData.height || 1) * canvas.uniformScale - inset * 2))
                radius: Math.min(4, theme.radius)
                color: isSelected
                       ? Qt.alpha(theme.accent, theme.light ? 0.24 : 0.28)
                       : (monMouse.containsMouse ? Qt.alpha(theme.foreground, 0.10) : Qt.alpha(theme.foreground, 0.05))
                border.width: isSelected ? 2 : 1
                border.color: isSelected ? theme.accent : Qt.alpha(theme.foreground, 0.25)

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.max(0, parent.width - 12)
                    spacing: 2

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: monRect.modelData.name || ""
                        font.pixelSize: 12
                        font.bold: true
                        color: monRect.isSelected ? theme.accent : theme.foreground
                        elide: Text.ElideRight
                    }

                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: monRect.modelData.displayName || ""
                        font.pixelSize: 10
                        color: map.mutedText
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    id: monMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: map.outputHovered(monRect.index)
                    onClicked: map.outputActivated(monRect.modelData.name)
                }
            }
        }
    }
}
