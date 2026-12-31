#include <QMap>
#include "video-tile.hpp"
#include "tally-obs.hpp"
#include "resource-monitor.hpp"
#include <QDateTime>
#include <cmath>

#include <QLabel>
#include <QMouseEvent>
#include <QShowEvent>
#include <QHideEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <QPainter>
#include <QFontMetrics>
#include <algorithm>

namespace mv {
namespace {
bool isVideo(TileKind kind)
{
    return kind == TileKind::Program || kind == TileKind::Preview || kind == TileKind::Scene || kind == TileKind::Source;
}
class NativeSurface final : public QWidget {
public:
    using QWidget::QWidget;
    QPaintEngine *paintEngine() const override { return nullptr; }
protected:
    void paintEvent(QPaintEvent *) override {}
};

struct SourceRef {
    obs_source_t *value;
    explicit SourceRef(obs_source_t *source) : value(source) {}
    ~SourceRef() { obs_source_release(value); }
    SourceRef(const SourceRef &) = delete;
    SourceRef &operator=(const SourceRef &) = delete;
};

} // namespace

// One GUI refresh owns the references. Never retain the buses across collection changes.
struct VideoTile::BusState {
    QMap<QPair<QString, QString>, QPair<bool, bool>> tally;
    SourceRef program{nullptr}, preview{nullptr};
    bool initialized = false, studio = false;

    void read()
    {
        if (initialized) return;
        initialized = true;
        studio = obs_frontend_preview_program_mode_active();
        if (studio) preview.value = obs_frontend_get_current_preview_scene();
        program.value = obs_get_output_source(0);
        if (!program.value) {
            auto *transition = obs_frontend_get_current_transition();
            if (transition && obs_transition_is_active(transition)) program.value = transition;
            else {
                obs_source_release(transition);
                program.value = obs_frontend_get_current_scene();
            }
        }
    }
};

// OBS serializes display drawing on its graphics thread. Never retain an
// OBS source via the frame cache or reuse its pixels across video frames.
struct VideoTile::SharedFrame {
    gs_texrender_t *render = nullptr;
    uint64_t stamp = 0;
    obs_source_t *identity = nullptr;
    uint32_t width = 0, height = 0;
    ~SharedFrame() {
        if (render) {
            obs_enter_graphics();
            gs_texrender_destroy(render);
            obs_leave_graphics();
        }
    }
    bool draw(obs_source_t *src, int w, int h, uint32_t sw, uint32_t sh) {
        if (w<=0 || h<=0 || w>1280 || h>1280 || w*h>1280*720 || gs_get_color_space() != GS_CS_SRGB) return false;
        const auto now = obs_get_video_frame_time();
        if (!now) return false;
        if (!render) render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        if (!render) return false;
        if (stamp != now) {
            gs_texrender_reset(render);
            if (!gs_texrender_begin(render, w, h)) return false;
            vec4 clear{};
            gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
            gs_ortho(0, float(sw), 0, float(sh), -100, 100);
            obs_source_video_render(src);
            gs_texrender_end(render);
            stamp = now;
            identity = src;
            width = sw;
            height = sh;
        }
        auto *texture = gs_texrender_get_texture(render);
        if (identity != src || width != sw || height != sh || !texture ||
            gs_texture_get_width(texture) != uint32_t(w) || gs_texture_get_height(texture) != uint32_t(h)) return false;
        auto *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
        gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), texture);
        while (gs_effect_loop(effect, "Draw")) gs_draw_sprite(texture, 0, sw, sh);
        return true;
    }
};

void VideoTile::refreshVideos(const QVector<VideoTile *> &tiles)
{
    BusState buses;
    QMap<QString, QVector<VideoTile *>> groups;
    for (auto *tile : tiles) {
        if (!isVideo(tile->config_.kind)) continue;
        tile->refresh(&buses);
        if (!tile->isVisible() || tile->window()->isMinimized() || !tile->surface_->isVisible()) continue;
        if (tile->config_.kind == TileKind::Source || tile->config_.kind == TileKind::Scene) {
            const QSize size = tile->surface_->size() * tile->devicePixelRatioF();
            const auto key = tile->config_.uuid + QString("/%1x%2").arg(size.width()).arg(size.height());
            groups[key].append(tile);
        }
    }
    int budget = 8;
    for (const auto &group : groups) {
        std::shared_ptr<SharedFrame> cache;
        if (group.size() > 1 && budget > 0 && group.first()->isVisible() && !group.first()->window()->isMinimized()) {
            --budget;
            cache = group.first()->sharedFrame_;
            if (!cache) cache = std::make_shared<SharedFrame>();
        }
        for (auto *tile : group) {
            auto old = cache;
            { std::lock_guard<std::mutex> lock(tile->mutex_); old.swap(tile->sharedFrame_); }
        }
    }
}

