import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Rectangle {
    id: card

    required property var item
    required property bool selected
    required property int previewRevision
    required property color cardBackground
    required property color cardHoverBackground
    required property color previewBackground
    required property color selectionColor
    required property color subtleBorder
    required property color mutedText

    signal activated()
    signal hovered()

    readonly property bool hasPreview: previewRevision > 0
    readonly property string encodedKey: encodeURIComponent(item.previewKey || "")

    implicitHeight: Math.round(Math.max(240, Math.min(440, width * 0.52)) + 64)
    radius: Math.max(4, theme.radius)
    color: selected ? Qt.tint(theme.background, Qt.alpha(selectionColor, theme.light ? 0.10 : 0.14))
                    : (mouse.containsMouse ? cardHoverBackground : cardBackground)
    border.width: selected ? 2 : 1
    border.color: selected ? selectionColor
                           : (mouse.containsMouse ? Qt.alpha(theme.foreground, theme.light ? 0.24 : 0.28) : subtleBorder)

    Behavior on border.color { ColorAnimation { duration: 90 } }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Math.max(2, Math.min(6, theme.radius))
            color: card.previewBackground
            border.width: 1
            border.color: Qt.alpha(theme.foreground, theme.light ? 0.08 : 0.09)
            clip: true

            Image {
                anchors.fill: parent
                anchors.margins: 2
                visible: card.hasPreview
                source: card.hasPreview ? ("image://preview/" + card.encodedKey + "?v=" + card.previewRevision) : ""
                sourceSize.width: Math.max(1, Math.round(width * Screen.devicePixelRatio))
                sourceSize.height: Math.max(1, Math.round(height * Screen.devicePixelRatio))
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                mipmap: false
            }

            Label {
                anchors.centerIn: parent
                visible: !card.hasPreview
                text: card.item.name || ""
                font.pixelSize: 18
                font.bold: true
                color: card.mutedText
            }

            Rectangle {
                visible: !!card.item.focused
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.88)
                border.width: 1
                border.color: Qt.alpha(card.selectionColor, 0.65)
                implicitWidth: focusedRow.implicitWidth + 12
                implicitHeight: focusedRow.implicitHeight + 6

                RowLayout {
                    id: focusedRow
                    anchors.centerIn: parent
                    spacing: 5

                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: card.selectionColor
                    }

                    Label {
                        text: qsTr("Focused")
                        font.pixelSize: 10
                        font.bold: true
                        color: theme.foreground
                    }
                }
            }

            Rectangle {
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.88)
                border.width: 1
                border.color: Qt.alpha(theme.foreground, 0.18)
                implicitWidth: portLabel.implicitWidth + 10
                implicitHeight: portLabel.implicitHeight + 5

                Label {
                    id: portLabel
                    anchors.centerIn: parent
                    text: card.item.name || ""
                    font.pixelSize: 10
                    font.bold: true
                    color: theme.foreground
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            Label {
                Layout.fillWidth: true
                text: card.item.displayName || card.item.name || ""
                font.pixelSize: 14
                font.weight: Font.DemiBold
                color: theme.foreground
                elide: Text.ElideRight
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: card.item.refreshRate > 0
                          ? qsTr("%1 × %2 · %3 Hz").arg(card.item.width).arg(card.item.height).arg(card.item.refreshRate)
                          : qsTr("%1 × %2").arg(card.item.width).arg(card.item.height)
                    font.pixelSize: 11
                    color: card.mutedText
                }

                Item { Layout.fillWidth: true }

                Label {
                    visible: !!(card.item.activeWorkspace)
                    text: qsTr("WS %1").arg(card.item.activeWorkspace || "")
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    color: card.selected ? card.selectionColor : card.mutedText
                }
            }
        }
    }

    MouseArea {
        id: mouse
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onEntered: card.hovered()
        onClicked: card.activated()
    }
}
