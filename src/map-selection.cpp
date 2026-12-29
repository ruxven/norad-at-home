#include "map-selection.hpp"

#include "instruments.hpp"

namespace hud {

bool mapSelectionSupports(Metric id){
    if(id==LaunchBar)return true;
    if(!mapSource(id))return false;
    return id!=Orbitals && id!=Juno && id!=Planets;
}

Config mapSelection(const Config& source,const MapSelectionState& state){
    if(state.readings){
        auto c=source.active();
        c.setReading(RoadCameras,false);c.setReading(Roads,false);
        c.columns=state.readingColumns;c.rows=state.readingRows;c.corner=0;
        c.skin=Skin::Default;c.color=rgb(239,238,240);c.brightness=100;
        c.fullMap=c.browsingMap=false;
        c.shuffle=false;
        return c;
    }
    Config c=source;
    c.setAllReadings(false);
    // The map window has its own neutral inspector. Keep the saved HUD
    // skin and custom tint for the widget and the screen saver.
    c.skin=Skin::Default;c.color=orange;c.brightness=100;
    c.fullMap=true;c.browsingMap=true;c.windowRadius=state.radius;
    if(state.plotAspect>0)
        c.windowAspect=state.plotAspect;
    if(state.location.valid()){c.place=state.location;c.mapPanned=true;}
    c.newsTown=state.newsTown.valid()?state.newsTown:state.home;
    if(state.window){c.windowDensity=state.density;c.windowMinutes=state.minutes;}
    const bool solo=mapSelectionSupports(state.focus) && source.readingOn(state.focus);
    for(int i=0;i<ReadingEnd;++i){
        auto id=Metric(i);
        if(mapSelectionSupports(id) &&
           (solo && id!=Roads?id==state.focus:source.readingOn(id)))c.setReading(id,true);
    }
    return c;
}

} // namespace hud