VideoTile::VideoTile(const TileConfig &config, bool showNames, QWidget *parent)
    : QWidget(parent), config_(config), showNames_(showNames)
{
    profileGpu_ = qEnvironmentVariableIsSet("SJ_MV_GPU_TIMING");
    smokeLog_ = qEnvironmentVariableIsSet("MV_SMOKE_OUTPUT");
    setObjectName("multiviewTile");
    setAttribute(Qt::WA_StyledBackground, true);
    setMinimumSize(0, 0);
    setStyleSheet("#multiviewTile { background:#080a0c; border:3px solid #363d46; }");
    auto *layout = new QVBoxLayout(this);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(0);
    surface_ = new NativeSurface(this);
    // Stats and empty tiles never acquire a native child window or swap chain.
    if (isVideo(config_.kind)) {
        surface_->setAttribute(Qt::WA_DontCreateNativeAncestors);
        surface_->setAttribute(Qt::WA_StaticContents);
        surface_->setAttribute(Qt::WA_NativeWindow);
        surface_->setAttribute(Qt::WA_PaintOnScreen);
        surface_->setAttribute(Qt::WA_NoSystemBackground);
        surface_->setAttribute(Qt::WA_OpaquePaintEvent);
        surface_->windowHandle()->installEventFilter(this);
        connect(surface_->windowHandle(), &QWindow::screenChanged, this, [this] {
            createDisplay();
            if (display_)
                obs_display_update_color_space(display_);
        });
    }
    surface_->installEventFilter(this);
    layout->addWidget(surface_, 1);
    message_ = new QLabel(this);
    message_->setAlignment(Qt::AlignCenter);
    message_->setWordWrap(true);
    message_->setTextFormat(Qt::PlainText);
    message_->setStyleSheet("color:#aeb9c6; background:#080a0c; border:none; padding:8px;");
    layout->addWidget(message_, 1);
    name_ = new QLabel(this);
    name_->setAlignment(Qt::AlignCenter);
    name_->setStyleSheet("color:white; background:#171c23; border:none; padding:4px;");
    name_->setTextFormat(Qt::PlainText);
    name_->hide(); // Metadata only; the name is composited into the video.
    name_->installEventFilter(this);
    timer_ = new QTimer(this);
    timer_->setInterval(1000);
    connect(timer_, &QTimer::timeout, this, [this] { refresh(); });
    obs_frontend_add_event_callback(frontendEvent, this);
    surface_->hide();
    message_->setText(config_.kind == TileKind::Empty ? QString() : QStringLiteral("불러오는 중"));
}

VideoTile::~VideoTile()
{
    obs_frontend_remove_event_callback(frontendEvent, this);
    timer_->stop();
    if (display_) {
        obs_remove_tick_callback(tick, this);
        obs_display_remove_draw_callback(display_, draw, this);
        obs_display_destroy(display_);
        display_ = nullptr;
    }
    releaseSource();
    obs_enter_graphics();
    if (gpuTimer_) gs_timer_destroy(gpuTimer_);
    if (gpuRange_) gs_timer_range_destroy(gpuRange_);
    gs_texture_destroy(nameTexture_);
    nameTexture_ = nullptr;
    obs_leave_graphics();
}

