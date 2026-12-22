.pragma library

var MAX_PAYLOAD_BYTES = 16384
var VALID_TYPES = {
  "window": true,
  "screen": true,
  "workspace": true,
  "region": true
}

function sanitizeText(value, maxLen) {
  if (value === null || value === undefined)
    return ""
  var limit = maxLen > 0 ? maxLen : 160
  var text = String(value)
    .replace(/[\u0000-\u001f\u007f-\u009f]/g, " ")
    .replace(/\s+/g, " ")
    .trim()
  if (text.length > limit)
    text = text.slice(0, limit - 1).trim() + "…"
  return text
}

// Neutralize HTML/Qt rich-text delimiters before handing dynamic text to any
// shared sink (such as bar tooltips) whose internal Text format this plugin
// does not control. Uses angle-bracket lookalikes so it stays readable under
// both PlainText and AutoText while preventing tag parsing.
function neutralizeMarkup(value, maxLen) {
  var plain = sanitizeText(value, maxLen)
  return plain.replace(/</g, "\u2039").replace(/>/g, "\u203a")
}

function isPortalStreamNode(node) {
  if (!node)
    return false
  var props = node.properties || null
  var mediaClass = props && props["media.class"] ? String(props["media.class"]) : ""
  if (mediaClass.length > 0 && mediaClass.indexOf("Video/") !== 0)
    return false
  var name = node.name ? String(node.name) : ""
  var mediaName = props && props["media.name"] ? String(props["media.name"]) : ""
  return name.indexOf("xdph-streaming-") === 0
    || mediaName.indexOf("xdph-streaming-") === 0
    || name === "xdg-desktop-portal-hyprland"
}

function emptyShareState() {
  return {
    valid: false,
    type: "",
    label: "",
    appLabel: "",
    workspaceName: "",
    isSpecialWorkspace: false,
    monitorName: ""
  }
}

function parseShareState(rawText) {
  if (typeof rawText !== "string" || rawText.length === 0 || rawText.length > MAX_PAYLOAD_BYTES)
    return emptyShareState()

  var parsed = null
  try {
    parsed = JSON.parse(rawText)
  } catch (e) {
    return emptyShareState()
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed))
    return emptyShareState()

  var type = typeof parsed.type === "string" ? parsed.type : ""
  if (!VALID_TYPES[type])
    return emptyShareState()

  return {
    valid: true,
    type: type,
    label: sanitizeText(parsed.label, 120),
    appLabel: sanitizeText(parsed.appLabel, 48),
    workspaceName: sanitizeText(parsed.workspaceName, 48),
    isSpecialWorkspace: parsed.isSpecialWorkspace === true,
    monitorName: sanitizeText(parsed.monitorName, 48)
  }
}
