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
    readonly property string titleText: item.title || item.appLabel || ""
    readonly property string appText: item.appLabel || ""
    readonly property bool showSubtitle: appText.length > 0 && titleText.toLowerCase().indexOf(appText.toLowerCase()) < 0

    implicitHeight: 196
    radius: theme.radius
    color: selected ? Qt.alpha(theme.accent, theme.light ? 0.14 : 0.16)
                    : (mouse.containsMouse ? Qt.alpha(theme.foreground, 0.05) : cardBackground)
    border.width: selected ? 2 : 1
    border.color: selected ? theme.accent : (mouse.containsMouse ? Qt.alpha(theme.accent, 0.5) : subtleBorder)

    Behavior on border.color { ColorAnimation { duration: 100 } }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        // Thumbnail preview surface with crisp app-icon fallback.
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Math.min(4, theme.radius)
            color: card.previewBackground
            clip: true

            Image {
                anchors.fill: parent
                visible: card.hasPreview
                source: card.hasPreview ? ("image://preview/" + card.encodedKey + "?v=" + card.previewRevision) : ""
                fillMode: Image.PreserveAspectFit
                asynchronous: true
                smooth: true
                mipmap: true
            }

            Image {
                anchors.centerIn: parent
                visible: !card.hasPreview
                source: "image://appicon/" + card.encodedClass
                sourceSize.width: 44
                sourceSize.height: 44
                width: 44
                height: 44
                smooth: true
            }

            // Compact badge only when the window belongs to a Hyprland tab group.
            Rectangle {
                visible: card.isGrouped
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 6
                radius: Math.min(4, theme.radius)
                color: card.isHiddenInGroup
                       ? Qt.alpha(theme.colors.yellow || theme.accent, 0.92)
                       : Qt.alpha(theme.accent, 0.92)
                implicitWidth: groupBadgeLabel.implicitWidth + 10
                implicitHeight: groupBadgeLabel.implicitHeight + 4

                Label {
                    id: groupBadgeLabel
                    anchors.centerIn: parent
                    text: card.isHiddenInGroup
                          ? qsTr("Hidden %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                          : qsTr("Tab %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                    font.pixelSize: 10
                    font.bold: true
                    color: card.isHiddenInGroup ? "#111111" : theme.accentForeground
                }
            }
        }

        // Quiet footer: app icon + clean title (+ muted app name when distinct).
        RowLayout {
            Layout.fillWidth: true
            spacing: 8

            Image {
                Layout.preferredWidth: 18
                Layout.preferredHeight: 18
                source: "image://appicon/" + card.encodedClass
                sourceSize.width: 24
                sourceSize.height: 24
                smooth: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Label {
                    Layout.fillWidth: true
                    text: card.titleText
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    color: theme.foreground
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                Label {
                    visible: card.showSubtitle
                    Layout.fillWidth: true
                    text: card.appText
                    font.pixelSize: 10
                    color: card.mutedText
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    maximumLineCount: 1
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