void VideoTile::setClickOptions(bool single, bool doubleTransition)
{
    singleClick_ = single;
    doubleTransition_ = doubleTransition;
    surface_->setCursor((single || doubleTransition) && config_.kind == TileKind::Scene ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void VideoTile::releaseSource()
{
    obs_source_t *previous;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        previous = source_;
        source_ = nullptr;
        renderProgram_ = false;
    }
    if (previous) {
        obs_source_dec_showing(previous);
        obs_source_release(previous);
    }
}

void VideoTile::suspend()
{
    resourceMonitor_.reset();
    suspended_ = true;
    timer_->stop();
    rate_.store(-1, std::memory_order_relaxed);
    releaseSource();
}

void VideoTile::resume()
{
    suspended_ = false;
    if (isVisible()) {
        refresh();
        createDisplay();
        if (!isVideo(config_.kind)) timer_->start();
    }
}

void VideoTile::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!suspended_) {
        refresh();
        if (!isVideo(config_.kind)) timer_->start();
        QTimer::singleShot(0, this, [this] { createDisplay(); });
    }
}

void VideoTile::hideEvent(QHideEvent *event)
{
    resourceMonitor_.reset();
    timer_->stop();
    rate_.store(-1, std::memory_order_relaxed);
    releaseSource();
    QWidget::hideEvent(event);
}

void VideoTile::createDisplay()
{
    if (smokeLog_ && !display_ && loggedCreateSkips_++ < 3)
        blog(LOG_INFO, "[mv-display-attempt] tile=%p suspended=%d visible=%d surfaceVisible=%d handle=%p exposed=%d surface=%dx%d",
             static_cast<void *>(this), int(suspended_), int(isVisible()), int(surface_->isVisible()),
             static_cast<void *>(surface_->windowHandle()), int(surface_->windowHandle() && surface_->windowHandle()->isExposed()),
             surface_->width(), surface_->height());
    if (window()->isMinimized() || suspended_ || !surface_->isVisible() || !isVisible())
        return;
    if (!surface_->windowHandle() || !surface_->windowHandle()->isExposed())
        return;
    void *nativeWindow=reinterpret_cast<void *>(surface_->winId());
    if(display_ && displayWindow_!=nativeWindow){
        obs_remove_tick_callback(tick, this);
        obs_display_remove_draw_callback(display_,draw,this);
        obs_display_destroy(display_);
        display_=nullptr;
    }
    const auto dpr = surface_->devicePixelRatioF();
    uint32_t width = uint32_t(std::max(1, qRound(surface_->width() * dpr)));
    uint32_t height = uint32_t(std::max(1, qRound(surface_->height() * dpr)));
    if (!display_) {
        gs_init_data info{};
        info.cx = width;
        info.cy = height;
        info.format = GS_BGRA;
        info.zsformat = GS_ZS_NONE;
        displayWindow_=nativeWindow;
        info.window.hwnd = nativeWindow;
        display_ = obs_display_create(&info, 0xFF080A0C);
        if (smokeLog_)
            blog(LOG_INFO, "[mv-display] tile=%p kind=%d hwnd=%p create=%p size=%ux%u rect=%d,%d,%d,%d exposed=%d",
                 static_cast<void *>(this), int(config_.kind), info.window.hwnd, static_cast<void *>(display_), width, height,
                 surface_->x(), surface_->y(), surface_->width(), surface_->height(), int(surface_->windowHandle()->isExposed()));
        if (display_) {
            obs_display_add_draw_callback(display_, draw, this);
            clock_ = {};
            obs_add_tick_callback(tick, this);
        }
        else {
            message_->setText(QStringLiteral("영상 표시 장치를 만들 수 없습니다"));
            message_->show();
            blog(LOG_ERROR, "[obs-multiview] Failed to create tile display");
        }
    } else {
        uint32_t w = 0, h = 0;
        obs_display_size(display_, &w, &h);
        if (w != width || h != height) obs_display_resize(display_, width, height);
    }
}

void VideoTile::tick(void *data, float elapsed)
{
    auto *tile = static_cast<VideoTile *>(data);
    const int rate = tile->rate_.load(std::memory_order_relaxed);
    const bool enabled = tile->clock_.due(rate, elapsed);
    if (obs_display_enabled(tile->display_) != enabled)
        obs_display_set_enabled(tile->display_, enabled);
}

