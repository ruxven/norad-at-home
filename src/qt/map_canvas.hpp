#pragma once

#include "full-map.hpp"
#include "map-selection.hpp"

#include <QImage>
#include <QWidget>

#include <functional>
#include <vector>

class QTimer;

namespace hud::qt {

// Persistent read-only Qt host for the shared windowed FullMapView renderer.
// The widget owns the renderer, pick map and pixel/QImage buffers so resize,
// feed refreshes and animation frames do not rebuild the map scene.
class MapCanvas : public QWidget {
public:
    explicit MapCanvas(QWidget* parent = nullptr);
    ~MapCanvas() override;

    void setOnResize(std::function<void()> callback) { onResize_ = std::move(callback); }

    // Set the windowed camera/manual state before computing plotAspect, then
    // return the plot aspect used by mapSelection()'s windowAspect.
    double prepare(const MapSelectionState& state);
    double plotAspect() const;

    // Collect a fresh snapshot and schedule/present a frame. The map config
    // must already be the mapSelection() result for the same state.
    void showSnapshot(const Model& model, const Config& mapConfig,
                      const MapSelectionState& state, Tick utc);

    // Suspend timer-driven rendering while another view (the saver) is on
    // screen. While paused, show/resize/timer/snapshot work is deferred.
    // Resume with setPaused(false) and submit a fresh snapshot.
    void setPaused(bool paused);
    bool isPaused() const { return paused_; }

    bool hasFrame() const { return hasFrame_; }
    const QImage& frameImage() const { return image_; }
    const MapPicks& picks() const { return picks_; }
    FullMapView& view() { return view_; }
    const FullMapView& view() const { return view_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void renderFrame();
    void armTimer(int elapsedMs = 0);
    void ensureTimer();

    FullMapView view_;
    MapPicks picks_;
    std::vector<std::uint32_t> pixels_;
    QImage image_;
    QTimer* timer_ = nullptr;
    std::function<void()> onResize_;
    bool hasFrame_ = false;
    bool dirty_ = false;
    bool rendering_ = false;
    bool paused_ = false;
};

} // namespace hud::qt