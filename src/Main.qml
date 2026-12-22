import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1120
    height: 760
    minimumWidth: 680
    minimumHeight: 500
    visible: !backend.layerShellMode
    title: qsTr("Share Screen")
    color: backend.layerShellMode ? "transparent" : theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: translator.rightToLeft

    // Thoughtful theme surface hierarchy: on monochrome/slate themes where
    // `accent` is a low-chroma grey, promote `foreground` for selection rings
    // and primary CTAs so interactive focus always reads crisply; on vivid
    // themes keep `theme.accent` and `theme.accentForeground`.
    readonly property bool isMonochromeAccent: theme.accent.hsvSaturation < 0.22
    readonly property color selectionColor: isMonochromeAccent ? theme.foreground : theme.accent
    readonly property color ctaFill: isMonochromeAccent ? theme.foreground : theme.accent
    readonly property color ctaForeground: {
        if (!isMonochromeAccent)
            return theme.accentForeground
        const lum = 0.2126 * ctaFill.r + 0.7152 * ctaFill.g + 0.0722 * ctaFill.b
        return lum > 0.45 ? "#101315" : "#ffffff"
    }

    readonly property color panelBorder: Qt.alpha(theme.foreground, theme.light ? 0.16 : 0.18)
    readonly property color cardSurface: Qt.tint(theme.background, Qt.alpha(theme.foreground, theme.light ? 0.035 : 0.048))
    readonly property color cardHoverSurface: Qt.tint(theme.background, Qt.alpha(theme.foreground, theme.light ? 0.07 : 0.09))
    readonly property color trackSurface: Qt.tint(theme.background, Qt.alpha(theme.foreground, theme.light ? 0.05 : 0.06))
    readonly property color activeSegmentSurface: Qt.tint(theme.background, Qt.alpha(theme.foreground, theme.light ? 0.11 : 0.15))
    readonly property color previewSurface: theme.light
                                            ? Qt.tint(theme.background, Qt.rgba(0, 0, 0, 0.055))
                                            : Qt.darker(theme.background, 1.42)
    readonly property color subtleBorder: Qt.alpha(theme.foreground, theme.light ? 0.11 : 0.11)
    readonly property color mutedText: Qt.alpha(theme.foreground, 0.64)

    readonly property bool typing: searchField.activeFocus && backend.activeTab === 0
    readonly property bool typingNonEmpty: typing && searchField.text.length > 0

    // Spacious 2-column grid (macOS Teams native style) so every window preview
    // is large and easy to recognize at a glance while scrolling.
    readonly property int windowGridColumns: panel.width >= 680 ? 2 : 1
    readonly property int outputGridColumns: backend.outputs.length <= 1 ? 1 : (panel.width >= 680 ? 2 : 1)
    readonly property int workspaceGridColumns: panel.width >= 680 ? 2 : 1
    property bool scrollHoverLock: false

    Timer {
        id: scrollLockTimer
        interval: 140
        onTriggered: win.scrollHoverLock = false
    }

    function lockHoverDuringScroll() {
        win.scrollHoverLock = true
        scrollLockTimer.restart()
    }

    function focusSearchIfWindowsTab() {
        if (backend.activeTab === 0) {
            searchField.forceActiveFocus()
        } else {
            rootMirror.forceActiveFocus()
        }
    }

    function handleEscape() {
        if (helpPopup.opened) {
            helpPopup.close()
            return
        }
        if (backend.activeTab === 0 && backend.searchQuery.length > 0) {
            backend.searchQuery = ""
            return
        }
        if (backend.activeTab === 0 && backend.workspaceFilter.length > 0) {
            backend.workspaceFilter = ""
            return
        }
        backend.cancel()
    }

    function ensureVisibleInFlickable(flick, contentRoot, targetItem) {
        if (!flick || !contentRoot || !targetItem)
            return
        const pos = targetItem.mapToItem(contentRoot, 0, 0)
        const top = pos.y
        const bottom = top + targetItem.height
        const pad = 16
        if (top - pad < flick.contentY) {
            flick.contentY = Math.max(0, top - pad)
        } else if (bottom + pad > flick.contentY + flick.height) {
            const maxScroll = Math.max(0, flick.contentHeight - flick.height)
            flick.contentY = Math.min(maxScroll, bottom + pad - flick.height)
        }
    }

    function gridStepColumns() {
        if (backend.activeTab === 0)
            return win.windowGridColumns
        if (backend.activeTab === 1)
            return win.outputGridColumns
        if (backend.activeTab === 2)
            return win.workspaceGridColumns
        return 1
    }

    Component.onCompleted: focusSearchIfWindowsTab()

    // On Wayland layer-shell, wl_keyboard.enter arrives after show(), so grab
    // search focus when the window actually becomes active.
    onActiveChanged: if (active) focusSearchIfWindowsTab()

    Connections {
        target: backend
        function onActiveTabChanged() {
            win.focusSearchIfWindowsTab()
        }
    }

    Shortcut { sequence: "F1"; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: helpPopup.opened ? helpPopup.close() : helpPopup.open() }

    Shortcut { sequence: "Escape"; onActivated: win.handleEscape() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: backend.cancel() }
    Shortcut { sequence: "Ctrl+W"; onActivated: backend.cancel() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: backend.cancel() }

    Shortcut { sequence: "Tab"; onActivated: backend.activeTab = (backend.activeTab + 1) % 4 }
    Shortcut { sequence: "Backtab"; onActivated: backend.activeTab = (backend.activeTab + 3) % 4 }
    Shortcut { sequence: "Ctrl+1"; onActivated: backend.activeTab = 0 }
    Shortcut { sequence: "Ctrl+2"; onActivated: backend.activeTab = 1 }
    Shortcut { sequence: "Ctrl+3"; onActivated: backend.activeTab = 2 }
    Shortcut { sequence: "Ctrl+4"; onActivated: backend.activeTab = 3 }

    Shortcut {
        sequence: "Ctrl+F"
        onActivated: {
            backend.activeTab = 0
            searchField.forceActiveFocus()
            searchField.selectAll()
        }
    }
    Shortcut {
        sequence: "/"
        enabled: !win.typing
        onActivated: {
            backend.activeTab = 0
            searchField.forceActiveFocus()
        }
    }
    Shortcut {
        sequence: "Ctrl+G"
        enabled: backend.groupedWindowCount > 0
        onActivated: {
            backend.activeTab = 0
            backend.workspaceFilter = backend.workspaceFilter === "__grouped__" ? "" : "__grouped__"
        }
    }
    Shortcut { sequence: "Ctrl+R"; onActivated: backend.refresh() }

    Shortcut { sequence: "Down"; enabled: !helpPopup.opened; onActivated: backend.moveSelection(win.gridStepColumns()) }
    Shortcut { sequence: "Up"; enabled: !helpPopup.opened; onActivated: backend.moveSelection(-win.gridStepColumns()) }
    Shortcut { sequence: "Right"; enabled: !helpPopup.opened && !win.typingNonEmpty; onActivated: backend.moveSelection(win.rightToLeft ? -1 : 1) }
    Shortcut { sequence: "Left"; enabled: !helpPopup.opened && !win.typingNonEmpty; onActivated: backend.moveSelection(win.rightToLeft ? 1 : -1) }
    Shortcut { sequence: "Return"; enabled: !helpPopup.opened; onActivated: backend.activateSelected() }
    Shortcut { sequence: "Enter"; enabled: !helpPopup.opened; onActivated: backend.activateSelected() }

    // Full-screen scrim in Wayland layer-shell mode: outside click cancels.
    Rectangle {
        anchors.fill: parent
        color: backend.layerShellMode ? Qt.rgba(0, 0, 0, 0.56) : theme.background

        MouseArea {
            anchors.fill: parent
            enabled: backend.layerShellMode
            onClicked: backend.cancel()
        }
    }

    // Integer-snapped modal container centered over the Hyprland window that
    // initiated sharing (clamped safely inside the monitor's usable bounds so it
    // never clips off-screen or under the top bar).
    Item {
        id: rootMirror
        focus: true
        readonly property int modalMargin: 24
        width: backend.layerShellMode
               ? Math.round(Math.min(1280, Math.max(760, parent.width * 0.72)))
               : parent.width
        height: backend.layerShellMode
                ? Math.round(Math.min(900, Math.max(540, parent.height * 0.80)))
                : parent.height
        x: {
            if (!backend.layerShellMode)
                return 0
            const minX = backend.monitorReservedLeft + modalMargin
            const maxX = Math.max(minX, parent.width - backend.monitorReservedRight - width - modalMargin)
            const desired = backend.hasCallerAnchor
                            ? Math.round(backend.callerCenterX - width / 2)
                            : Math.round((parent.width - width) / 2)
            return Math.max(minX, Math.min(maxX, desired))
        }
        y: {
            if (!backend.layerShellMode)
                return 0
            const minY = backend.monitorReservedTop + modalMargin
            const maxY = Math.max(minY, parent.height - backend.monitorReservedBottom - height - modalMargin)
            const desired = backend.hasCallerAnchor
                            ? Math.round(backend.callerCenterY - height / 2)
                            : Math.round((parent.height - height) / 2)
            return Math.max(minY, Math.min(maxY, desired))
        }
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Rectangle {
            id: panel
            anchors.fill: parent
            color: theme.background
            radius: backend.layerShellMode ? Math.max(6, theme.radius) : 0
            border.width: backend.layerShellMode ? 1 : 0
            border.color: backend.layerShellMode ? win.panelBorder : "transparent"
            clip: true

            MouseArea {
                anchors.fill: parent
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // ── Single-row sleek header: segmented tabs + inline search + actions ──
                Item {
                    Layout.fillWidth: true
                    implicitHeight: 58

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 14
                        spacing: 12

                        // Recessed macOS-style segmented control
                        Rectangle {
                            radius: Math.max(5, Math.min(8, theme.radius))
                            color: win.trackSurface
                            border.width: 1
                            border.color: win.subtleBorder
                            implicitWidth: segRow.implicitWidth + 6
                            implicitHeight: 36

                            RowLayout {
                                id: segRow
                                anchors.centerIn: parent
                                spacing: 2

                                Repeater {
                                    model: [
                                        { id: 0, objectName: "tabWindows", label: qsTr("Windows") },
                                        { id: 1, objectName: "tabScreens", label: qsTr("Screens") },
                                        { id: 2, objectName: "tabWorkspaces", label: qsTr("Workspaces") },
                                        { id: 3, objectName: "tabRegion", label: qsTr("Region") }
                                    ]

                                    delegate: Rectangle {
                                        id: tabPill
                                        required property var modelData
                                        readonly property bool active: backend.activeTab === modelData.id

                                        objectName: modelData.objectName
                                        radius: Math.max(3, Math.min(6, theme.radius))
                                        color: active
                                               ? win.activeSegmentSurface
                                               : (tabMouse.containsMouse ? Qt.alpha(theme.foreground, 0.06) : "transparent")
                                        border.width: active ? 1 : 0
                                        border.color: active ? Qt.alpha(theme.foreground, theme.light ? 0.14 : 0.18) : "transparent"
                                        implicitWidth: tabLbl.implicitWidth + 24
                                        implicitHeight: 30

                                        Label {
                                            id: tabLbl
                                            anchors.centerIn: parent
                                            text: tabPill.modelData.label
                                            font.pixelSize: 13
                                            font.weight: tabPill.active ? Font.DemiBold : Font.Normal
                                            color: tabPill.active ? theme.foreground : win.mutedText
                                        }

                                        MouseArea {
                                            id: tabMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: backend.activeTab = tabPill.modelData.id
                                        }
                                    }
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // Compact inline search field (Windows tab)
                        Rectangle {
                            visible: backend.activeTab === 0
                            Layout.preferredWidth: Math.min(280, Math.max(180, Math.round(panel.width * 0.25)))
                            implicitHeight: 34
                            radius: Math.max(4, Math.min(6, theme.radius))
                            color: win.cardSurface
                            border.width: searchField.activeFocus ? 1 : 1
                            border.color: searchField.activeFocus
                                          ? Qt.alpha(win.selectionColor, 0.72)
                                          : win.subtleBorder

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 6
                                spacing: 6

                                Label {
                                    text: "⌕"
                                    font.pixelSize: 15
                                    color: searchField.activeFocus ? theme.foreground : win.mutedText
                                }

                                TextInput {
                                    id: searchField
                                    objectName: "searchField"
                                    Layout.fillWidth: true
                                    color: theme.foreground
                                    selectionColor: win.selectionColor
                                    selectedTextColor: win.ctaForeground
                                    horizontalAlignment: win.rightToLeft ? TextInput.AlignRight : TextInput.AlignLeft
                                    font.pixelSize: 13
                                    clip: true
                                    text: backend.searchQuery
                                    onTextChanged: if (backend.searchQuery !== text) backend.searchQuery = text
                                    onAccepted: backend.activateSelected()

                                    Label {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        visible: searchField.text.length === 0
                                        text: qsTr("Type to filter windows…")
                                        color: win.mutedText
                                        horizontalAlignment: Text.AlignLeft
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                }

                                Label {
                                    visible: backend.searchQuery.length > 0 || backend.workspaceFilter.length > 0
                                    text: qsTr("%1 / %2").arg(backend.filteredWindows.length).arg(backend.totalWindowCount)
                                    font.pixelSize: 11
                                    color: win.mutedText
                                }

                                AbstractButton {
                                    id: clearSearchBtn
                                    visible: searchField.text.length > 0
                                    implicitWidth: 22
                                    implicitHeight: 22
                                    hoverEnabled: true
                                    focusPolicy: Qt.NoFocus
                                    onClicked: {
                                        backend.searchQuery = ""
                                        searchField.forceActiveFocus()
                                    }
                                    background: Rectangle {
                                        radius: Math.max(3, Math.min(4, theme.radius))
                                        color: clearSearchBtn.hovered ? Qt.alpha(theme.foreground, 0.10) : "transparent"
                                    }
                                    contentItem: Label {
                                        text: "×"
                                        font.pixelSize: 14
                                        color: win.mutedText
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }
                            }
                        }

                        // Quiet icon buttons for help & cancel
                        AbstractButton {
                            id: helpBtn
                            objectName: "helpButton"
                            implicitWidth: 32
                            implicitHeight: 32
                            hoverEnabled: true
                            focusPolicy: Qt.NoFocus
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Keyboard Shortcuts")
                            onClicked: helpPopup.opened ? helpPopup.close() : helpPopup.open()
                            background: Rectangle {
                                radius: Math.max(4, Math.min(6, theme.radius))
                                color: helpBtn.hovered ? Qt.alpha(theme.foreground, 0.09) : "transparent"
                            }
                            contentItem: Label {
                                text: "?"
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                color: helpBtn.hovered ? theme.foreground : win.mutedText
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        AbstractButton {
                            id: closeBtn
                            objectName: "closeButton"
                            implicitWidth: 32
                            implicitHeight: 32
                            hoverEnabled: true
                            focusPolicy: Qt.NoFocus
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Cancel")
                            onClicked: backend.cancel()
                            background: Rectangle {
                                radius: Math.max(4, Math.min(6, theme.radius))
                                color: closeBtn.hovered ? Qt.alpha(theme.foreground, 0.09) : "transparent"
                            }
                            contentItem: Label {
                                text: "×"
                                font.pixelSize: 17
                                color: closeBtn.hovered ? theme.foreground : win.mutedText
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: win.subtleBorder
                }

                // ── Main content stack ───────────────────────────────────────
                StackLayout {
                    id: pages
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: backend.activeTab

                    // ── Page 0: Windows (macOS Teams style continuous scroll) ─
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 18
                            anchors.rightMargin: 18
                            anchors.topMargin: 12
                            anchors.bottomMargin: 14
                            spacing: 12

                            // Quiet workspace & group filter strip
                            Flickable {
                                id: filterFlick
                                visible: backend.workspaceFilters.length > 1
                                Layout.fillWidth: true
                                implicitHeight: 28
                                contentWidth: Math.max(width, filterRow.implicitWidth)
                                contentHeight: 28
                                clip: true
                                pixelAligned: true
                                flickableDirection: Flickable.HorizontalFlick

                                Row {
                                    id: filterRow
                                    spacing: 6
                                    height: 28
                                    x: win.rightToLeft && implicitWidth < filterFlick.width
                                       ? (filterFlick.width - implicitWidth)
                                       : 0

                                    Repeater {
                                        model: backend.workspaceFilters
                                        delegate: Rectangle {
                                            id: chip
                                            required property var modelData
                                            readonly property bool active: backend.workspaceFilter === modelData.id
                                            readonly property string chipText: {
                                                if (modelData.kind === "all")
                                                    return qsTr("All")
                                                if (modelData.kind === "grouped")
                                                    return qsTr("Grouped")
                                                if (modelData.isSpecial)
                                                    return modelData.displayName
                                                return qsTr("WS %1").arg(modelData.displayName)
                                            }

                                            objectName: "filter_" + (modelData.id || "all")
                                            height: 26
                                            width: chipRow.implicitWidth + 18
                                            radius: Math.max(4, Math.min(6, theme.radius))
                                            color: active
                                                   ? win.activeSegmentSurface
                                                   : (chipMouse.containsMouse ? Qt.alpha(theme.foreground, 0.06) : "transparent")
                                            border.width: 1
                                            border.color: active
                                                          ? Qt.alpha(win.selectionColor, 0.55)
                                                          : win.subtleBorder

                                            RowLayout {
                                                id: chipRow
                                                anchors.centerIn: parent
                                                spacing: 5

                                                Rectangle {
                                                    visible: chip.modelData.kind === "workspace" && !!chip.modelData.isActive
                                                    Layout.preferredWidth: 5
                                                    Layout.preferredHeight: 5
                                                    radius: 3
                                                    color: win.selectionColor
                                                }

                                                Label {
                                                    text: chip.chipText
                                                    font.pixelSize: 11
                                                    font.weight: chip.active ? Font.DemiBold : Font.Normal
                                                    color: chip.active ? theme.foreground : win.mutedText
                                                }
                                            }

                                            MouseArea {
                                                id: chipMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: backend.workspaceFilter = (chip.active && chip.modelData.id !== "") ? "" : chip.modelData.id
                                            }
                                        }
                                    }
                                }
                            }

                            // Continuous 2-column scrollable grid in Hyprland open order
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                Flickable {
                                    id: windowsFlick
                                    anchors.fill: parent
                                    contentWidth: width
                                    contentHeight: windowsGrid.implicitHeight + 4
                                    clip: true
                                    pixelAligned: true
                                    boundsBehavior: Flickable.StopAtBounds
                                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                    WheelScroll {
                                        flickable: windowsFlick
                                        onScrolled: win.lockHoverDuringScroll()
                                    }

                                    Flow {
                                        id: windowsGrid
                                        width: Math.max(200, windowsFlick.width - 12)
                                        spacing: 14

                                        readonly property int cardWidth: Math.floor((width - (win.windowGridColumns - 1) * spacing) / win.windowGridColumns)

                                        Repeater {
                                            model: backend.filteredWindows
                                            delegate: WindowCard {
                                                required property var modelData
                                                width: windowsGrid.cardWidth
                                                height: implicitHeight
                                                item: modelData
                                                selected: backend.activeTab === 0 && backend.selectedIndex === modelData.flatIndex
                                                previewRevision: backend.readyPreviews[modelData.previewKey] || 0
                                                cardBackground: win.cardSurface
                                                cardHoverBackground: win.cardHoverSurface
                                                previewBackground: win.previewSurface
                                                selectionColor: win.selectionColor
                                                subtleBorder: win.subtleBorder
                                                mutedText: win.mutedText
                                                onHovered: if (!win.scrollHoverLock) backend.selectedIndex = modelData.flatIndex
                                                onActivated: backend.selectWindow(modelData.handleLo)
                                                onSelectedChangedToActive: function(target) {
                                                    win.ensureVisibleInFlickable(windowsFlick, windowsGrid, target)
                                                }
                                            }
                                        }
                                    }
                                }

                                // Empty state
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    visible: backend.filteredWindows.length === 0
                                    spacing: 10

                                    Label {
                                        objectName: "emptyWindowsLabel"
                                        Layout.alignment: Qt.AlignHCenter
                                        text: backend.totalWindowCount === 0
                                              ? qsTr("No shareable windows were reported by the portal.")
                                              : qsTr("No windows match your filter.")
                                        font.pixelSize: 14
                                        color: win.mutedText
                                    }

                                    Button {
                                        visible: backend.totalWindowCount > 0 && (backend.searchQuery.length > 0 || backend.workspaceFilter.length > 0)
                                        Layout.alignment: Qt.AlignHCenter
                                        text: qsTr("Clear filter")
                                        Material.roundedScale: theme.radius
                                        focusPolicy: Qt.NoFocus
                                        onClicked: {
                                            backend.searchQuery = ""
                                            backend.workspaceFilter = ""
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // ── Page 1: Screens (Outputs) ────────────────────────────
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 18
                            spacing: 14

                            MonitorMap {
                                visible: backend.outputs.length > 1
                                Layout.fillWidth: true
                                outputs: backend.outputs
                                selectedIndex: backend.activeTab === 1 ? backend.selectedIndex : -1
                                cardBackground: win.cardSurface
                                subtleBorder: win.subtleBorder
                                mutedText: win.mutedText
                                onOutputHovered: function(idx) { backend.selectedIndex = idx }
                                onOutputActivated: function(name) { backend.selectOutput(name) }
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                Flickable {
                                    id: outputsFlick
                                    anchors.fill: parent
                                    contentWidth: width
                                    contentHeight: outputsGrid.implicitHeight + 4
                                    clip: true
                                    pixelAligned: true
                                    boundsBehavior: Flickable.StopAtBounds
                                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                    WheelScroll {
                                        flickable: outputsFlick
                                        onScrolled: win.lockHoverDuringScroll()
                                    }

                                    Flow {
                                        id: outputsGrid
                                        width: Math.max(200, outputsFlick.width - 12)
                                        spacing: 14

                                        readonly property int cardWidth: Math.floor((width - (win.outputGridColumns - 1) * spacing) / win.outputGridColumns)

                                        Repeater {
                                            model: backend.outputs
                                            delegate: OutputCard {
                                                required property var modelData
                                                width: outputsGrid.cardWidth
                                                height: implicitHeight
                                                item: modelData
                                                selected: backend.activeTab === 1 && backend.selectedIndex === modelData.index
                                                previewRevision: backend.readyPreviews[modelData.previewKey] || 0
                                                cardBackground: win.cardSurface
                                                cardHoverBackground: win.cardHoverSurface
                                                previewBackground: win.previewSurface
                                                selectionColor: win.selectionColor
                                                subtleBorder: win.subtleBorder
                                                mutedText: win.mutedText
                                                onHovered: if (!win.scrollHoverLock) backend.selectedIndex = modelData.index
                                                onActivated: backend.selectOutput(modelData.name)
                                            }
                                        }
                                    }
                                }

                                Label {
                                    anchors.centerIn: parent
                                    visible: backend.outputs.length === 0
                                    text: qsTr("No displays available to share.")
                                    font.pixelSize: 14
                                    color: win.mutedText
                                }
                            }
                        }
                    }

                    // ── Page 2: Workspaces ───────────────────────────────────
                    Item {
                        Item {
                            anchors.fill: parent
                            anchors.margins: 18

                            Flickable {
                                id: workspacesFlick
                                anchors.fill: parent
                                visible: backend.workspaces.length > 0
                                contentWidth: width
                                contentHeight: workspacesGrid.implicitHeight + 4
                                clip: true
                                pixelAligned: true
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                WheelScroll {
                                    flickable: workspacesFlick
                                    onScrolled: win.lockHoverDuringScroll()
                                }

                                Flow {
                                    id: workspacesGrid
                                    width: Math.max(200, workspacesFlick.width - 12)
                                    spacing: 14

                                    readonly property int cardWidth: Math.floor((width - (win.workspaceGridColumns - 1) * spacing) / win.workspaceGridColumns)

                                    Repeater {
                                        model: backend.workspaces
                                        delegate: WorkspaceCard {
                                            required property var modelData
                                            width: workspacesGrid.cardWidth
                                            height: implicitHeight
                                            item: modelData
                                            selected: backend.activeTab === 2 && backend.selectedIndex === modelData.index
                                            previewRevision: backend.readyPreviews[modelData.previewKey] || 0
                                            cardBackground: win.cardSurface
                                            cardHoverBackground: win.cardHoverSurface
                                            previewBackground: win.previewSurface
                                            selectionColor: win.selectionColor
                                            subtleBorder: win.subtleBorder
                                            mutedText: win.mutedText
                                            onHovered: if (!win.scrollHoverLock) backend.selectedIndex = modelData.index
                                            onActivated: backend.selectWorkspace(modelData.trackerId, modelData.name)
                                        }
                                    }
                                }
                            }

                            ColumnLayout {
                                anchors.centerIn: parent
                                visible: backend.workspaces.length === 0
                                spacing: 8
                                width: Math.min(parent.width - 32, 460)

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    text: qsTr("No workspaces were reported by the portal.")
                                    font.pixelSize: 15
                                    font.bold: true
                                    color: theme.foreground
                                    wrapMode: Text.Wrap
                                }

                                Label {
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignHCenter
                                    text: qsTr("Workspace sharing requires xdg-desktop-portal-hyprland 1.5 or newer.")
                                    font.pixelSize: 12
                                    color: win.mutedText
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }

                    // ── Page 3: Region ───────────────────────────────────────
                    Item {
                        ColumnLayout {
                            anchors.centerIn: parent
                            width: Math.min(parent.width - 64, 420)
                            spacing: 16

                            Rectangle {
                                Layout.alignment: Qt.AlignHCenter
                                implicitWidth: 64
                                implicitHeight: 64
                                radius: Math.max(6, theme.radius)
                                color: Qt.alpha(win.selectionColor, 0.12)
                                border.width: 1
                                border.color: Qt.alpha(win.selectionColor, 0.55)

                                Label {
                                    anchors.centerIn: parent
                                    text: "⌖"
                                    font.pixelSize: 28
                                    color: win.selectionColor
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("Share a Screen Region")
                                font.pixelSize: 17
                                font.weight: Font.DemiBold
                                color: theme.foreground
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("Drag a rectangle on any display. Press Escape to come back.")
                                font.pixelSize: 13
                                color: win.mutedText
                                wrapMode: Text.Wrap
                            }

                            Label {
                                objectName: "regionErrorLabel"
                                visible: backend.regionErrorKey.length > 0
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: backend.regionErrorKey === "missing"
                                      ? qsTr("slurp is not installed. Install slurp to select a screen region.")
                                      : qsTr("Could not read a valid region from slurp.")
                                font.pixelSize: 12
                                font.bold: true
                                color: theme.colors.bright_red || "#ff3b30"
                                wrapMode: Text.Wrap
                            }

                            AbstractButton {
                                id: selectRegionButton
                                objectName: "selectRegionButton"
                                Layout.alignment: Qt.AlignHCenter
                                implicitHeight: 36
                                leftPadding: 20
                                rightPadding: 20
                                hoverEnabled: true
                                enabled: !backend.regionBusy
                                focusPolicy: Qt.NoFocus
                                text: backend.regionBusy ? qsTr("Selecting region…") : qsTr("Select Region")
                                onClicked: backend.startRegionSelection()

                                background: Rectangle {
                                    radius: Math.max(4, Math.min(6, theme.radius))
                                    color: !selectRegionButton.enabled
                                           ? Qt.alpha(win.ctaFill, 0.45)
                                           : (selectRegionButton.pressed
                                              ? Qt.darker(win.ctaFill, 1.12)
                                              : (selectRegionButton.hovered ? Qt.lighter(win.ctaFill, 1.06) : win.ctaFill))
                                }

                                contentItem: Label {
                                    text: selectRegionButton.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                    color: win.ctaForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: win.subtleBorder
                }

                // ── Slim footer bar ──────────────────────────────────────────
                Item {
                    Layout.fillWidth: true
                    implicitHeight: 54

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        spacing: 12

                        CheckBox {
                            id: restoreCheck
                            objectName: "restoreTokenCheck"
                            text: qsTr("Remember choice")
                            checked: backend.allowRestoreToken
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onToggled: backend.allowRestoreToken = checked
                        }

                        Item { Layout.fillWidth: true }

                        AbstractButton {
                            id: shareButton
                            objectName: "shareButton"
                            implicitHeight: 34
                            leftPadding: 20
                            rightPadding: 20
                            hoverEnabled: true
                            focusPolicy: Qt.NoFocus
                            text: backend.activeTab === 3 ? qsTr("Select Region") : qsTr("Share")
                            enabled: (backend.activeTab === 0 && backend.filteredWindows.length > 0)
                                     || (backend.activeTab === 1 && backend.outputs.length > 0)
                                     || (backend.activeTab === 2 && backend.workspaces.length > 0)
                                     || (backend.activeTab === 3 && !backend.regionBusy)
                            onClicked: backend.activateSelected()

                            background: Rectangle {
                                radius: Math.max(4, Math.min(6, theme.radius))
                                color: !shareButton.enabled
                                       ? Qt.alpha(win.ctaFill, 0.35)
                                       : (shareButton.pressed
                                          ? Qt.darker(win.ctaFill, 1.12)
                                          : (shareButton.hovered ? Qt.lighter(win.ctaFill, 1.06) : win.ctaFill))
                            }

                            contentItem: Label {
                                text: shareButton.text
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                color: win.ctaForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }
    }

    ShortcutHelp {
        id: helpPopup
        objectName: "help"
        rightToLeft: win.rightToLeft
    }
}
