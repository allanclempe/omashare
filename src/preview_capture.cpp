#include "preview_capture.h"

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "hyprland-toplevel-mapping-v1-client-protocol.h"
#include "hyprland-workspace-image-capture-source-v1-client-protocol.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QStandardPaths>
#include <QTextStream>
#include <QTransform>
#include <QUrl>

#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <memory>
#include <poll.h>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr int kThumbnailMaxWidth = 1280;
constexpr int kThumbnailMaxHeight = 960;
constexpr int kConstraintsTimeoutMs = 450;
constexpr int kFrameTimeoutMs = 650;

QImage::Format qImageFormatForWlShm(uint32_t fmt) {
    switch (fmt) {
    case WL_SHM_FORMAT_ARGB8888:
        return QImage::Format_ARGB32;
    case WL_SHM_FORMAT_XRGB8888:
        return QImage::Format_RGB32;
    case WL_SHM_FORMAT_ABGR8888:
        return QImage::Format_RGBA8888;
    case WL_SHM_FORMAT_XBGR8888:
        return QImage::Format_RGBX8888;
    case WL_SHM_FORMAT_ARGB2101010:
        return QImage::Format_A2RGB30_Premultiplied;
    case WL_SHM_FORMAT_XRGB2101010:
        return QImage::Format_RGB30;
    case WL_SHM_FORMAT_ABGR2101010:
        return QImage::Format_A2BGR30_Premultiplied;
    case WL_SHM_FORMAT_XBGR2101010:
        return QImage::Format_BGR30;
    default:
        return QImage::Format_Invalid;
    }
}

QImage applyWaylandTransform(const QImage &src, uint32_t transform) {
    QImage out = src;
    switch (transform) {
    case WL_OUTPUT_TRANSFORM_90:
        out = out.transformed(QTransform().rotate(270));
        break;
    case WL_OUTPUT_TRANSFORM_180:
        out = out.transformed(QTransform().rotate(180));
        break;
    case WL_OUTPUT_TRANSFORM_270:
        out = out.transformed(QTransform().rotate(90));
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED:
        out = out.flipped(Qt::Horizontal);
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_90:
        out = out.flipped(Qt::Horizontal).transformed(QTransform().rotate(270));
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_180:
        out = out.flipped(Qt::Horizontal).transformed(QTransform().rotate(180));
        break;
    case WL_OUTPUT_TRANSFORM_FLIPPED_270:
        out = out.flipped(Qt::Horizontal).transformed(QTransform().rotate(90));
        break;
    default:
        break;
    }
    return out;
}

