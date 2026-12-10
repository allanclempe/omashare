#include "xdph.h"

#include <QRegularExpression>
#include <charconv>
#include <limits>
#include <string_view>

namespace Xdph {

namespace {

bool parseUInt32(std::string_view sv, quint32 &out) {
    if (sv.empty())
        return false;
    uint32_t value = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size())
        return false;
    out = value;
    return true;
}

bool parseUInt64(std::string_view sv, quint64 &out) {
    if (sv.empty())
        return false;
    uint64_t value = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size())
        return false;
    out = value;
    return true;
}

bool parseInt32(std::string_view sv, int &out) {
    if (sv.empty())
        return false;
    int32_t value = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), value);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size())
        return false;
    out = value;
    return true;
}

std::optional<std::string_view> takeUntil(std::string_view &sv, std::string_view delimiter) {
    const size_t pos = sv.find(delimiter);
    if (pos == std::string_view::npos)
        return std::nullopt;
    const std::string_view part = sv.substr(0, pos);
    sv.remove_prefix(pos + delimiter.size());
    return part;
}

std::optional<QString> takeLengthPrefixed(std::string_view &sv) {
    const auto lenStr = takeUntil(sv, ":");
    if (!lenStr)
        return std::nullopt;
    quint32 byteLen = 0;
    if (!parseUInt32(*lenStr, byteLen) || byteLen > sv.size())
        return std::nullopt;
    const QString value = QString::fromUtf8(sv.data(), static_cast<qsizetype>(byteLen));
    sv.remove_prefix(byteLen);
    return value;
}

} // namespace

QVector<WindowEntry> parseWindowList(const QByteArray &raw) {
    QVector<WindowEntry> entries;
    std::string_view sv(raw.constData(), static_cast<size_t>(raw.size()));

    while (!sv.empty()) {
        const auto idPart = takeUntil(sv, "[HC>]");
        if (!idPart)
            break;
        quint32 handleLo = 0;
        if (!parseUInt32(*idPart, handleLo))
            break;

        const auto classPart = takeUntil(sv, "[HT>]");
        if (!classPart)
            break;

        const auto titlePart = takeUntil(sv, "[HE>]");
        if (!titlePart)
            break;

        const auto addrPart = takeUntil(sv, "[HA>]");
        if (!addrPart)
            break;
        quint64 windowAddress = 0;
        if (!parseUInt64(*addrPart, windowAddress))
            break;

        WindowEntry entry;
        entry.handleLo = handleLo;
        entry.windowClass = QString::fromUtf8(classPart->data(), static_cast<qsizetype>(classPart->size()));
        entry.title = QString::fromUtf8(titlePart->data(), static_cast<qsizetype>(titlePart->size()));
        entry.windowAddress = windowAddress;
        entries.push_back(std::move(entry));
    }

    return entries;
}

QVector<OutputEntry> parseOutputList(const QByteArray &raw) {
    QVector<OutputEntry> entries;
    std::string_view sv(raw.constData(), static_cast<size_t>(raw.size()));

    while (!sv.empty()) {
        const auto name = takeLengthPrefixed(sv);
        if (!name || sv.empty() || sv.front() != ':')
            break;
        sv.remove_prefix(1);

        const auto xStr = takeUntil(sv, ":");
        const auto yStr = takeUntil(sv, ":");
        const auto wStr = takeUntil(sv, ":");
        const auto hStr = takeUntil(sv, ";");
        if (!xStr || !yStr || !wStr || !hStr)
            break;

        OutputEntry output;
        output.name = *name;
        if (!parseInt32(*xStr, output.x) || !parseInt32(*yStr, output.y) || !parseInt32(*wStr, output.width)
            || !parseInt32(*hStr, output.height) || output.name.isEmpty() || output.width <= 0 || output.height <= 0) {
            continue;
        }
        output.hasGeometry = true;
        entries.push_back(std::move(output));
    }

    return entries;
}

QVector<WorkspaceEntry> parseWorkspaceListV3(const QByteArray &raw) {
    QVector<WorkspaceEntry> entries;
    std::string_view sv(raw.constData(), static_cast<size_t>(raw.size()));

    while (!sv.empty()) {
        const auto idPart = takeUntil(sv, "[HN>]");
        if (!idPart)
            break;
        quint64 trackerId = 0;
        if (!parseUInt64(*idPart, trackerId) || trackerId == 0)
            break;

        const auto name = takeLengthPrefixed(sv);
        if (!name || !sv.starts_with("[HM>]"))
            break;
        sv.remove_prefix(5);

        const auto countPart = takeUntil(sv, ":");
        if (!countPart)
            break;
        quint32 outputCount = 0;
        if (!parseUInt32(*countPart, outputCount))
            break;

        QStringList outputs;
        outputs.reserve(static_cast<qsizetype>(outputCount));
        bool ok = true;
        for (quint32 i = 0; i < outputCount; ++i) {
            const auto outName = takeLengthPrefixed(sv);
            if (!outName) {
                ok = false;
                break;
            }
            if (!outName->isEmpty() && !outputs.contains(*outName))
                outputs.push_back(*outName);
        }
        if (!ok || !sv.starts_with("[HE>]"))
            break;
        sv.remove_prefix(5);

        WorkspaceEntry ws;
        ws.trackerId = trackerId;
        ws.name = *name;
        ws.outputs = std::move(outputs);
        entries.push_back(std::move(ws));
    }

    return entries;
}