bool VideoTile::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched==surface_ || watched==surface_->windowHandle()) &&
        (event->type()==QEvent::Expose || event->type()==QEvent::WinIdChange || event->type()==QEvent::DevicePixelRatioChange)
        && !resizePending_ && isVideo(config_.kind)) {
        resizePending_=true;
        QTimer::singleShot(0,this,[this]{resizePending_=false;createDisplay();});
    }
    if (watched == surface_ && (event->type() == QEvent::Resize || event->type() == QEvent::Show))
        QTimer::singleShot(0, this, [this] { updateNameOverlay(); createDisplay(); });
    if ((watched == surface_ || watched == name_) &&
        (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            if (linkedClick) {
                if (!suspended_ && event->type() == QEvent::MouseButtonPress) linkedClick();
            } else switchScene(event->type() == QEvent::MouseButtonDblClick);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void VideoTile::switchScene(bool doubleClick)
{
    if (suspended_ || config_.kind != TileKind::Scene ||
        (doubleClick ? !doubleTransition_ : !singleClick_))
        return;
    SourceRef source(obs_get_source_by_uuid(config_.uuid.toUtf8().constData()));
    if (!source.value || !obs_source_is_scene(source.value) || obs_source_removed(source.value))
        return;
    const bool studio = obs_frontend_preview_program_mode_active();
    if (doubleClick) {
        if (studio) {
            obs_frontend_set_current_preview_scene(source.value);
            obs_frontend_preview_program_trigger_transition();
        } else {
            obs_frontend_set_current_scene(source.value);
        }
    } else if (studio) {
        obs_frontend_set_current_preview_scene(source.value);
    } else {
        obs_frontend_set_current_scene(source.value);
    }
}

void VideoTile::frontendEvent(obs_frontend_event event, void *data)
{
    auto *tile = static_cast<VideoTile *>(data);
    // Frontend events run on the OBS GUI thread. Cleanup must release references
    // before OBS destroys the old scene collection, so do not queue this path.
    switch (event) {
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
    case OBS_FRONTEND_EVENT_EXIT:
        tile->suspend();
        break;
    case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED:
    case OBS_FRONTEND_EVENT_FINISHED_LOADING:
        tile->resume();
        break;
    default:
        break;
    }
}

void VideoTile::refresh(BusState *shared)
{
    if (!offscreen_ && window()->isMinimized()) {
        rate_.store(-1, std::memory_order_relaxed);
        return;
    }
    if (suspended_ || (!offscreen_ && !isVisible()))
        return;
    const bool stats = config_.kind == TileKind::Stats;
    const bool empty = config_.kind == TileKind::Empty;
    QString title;
    bool program = false;
    obs_source_t *next = nullptr;
    switch (config_.kind) {
    case TileKind::Program:
        title = QStringLiteral("프로그램");
        program = true;
        break;
    case TileKind::Preview:
        title = QStringLiteral("프리뷰");
        if (obs_frontend_preview_program_mode_active())
            next = obs_frontend_get_current_preview_scene();
        else if(!offscreen_ || !strictPreview_)
            program = true;
        break;
    case TileKind::Scene:
    case TileKind::Source:
        next = obs_get_source_by_uuid(config_.uuid.toUtf8().constData());
        if(offscreen_&&!next&&!config_.binding.isEmpty()){
            next=obs_get_source_by_name(config_.binding.toUtf8().constData());
            if(next&&config_.kind==TileKind::Scene&&!obs_scene_from_source(next)){obs_source_release(next);next=nullptr;}
        }
        if(offscreen_&&next)config_.binding=QString::fromUtf8(obs_source_get_name(next));
        if (next && obs_source_removed(next)) {
            obs_source_release(next);
            next = nullptr;
        }
        title = next ? QString::fromUtf8(obs_source_get_name(next)) : QStringLiteral("대상 없음");
        break;
    case TileKind::Stats: title = QStringLiteral("OBS 통계"); break;
    case TileKind::Clock: title = QStringLiteral("시계"); break;
    case TileKind::Resources: title = QStringLiteral("CPU / GPU (OBS)"); break;
    case TileKind::Tree: case TileKind::Sources: break;
    case TileKind::Empty: title = QStringLiteral("빈칸"); break;
    }
    bool red = config_.kind == TileKind::Program;
    bool green = config_.kind == TileKind::Preview && obs_frontend_preview_program_mode_active();
    if (next && (config_.kind == TileKind::Scene || config_.kind == TileKind::Source)) {
        const bool ownTally = config_.tallyUuid == config_.uuid;
        SourceRef explicitSource(config_.tallyUuid.isEmpty() || ownTally ? nullptr :
            obs_get_source_by_uuid(config_.tallyUuid.toUtf8().constData()));
        auto *basis = ownTally ? next : explicitSource.value;
        const bool validTally = ownTally || config_.tallyUuid.isEmpty() ||
            (explicitSource.value && !obs_source_removed(explicitSource.value));
        if (validTally) {
            BusState local;
            auto &buses = shared ? *shared : local;
            buses.read();
            const auto key = qMakePair(config_.uuid, config_.tallyUuid);
            auto hit = buses.tally.constFind(key);
            if (hit == buses.tally.constEnd()) {
                red = buses.program.value && sourceOnRoot(buses.program.value, next, basis);
                green = buses.studio && buses.preview.value && sourceOnRoot(buses.preview.value, next, basis);
                buses.tally.insert(key, qMakePair(red, green));
            } else {
                red = hit.value().first;
                green = hit.value().second;
            }
        }
    }
    // Release outside the render mutex: source destruction may enter graphics.
    // The GUI thread owns source changes. Avoid repeated showing signals for
    // an unchanged source; release the temporary lookup reference instead.
    const bool sourceChanged = next != source_;
    if (sourceChanged && next)
        obs_source_inc_showing(next);
    obs_source_t *previous;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        previous = sourceChanged ? source_ : nullptr;
        if (sourceChanged) source_ = next;
        renderProgram_ = program;
    }
    if (previous) {
        obs_source_dec_showing(previous);
        obs_source_release(previous);
    }
    if (!sourceChanged && next) obs_source_release(next);
    const bool video = isVideo(config_.kind) && (program || next);
    surface_->setVisible(video);
    if (!offscreen_ && video) {
        if (mode_ == Performance::Automatic && shared) {
            const auto interval = obs_get_frame_interval_ns();
            if (interval) load_.sample(double(obs_get_average_frame_time_ns()) / interval);
        }
        const bool primary = config_.kind == TileKind::Program || config_.kind == TileKind::Preview;
        const int rate = displayRate(mode_, primary, red || green, auxiliaryFps_, load_.busy);
        if (rate_.exchange(rate, std::memory_order_relaxed) < 0 || !display_)
            createDisplay();
    }
    message_->setVisible(!video);
    if (!video) {
        rate_.store(-1, std::memory_order_relaxed);
        if (stats)
            updateStats();
        else if (config_.kind == TileKind::Clock) {
            const auto now = QDateTime::currentDateTime();
            message_->setText((config_.label.isEmpty() ? QString() : config_.label + "\n") + now.toString("yyyy-MM-dd\nhh:mm:ss"));
            setProperty("clockText", now.toString(Qt::ISODate));
        } else if (config_.kind == TileKind::Resources) {
            if (!resourceMonitor_) resourceMonitor_ = ResourceMonitor::acquire();
            const auto sample = resourceMonitor_ ? resourceMonitor_->snapshot() : ResourceSnapshot{};
            const auto percent = [](double value) { return std::isfinite(value) ? QString::number(value, 'f', 1) + "%" : QStringLiteral("측정 불가"); };
            message_->setText((config_.label.isEmpty() ? QStringLiteral("OBS 사용량") : config_.label) +
                QStringLiteral("\nCPU %1\nGPU %2\nGPU: 최대 엔진").arg(percent(sample.cpuPercent), percent(sample.gpuPercent)) + (std::isfinite(sample.dedicatedMiB) ? QStringLiteral("\n전용 GPU 메모리 %1 MiB").arg(sample.dedicatedMiB,0,'f',0) : QString()));
            setProperty("resourceText", message_->text());
        }
        else
            message_->setText(empty ? QString() : QStringLiteral("장면 또는 소스를 선택해 주세요\n삭제된 대상은 설정에서 다시 지정하세요"));
    }
    const auto &caption = config_.label.isEmpty() ? title : config_.label;
    if (name_->text() != caption)
        name_->setText(caption);
    name_->setToolTip(title);
    const int style = (red ? 1 : 0) | (green ? 2 : 0);
    if (style != tallyStyle_) {
        tallyStyle_ = style;
        const QString color = red ? QStringLiteral("#ef4444") : green ? QStringLiteral("#22c55e") : QStringLiteral("#363d46");
        // Program takes precedence when also present in preview.
        setStyleSheet(QStringLiteral("#multiviewTile { background:#080a0c; border:3px solid %1; }").arg(color));
    }
    updateNameOverlay();
}

void VideoTile::updateNameOverlay()
{
    const bool enabled = showNames_ && isVideo(config_.kind);
    const QString color = QStringLiteral("#ffffff");
    const QString background = (tallyStyle_ & 1) ? QStringLiteral("#ef4444") :
        (tallyStyle_ & 2) ? QStringLiteral("#22c55e") : QStringLiteral("#000000");
    setProperty("nameOverlayText", name_->text());
    setProperty("nameOverlayColor", color);
    setProperty("nameOverlayBackground", background);
    setProperty("nameOverlayEnabled", enabled);
    const qreal dpr = surface_->devicePixelRatioF();
    const QString key = QStringLiteral("%1|%2|%3|%4|%5|%6")
        .arg(name_->text()).arg(tallyStyle_).arg(enabled).arg(surface_->width()).arg(surface_->height()).arg(dpr);
    if (key == nameImageKey_)
        return;
    nameImageKey_ = key;
    QImage image;
    const int available = surface_->width() - 16;
    if (enabled && available > 16 && surface_->height() > 24 && !name_->text().isEmpty()) {
        QFont font = this->font();
        font.setPixelSize(std::clamp(surface_->height() / 21, 10, 16));
        font.setBold(true);
        const QFontMetrics metrics(font);
        const QString text = metrics.elidedText(name_->text(), Qt::ElideRight, available - 12);
        const int width = std::min(available, metrics.horizontalAdvance(text) + 12);
        const int height = metrics.height() + 4;
        image = QImage(std::max(1, qRound(width * dpr)), std::max(1, qRound(height * dpr)), QImage::Format_RGBA8888);
        image.setDevicePixelRatio(dpr);
        image.fill(QColor(background));
        QPainter painter(&image);
        painter.setFont(font);
        painter.setPen(QColor(color));
        painter.drawText(QRect(6, 2, width - 12, metrics.height()), Qt::AlignCenter, text);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    nameImage_ = std::move(image);
    nameImageDirty_ = true;
}

// Called only by the display draw callback, with graphics context and mutex held.
void VideoTile::drawNameOverlay(uint32_t cx, uint32_t cy)
{
    if (nameImageDirty_) {
        gs_texture_destroy(nameTexture_);
        nameTexture_ = nullptr;
        if (!nameImage_.isNull()) {
            const uint8_t *pixels = nameImage_.constBits();
            nameTexture_ = gs_texture_create(uint32_t(nameImage_.width()), uint32_t(nameImage_.height()), GS_RGBA, 1, &pixels, 0);
        }
        nameImageDirty_ = false;
    }
    if (!nameTexture_ || !cx || !cy)
        return;
    const uint32_t width = gs_texture_get_width(nameTexture_);
    const uint32_t height = gs_texture_get_height(nameTexture_);
    const float margin = float(6 * nameImage_.devicePixelRatio());
    gs_viewport_push();
    gs_projection_push();
    gs_matrix_push();
    gs_blend_state_push();
    gs_enable_blending(true);
    gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
    gs_set_viewport(0, 0, int(cx), int(cy));
    gs_ortho(0, float(cx), 0, float(cy), -100, 100);
    gs_matrix_identity();
    gs_matrix_translate3f(std::max(0.0f, (float(cx) - width) / 2), std::max(0.0f, float(cy) - height - margin), 0);
    gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), nameTexture_);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(nameTexture_, 0, width, height);
    gs_blend_state_pop();
    gs_matrix_pop();
    gs_projection_pop();
    gs_viewport_pop();
}

