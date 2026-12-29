#pragma once

#include "hud.hpp"

namespace hud {

// The map window's navigation state, without any windowing or renderer types.
// Both the legacy Win32 MapWindow and the Qt map canvas build their read-only
// map configuration from this small snapshot.
struct MapSelectionState {
    bool readings=false;
    Metric focus=Count;
    double radius=homeMapMiles;
    // Zero means the caller has no valid plot rectangle; keep source.windowAspect.
    double plotAspect=0;
    bool window=false;
    int density=defaultDensity;
    int minutes=defaultReportMinutes;
    Place location;
    Place newsTown;
    Place home;
    int readingColumns=1;
    int readingRows=1;
};

// Map-only sources accepted by the map window. Scene feeds (Orbitals, Juno,
// Planets) are deliberately excluded, matching FullMapView::isScene().
bool mapSelectionSupports(Metric id);

// Reproduce MapWindow::selection() for the current map/navigation state.
Config mapSelection(const Config& source,const MapSelectionState& state);

} // namespace hud