int createAnonymousShmFile(std::size_t size) {
    int fd = memfd_create("omashare-preview", MFD_CLOEXEC);
    if (fd < 0)
        return -1;
    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

struct OutputObj {
    wl_output *output = nullptr;
    QString name;
};

struct ToplevelObj {
    ext_foreign_toplevel_handle_v1 *handle = nullptr;
    hyprland_toplevel_window_mapping_handle_v1 *mapping = nullptr;
    QString appId;
    QString title;
    quint64 address = 0;
    bool closed = false;
    bool mappingDone = false;
};

struct WorkspaceObj {
    ext_workspace_handle_v1 *handle = nullptr;
    QString name;
    bool removed = false;
};

struct WaylandContext {
    wl_display *display = nullptr;
    wl_registry *registry = nullptr;
    wl_shm *shm = nullptr;
    ext_image_copy_capture_manager_v1 *captureManager = nullptr;
    ext_output_image_capture_source_manager_v1 *outputSourceManager = nullptr;
    ext_foreign_toplevel_image_capture_source_manager_v1 *toplevelSourceManager = nullptr;
    ext_foreign_toplevel_list_v1 *toplevelList = nullptr;
    hyprland_toplevel_mapping_manager_v1 *mappingManager = nullptr;
    ext_workspace_manager_v1 *workspaceManager = nullptr;
    hyprland_workspace_image_capture_source_manager_v1 *workspaceSourceManager = nullptr;

    std::vector<std::unique_ptr<OutputObj>> outputs;
    std::vector<std::unique_ptr<ToplevelObj>> toplevels;
    std::vector<std::unique_ptr<WorkspaceObj>> workspaces;

    ~WaylandContext() {
        for (auto &tl : toplevels) {
            if (tl->mapping)
                hyprland_toplevel_window_mapping_handle_v1_destroy(tl->mapping);
            if (tl->handle)
                ext_foreign_toplevel_handle_v1_destroy(tl->handle);
        }
        for (auto &ws : workspaces) {
            if (ws->handle)
                ext_workspace_handle_v1_destroy(ws->handle);
        }
        for (auto &o : outputs) {
            if (o->output)
                wl_output_release(o->output);
        }
        if (workspaceSourceManager)
            hyprland_workspace_image_capture_source_manager_v1_destroy(workspaceSourceManager);
        if (workspaceManager)
            ext_workspace_manager_v1_destroy(workspaceManager);
        if (mappingManager)
            hyprland_toplevel_mapping_manager_v1_destroy(mappingManager);
        if (toplevelList)
            ext_foreign_toplevel_list_v1_destroy(toplevelList);
        if (toplevelSourceManager)
            ext_foreign_toplevel_image_capture_source_manager_v1_destroy(toplevelSourceManager);
        if (outputSourceManager)
            ext_output_image_capture_source_manager_v1_destroy(outputSourceManager);
        if (captureManager)
            ext_image_copy_capture_manager_v1_destroy(captureManager);
        if (shm)
            wl_shm_destroy(shm);
        if (registry)
            wl_registry_destroy(registry);
        if (display)
            wl_display_disconnect(display);
    }
};

void outputGeometry(void *, wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t, const char *, const char *, int32_t) {}
void outputMode(void *, wl_output *, uint32_t, int32_t, int32_t, int32_t) {}
void outputDone(void *, wl_output *) {}
void outputScale(void *, wl_output *, int32_t) {}
void outputName(void *data, wl_output *, const char *name) {
    static_cast<OutputObj *>(data)->name = name ? QString::fromUtf8(name) : QString();
}
void outputDescription(void *, wl_output *, const char *) {}

constexpr wl_output_listener kOutputListener{outputGeometry, outputMode, outputDone, outputScale, outputName, outputDescription};

void toplevelClosed(void *data, ext_foreign_toplevel_handle_v1 *) {
    static_cast<ToplevelObj *>(data)->closed = true;
}
void toplevelDone(void *, ext_foreign_toplevel_handle_v1 *) {}
void toplevelTitle(void *data, ext_foreign_toplevel_handle_v1 *, const char *title) {
    static_cast<ToplevelObj *>(data)->title = title ? QString::fromUtf8(title) : QString();
}
void toplevelAppId(void *data, ext_foreign_toplevel_handle_v1 *, const char *appId) {
    static_cast<ToplevelObj *>(data)->appId = appId ? QString::fromUtf8(appId) : QString();
}
void toplevelIdentifier(void *, ext_foreign_toplevel_handle_v1 *, const char *) {}

constexpr ext_foreign_toplevel_handle_v1_listener kToplevelListener{
    toplevelClosed, toplevelDone, toplevelTitle, toplevelAppId, toplevelIdentifier};

void toplevelListNew(void *data, ext_foreign_toplevel_list_v1 *, ext_foreign_toplevel_handle_v1 *handle) {
    auto &ctx = *static_cast<WaylandContext *>(data);
    auto obj = std::make_unique<ToplevelObj>();
    obj->handle = handle;
    ext_foreign_toplevel_handle_v1_add_listener(handle, &kToplevelListener, obj.get());
    ctx.toplevels.push_back(std::move(obj));
}
void toplevelListFinished(void *, ext_foreign_toplevel_list_v1 *) {}

constexpr ext_foreign_toplevel_list_v1_listener kToplevelListListener{toplevelListNew, toplevelListFinished};

void mappingWindowAddress(void *data, hyprland_toplevel_window_mapping_handle_v1 *, uint32_t hi, uint32_t lo) {
    auto *tl = static_cast<ToplevelObj *>(data);
    tl->address = (static_cast<quint64>(hi) << 32) | static_cast<quint64>(lo);
    tl->mappingDone = true;
}
void mappingFailed(void *data, hyprland_toplevel_window_mapping_handle_v1 *) {
    static_cast<ToplevelObj *>(data)->mappingDone = true;
}

constexpr hyprland_toplevel_window_mapping_handle_v1_listener kMappingListener{mappingWindowAddress, mappingFailed};

void workspaceId(void *, ext_workspace_handle_v1 *, const char *) {}
void workspaceName(void *data, ext_workspace_handle_v1 *, const char *name) {
    static_cast<WorkspaceObj *>(data)->name = name ? QString::fromUtf8(name) : QString();
}
void workspaceCoordinates(void *, ext_workspace_handle_v1 *, wl_array *) {}
void workspaceState(void *, ext_workspace_handle_v1 *, uint32_t) {}
void workspaceCapabilities(void *, ext_workspace_handle_v1 *, uint32_t) {}
void workspaceRemoved(void *data, ext_workspace_handle_v1 *) {
    static_cast<WorkspaceObj *>(data)->removed = true;
}

constexpr ext_workspace_handle_v1_listener kWorkspaceListener{
    workspaceId, workspaceName, workspaceCoordinates, workspaceState, workspaceCapabilities, workspaceRemoved};

void wsGroupCapabilities(void *, ext_workspace_group_handle_v1 *, uint32_t) {}
void wsGroupOutputEnter(void *, ext_workspace_group_handle_v1 *, wl_output *) {}
void wsGroupOutputLeave(void *, ext_workspace_group_handle_v1 *, wl_output *) {}
void wsGroupWorkspaceEnter(void *, ext_workspace_group_handle_v1 *, ext_workspace_handle_v1 *) {}
void wsGroupWorkspaceLeave(void *, ext_workspace_group_handle_v1 *, ext_workspace_handle_v1 *) {}
void wsGroupRemoved(void *, ext_workspace_group_handle_v1 *group) {
    ext_workspace_group_handle_v1_destroy(group);
}

constexpr ext_workspace_group_handle_v1_listener kWsGroupListener{
    wsGroupCapabilities, wsGroupOutputEnter, wsGroupOutputLeave, wsGroupWorkspaceEnter, wsGroupWorkspaceLeave, wsGroupRemoved};

void wsManagerGroup(void *, ext_workspace_manager_v1 *, ext_workspace_group_handle_v1 *group) {
    ext_workspace_group_handle_v1_add_listener(group, &kWsGroupListener, nullptr);
}
void wsManagerWorkspace(void *data, ext_workspace_manager_v1 *, ext_workspace_handle_v1 *ws) {
    auto &ctx = *static_cast<WaylandContext *>(data);
    auto obj = std::make_unique<WorkspaceObj>();
    obj->handle = ws;
    ext_workspace_handle_v1_add_listener(ws, &kWorkspaceListener, obj.get());
    ctx.workspaces.push_back(std::move(obj));
}
void wsManagerDone(void *, ext_workspace_manager_v1 *) {}
void wsManagerFinished(void *, ext_workspace_manager_v1 *) {}

constexpr ext_workspace_manager_v1_listener kWsManagerListener{wsManagerGroup, wsManagerWorkspace, wsManagerDone, wsManagerFinished};

void registryGlobal(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    auto &ctx = *static_cast<WaylandContext *>(data);
    if (std::strcmp(interface, wl_shm_interface.name) == 0) {
        ctx.shm = static_cast<wl_shm *>(wl_registry_bind(registry, name, &wl_shm_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
        ctx.captureManager = static_cast<ext_image_copy_capture_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_image_copy_capture_manager_v1_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
        ctx.outputSourceManager = static_cast<ext_output_image_capture_source_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_output_image_capture_source_manager_v1_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name) == 0) {
        ctx.toplevelSourceManager = static_cast<ext_foreign_toplevel_image_capture_source_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_foreign_toplevel_image_capture_source_manager_v1_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, ext_foreign_toplevel_list_v1_interface.name) == 0) {
        ctx.toplevelList = static_cast<ext_foreign_toplevel_list_v1 *>(
            wl_registry_bind(registry, name, &ext_foreign_toplevel_list_v1_interface, std::min(version, 1u)));
        ext_foreign_toplevel_list_v1_add_listener(ctx.toplevelList, &kToplevelListListener, &ctx);
    } else if (std::strcmp(interface, hyprland_toplevel_mapping_manager_v1_interface.name) == 0) {
        ctx.mappingManager = static_cast<hyprland_toplevel_mapping_manager_v1 *>(
            wl_registry_bind(registry, name, &hyprland_toplevel_mapping_manager_v1_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
        ctx.workspaceManager = static_cast<ext_workspace_manager_v1 *>(
            wl_registry_bind(registry, name, &ext_workspace_manager_v1_interface, std::min(version, 1u)));
        ext_workspace_manager_v1_add_listener(ctx.workspaceManager, &kWsManagerListener, &ctx);
    } else if (std::strcmp(interface, hyprland_workspace_image_capture_source_manager_v1_interface.name) == 0) {
        ctx.workspaceSourceManager = static_cast<hyprland_workspace_image_capture_source_manager_v1 *>(
            wl_registry_bind(registry, name, &hyprland_workspace_image_capture_source_manager_v1_interface, std::min(version, 1u)));
    } else if (std::strcmp(interface, wl_output_interface.name) == 0 && version >= 4) {
        auto out = std::make_unique<OutputObj>();
        out->output = static_cast<wl_output *>(wl_registry_bind(registry, name, &wl_output_interface, 4));
        wl_output_add_listener(out->output, &kOutputListener, out.get());
        ctx.outputs.push_back(std::move(out));
    }
}
void registryRemoved(void *, wl_registry *, uint32_t) {}

constexpr wl_registry_listener kRegistryListener{registryGlobal, registryRemoved};

struct SingleCaptureState {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint32_t> shmFormats;
    uint32_t transform = WL_OUTPUT_TRANSFORM_NORMAL;
    bool constraintsDone = false;
    bool stopped = false;
    bool frameDone = false;
    bool frameReady = false;
};

void capBufferSize(void *data, ext_image_copy_capture_session_v1 *, uint32_t width, uint32_t height) {
    auto *st = static_cast<SingleCaptureState *>(data);
    st->width = width;
    st->height = height;
}
void capShmFormat(void *data, ext_image_copy_capture_session_v1 *, uint32_t format) {
    static_cast<SingleCaptureState *>(data)->shmFormats.push_back(format);
}
void capDmabufDevice(void *, ext_image_copy_capture_session_v1 *, wl_array *) {}
void capDmabufFormat(void *, ext_image_copy_capture_session_v1 *, uint32_t, wl_array *) {}
void capSessionDone(void *data, ext_image_copy_capture_session_v1 *) {
    static_cast<SingleCaptureState *>(data)->constraintsDone = true;
}
void capSessionStopped(void *data, ext_image_copy_capture_session_v1 *) {
    auto *st = static_cast<SingleCaptureState *>(data);
    st->stopped = true;
    st->constraintsDone = true;
    st->frameDone = true;
}

constexpr ext_image_copy_capture_session_v1_listener kCapSessionListener{
    capBufferSize, capShmFormat, capDmabufDevice, capDmabufFormat, capSessionDone, capSessionStopped};

void capFrameTransform(void *data, ext_image_copy_capture_frame_v1 *, uint32_t transform) {
    static_cast<SingleCaptureState *>(data)->transform = transform;
}
void capFrameDamage(void *, ext_image_copy_capture_frame_v1 *, int32_t, int32_t, int32_t, int32_t) {}
void capFramePresentation(void *, ext_image_copy_capture_frame_v1 *, uint32_t, uint32_t, uint32_t) {}
void capFrameReady(void *data, ext_image_copy_capture_frame_v1 *) {
    auto *st = static_cast<SingleCaptureState *>(data);
    st->frameReady = true;
    st->frameDone = true;
}
void capFrameFailed(void *data, ext_image_copy_capture_frame_v1 *, uint32_t) {
    static_cast<SingleCaptureState *>(data)->frameDone = true;
}

constexpr ext_image_copy_capture_frame_v1_listener kCapFrameListener{
    capFrameTransform, capFrameDamage, capFramePresentation, capFrameReady, capFrameFailed};

bool dispatchUntil(wl_display *display, const bool *done, const std::atomic_bool &cancelled, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!*done && !cancelled.load(std::memory_order_relaxed)) {
        if (wl_display_dispatch_pending(display) < 0)
            return false;
        if (*done || cancelled.load(std::memory_order_relaxed))
            return *done;

        while (wl_display_prepare_read(display) != 0) {
            if (wl_display_dispatch_pending(display) < 0)
                return false;
            if (*done || cancelled.load(std::memory_order_relaxed))
                return *done;
        }

        bool needFlush = false;
        if (wl_display_flush(display) < 0) {
            if (errno != EAGAIN) {
                wl_display_cancel_read(display);
                return false;
            }
            needFlush = true;
        }

        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (remaining.count() <= 0) {
            wl_display_cancel_read(display);
            return false;
        }

        const int sliceMs = static_cast<int>(std::min<int64_t>(remaining.count(), 50));
        pollfd pfd{wl_display_get_fd(display), static_cast<short>(POLLIN | (needFlush ? POLLOUT : 0)), 0};
        const int rc = poll(&pfd, 1, sliceMs);
        if (rc < 0) {
            wl_display_cancel_read(display);
            if (errno == EINTR)
                continue;
            return false;
        }
        if (rc == 0) {
            wl_display_cancel_read(display);
            continue;
        }
        if (pfd.revents & POLLIN) {
            if (wl_display_read_events(display) < 0)
                return false;
        } else {
            wl_display_cancel_read(display);
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
                return false;
        }
    }
    return *done;
}

QImage captureFromSource(WaylandContext &ctx, ext_image_capture_source_v1 *source, const std::atomic_bool &cancelled) {
    if (!ctx.captureManager || !ctx.shm || !source)
        return {};

    SingleCaptureState st;
    ext_image_copy_capture_session_v1 *session = ext_image_copy_capture_manager_v1_create_session(ctx.captureManager, source, 0);
    if (!session)
        return {};
    ext_image_copy_capture_session_v1_add_listener(session, &kCapSessionListener, &st);

    QImage result;
    if (dispatchUntil(ctx.display, &st.constraintsDone, cancelled, kConstraintsTimeoutMs) && !st.stopped
        && st.width > 0 && st.height > 0 && st.width <= 16384 && st.height <= 16384) {

        constexpr uint32_t preferred[] = {
            WL_SHM_FORMAT_ARGB8888,   WL_SHM_FORMAT_XRGB8888,   WL_SHM_FORMAT_ABGR8888,   WL_SHM_FORMAT_XBGR8888,
            WL_SHM_FORMAT_ARGB2101010, WL_SHM_FORMAT_XRGB2101010, WL_SHM_FORMAT_ABGR2101010, WL_SHM_FORMAT_XBGR2101010,
        };
        uint32_t chosenFormat = 0;
        QImage::Format qFmt = QImage::Format_Invalid;
        for (uint32_t cand : preferred) {
            if (std::find(st.shmFormats.begin(), st.shmFormats.end(), cand) != st.shmFormats.end()) {
                chosenFormat = cand;
                qFmt = qImageFormatForWlShm(cand);
                break;
            }
        }

        if (qFmt != QImage::Format_Invalid) {
            const std::size_t stride = static_cast<std::size_t>(st.width) * 4;
            const std::size_t byteSize = stride * static_cast<std::size_t>(st.height);
            const int fd = createAnonymousShmFile(byteSize);
            if (fd >= 0) {
                void *mem = mmap(nullptr, byteSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
                if (mem != MAP_FAILED) {
                    wl_shm_pool *pool = wl_shm_create_pool(ctx.shm, fd, static_cast<int32_t>(byteSize));
                    wl_buffer *buffer = wl_shm_pool_create_buffer(
                        pool, 0, static_cast<int32_t>(st.width), static_cast<int32_t>(st.height),
                        static_cast<int32_t>(stride), chosenFormat);
                    ext_image_copy_capture_frame_v1 *frame = ext_image_copy_capture_session_v1_create_frame(session);
                    if (frame && buffer) {
                        ext_image_copy_capture_frame_v1_add_listener(frame, &kCapFrameListener, &st);
                        ext_image_copy_capture_frame_v1_attach_buffer(frame, buffer);
                        ext_image_copy_capture_frame_v1_damage_buffer(
                            frame, 0, 0, static_cast<int32_t>(st.width), static_cast<int32_t>(st.height));
                        ext_image_copy_capture_frame_v1_capture(frame);

                        if (dispatchUntil(ctx.display, &st.frameDone, cancelled, kFrameTimeoutMs) && st.frameReady) {
                            QImage raw(static_cast<const uchar *>(mem), static_cast<int>(st.width),
                                       static_cast<int>(st.height), static_cast<qsizetype>(stride), qFmt);
                            QImage owned = raw.convertToFormat(QImage::Format_ARGB32);
                            if (st.transform != WL_OUTPUT_TRANSFORM_NORMAL)
                                owned = applyWaylandTransform(owned, st.transform);
                            if (owned.width() > kThumbnailMaxWidth || owned.height() > kThumbnailMaxHeight) {
                                owned = owned.scaled(kThumbnailMaxWidth, kThumbnailMaxHeight, Qt::KeepAspectRatio,
                                                     Qt::SmoothTransformation);
                            }
                            result = std::move(owned);
                        }
                    }
                    if (frame)
                        ext_image_copy_capture_frame_v1_destroy(frame);
                    if (buffer)
                        wl_buffer_destroy(buffer);
                    if (pool)
                        wl_shm_pool_destroy(pool);
                    munmap(mem, byteSize);
                }
                close(fd);
            }
        }
    }

    ext_image_copy_capture_session_v1_destroy(session);
    wl_display_flush(ctx.display);
    return result;
}

QImage paintSyntheticPreview(const QString &title, const QString &subtitle, const QColor &bg, const QColor &fg,
                             const QColor &accent, int styleSeed, bool isWorkspace) {
    QImage img(960, 600, QImage::Format_ARGB32);
    img.fill(Qt::transparent);

    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.scale(2.0, 2.0);
    const QRect logicalRect(0, 0, 480, 300);

    const QColor surface = bg.lightness() < 128 ? bg.lighter(128) : bg.darker(106);
    const QColor cardBg = bg.lightness() < 128 ? bg.lighter(155) : bg.darker(114);
    const QColor muted(fg.red(), fg.green(), fg.blue(), 130);

    p.fillRect(logicalRect, surface);

    if (isWorkspace) {
        // Miniature tiled workspace grid.
        const int pad = 16;
        QRect left(pad, pad + 18, 210, 218);
        QRect topRight(pad + 222, pad + 18, 226, 102);
        QRect botRight(pad + 222, pad + 132, 226, 104);

        // Top bar
        p.fillRect(QRect(0, 0, 480, 22), bg.darker(115));
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawRoundedRect(QRect(12, 6, 36, 10), 3, 3);

        p.setBrush(cardBg);
        p.setPen(QPen(accent, 2));
        p.drawRoundedRect(left, 6, 6);
        p.setPen(QPen(muted, 1));
        p.drawRoundedRect(topRight, 6, 6);
        p.drawRoundedRect(botRight, 6, 6);

        p.setPen(fg);
        QFont f;
        f.setPixelSize(16);
        f.setBold(true);
        p.setFont(f);
        p.drawText(left.adjusted(12, 12, -12, -12), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, title);

        f.setPixelSize(12);
        f.setBold(false);
        p.setFont(f);
        p.setPen(muted);
        p.drawText(topRight.adjusted(12, 12, -12, -12), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, subtitle);
        return img;
    }

    // Stylized application window preview.
    p.fillRect(QRect(0, 0, 480, 34), bg.darker(112));
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(14, 12, 10, 10);
    p.setBrush(muted);
    p.drawEllipse(30, 12, 10, 10);
    p.drawEllipse(46, 12, 10, 10);

    // Sidebar + content blocks
    p.fillRect(QRect(0, 34, 118, 236), cardBg);
    for (int i = 0; i < 5; ++i) {
        p.setBrush(i == (styleSeed % 5) ? accent : QColor(fg.red(), fg.green(), fg.blue(), 42));
        p.drawRoundedRect(QRect(14, 52 + i * 26, 86 - (i % 2) * 18, 12), 4, 4);
    }

    for (int i = 0; i < 6; ++i) {
        const int lineW = 140 + ((styleSeed * 37 + i * 53) % 175);
        p.setBrush(QColor(fg.red(), fg.green(), fg.blue(), i == 0 ? 90 : 38));
        p.drawRoundedRect(QRect(140, 56 + i * 24, lineW, i == 0 ? 14 : 10), 4, 4);
    }

    QFont f;
    f.setPixelSize(13);
    f.setBold(true);
    p.setFont(f);
    p.setPen(fg);
    p.drawText(QRect(66, 0, 400, 34), Qt::AlignVCenter | Qt::AlignLeft, title);

    f.setPixelSize(11);
    f.setBold(false);
    p.setFont(f);
    p.setPen(muted);
    p.drawText(QRect(140, 224, 320, 28), Qt::AlignVCenter | Qt::AlignLeft, subtitle);

    return img;
}

QString lookupDesktopIcon(const QString &windowClass) {
    if (windowClass.isEmpty())
        return {};

    const QString lower = windowClass.toLower();
    QStringList dirs = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    dirs.removeDuplicates();

    // Fast path: `<class>.desktop` or `<lower>.desktop`.
    auto parseIconFromFile = [](const QString &filePath, const QString &matchWmClass, bool requireWmMatch) -> QString {
        QFile f(filePath);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            return {};
        QTextStream in(&f);
        bool inDesktopEntry = false;
        QString icon;
        QString wmClass;
        while (!in.atEnd()) {
            const QString line = in.readLine().trimmed();
            if (line.startsWith('[')) {
                inDesktopEntry = (line == QStringLiteral("[Desktop Entry]"));
                continue;
            }
            if (!inDesktopEntry)
                continue;
            if (line.startsWith(QStringLiteral("Icon=")))
                icon = line.mid(5).trimmed();
            else if (line.startsWith(QStringLiteral("StartupWMClass=")))
                wmClass = line.mid(15).trimmed();
        }
        if (requireWmMatch && wmClass.compare(matchWmClass, Qt::CaseInsensitive) != 0)
            return {};
        return icon;
    };

    for (const QString &dir : dirs) {
        const QString exact = dir + QLatin1Char('/') + windowClass + QStringLiteral(".desktop");
        if (QFileInfo::exists(exact)) {
            const QString icon = parseIconFromFile(exact, windowClass, false);
            if (!icon.isEmpty())
                return icon;
        }
        const QString lowered = dir + QLatin1Char('/') + lower + QStringLiteral(".desktop");
        if (lowered != exact && QFileInfo::exists(lowered)) {
            const QString icon = parseIconFromFile(lowered, windowClass, false);
            if (!icon.isEmpty())
                return icon;
        }
    }

    // Fallback scan for StartupWMClass matches.
    for (const QString &dir : dirs) {
        const QFileInfoList files = QDir(dir).entryInfoList({QStringLiteral("*.desktop")}, QDir::Files);
        for (const QFileInfo &info : files) {
            const QString icon = parseIconFromFile(info.filePath(), windowClass, true);
            if (!icon.isEmpty())
                return icon;
        }
    }

    return {};
}

} // namespace

void PreviewStore::setImage(const QString &key, const QImage &image) {
    QMutexLocker locker(&m_mutex);
    m_images.insert(key, image);
}

QImage PreviewStore::image(const QString &key) const {
    QMutexLocker locker(&m_mutex);
    return m_images.value(key);
}

bool PreviewStore::hasImage(const QString &key) const {
    QMutexLocker locker(&m_mutex);
    return m_images.contains(key) && !m_images.value(key).isNull();
}

void PreviewStore::clear() {
    QMutexLocker locker(&m_mutex);
    m_images.clear();
}

PreviewImageProvider::PreviewImageProvider(std::shared_ptr<PreviewStore> store)
    : QQuickImageProvider(QQuickImageProvider::Image), m_store(std::move(store)) {}

QImage PreviewImageProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize) {
    const qsizetype q = id.indexOf('?');
    const QString key = QUrl::fromPercentEncoding((q >= 0 ? id.left(q) : id).toUtf8());
    QImage img = m_store ? m_store->image(key) : QImage();
    if (img.isNull()) {
        // Return a 1x1 transparent pixel so QML never logs an image error when a
        // preview hasn't arrived yet; QML hides the Image until hasPreview is true.
        img = QImage(1, 1, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
    } else if (requestedSize.isValid() && !requestedSize.isEmpty()) {
        img = img.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (size)
        *size = img.size();
    return img;
}

AppIconProvider::AppIconProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}

QString AppIconProvider::resolveIconName(const QString &windowClass) {
    if (windowClass.isEmpty())
        return {};
    if (QIcon::hasThemeIcon(windowClass))
        return windowClass;
    const QString lower = windowClass.toLower();
    if (QIcon::hasThemeIcon(lower))
        return lower;
    const QString desktopIcon = lookupDesktopIcon(windowClass);
    if (!desktopIcon.isEmpty())
        return desktopIcon;
    // Try last dotted component (e.g. `com.mitchellh.ghostty` -> `ghostty`).
    const qsizetype dot = lower.lastIndexOf('.');
    if (dot >= 0) {
        const QString tail = lower.mid(dot + 1);
        if (QIcon::hasThemeIcon(tail))
            return tail;
    }
    return {};
}

QImage AppIconProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize) {
    const QString windowClass = QUrl::fromPercentEncoding(id.toUtf8());
    const int dim = requestedSize.isValid() && requestedSize.width() > 0 ? requestedSize.width() : 48;

    QString iconName;
    {
        QMutexLocker locker(&m_mutex);
        auto it = m_iconCache.constFind(windowClass);
        if (it != m_iconCache.constEnd()) {
            iconName = *it;
        } else {
            iconName = resolveIconName(windowClass);
            m_iconCache.insert(windowClass, iconName);
        }
    }

    QIcon icon;
    if (!iconName.isEmpty()) {
        if (QFileInfo::exists(iconName))
            icon = QIcon(iconName);
        else
            icon = QIcon::fromTheme(iconName);
    }

    QImage img;
    if (!icon.isNull())
        img = icon.pixmap(QSize(dim, dim)).toImage();

    if (img.isNull()) {
        // Crisp monogram fallback when no system icon exists for the app class.
        img = QImage(dim, dim, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setBrush(QColor(128, 128, 128, 52));
        p.setPen(QPen(QColor(180, 180, 180, 90), 1.5));
        p.drawRoundedRect(QRectF(1.5, 1.5, dim - 3.0, dim - 3.0), dim * 0.22, dim * 0.22);

        QString letter = windowClass.trimmed();
        const qsizetype dot = letter.lastIndexOf('.');
        if (dot >= 0 && dot + 1 < letter.size())
            letter = letter.mid(dot + 1);
        const QString glyph = letter.isEmpty() ? QStringLiteral("?") : letter.left(1).toUpper();
        QFont f;
        f.setPixelSize(std::max(12, dim / 2));
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(220, 220, 220, 220));
        p.drawText(img.rect(), Qt::AlignCenter, glyph);
    }

    if (size)
        *size = img.size();
    return img;
}

PreviewCaptureManager::PreviewCaptureManager(std::shared_ptr<PreviewStore> store, QObject *parent)
    : QObject(parent), m_store(std::move(store)), m_cancelToken(std::make_shared<std::atomic_bool>(false)) {}

PreviewCaptureManager::~PreviewCaptureManager() {
    cancel();
}

void PreviewCaptureManager::cancel() {
    if (m_cancelToken)
        m_cancelToken->store(true, std::memory_order_relaxed);
    if (m_thread) {
        m_thread->quit();
        m_thread->wait(1500);
        delete m_thread;
        m_thread = nullptr;
    }
}

void PreviewCaptureManager::startCapture(const Hypr::Catalog &catalog) {
    cancel();

    // Build ordered queue: windows first (matches default tab), then outputs,
    // then workspaces, so the active view populates immediately.
    QVector<CaptureRequest> requests;
    requests.reserve(catalog.windows.size() + catalog.outputs.size() + catalog.workspaces.size());

    for (const Hypr::EnrichedWindow &w : catalog.windows) {
        requests.push_back({CaptureRequest::Kind::Window, w.previewKey, w.windowAddress, w.windowClass, w.title, {}});
    }
    for (const Hypr::EnrichedOutput &o : catalog.outputs) {
        requests.push_back({CaptureRequest::Kind::Output, o.previewKey, 0, {}, {}, o.name});
    }
    for (const Hypr::EnrichedWorkspace &ws : catalog.workspaces) {
        requests.push_back({CaptureRequest::Kind::Workspace, ws.previewKey, 0, {}, {}, ws.name});
    }
    if (requests.isEmpty())
        return;

    m_cancelToken = std::make_shared<std::atomic_bool>(false);
    auto cancelToken = m_cancelToken;
    auto store = m_store;

    m_thread = QThread::create([this, requests = std::move(requests), cancelToken, store]() {
        WaylandContext ctx;
        ctx.display = wl_display_connect(nullptr);
        if (!ctx.display) {
            QMetaObject::invokeMethod(this, &PreviewCaptureManager::finished, Qt::QueuedConnection);
            return;
        }

        ctx.registry = wl_display_get_registry(ctx.display);
        wl_registry_add_listener(ctx.registry, &kRegistryListener, &ctx);
        wl_display_roundtrip(ctx.display); // discover globals
        wl_display_roundtrip(ctx.display); // populate output names, toplevels, workspaces

        if (ctx.mappingManager) {
            for (auto &tl : ctx.toplevels) {
                if (tl->handle && !tl->closed) {
                    tl->mapping = hyprland_toplevel_mapping_manager_v1_get_window_for_toplevel(ctx.mappingManager, tl->handle);
                    hyprland_toplevel_window_mapping_handle_v1_add_listener(tl->mapping, &kMappingListener, tl.get());
                }
            }
            wl_display_roundtrip(ctx.display); // resolve 64-bit window addresses
        }

        if (!ctx.captureManager || !ctx.shm) {
            QMetaObject::invokeMethod(this, &PreviewCaptureManager::finished, Qt::QueuedConnection);
            return;
        }

        for (const CaptureRequest &req : requests) {
            if (cancelToken->load(std::memory_order_relaxed))
                break;

            ext_image_capture_source_v1 *source = nullptr;
            if (req.kind == CaptureRequest::Kind::Window && ctx.toplevelSourceManager) {
                ToplevelObj *match = nullptr;
                if (req.windowAddress != 0) {
                    for (auto &tl : ctx.toplevels) {
                        if (!tl->closed && tl->address == req.windowAddress) {
                            match = tl.get();
                            break;
                        }
                    }
                    if (!match) {
                        const quint32 lo = static_cast<quint32>(req.windowAddress & 0xFFFFFFFFu);
                        for (auto &tl : ctx.toplevels) {
                            if (!tl->closed && tl->address != 0 && static_cast<quint32>(tl->address & 0xFFFFFFFFu) == lo) {
                                match = tl.get();
                                break;
                            }
                        }
                    }
                }
                if (!match) {
                    for (auto &tl : ctx.toplevels) {
                        if (!tl->closed && tl->appId == req.windowClass && tl->title == req.windowTitle) {
                            match = tl.get();
                            break;
                        }
                    }
                }
                if (match && match->handle)
                    source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(ctx.toplevelSourceManager, match->handle);
            } else if (req.kind == CaptureRequest::Kind::Output && ctx.outputSourceManager) {
                for (auto &o : ctx.outputs) {
                    if (o->output && o->name == req.name) {
                        source = ext_output_image_capture_source_manager_v1_create_source(ctx.outputSourceManager, o->output);
                        break;
                    }
                }
            } else if (req.kind == CaptureRequest::Kind::Workspace && ctx.workspaceSourceManager) {
                for (auto &ws : ctx.workspaces) {
                    if (ws->handle && !ws->removed && ws->name == req.name) {
                        source = hyprland_workspace_image_capture_source_manager_v1_create_source(
                            ctx.workspaceSourceManager, ws->handle,
                            HYPRLAND_WORKSPACE_IMAGE_CAPTURE_SOURCE_MANAGER_V1_CAPTURE_MODE_EVERYTHING);
                        break;
                    }
                }
            }

            if (!source)
                continue;

            QImage img = captureFromSource(ctx, source, *cancelToken);
            ext_image_capture_source_v1_destroy(source);
            wl_display_flush(ctx.display);

            if (!img.isNull() && !cancelToken->load(std::memory_order_relaxed)) {
                store->setImage(req.previewKey, img);
                QMetaObject::invokeMethod(
                    this, [this, key = req.previewKey]() { emit previewReady(key); }, Qt::QueuedConnection);
            }
        }

        QMetaObject::invokeMethod(this, &PreviewCaptureManager::finished, Qt::QueuedConnection);
    });
    m_thread->start();
}

void PreviewCaptureManager::populateDemoPreviews(PreviewStore &store, const Hypr::Catalog &catalog,
                                                 const QColor &background, const QColor &foreground,
                                                 const QColor &accent) {
    int seed = 1;
    for (const Hypr::EnrichedWindow &w : catalog.windows) {
        store.setImage(w.previewKey,
                       paintSyntheticPreview(w.title, w.windowClass, background, foreground, accent, seed++, false));
    }
    for (const Hypr::EnrichedOutput &o : catalog.outputs) {
        const QString sub = QStringLiteral("%1 × %2 · %3 Hz").arg(o.width).arg(o.height).arg(qRound(o.refreshRate));
        store.setImage(o.previewKey, paintSyntheticPreview(o.displayName, sub, background, foreground, accent, seed++, true));
    }
    for (const Hypr::EnrichedWorkspace &ws : catalog.workspaces) {
        const QString sub = ws.windowSummaries.join(QStringLiteral(" · "));
        store.setImage(ws.previewKey,
                       paintSyntheticPreview(Hypr::workspaceDisplayName(ws.name, ws.isSpecial), sub, background,
                                             foreground, accent, seed++, true));
    }
}
