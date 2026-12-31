#pragma once

#include "full-map.hpp"
#include "map-selection.hpp"

#include <QImage>
#include <QPoint>
#include <QWidget>

#include <functional>
#include <vector>

class QMouseEvent;
class QTimer;
class QWheelEvent;

namespace hud::qt {

// Persistent read-only Qt host for the shared windowed FullMapView renderer.
// The widget owns the renderer, pick map and pixel/QImage buffers so resize,
// feed refreshes and animation frames do not rebuild the map scene.
class MapCanvas : public QWidget {
public:
    explicit MapCanvas(QWidget* parent = nullptr);
    ~MapCanvas() override;

    void setOnResize(std::function<void()> callback) { onResize_ = std::move(callback); }
    // Interactive shell hooks. The canvas owns pointer/wheel handling and
    // reports map-space pan deltas, zoom steps and picked map keys; the
    // controller owns the navigation/config state and replies with a snapshot.
    std::function<void(double steps)> onZoom;
    std::function<void(double eastMiles, double northMiles)> onPanBy;
    std::function<void(const hud::MapKey& key)> onSelect;

    // Update the persistent renderer's selection so the next snapshot draws
    // the inspector for the chosen mark. An empty key clears the selection.
    void setSelection(const hud::MapKey& key);
    const hud::MapKey& selection() const { return view_.manual.selected; }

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
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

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
    bool pressing_ = false;
    bool dragging_ = false;
    QPoint pressPos_;
    QPoint lastPos_;
};

} // namespace hud::qt