void VideoTile::updateStats()
{
    const auto frames = obs_get_total_frames();
    const auto lagged = obs_get_lagged_frames();
    QString text = QStringLiteral("%1 FPS\n렌더링 지연 %2 / %3\n평균 렌더링 %4 ms")
        .arg(obs_get_active_fps(), 0, 'f', 2).arg(lagged).arg(frames)
        .arg(double(obs_get_average_frame_time_ns()) / 1000000.0, 0, 'f', 2);
    obs_output_t *output = obs_frontend_get_streaming_output();
    if (output) {
        text += QStringLiteral("\n송출 %1\n네트워크 드롭 %2")
            .arg(obs_output_active(output) ? QStringLiteral("진행 중") : QStringLiteral("대기"))
            .arg(obs_output_get_frames_dropped(output));
        obs_output_release(output);
    }
    if (showNames_)
        text.prepend((config_.label.isEmpty() ? QStringLiteral("OBS 통계") : config_.label) + QStringLiteral("\n"));
    message_->setText(text);
}

void VideoTile::draw(void *data, uint32_t cx, uint32_t cy)
{
    auto *tile = static_cast<VideoTile *>(data);
    std::lock_guard<std::mutex> lock(tile->mutex_);
    if (tile->smokeLog_ && (tile->loggedDrawCount_ < 2 || tile->loggedDrawWidth_ != cx || tile->loggedDrawHeight_ != cy)) {
        tile->loggedDrawWidth_ = cx;
        tile->loggedDrawHeight_ = cy;
        ++tile->loggedDrawCount_;
        if (tile->loggedDrawCount_ == 2)
            QMetaObject::invokeMethod(tile, [tile] { tile->setProperty("sjFrameDrawn", true); }, Qt::QueuedConnection);
        blog(LOG_INFO, "[mv-draw] tile=%p size=%ux%u main=%d source=%s sourceSize=%ux%u",
             static_cast<void *>(tile), cx, cy, int(tile->renderProgram_),
             tile->source_ ? obs_source_get_name(tile->source_) : "(null)",
             tile->source_ ? obs_source_get_width(tile->source_) : 0,
             tile->source_ ? obs_source_get_height(tile->source_) : 0);
    }
    if (!tile->renderProgram_ && !tile->source_)
        return;
    uint32_t width = 0, height = 0;
    if (tile->renderProgram_) {
        obs_video_info info{};
        if (!obs_get_video_info(&info))
            return;
        width = info.base_width;
        height = info.base_height;
    } else {
        width = obs_source_get_width(tile->source_);
        height = obs_source_get_height(tile->source_);
    }
    if (!width || !height || !cx || !cy) {
        tile->drawNameOverlay(cx, cy);
        return;
    }
    // Opt in only. Read the GPU timestamps several draws after submission.
    const auto phase = tile->profileGpu_ ? tile->samples_++ % 120 : 1;
    if (!phase && !tile->gpuTimer_ && !tile->gpuRange_) {
        tile->gpuTimer_ = gs_timer_create();
        tile->gpuRange_ = gs_timer_range_create();
    }
    const bool profile = tile->gpuTimer_ && tile->gpuRange_;
    if (profile && phase == 12) {
        bool disjoint = true;
        uint64_t hz = 0, ticks = 0;
        if (gs_timer_range_get_data(tile->gpuRange_, &disjoint, &hz) && !disjoint && hz &&
            gs_timer_get_data(tile->gpuTimer_, &ticks))
            blog(LOG_INFO, "[SJ-Multiview] tile=%p %ux%u GPU=%.3f ms", data, cx, cy, 1000.0 * ticks / hz);
    }
    if (profile && !phase) { gs_timer_range_begin(tile->gpuRange_); gs_timer_begin(tile->gpuTimer_); }
    const float scale = std::min(float(cx) / float(width), float(cy) / float(height));
    const int w = std::max(1, int(float(width) * scale));
    const int h = std::max(1, int(float(height) * scale));
    gs_viewport_push();
    gs_projection_push();
    gs_matrix_push();
    gs_matrix_identity();
    gs_set_viewport((int(cx) - w) / 2, (int(cy) - h) / 2, w, h);
    gs_ortho(0.0f, float(width), 0.0f, float(height), -100.0f, 100.0f);
    if (tile->renderProgram_)
        obs_render_main_texture();
    else if (!tile->sharedFrame_ || !tile->sharedFrame_->draw(tile->source_, w, h, width, height))
        obs_source_video_render(tile->source_);
    if (profile && !phase) { gs_timer_end(tile->gpuTimer_); gs_timer_range_end(tile->gpuRange_); }
    gs_matrix_pop();
    gs_projection_pop();
    gs_viewport_pop();
    tile->drawNameOverlay(cx, cy);
}
} // namespace mv
