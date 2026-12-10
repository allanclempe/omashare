#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtTypes>
#include <optional>

namespace Xdph {

struct WindowEntry {
    quint32 handleLo = 0;
    QString windowClass;
    QString title;
    quint64 windowAddress = 0;
};

struct OutputEntry {
    QString name;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool hasGeometry = false;
};

struct WorkspaceEntry {
    quint64 trackerId = 0;
    QString name;
    QStringList outputs;
};

struct RegionSelection {
    QString output;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

enum class SelectionType {
    None,
    Window,
    Output,
    Workspace,
    Region,
};

struct Selection {
    SelectionType type = SelectionType::None;
    quint32 windowHandleLo = 0;
    QString output;
    quint64 workspaceId = 0;
    QString workspaceName;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

// Parse XDPH_WINDOW_SHARING_LIST:
// `<handleLo>[HC>]<class>[HT>]<title>[HE>]<windowAddress>[HA>]...`
QVector<WindowEntry> parseWindowList(const QByteArray &raw);

// Parse XDPH_OUTPUT_SHARING_LIST:
// `<nameByteLen>:<name>:<x>:<y>:<w>:<h>;...`
QVector<OutputEntry> parseOutputList(const QByteArray &raw);

// Parse XDPH_WORKSPACE_SHARING_LIST_V3:
// `<trackerId>[HN>]<nameByteLen>:<name>[HM>]<outCount>:<outLen>:<outName>...[HE>]...`
QVector<WorkspaceEntry> parseWorkspaceListV3(const QByteArray &raw);

// Parse XDPH_WORKSPACE_SHARING_LIST_V2:
// `<nameByteLen>:<name>:<trackerId>;...`
QVector<WorkspaceEntry> parseWorkspaceListV2(const QByteArray &raw);

// Parse legacy XDPH_WORKSPACE_SHARING_LIST:
// `<name>[HN>]...`
QVector<WorkspaceEntry> parseWorkspaceListLegacy(const QByteArray &raw);

// Choose the richest available workspace list (V3 -> V2 -> legacy).
QVector<WorkspaceEntry> parseBestWorkspaceList(const QByteArray &v3, const QByteArray &v2, const QByteArray &legacy);

// Parse `slurp -f "%o %X %Y %W %H"` (or `<output>@<x>,<y>,<w>,<h>`) output.
// If knownOutputs is non-empty, output must match one of them.
std::optional<RegionSelection> parseSlurpRegion(const QString &raw, const QStringList &knownOutputs = {});

// Format the `[SELECTION]...` line expected by xdg-desktop-portal-hyprland.
QString formatSelection(const Selection &selection, bool allowToken);

} // namespace Xdph
