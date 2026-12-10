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
    readonly property string workspaceHeading: item.isSpecial
                                               ? qsTr("Special · %1").arg(item.displayName || item.name)
                                               : qsTr("Workspace %1").arg(item.displayName || item.name)
    readonly property var summaryList: item.windowSummaries || []

    implicitHeight: 226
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
                text: card.item.displayName || card.item.name || ""
                font.pixelSize: 22
                font.bold: true
                color: card.mutedText
            }

            Rectangle {
                visible: !!card.item.isActive
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: theme.accent
                implicitWidth: currentLabel.implicitWidth + 12
                implicitHeight: currentLabel.implicitHeight + 6

                Label {
                    id: currentLabel
                    anchors.centerIn: parent
                    text: qsTr("Current")
                    font.pixelSize: 10
                    font.bold: true
                    color: theme.accentForeground
                }
            }

            Rectangle {
                visible: !!(card.item.outputs)
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.86)
                border.width: 1
                border.color: Qt.alpha(theme.foreground, 0.2)
                implicitWidth: monLabel.implicitWidth + 10
                implicitHeight: monLabel.implicitHeight + 4

                Label {
                    id: monLabel
                    anchors.centerIn: parent
                    text: card.item.outputs || ""
                    font.pixelSize: 10
                    color: theme.foreground
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: card.workspaceHeading
                    font.pixelSize: 13
                    font.bold: true
                    color: theme.foreground
                    elide: Text.ElideRight
                }

                Label {
                    text: qsTr("%Ln windows", "", card.item.windowCount || 0)
                    font.pixelSize: 11
                    color: card.selected ? theme.accent : card.mutedText
                }
            }

            Label {
                Layout.fillWidth: true
                Layout.preferredHeight: 30
                text: card.summaryList.length > 0 ? card.summaryList.join(" · ") : qsTr("Empty workspace")
                font.pixelSize: 11
                color: card.mutedText
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                maximumLineCount: 2
                elide: Text.ElideRight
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
