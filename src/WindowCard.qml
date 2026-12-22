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
    readonly property string workspaceBadge: {
        const name = item.workspaceDisplayName || ""
        if (name.length === 0)
            return ""
        return item.isSpecialWorkspace ? name : qsTr("WS %1").arg(name)
    }

    implicitHeight: Math.round(Math.max(210, Math.min(312, width * 0.54)) + 56)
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

        // Large, crisp window thumbnail stage with subtle inner frame so dark
        // windows remain clearly bounded against the preview surface.
        Rectangle {
            id: previewFrame
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Math.max(2, Math.min(6, theme.radius))
            color: card.previewBackground
            border.width: 1
            border.color: Qt.alpha(theme.foreground, theme.light ? 0.08 : 0.09)
            clip: true

            Image {
                id: previewImg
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

            Image {
                anchors.centerIn: parent
                visible: !card.hasPreview
                source: "image://appicon/" + card.encodedClass
                sourceSize.width: 64
                sourceSize.height: 64
                width: 48
                height: 48
                smooth: true
            }

            // Compact badge only when the window belongs to a Hyprland tab group.
            Rectangle {
                visible: card.isGrouped
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.margins: 8
                radius: Math.min(4, theme.radius)
                color: card.isHiddenInGroup
                       ? Qt.alpha(theme.colors.yellow || card.selectionColor, 0.92)
                       : Qt.alpha(theme.background, 0.88)
                border.width: card.isHiddenInGroup ? 0 : 1
                border.color: Qt.alpha(theme.foreground, 0.24)
                implicitWidth: groupBadgeLabel.implicitWidth + 12
                implicitHeight: groupBadgeLabel.implicitHeight + 5

                Label {
                    id: groupBadgeLabel
                    anchors.centerIn: parent
                    text: card.isHiddenInGroup
                          ? qsTr("Hidden %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                          : qsTr("Tab %1/%2").arg(card.item.groupIndex).arg(card.item.groupSize)
                    font.pixelSize: 10
                    font.bold: true
                    color: card.isHiddenInGroup ? "#111111" : theme.foreground
                }
            }
        }

        // Clean metadata row: app icon + crisp title (+ muted app name) + workspace badge.
        RowLayout {
            Layout.fillWidth: true
            spacing: 9

            Image {
                Layout.preferredWidth: 20
                Layout.preferredHeight: 20
                Layout.alignment: Qt.AlignVCenter
                source: "image://appicon/" + card.encodedClass
                sourceSize.width: 40
                sourceSize.height: 40
                smooth: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1

                Label {
                    Layout.fillWidth: true
                    text: card.titleText
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    color: theme.foreground
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }

                Label {
                    visible: card.showSubtitle
                    Layout.fillWidth: true
                    text: card.appText
                    font.pixelSize: 11
                    color: card.mutedText
                    horizontalAlignment: Text.AlignLeft
                    elide: Text.ElideRight
                    maximumLineCount: 1
                }
            }

            Rectangle {
                visible: card.workspaceBadge.length > 0
                Layout.alignment: Qt.AlignVCenter
                radius: Math.max(3, Math.min(5, theme.radius))
                color: Qt.alpha(theme.foreground, theme.light ? 0.06 : 0.08)
                border.width: 1
                border.color: card.item.isActiveWorkspace
                              ? Qt.alpha(card.selectionColor, 0.55)
                              : Qt.alpha(theme.foreground, 0.10)
                implicitWidth: wsBadgeRow.implicitWidth + 12
                implicitHeight: 22

                RowLayout {
                    id: wsBadgeRow
                    anchors.centerIn: parent
                    spacing: 5

                    Rectangle {
                        visible: !!card.item.isActiveWorkspace
                        Layout.preferredWidth: 5
                        Layout.preferredHeight: 5
                        radius: 3
                        color: card.selectionColor
                    }

                    Label {
                        text: card.workspaceBadge
                        font.pixelSize: 10
                        font.weight: card.item.isActiveWorkspace ? Font.DemiBold : Font.Normal
                        color: card.item.isActiveWorkspace ? theme.foreground : card.mutedText
                    }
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
