import QtQuick

// Mouse-wheel and touchpad scrolling for Flickable views, matching Omarchy
// shell's touchpad scroll multiplier (3.0x on Wayland layer surfaces where
// Hyprland's touchpad scroll_factor is already applied).
WheelHandler {
    id: root

    required property Flickable flickable
    property real stepHeight: 36

    signal scrolled()

    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
    target: null

    onWheel: function(event) {
        const delta = event.pixelDelta.y !== 0
                      ? event.pixelDelta.y * 3.0
                      : (event.angleDelta.y / 120.0) * root.stepHeight * 3.0
        if (delta === 0) {
            event.accepted = false
            return
        }
        const bottom = root.flickable.originY + Math.max(0, root.flickable.contentHeight - root.flickable.height)
        const nextY = Math.max(root.flickable.originY, Math.min(bottom, root.flickable.contentY - delta))
        if (nextY !== root.flickable.contentY) {
            root.scrolled()
            root.flickable.contentY = nextY
        }
        event.accepted = true
    }
}
