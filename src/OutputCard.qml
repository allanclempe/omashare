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
    required property color previewBackground
    required property color subtleBorder
    required property color mutedText

    signal activated()
    signal hovered()

    readonly property bool hasPreview: previewRevision > 0
    readonly property string encodedKey: encodeURIComponent(item.previewKey || "")

    implicitHeight: 236
    radius: theme.radius
    color: selected ? Qt.alpha(theme.accent, theme.light ? 0.14 : 0.16)
                    : (mouse.containsMouse ? Qt.alpha(theme.foreground, 0.06) : cardBackground)
    border.width: selected ? 2 : 1
    border.color: selected ? theme.accent : (mouse.containsMouse ? Qt.alpha(theme.accent, 0.55) : subtleBorder)

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Math.min(4, theme.radius)
            color: card.previewBackground
            border.width: 1
            border.color: Qt.alpha(theme.foreground, 0.08)
            clip: true

            Image {
                anchors.fill: parent
                anchors.margins: 2
                visible: card.hasPreview
                source: card.hasPreview ? ("image://preview/" + card.encodedKey + "?v=" + card.previewRevision) : ""
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                mipmap: true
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
                color: theme.accent
                implicitWidth: focusedLabel.implicitWidth + 12
                implicitHeight: focusedLabel.implicitHeight + 6

                Label {
                    id: focusedLabel
                    anchors.centerIn: parent
                    text: qsTr("Focused")
                    font.pixelSize: 10
                    font.bold: true
                    color: theme.accentForeground
                }
            }

            Rectangle {
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.86)
                border.width: 1
                border.color: Qt.alpha(theme.foreground, 0.2)
                implicitWidth: portLabel.implicitWidth + 10
                implicitHeight: portLabel.implicitHeight + 4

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
                font.bold: true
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
                    font.bold: true
                    color: card.selected ? theme.accent : card.mutedText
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
