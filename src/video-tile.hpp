#pragma once

#include "layout-model.hpp"
#include <QWidget>
#include <QVector>
#include <QImage>
#include <obs.h>
#include <obs-frontend-api.h>
#include <atomic>
#include <mutex>
#include <memory>
#include <functional>

class QLabel;
class QTimer;

namespace mv {
class ResourceMonitor;
class VideoTile final : public QWidget {
    friend class Wireless;
    bool offscreen_ = false,strictPreview_=false;
public:
    VideoTile(const TileConfig &config, bool showNames, QWidget *parent = nullptr);
    ~VideoTile() override;
    void setClickOptions(bool single, bool doubleTransition);
    void setPerformance(Performance mode, int fps) { mode_ = mode; auxiliaryFps_ = fps; }
    void suspend();
    std::function<void()> linkedClick;
    int busFlags() const { return tallyStyle_; }
    void linkedName(const QString &name) { config_.label = name; }
    void resume();
    static void refreshVideos(const QVector<VideoTile *> &tiles);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    static void draw(void *data, uint32_t cx, uint32_t cy);
    static void frontendEvent(obs_frontend_event event, void *data);
    struct BusState;
    void refresh(BusState *shared = nullptr);
    void createDisplay();
    void releaseSource();
    void switchScene(bool doubleClick);
    void updateStats();
    void updateNameOverlay();
    void drawNameOverlay(uint32_t cx, uint32_t cy);

    TileConfig config_;
    QWidget *surface_ = nullptr;
    QLabel *name_ = nullptr;
    QLabel *message_ = nullptr;
    QTimer *timer_ = nullptr;
    std::shared_ptr<ResourceMonitor> resourceMonitor_;
    // GUI publishes a rate, the OBS video thread alone gates the swap chain.
    Performance mode_ = Performance::Balanced;
    int auxiliaryFps_ = 15;
    LoadGate load_;
    DisplayClock clock_;
    std::atomic<int> rate_{-1};
    static void tick(void *, float);
    obs_display_t *display_ = nullptr;
    void *displayWindow_ = nullptr;
    bool resizePending_ = false;
    // The mutex protects the render snapshot; OBS references never outlive it.
    std::mutex mutex_;
    QImage nameImage_;
    bool nameImageDirty_ = false;
    gs_texture_t *nameTexture_ = nullptr;
    QString nameImageKey_;
    obs_source_t *source_ = nullptr;
    bool renderProgram_ = false;
    bool suspended_ = false;
    bool singleClick_ = false;
    bool doubleTransition_ = false;
    bool showNames_ = true;
    int tallyStyle_ = -1;
    struct SharedFrame;
    std::shared_ptr<SharedFrame> sharedFrame_;
    gs_timer_t *gpuTimer_ = nullptr;
    gs_timer_range_t *gpuRange_ = nullptr;
    bool profileGpu_ = false;
    unsigned samples_ = 0;
    bool smokeLog_ = false;
    uint32_t loggedDrawWidth_ = 0;
    uint32_t loggedDrawHeight_ = 0;
    unsigned loggedDrawCount_ = 0;
    unsigned loggedCreateSkips_ = 0;
};
} // namespace mv
