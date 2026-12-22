#pragma once

#include "hyprland_state.h"
#include "share_session.h"

#include <QColor>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QTimer>

class IndicatorBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString shareType READ shareType NOTIFY shareChanged)
    Q_PROPERTY(QString displayLabel READ displayLabel NOTIFY shareChanged)
    Q_PROPERTY(QString detailTitle READ detailTitle NOTIFY shareChanged)
    Q_PROPERTY(QString windowClass READ windowClass NOTIFY shareChanged)
    Q_PROPERTY(QString awayWorkspaceName READ awayWorkspaceName NOTIFY placementChanged)
    Q_PROPERTY(bool awayIsSpecialWorkspace READ awayIsSpecialWorkspace NOTIFY placementChanged)
    Q_PROPERTY(QString awayMonitorName READ awayMonitorName NOTIFY placementChanged)
    Q_PROPERTY(bool isAway READ isAway NOTIFY placementChanged)
    Q_PROPERTY(QString targetMonitorName READ targetMonitorName NOTIFY placementChanged)
    Q_PROPERTY(int pillX READ pillX NOTIFY placementChanged)
    Q_PROPERTY(int pillY READ pillY NOTIFY placementChanged)
    Q_PROPERTY(bool layerShellMode READ layerShellMode CONSTANT)
    Q_PROPERTY(bool streamActive READ streamActive NOTIFY streamActiveChanged)
    Q_PROPERTY(bool demoMode READ demoMode NOTIFY shareChanged)
    Q_PROPERTY(bool stopping READ stopping NOTIFY stoppingChanged)
    Q_PROPERTY(QColor liveColor READ liveColor NOTIFY highlightColorChanged)

public:
    struct PillPlacement {
        QString monitorName;
        int x = 16;
        int y = 36;
        bool isAway = false;
        QString liveTitle;
        QString awayWorkspaceName;
        bool awayIsSpecialWorkspace = false;
        QString awayMonitorName;
    };

    explicit IndicatorBackend(QObject *parent = nullptr);
    ~IndicatorBackend() override;

    // Pure geometry helper used both live and in unit tests.
    static PillPlacement computePillPlacement(const ShareSession::ActiveShare &share, const Hypr::Snapshot &snap,
                                              int pillWidth, int pillHeight);

    void setLayerShellMode(bool enabled) { m_layerShellMode = enabled; }
    bool layerShellMode() const { return m_layerShellMode; }

    void setHighlightColors(const QColor &primary, const QColor &secondary);

    // Override external paths/commands for tests.
    void setPathsForTesting(const QString &statePath, const QString &hyprSocketPath,
                            const QString &hyprEventSocketPath, const QString &pwDumpCmd, const QString &pwCliCmd);
    void setGracePeriodMs(int ms) { m_gracePeriodMs = ms; }
    void setEmptyGraceMs(int ms) { m_emptyGraceMs = std::max(0, ms); }
    void setPollIntervalMs(int ms);

    // Start tracking an active share loaded from statePath (or explicit share).
    bool startLive(const std::optional<ShareSession::ActiveShare> &explicitShare = std::nullopt);
    void loadDemo(bool away = false);

    // Cleanly release Hyprland rules/state if this process still owns the session.
    void cleanupIfOwner();

    QString shareType() const { return m_share.type; }
    QString displayLabel() const;
    QString detailTitle() const { return m_liveTitle.isEmpty() ? m_share.label : m_liveTitle; }
    QString windowClass() const { return m_share.windowClass; }
    QString awayWorkspaceName() const { return m_awayWorkspaceName; }
    bool awayIsSpecialWorkspace() const { return m_awayIsSpecialWorkspace; }
    QString awayMonitorName() const { return m_awayMonitorName; }
    bool isAway() const { return m_isAway; }
    QString targetMonitorName() const { return m_targetMonitorName; }
    int pillX() const { return m_pillX; }
    int pillY() const { return m_pillY; }
    bool demoMode() const { return m_demoMode; }
    bool streamActive() const { return m_streamActive; }
    bool stopping() const { return m_stopping; }
    QColor liveColor() const { return QColor(m_primaryHighlightHex); }

    Q_INVOKABLE void setPillSize(int width, int height);
    Q_INVOKABLE void jumpToShared();
    Q_INVOKABLE void stopSharing();
    Q_INVOKABLE void toggleDemoAway();

signals:
    void shareChanged();
    void placementChanged();
    void streamActiveChanged();
    void stoppingChanged();
    void highlightColorChanged();
    void finished();

private:
    void connectEvents();
    void handleEventLine(const QByteArray &line);
    void refreshPlacement();
    void applyHyprlandRules();
    void activateLiveStream();
    void startPipewireCheck();
    void handlePipewireResult(const QByteArray &stdoutBytes);
    void finishSession();

    ShareSession::ActiveShare m_share;
    bool m_layerShellMode = false;
    bool m_demoMode = false;
    bool m_stopping = false;
    bool m_cleanedUp = false;

    QString m_statePath;
    QString m_hyprSocketPath;
    QString m_hyprEventSocketPath;
    QString m_pwDumpCmd;
    QString m_pwCliCmd;

    QString m_primaryHighlightHex = QStringLiteral("#ff3b30");
    QString m_secondaryHighlightHex = QStringLiteral("#ff6259");

    int m_pillWidth = 320;
    int m_pillHeight = 36;
    QString m_targetMonitorName;
    int m_pillX = 16;
    int m_pillY = 36;
    bool m_isAway = false;
    QString m_liveTitle;
    QString m_awayWorkspaceName;
    bool m_awayIsSpecialWorkspace = false;
    QString m_awayMonitorName;

    QLocalSocket m_events;
    QByteArray m_eventBuffer;
    QTimer m_eventReconnect;
    QTimer m_geometryDebounce;
    QTimer m_geometryFallback;

    QProcess m_pwProcess;
    QTimer m_pwPollTimer;
    QTimer m_pwTimeout;
    bool m_sawLiveStream = false;
    bool m_streamActive = false;
    bool m_sawPreviewStream = false;
    bool m_hadBrowserSharingBarAtStart = false;
    QSet<quint32> m_previewNodeIds;
    int m_consecutiveEmptyPolls = 0;
    qint64 m_emptySinceMs = 0;
    qint64 m_startedMonotonicMs = 0;
    int m_gracePeriodMs = 45000;
    int m_emptyGraceMs = 3000;
    int m_pollIntervalMs = 1500;
    int m_startupPollIntervalMs = 100;
};
