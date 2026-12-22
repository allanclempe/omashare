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
    readonly property string workspaceHeading: item.isSpecial
                                               ? qsTr("Special · %1").arg(item.displayName || item.name)
                                               : qsTr("Workspace %1").arg(item.displayName || item.name)
    readonly property var summaryList: item.windowSummaries || []

    implicitHeight: Math.round(Math.max(220, Math.min(316, width * 0.54)) + 68)
    radius: Math.max(4, theme.radius)
    color: selected ? Qt.tint(theme.background, Qt.alpha(selectionColor, theme.light ? 0.10 : 0.14))
                    : (mouse.containsMouse ? cardHoverBackground : cardBackground)
    border.width: selected ? 2 : 1
    border.color: selected ? selectionColor
                           : (mouse.containsMouse ? Qt.alpha(theme.foreground, theme.light ? 0.24 : 0.28) : subtleBorder)

    Behavior on border.color { ColorAnimation { duration: 90 } }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 9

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
                color: Qt.alpha(theme.background, 0.88)
                border.width: 1
                border.color: Qt.alpha(card.selectionColor, 0.65)
                implicitWidth: currentRow.implicitWidth + 12
                implicitHeight: currentRow.implicitHeight + 6

                RowLayout {
                    id: currentRow
                    anchors.centerIn: parent
                    spacing: 5

                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: card.selectionColor
                    }

                    Label {
                        text: qsTr("Current")
                        font.pixelSize: 10
                        font.bold: true
                        color: theme.foreground
                    }
                }
            }

            Rectangle {
                visible: !!(card.item.outputs)
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.88)
                border.width: 1
                border.color: Qt.alpha(theme.foreground, 0.18)
                implicitWidth: monLabel.implicitWidth + 10
                implicitHeight: monLabel.implicitHeight + 5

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
                    font.weight: Font.DemiBold
                    color: theme.foreground
                    elide: Text.ElideRight
                }

                Label {
                    text: qsTr("%Ln windows", "", card.item.windowCount || 0)
                    font.pixelSize: 11
                    color: card.selected ? card.selectionColor : card.mutedText
                }
            }

            Label {
                Layout.fillWidth: true
                Layout.preferredHeight: 28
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
