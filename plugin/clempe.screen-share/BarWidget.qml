import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import Quickshell.Services.Pipewire
import qs.Commons
import qs.Commons as Commons
import qs.Ui
import "ShareModel.js" as ShareModel

BarWidget {
  id: root
  moduleName: "clempe.screen-share"

  // Preview toggles for `omarchy agent look plugin --set previewActive=true`.
  property bool previewActive: false
  property bool previewPopup: false

  property bool popupOpen: previewPopup
  property var shareMeta: ShareModel.emptyShareState()

  function close() {
    popupOpen = false
  }

  readonly property string runtimeDir: Quickshell.env("XDG_RUNTIME_DIR") || ""
  readonly property string stateFilePath: runtimeDir !== "" ? (runtimeDir + "/omashare/active.json") : ""

  readonly property var portalStreams: {
    var nodes = Pipewire.nodes ? Pipewire.nodes.values : []
    var matches = []
    for (var i = 0; i < nodes.length; i++) {
      if (ShareModel.isPortalStreamNode(nodes[i]))
        matches.push(nodes[i])
    }
    return matches
  }

  readonly property bool sharingActive: previewActive || portalStreams.length > 0
  readonly property int activeStreamCount: previewActive ? 1 : portalStreams.length

  readonly property var effectiveMeta: {
    if (previewActive) {
      return {
        valid: true,
        type: "window",
        label: "Design Review — Roadmap Board",
        appLabel: "Chromium",
        workspaceName: "1",
        isSpecialWorkspace: false,
        monitorName: "DP-3"
      }
    }
    return shareMeta
  }

  readonly property string targetHeadline: {
    var m = effectiveMeta
    if (!m.valid)
      return strings.t("popup.sharingUnknown")
    if (m.type === "window") {
      if (m.appLabel && m.label && m.label !== m.appLabel)
        return m.appLabel + " — " + m.label
      return m.label || m.appLabel || strings.t("popup.sharingUnknown")
    }
    if (m.type === "workspace") {
      var wsName = m.workspaceName || m.label
      if (m.isSpecialWorkspace) {
        var shortName = wsName.indexOf("special:") === 0 ? wsName.slice(8) : wsName
        return strings.t("popup.specialWorkspace").arg(shortName)
      }
      return strings.t("popup.workspace").arg(wsName)
    }
    if (m.type === "region")
      return m.label ? (strings.t("popup.region") + " (" + m.label + ")") : strings.t("popup.region")
    return m.label || m.monitorName || strings.t("popup.sharingUnknown")
  }

  readonly property string targetSubtitle: {
    var m = effectiveMeta
    var parts = []
    if (m.valid && m.type === "window" && m.workspaceName) {
      if (m.isSpecialWorkspace) {
        var shortName = m.workspaceName.indexOf("special:") === 0 ? m.workspaceName.slice(8) : m.workspaceName
        parts.push(strings.t("popup.specialWorkspace").arg(shortName))
      } else {
        parts.push(strings.t("popup.workspace").arg(m.workspaceName))
      }
    }
    if (m.valid && m.monitorName && m.type !== "screen")
      parts.push(m.monitorName)
    if (activeStreamCount > 1)
      parts.push(strings.tn("popup.streamCount", activeStreamCount).arg(Commons.I18n.formatNumber(activeStreamCount)))
    return parts.join(" · ")
  }

  readonly property string safeTooltip: {
    var m = effectiveMeta
    if (m.valid) {
      var shortTarget = m.type === "window" ? (m.appLabel || m.label) : targetHeadline
      if (shortTarget)
        return strings.t("tooltip.sharing").arg(ShareModel.neutralizeMarkup(shortTarget, 64))
    }
    return strings.t("tooltip.active")
  }

  onSharingActiveChanged: {
    if (!sharingActive) {
      popupOpen = false
      shareMeta = ShareModel.emptyShareState()
    } else if (!previewActive) {
      if (root.bar)
        root.bar.run("omashare --ensure-indicator")
      if (stateFilePath !== "")
        shareFile.reload()
    }
  }

  onPreviewPopupChanged: popupOpen = previewPopup

  visible: sharingActive
  implicitWidth: sharingActive ? button.implicitWidth : 0
  implicitHeight: barSize

  Commons.Translations {
    id: strings
    directory: Qt.resolvedUrl("i18n")
  }

  // Only watches active.json while a PipeWire portal share is actually active.
  FileView {
    id: shareFile
    path: root.sharingActive && !root.previewActive ? root.stateFilePath : ""
    watchChanges: root.sharingActive && !root.previewActive
    onLoaded: root.shareMeta = ShareModel.parseShareState(shareFile.text())
    onFileChanged: reload()
    onLoadFailed: root.shareMeta = ShareModel.emptyShareState()
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    visible: root.sharingActive
    text: "󱒃"
    active: true
    useActiveColor: true
    activeColor: root.bar ? root.bar.urgent : Commons.Color.urgent
    tooltipText: root.safeTooltip
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) {
        root.popupOpen = false
        if (root.bar) root.bar.run("omashare --stop")
      } else {
        root.popupOpen = !root.popupOpen
      }
    }
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen && root.sharingActive
    contentWidth: popup.fittedContentWidth(Style.space(300))
    contentHeight: popup.fittedContentHeight(column.implicitHeight)

    ColumnLayout {
      id: column
      width: parent.width
      spacing: Style.space(10)

      RowLayout {
        Layout.fillWidth: true
        spacing: Style.space(8)

        Rectangle {
          Layout.preferredWidth: Style.space(8)
          Layout.preferredHeight: Style.space(8)
          radius: width / 2
          color: Commons.Color.urgent
          Layout.alignment: Qt.AlignVCenter
        }

        Text {
          textFormat: Text.PlainText
          text: strings.t("popup.title")
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.subtitle
          font.bold: true
          elide: Text.ElideRight
          Layout.fillWidth: true
        }
      }

      Column {
        Layout.fillWidth: true
        spacing: Style.space(3)

        Text {
          width: parent.width
          textFormat: Text.PlainText
          text: root.targetHeadline
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.body
          elide: Text.ElideRight
        }

        Text {
          width: parent.width
          visible: root.targetSubtitle !== ""
          textFormat: Text.PlainText
          text: root.targetSubtitle
          color: Qt.alpha(Commons.Color.popups.text, 0.70)
          font.family: Style.font.family
          font.pixelSize: Style.font.bodySmall
          elide: Text.ElideRight
        }
      }

      RowLayout {
        Layout.fillWidth: true
        spacing: Style.space(8)

        Button {
          visible: root.effectiveMeta.valid
          Layout.fillWidth: true
          bordered: true
          text: strings.t("action.jump")
          foreground: Commons.Color.popups.text
          onClicked: {
            root.popupOpen = false
            if (root.bar) root.bar.run("omashare --focus-active")
          }
        }

        Button {
          Layout.fillWidth: true
          bordered: true
          iconText: "󰙦"
          text: strings.t("action.stop")
          foreground: Commons.Color.urgent
          accent: Commons.Color.urgent
          onClicked: {
            root.popupOpen = false
            if (root.bar) root.bar.run("omashare --stop")
          }
        }
      }
    }
  }
}
