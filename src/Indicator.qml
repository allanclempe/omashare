import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

Window {
    id: root
    visible: false
    color: "transparent"
    flags: Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.Tool
    title: qsTr("Screen Sharing")
    width: Math.max(180, Math.ceil(pill.implicitWidth))
    height: Math.max(36, Math.ceil(pill.implicitHeight))
    minimumWidth: width
    minimumHeight: height

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property color liveColor: theme.colors.red ? theme.colors.red : "#ff4d6d"
    readonly property color liveForeground: {
        const lum = 0.2126 * liveColor.r + 0.7152 * liveColor.g + 0.0722 * liveColor.b
        return lum > 0.55 ? "#111111" : "#ffffff"
    }
    readonly property color surfaceColor: Qt.alpha(theme.background, 0.94)
    readonly property color secondaryText: Qt.alpha(theme.foreground, 0.68)
    readonly property color dividerColor: Qt.alpha(theme.foreground, 0.16)
    readonly property int pillRadius: theme.radius > 0 ? Math.min(18, theme.radius + 4) : 0
    readonly property int buttonRadius: theme.radius > 0 ? Math.min(12, theme.radius) : 0

    readonly property string sharingText: {
        const label = shareIndicator.displayLabel
        if (shareIndicator.shareType === "workspace") {
            return shareIndicator.awayIsSpecialWorkspace
                ? qsTr("Sharing %1").arg(qsTr("Special · %1").arg(label))
                : qsTr("Sharing %1").arg(qsTr("Workspace %1").arg(label))
        }
        if (shareIndicator.shareType === "region")
            return qsTr("Sharing Region")
        if (label.length > 0)
            return qsTr("Sharing %1").arg(label)
        return qsTr("Sharing Screen")
    }

    readonly property string awayContextText: {
        if (!shareIndicator.isAway)
            return ""
        if (shareIndicator.awayWorkspaceName.length > 0) {
            return shareIndicator.awayIsSpecialWorkspace
                ? qsTr("Special · %1").arg(shareIndicator.awayWorkspaceName)
                : qsTr("WS %1").arg(shareIndicator.awayWorkspaceName)
        }
        return shareIndicator.awayMonitorName
    }

    function syncPillSize() {
        const w = Math.max(180, Math.ceil(pill.implicitWidth))
        const h = Math.max(36, Math.ceil(pill.implicitHeight))
        shareIndicator.setPillSize(w, h)
        if (shareIndicator.layerShellMode) {
            root.width = w
            root.height = h
        }
    }

    Component.onCompleted: {
        syncPillSize()
        if (!shareIndicator.layerShellMode)
            root.visible = shareIndicator.streamActive
    }

    Connections {
        target: shareIndicator
        function onStreamActiveChanged() {
            if (!shareIndicator.layerShellMode)
                root.visible = shareIndicator.streamActive
        }
    }

    Shortcut {
        sequence: "A"
        enabled: shareIndicator.demoMode
        onActivated: shareIndicator.toggleDemoAway()
    }

    Rectangle {
        id: pill
        objectName: "indicatorPill"
        anchors.centerIn: parent
        implicitWidth: contentRow.implicitWidth + 20
        implicitHeight: 36
        width: implicitWidth
        height: implicitHeight
        radius: root.pillRadius
        color: root.surfaceColor
        border.width: 1
        border.color: Qt.alpha(root.liveColor, 0.58)
        clip: true

        LayoutMirroring.enabled: translator.rightToLeft
        LayoutMirroring.childrenInherit: true

        onImplicitWidthChanged: root.syncPillSize()
        onImplicitHeightChanged: root.syncPillSize()

        RowLayout {
            id: contentRow
            anchors.centerIn: parent
            spacing: 8

            Item {
                Layout.preferredWidth: 14
                Layout.preferredHeight: 14
                Layout.alignment: Qt.AlignVCenter

                Rectangle {
                    id: pulseHalo
                    anchors.centerIn: parent
                    width: 14
                    height: 14
                    radius: 7
                    color: root.liveColor
                    opacity: 0.28

                    SequentialAnimation on opacity {
                        running: !shareIndicator.stopping && !shareIndicator.demoMode
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.55; duration: 900; easing.type: Easing.InOutSine }
                        NumberAnimation { to: 0.16; duration: 900; easing.type: Easing.InOutSine }
                    }
                }

                Rectangle {
                    anchors.centerIn: parent
                    width: 8
                    height: 8
                    radius: 4
                    color: root.liveColor
                }
            }

            Item {
                Layout.preferredWidth: labelRow.implicitWidth
                Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter

                RowLayout {
                    id: labelRow
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6

                    Text {
                        id: primaryLabel
                        objectName: "sharingLabel"
                        text: root.sharingText
                        textFormat: Text.PlainText
                        color: theme.foreground
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                        Layout.maximumWidth: 210
                    }

                    Text {
                        objectName: "awayContextLabel"
                        visible: root.awayContextText.length > 0
                        text: "· " + root.awayContextText
                        textFormat: Text.PlainText
                        color: root.secondaryText
                        font.pixelSize: 11
                        elide: Text.ElideRight
                        Layout.maximumWidth: 110
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: shareIndicator.isAway && !shareIndicator.stopping
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: shareIndicator.jumpToShared()
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.preferredHeight: 16
                Layout.alignment: Qt.AlignVCenter
                color: root.dividerColor
            }

            AbstractButton {
                id: jumpBtn
                objectName: "jumpButton"
                visible: shareIndicator.isAway
                enabled: !shareIndicator.stopping
                Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter
                leftPadding: 9
                rightPadding: 9
                hoverEnabled: true
                onClicked: shareIndicator.jumpToShared()

                background: Rectangle {
                    radius: root.buttonRadius
                    color: jumpBtn.pressed
                        ? Qt.alpha(theme.accent, 0.30)
                        : (jumpBtn.hovered ? Qt.alpha(theme.accent, 0.20) : Qt.alpha(theme.foreground, 0.09))
                    border.width: 1
                    border.color: jumpBtn.hovered ? Qt.alpha(theme.accent, 0.55) : Qt.alpha(theme.foreground, 0.14)
                }

                contentItem: Text {
                    text: qsTr("Jump")
                    textFormat: Text.PlainText
                    color: theme.foreground
                    font.pixelSize: 11
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            AbstractButton {
                id: stopBtn
                objectName: "stopButton"
                enabled: !shareIndicator.stopping
                Layout.preferredHeight: 24
                Layout.alignment: Qt.AlignVCenter
                leftPadding: 10
                rightPadding: 10
                hoverEnabled: true
                onClicked: shareIndicator.stopSharing()

                background: Rectangle {
                    radius: root.buttonRadius
                    color: stopBtn.pressed
                        ? Qt.darker(root.liveColor, 1.18)
                        : (stopBtn.hovered ? Qt.lighter(root.liveColor, 1.08) : root.liveColor)
                }

                contentItem: Text {
                    text: shareIndicator.stopping ? qsTr("Stopping…") : qsTr("Stop")
                    textFormat: Text.PlainText
                    color: root.liveForeground
                    font.pixelSize: 11
                    font.weight: Font.Bold
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }
}