QVector<WorkspaceEntry> parseWorkspaceListV2(const QByteArray &raw) {
    QVector<WorkspaceEntry> entries;
    std::string_view sv(raw.constData(), static_cast<size_t>(raw.size()));

    while (!sv.empty()) {
        const auto name = takeLengthPrefixed(sv);
        if (!name || sv.empty() || sv.front() != ':')
            break;
        sv.remove_prefix(1);

        const auto idPart = takeUntil(sv, ";");
        if (!idPart)
            break;
        quint64 trackerId = 0;
        if (!parseUInt64(*idPart, trackerId) || trackerId == 0)
            continue;

        WorkspaceEntry ws;
        ws.trackerId = trackerId;
        ws.name = *name;
        entries.push_back(std::move(ws));
    }

    return entries;
}

QVector<WorkspaceEntry> parseWorkspaceListLegacy(const QByteArray &raw) {
    QVector<WorkspaceEntry> entries;
    std::string_view sv(raw.constData(), static_cast<size_t>(raw.size()));

    while (!sv.empty()) {
        const auto namePart = takeUntil(sv, "[HN>]");
        if (!namePart)
            break;
        if (namePart->empty())
            continue;
        WorkspaceEntry ws;
        ws.trackerId = 0;
        ws.name = QString::fromUtf8(namePart->data(), static_cast<qsizetype>(namePart->size()));
        entries.push_back(std::move(ws));
    }

    return entries;
}

QVector<WorkspaceEntry> parseBestWorkspaceList(const QByteArray &v3, const QByteArray &v2, const QByteArray &legacy) {
    if (!v3.isEmpty()) {
        auto parsed = parseWorkspaceListV3(v3);
        if (!parsed.isEmpty())
            return parsed;
    }
    if (!v2.isEmpty()) {
        auto parsed = parseWorkspaceListV2(v2);
        if (!parsed.isEmpty())
            return parsed;
    }
    return parseWorkspaceListLegacy(legacy);
}

std::optional<RegionSelection> parseSlurpRegion(const QString &raw, const QStringList &knownOutputs) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;

    QString output;
    int x = 0, y = 0, w = 0, h = 0;

    // Accept both `slurp -f "%o %X %Y %W %H"` and `<output>@<x>,<y>,<w>,<h>`.
    static const QRegularExpression spaceRe(QStringLiteral("^(\\S+)\\s+(-?\\d+)\\s+(-?\\d+)\\s+(\\d+)\\s+(\\d+)$"));
    static const QRegularExpression atRe(QStringLiteral("^([^@\\s]+)@(-?\\d+),(-?\\d+),(\\d+),(\\d+)$"));

    QRegularExpressionMatch match = spaceRe.match(trimmed);
    if (!match.hasMatch())
        match = atRe.match(trimmed);
    if (!match.hasMatch())
        return std::nullopt;

    output = match.captured(1);
    bool okX = false, okY = false, okW = false, okH = false;
    x = match.captured(2).toInt(&okX);
    y = match.captured(3).toInt(&okY);
    w = match.captured(4).toInt(&okW);
    h = match.captured(5).toInt(&okH);

    if (!okX || !okY || !okW || !okH || x < 0 || y < 0 || w <= 0 || h <= 0)
        return std::nullopt;
    if (!knownOutputs.isEmpty() && !knownOutputs.contains(output))
        return std::nullopt;

    return RegionSelection{output, x, y, w, h};
}

QString formatSelection(const Selection &selection, bool allowToken) {
    const QString prefix = QStringLiteral("[SELECTION]") + (allowToken ? QStringLiteral("r/") : QStringLiteral("/"));

    switch (selection.type) {
    case SelectionType::Window:
        if (selection.windowHandleLo == 0)
            return {};
        return prefix + QStringLiteral("window:") + QString::number(selection.windowHandleLo);
    case SelectionType::Output:
        if (selection.output.isEmpty())
            return {};
        return prefix + QStringLiteral("screen:") + selection.output;
    case SelectionType::Workspace:
        if (selection.workspaceId != 0)
            return prefix + QStringLiteral("workspace-id:") + QString::number(selection.workspaceId);
        if (!selection.workspaceName.isEmpty())
            return prefix + QStringLiteral("workspace:") + selection.workspaceName;
        return {};
    case SelectionType::Region:
        if (selection.output.isEmpty() || selection.x < 0 || selection.y < 0 || selection.width <= 0
            || selection.height <= 0) {
            return {};
        }
        return prefix
            + QStringLiteral("region:%1@%2,%3,%4,%5")
                  .arg(selection.output)
                  .arg(selection.x)
                  .arg(selection.y)
                  .arg(selection.width)
                  .arg(selection.height);
    case SelectionType::None:
        return {};
    }

    return {};
}

} // namespace Xdph
