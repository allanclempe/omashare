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
    signal selectedChangedToActive(Item target)

    onSelectedChanged: if (selected) selectedChangedToActive(card)

    readonly property bool isGrouped: !!item.isGrouped
    readonly property bool isHiddenInGroup: !!item.isHiddenInGroup
    readonly property bool hasPreview: previewRevision > 0
    readonly property string encodedKey: encodeURIComponent(item.previewKey || "")
    readonly property string encodedClass: encodeURIComponent(item.windowClass || "")

    implicitHeight: 222
    radius: theme.radius
    color: selected ? Qt.alpha(theme.accent, theme.light ? 0.14 : 0.16)
                    : (mouse.containsMouse ? Qt.alpha(theme.foreground, 0.06) : cardBackground)
    border.width: selected ? 2 : 1
    border.color: selected ? theme.accent : (mouse.containsMouse ? Qt.alpha(theme.accent, 0.55) : subtleBorder)

    Behavior on border.color { ColorAnimation { duration: 100 } }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        // Thumbnail preview surface (16:9) with crisp app-icon fallback when
        // capture is pending or unavailable for a hidden window.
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

            ColumnLayout {
                anchors.centerIn: parent
                visible: !card.hasPreview
                spacing: 6

                Image {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 44
                    Layout.preferredHeight: 44
                    source: "image://appicon/" + card.encodedClass
                    sourceSize.width: 44
                    sourceSize.height: 44
                    smooth: true
                }

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: card.isHiddenInGroup ? qsTr("Hidden tab") : (card.item.appLabel || "")
                    font.pixelSize: 11
                    color: card.mutedText
                }
            }

            // Tab-group badge (top-left) so grouped and hidden-tab windows are
            // unmistakable at a glance.
            Rectangle {
                visible: card.isGrouped
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 6
                radius: Math.min(4, theme.radius)
                color: card.isHiddenInGroup
                       ? Qt.alpha(theme.colors.yellow || theme.accent, theme.light ? 0.92 : 0.88)
                       : Qt.alpha(theme.accent, 0.92)
                implicitWidth: groupBadgeRow.implicitWidth + 12
                implicitHeight: groupBadgeRow.implicitHeight + 6

                RowLayout {
                    id: groupBadgeRow
                    anchors.centerIn: parent
                    spacing: 4

                    Label {
                        text: card.isHiddenInGroup
                              ? qsTr("Hidden tab %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                              : qsTr("Tab %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                        font.pixelSize: 10
                        font.bold: true
                        color: card.isHiddenInGroup ? "#111111" : theme.accentForeground
                    }
                }
            }

            // Floating / Fullscreen badge (top-right).
            Rectangle {
                visible: !!card.item.isFullscreen || !!card.item.isFloating
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 6
                radius: Math.min(4, theme.radius)
                color: Qt.alpha(theme.background, 0.84)
                border.width: 1
                border.color: Qt.alpha(theme.foreground, 0.2)
                implicitWidth: stateBadgeLabel.implicitWidth + 10
                implicitHeight: stateBadgeLabel.implicitHeight + 4

                Label {
                    id: stateBadgeLabel
                    anchors.centerIn: parent
                    text: card.item.isFullscreen ? qsTr("Fullscreen") : qsTr("Floating")
                    font.pixelSize: 10
                    color: theme.foreground
                }
            }
        }

        // Metadata footer: icon + app name + readable 2-line title.
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Image {
                    Layout.preferredWidth: 16
                    Layout.preferredHeight: 16
                    source: "image://appicon/" + card.encodedClass
                    sourceSize.width: 24
                    sourceSize.height: 24
                    smooth: true
                }

                Label {
                    Layout.fillWidth: true
                    text: card.item.appLabel || ""
                    font.pixelSize: 11
                    font.bold: true
                    color: card.selected ? theme.accent : card.mutedText
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                Label {
                    visible: !!(card.item.monitorName)
                    text: card.item.monitorName || ""
                    font.pixelSize: 10
                    color: card.mutedText
                }
            }

            Label {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                text: card.item.title || ""
                font.pixelSize: 12
                font.weight: Font.Medium
                color: theme.foreground
                horizontalAlignment: Text.AlignLeft
                wrapMode: Text.WrapAtWordBoundaryOrAnywhere
                maximumLineCount: 2
                elide: Text.ElideRight
                verticalAlignment: Text.AlignTop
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
