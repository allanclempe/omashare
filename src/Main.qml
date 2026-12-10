import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1020
    height: 680
    minimumWidth: 680
    minimumHeight: 480
    visible: !backend.layerShellMode
    title: qsTr("Share Screen")
    color: backend.layerShellMode ? "transparent" : theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color cardSurface: theme.colors.lighter_background
                                         || (theme.light ? Qt.darker(theme.background, 1.04) : Qt.lighter(theme.background, 1.22))
    readonly property color previewSurface: theme.light ? Qt.darker(theme.background, 1.09) : Qt.darker(theme.background, 1.25)
    readonly property color subtleBorder: Qt.alpha(theme.foreground, theme.light ? 0.14 : 0.16)
    readonly property color mutedText: Qt.alpha(theme.foreground, 0.65)
    readonly property bool typing: searchField.activeFocus && backend.activeTab === 0
    readonly property bool typingNonEmpty: typing && searchField.text.length > 0
    readonly property int windowGridColumns: panel.width >= 760 ? 3 : 2
    readonly property int outputGridColumns: backend.outputs.length <= 1 ? 1 : (panel.width >= 760 ? 2 : 1)
    readonly property int workspaceGridColumns: panel.width >= 760 ? 3 : 2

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

    Connections {
        target: backend
        function onActiveTabChanged() {
            win.focusSearchIfWindowsTab()
        }
    }

    // Keyboard shortcuts. Bare letter shortcuts stay disabled while typing in
    // the search box; Ctrl+ and navigation keys stay active throughout.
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

    // Full-screen scrim in Wayland layer-shell mode: catches outside clicks to
    // cancel cleanly so the picker never gets stranded.
    Rectangle {
        anchors.fill: parent
        color: backend.layerShellMode ? Qt.rgba(0, 0, 0, 0.46) : theme.background

        MouseArea {
            anchors.fill: parent
            enabled: backend.layerShellMode
            onClicked: backend.cancel()
        }
    }

    Item {
        id: rootMirror
        focus: true
        anchors.centerIn: backend.layerShellMode ? parent : undefined
        anchors.fill: backend.layerShellMode ? undefined : parent
        width: backend.layerShellMode ? Math.min(1040, Math.max(680, parent.width - 96)) : parent.width
        height: backend.layerShellMode ? Math.min(720, Math.max(480, parent.height - 96)) : parent.height
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Rectangle {
            id: panel
            anchors.fill: parent
            color: theme.background
            radius: backend.layerShellMode ? theme.radius : 0
            border.width: backend.layerShellMode ? 2 : 0
            border.color: backend.layerShellMode ? theme.accent : "transparent"
            clip: true

            // Absorb clicks inside the dialog card so they don't hit the scrim.
            MouseArea {
                anchors.fill: parent
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // ── Top header + category tabs ───────────────────────────────
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 58
                    color: win.cardSurface

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 18
                        anchors.rightMargin: 14
                        spacing: 12

                        RowLayout {
                            spacing: 8

                            Label {
                                text: qsTr("Share Screen")
                                font.pixelSize: 16
                                font.bold: true
                                color: theme.foreground
                            }

                            Rectangle {
                                visible: backend.demoMode
                                radius: Math.min(4, theme.radius)
                                color: Qt.alpha(theme.accent, 0.2)
                                border.width: 1
                                border.color: Qt.alpha(theme.accent, 0.5)
                                implicitWidth: demoLabel.implicitWidth + 10
                                implicitHeight: demoLabel.implicitHeight + 4

                                Label {
                                    id: demoLabel
                                    anchors.centerIn: parent
                                    text: qsTr("Preview")
                                    font.pixelSize: 10
                                    font.bold: true
                                    color: theme.accent
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // Category segmented bar: Windows | Screens | Workspaces | Region
                        Rectangle {
                            radius: Math.min(4, theme.radius)
                            color: Qt.alpha(theme.foreground, theme.light ? 0.06 : 0.08)
                            border.width: 1
                            border.color: win.subtleBorder
                            implicitWidth: tabRow.implicitWidth + 6
                            implicitHeight: 34

                            RowLayout {
                                id: tabRow
                                anchors.centerIn: parent
                                spacing: 2

                                Repeater {
                                    model: [
                                        { id: 0, objectName: "tabWindows", label: qsTr("Windows"), count: backend.totalWindowCount },
                                        { id: 1, objectName: "tabScreens", label: qsTr("Screens"), count: backend.outputs.length },
                                        { id: 2, objectName: "tabWorkspaces", label: qsTr("Workspaces"), count: backend.workspaces.length },
                                        { id: 3, objectName: "tabRegion", label: qsTr("Region"), count: -1 }
                                    ]

                                    delegate: Rectangle {
                                        id: tabPill
                                        required property var modelData
                                        readonly property bool active: backend.activeTab === modelData.id

                                        objectName: modelData.objectName
                                        radius: Math.min(4, theme.radius)
                                        color: active ? theme.accent : (tabMouse.containsMouse ? Qt.alpha(theme.foreground, 0.08) : "transparent")
                                        implicitWidth: tabContent.implicitWidth + 20
                                        implicitHeight: 28

                                        RowLayout {
                                            id: tabContent
                                            anchors.centerIn: parent
                                            spacing: 6

                                            Label {
                                                text: tabPill.modelData.label
                                                font.pixelSize: 12
                                                font.bold: tabPill.active
                                                color: tabPill.active ? theme.accentForeground : theme.foreground
                                            }

                                            Label {
                                                visible: tabPill.modelData.count >= 0
                                                text: String(tabPill.modelData.count)
                                                font.pixelSize: 11
                                                color: tabPill.active
                                                       ? Qt.alpha(theme.accentForeground, 0.82)
                                                       : win.mutedText
                                            }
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

                        ToolButton {
                            objectName: "helpButton"
                            text: "?"
                            font.pixelSize: 14
                            font.bold: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Keyboard Shortcuts")
                            onClicked: helpPopup.opened ? helpPopup.close() : helpPopup.open()
                        }

                        ToolButton {
                            objectName: "closeButton"
                            text: "×"
                            font.pixelSize: 18
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Cancel")
                            onClicked: backend.cancel()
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

                    // ── Page 0: Windows (workspace-grouped + tab-group-aware) ─
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 16
                            spacing: 12

                            // Search bar + filter chips
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 40
                                    radius: Math.min(4, theme.radius)
                                    color: win.cardSurface
                                    border.width: searchField.activeFocus ? 2 : 1
                                    border.color: searchField.activeFocus ? theme.accent : win.subtleBorder

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 12
                                        anchors.rightMargin: 8
                                        spacing: 8

                                        TextInput {
                                            id: searchField
                                            objectName: "searchField"
                                            Layout.fillWidth: true
                                            color: theme.foreground
                                            selectionColor: theme.accent
                                            selectedTextColor: theme.accentForeground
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
                                                text: qsTr("Filter by window title, app, workspace, or group…")
                                                color: win.mutedText
                                                horizontalAlignment: Text.AlignLeft
                                                font.pixelSize: 13
                                                elide: Text.ElideRight
                                            }
                                        }

                                        ToolButton {
                                            visible: searchField.text.length > 0
                                            text: "×"
                                            implicitWidth: 28
                                            implicitHeight: 28
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.searchQuery = ""
                                                searchField.forceActiveFocus()
                                            }
                                        }
                                    }
                                }
                            }

                            // Workspace & Group filter chips
                            Flickable {
                                id: filterFlick
                                visible: backend.workspaceFilters.length > 1
                                Layout.fillWidth: true
                                implicitHeight: 30
                                contentWidth: Math.max(width, filterRow.implicitWidth)
                                contentHeight: 30
                                clip: true
                                flickableDirection: Flickable.HorizontalFlick

                                Row {
                                    id: filterRow
                                    spacing: 6
                                    height: 30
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
                                                    return qsTr("All (%1)").arg(modelData.count)
                                                if (modelData.kind === "current")
                                                    return qsTr("Current (%1)").arg(modelData.count)
                                                if (modelData.kind === "grouped")
                                                    return qsTr("Grouped (%1)").arg(modelData.count)
                                                if (modelData.isSpecial)
                                                    return qsTr("Special · %1 (%2)").arg(modelData.displayName).arg(modelData.count)
                                                return qsTr("WS %1 (%2)").arg(modelData.displayName).arg(modelData.count)
                                            }

                                            objectName: "filter_" + (modelData.id || "all")
                                            height: 28
                                            width: chipLabel.implicitWidth + 20
                                            radius: Math.min(4, theme.radius)
                                            color: active
                                                   ? theme.accent
                                                   : (chipMouse.containsMouse ? Qt.alpha(theme.foreground, 0.10) : win.cardSurface)
                                            border.width: 1
                                            border.color: active ? theme.accent : win.subtleBorder

                                            Label {
                                                id: chipLabel
                                                anchors.centerIn: parent
                                                text: chip.chipText
                                                font.pixelSize: 11
                                                font.bold: chip.active
                                                color: chip.active ? theme.accentForeground : theme.foreground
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

                            // Scrollable workspace-grouped windows
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                Flickable {
                                    id: windowsFlick
                                    anchors.fill: parent
                                    contentWidth: width
                                    contentHeight: sectionsColumn.implicitHeight
                                    clip: true
                                    boundsBehavior: Flickable.StopAtBounds
                                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                    ColumnLayout {
                                        id: sectionsColumn
                                        width: windowsFlick.width - 10
                                        spacing: 16

                                        Repeater {
                                            model: backend.windowSections
                                            delegate: ColumnLayout {
                                                id: sectionCol
                                                required property var modelData
                                                Layout.fillWidth: true
                                                spacing: 8

                                                // Workspace section header
                                                RowLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 8

                                                    Label {
                                                        text: sectionCol.modelData.workspaceName === ""
                                                              ? qsTr("Open Windows")
                                                              : (sectionCol.modelData.isSpecial
                                                                 ? qsTr("Special · %1").arg(sectionCol.modelData.displayName)
                                                                 : qsTr("Workspace %1").arg(sectionCol.modelData.displayName))
                                                        font.pixelSize: 12
                                                        font.bold: true
                                                        color: theme.foreground
                                                    }

                                                    Rectangle {
                                                        visible: !!sectionCol.modelData.isActive
                                                        radius: Math.min(4, theme.radius)
                                                        color: theme.accent
                                                        implicitWidth: wsCurrentLbl.implicitWidth + 10
                                                        implicitHeight: wsCurrentLbl.implicitHeight + 4

                                                        Label {
                                                            id: wsCurrentLbl
                                                            anchors.centerIn: parent
                                                            text: qsTr("Current")
                                                            font.pixelSize: 10
                                                            font.bold: true
                                                            color: theme.accentForeground
                                                        }
                                                    }

                                                    Label {
                                                        visible: !!(sectionCol.modelData.monitorName)
                                                        text: sectionCol.modelData.monitorName || ""
                                                        font.pixelSize: 11
                                                        color: win.mutedText
                                                    }

                                                    Label {
                                                        text: "·  " + qsTr("%Ln windows", "", sectionCol.modelData.windowCount)
                                                        font.pixelSize: 11
                                                        color: win.mutedText
                                                    }

                                                    Item { Layout.fillWidth: true }

                                                    // Quick action to share the entire workspace directly from its section header.
                                                    Rectangle {
                                                        visible: !!sectionCol.modelData.canShareWorkspace
                                                        radius: Math.min(4, theme.radius)
                                                        color: wsQuickMouse.containsMouse ? Qt.alpha(theme.accent, 0.16) : "transparent"
                                                        border.width: 1
                                                        border.color: wsQuickMouse.containsMouse ? theme.accent : win.subtleBorder
                                                        implicitWidth: wsQuickLbl.implicitWidth + 14
                                                        implicitHeight: wsQuickLbl.implicitHeight + 6

                                                        Label {
                                                            id: wsQuickLbl
                                                            anchors.centerIn: parent
                                                            text: qsTr("Share workspace")
                                                            font.pixelSize: 11
                                                            color: wsQuickMouse.containsMouse ? theme.accent : win.mutedText
                                                        }

                                                        MouseArea {
                                                            id: wsQuickMouse
                                                            anchors.fill: parent
                                                            hoverEnabled: true
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: backend.selectWorkspaceByName(sectionCol.modelData.workspaceName)
                                                        }
                                                    }
                                                }

                                                Flow {
                                                    id: sectionFlow
                                                    Layout.fillWidth: true
                                                    spacing: 10

                                                    readonly property real cardWidth: Math.floor((sectionsColumn.width - (win.windowGridColumns - 1) * 10) / win.windowGridColumns)

                                                    Repeater {
                                                        model: sectionCol.modelData.windows
                                                        delegate: WindowCard {
                                                            required property var modelData
                                                            width: sectionFlow.cardWidth
                                                            height: implicitHeight
                                                            item: modelData
                                                            selected: backend.activeTab === 0 && backend.selectedIndex === modelData.flatIndex
                                                            previewRevision: backend.readyPreviews[modelData.previewKey] || 0
                                                            cardBackground: win.cardSurface
                                                            previewBackground: win.previewSurface
                                                            subtleBorder: win.subtleBorder
                                                            mutedText: win.mutedText
                                                            onHovered: backend.selectedIndex = modelData.flatIndex
                                                            onActivated: backend.selectWindow(modelData.handleLo)
                                                            onSelectedChangedToActive: function(target) {
                                                                win.ensureVisibleInFlickable(windowsFlick, sectionsColumn, target)
                                                            }
                                                        }
                                                    }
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
                            anchors.margins: 16
                            spacing: 12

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
                                    contentHeight: outputsGrid.implicitHeight
                                    clip: true
                                    boundsBehavior: Flickable.StopAtBounds
                                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                    GridLayout {
                                        id: outputsGrid
                                        width: outputsFlick.width - 10
                                        columns: win.outputGridColumns
                                        columnSpacing: 12
                                        rowSpacing: 12

                                        Repeater {
                                            model: backend.outputs
                                            delegate: OutputCard {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 100
                                                item: modelData
                                                selected: backend.activeTab === 1 && backend.selectedIndex === modelData.index
                                                previewRevision: backend.readyPreviews[modelData.previewKey] || 0
                                                cardBackground: win.cardSurface
                                                previewBackground: win.previewSurface
                                                subtleBorder: win.subtleBorder
                                                mutedText: win.mutedText
                                                onHovered: backend.selectedIndex = modelData.index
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
                            anchors.margins: 16

                            Flickable {
                                id: workspacesFlick
                                anchors.fill: parent
                                visible: backend.workspaces.length > 0
                                contentWidth: width
                                contentHeight: workspacesGrid.implicitHeight
                                clip: true
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                Flow {
                                    id: workspacesGrid
                                    width: workspacesFlick.width - 10
                                    spacing: 12

                                    readonly property real cardWidth: Math.floor((width - (win.workspaceGridColumns - 1) * 12) / win.workspaceGridColumns)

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
                                            previewBackground: win.previewSurface
                                            subtleBorder: win.subtleBorder
                                            mutedText: win.mutedText
                                            onHovered: backend.selectedIndex = modelData.index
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
                            width: Math.min(parent.width - 64, 460)
                            spacing: 16

                            Rectangle {
                                Layout.alignment: Qt.AlignHCenter
                                implicitWidth: 72
                                implicitHeight: 72
                                radius: theme.radius
                                color: Qt.alpha(theme.accent, 0.14)
                                border.width: 2
                                border.color: theme.accent

                                Label {
                                    anchors.centerIn: parent
                                    text: "⌖"
                                    font.pixelSize: 32
                                    color: theme.accent
                                }
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("Share a Screen Region")
                                font.pixelSize: 18
                                font.bold: true
                                color: theme.foreground
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("This picker hides while you drag a rectangle on any display. Press Escape during selection to come back.")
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
                                color: theme.colors.red || "#e06c75"
                                wrapMode: Text.Wrap
                            }

                            Button {
                                id: selectRegionButton
                                objectName: "selectRegionButton"
                                Layout.alignment: Qt.AlignHCenter
                                text: backend.regionBusy ? qsTr("Selecting region…") : qsTr("Select Region")
                                enabled: !backend.regionBusy
                                highlighted: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.startRegionSelection()
                                contentItem: Label {
                                    text: selectRegionButton.text
                                    font: selectRegionButton.font
                                    color: theme.accentForeground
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

                // ── Footer bar ───────────────────────────────────────────────
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 54
                    color: win.cardSurface

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 16
                        spacing: 12

                        CheckBox {
                            id: restoreCheck
                            objectName: "restoreTokenCheck"
                            text: qsTr("Remember this choice")
                            checked: backend.allowRestoreToken
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onToggled: backend.allowRestoreToken = checked
                        }

                        Item { Layout.fillWidth: true }

                        Label {
                            visible: panel.width >= 760
                            text: qsTr("Enter share · Tab switch · Esc cancel · F1 shortcuts")
                            font.pixelSize: 11
                            color: win.mutedText
                        }

                        Button {
                            objectName: "cancelButton"
                            text: qsTr("Cancel")
                            flat: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.cancel()
                        }

                        Button {
                            id: shareButton
                            objectName: "shareButton"
                            text: backend.activeTab === 3 ? qsTr("Select Region") : qsTr("Share")
                            highlighted: true
                            enabled: (backend.activeTab === 0 && backend.filteredWindows.length > 0)
                                     || (backend.activeTab === 1 && backend.outputs.length > 0)
                                     || (backend.activeTab === 2 && backend.workspaces.length > 0)
                                     || (backend.activeTab === 3 && !backend.regionBusy)
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.activateSelected()
                            contentItem: Label {
                                text: shareButton.text
                                font: shareButton.font
                                color: theme.accentForeground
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
