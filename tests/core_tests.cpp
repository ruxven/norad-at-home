// Platform-neutral pure-logic fixtures ported from tests/test.cpp and
// tests/instruments.inc. Runs on Linux against norad_core without Win32, GDI+
// or network access. CHECK stays active under NDEBUG / Release builds.
#include "instruments.hpp"
#include "map-search.hpp"
#include "parsers.hpp"
#include "json_util.hpp"
#include "map-selection.hpp"
#include "platform/platform.hpp"
#include "platform/png.hpp"
#include "platform/resources.hpp"
#include "platform/strings.hpp"
#include "platform/time.hpp"
#include "platform/xml.hpp"
#include "crew-orbits.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace hud;

#define CHECK(test) do{if(!(test)){std::cerr<<"  CHECK failed at line "<<__LINE__<<": "<<#test<<std::endl;return false;}}while(false)

namespace {

std::wstring tempPath(const wchar_t* tag,const wchar_t* ext=L".json"){
    static unsigned counter=0;
    const auto dir=std::filesystem::temp_directory_path();
    const auto name=std::string("norad-core-test-")+json::utf8(tag)+"-"+
        std::to_string(processSeed())+"-"+std::to_string(counter++)+json::utf8(ext);
    return (dir/name).wstring();
}

bool writeText(const std::wstring& path,const std::string& text){
    const auto native=json::utf8(path);
    FILE* f=std::fopen(native.c_str(),"wb");
    if(!f)return false;
    const auto written=std::fwrite(text.data(),1,text.size(),f);
    const bool closed=std::fclose(f)==0;
    return closed && written==text.size();
}

bool removeFile(const std::wstring& path){
    return std::remove(json::utf8(path).c_str())==0;
}

// Ported from testSkins() in tests/test.cpp (parsing, builtin skins and
// layout projection/swap rules; GDI+ Surface painting stays on Windows).
bool testSkinsPure(){
    Skin custom;
    CHECK(parseSkin(R"({"version":1,"name":"Vector","colors":{"primary":"#5588ff"},
        "layouts":{"*":"levels","Flight grid":["vector","plate"]},
        "fields":{"number":{"font":"serif","ink":"paper","x":17}},
        "art":{"plot":[{"shape":"line","points":[0,6,30,12],"ink":"guide","motion":"pulse","offset":2}]}})",custom));
    CHECK(custom.colors[Skin::Primary]==RGB(85,136,255) && custom.number.x==17);
    CHECK(custom.screensaver.background==0 && custom.screensaver.clock.font==L"seven-segment");
    CHECK(custom.screensaver.clock.color==0xf42922 && custom.screensaver.utc.color==0xff342b);
    Skin night;
    CHECK(parseSkin(R"({"version":1,"name":"Night","screensaver":{"background":"#042448",
        "clock":{"font":"Consolas","size":1.3,"color":"#4bd1f0"},"utc":{"color":"#FAB072"},
        "labels":{"size":0.8,"font":"Segoe UI","color":"#9beaff"}}})",night));
    const auto& style=night.screensaver;
    CHECK(style.background==0x042448 && style.backdrop()==RGB(4,36,72));
    CHECK(style.clock.color==0x4bd1f0 && style.utc.color==0xfab072 && style.utc.size==1.3f);
    CHECK(style.clock.font==L"Consolas" && style.utc.font==style.clock.font);
    CHECK(style.labels.font==L"Segoe UI" && style.labels.color==0x9beaff && style.labels.size==.8f);
    CHECK(parseSkin(R"({"version":1,"name":"Day","screensaver":{"clock":{"color":"#000000"},
        "utc":{"font":"Arial","size":2},"labels":{"size":0.5},"background":"#ffffff"}})",night));
    CHECK(style.utc.color==0 && style.utc.size==2 && style.clock.size==1 && style.labels.size==.5f);
    CHECK(custom.layouts[Aircraft][0]==Skin::Vector && custom.layouts[Aircraft][1]==Skin::Plate);
    CHECK(custom.layouts[Moon][0]==Skin::Levels && custom.art[Skin::PlotArt][0].motion==Skin::Mark::Pulse);
    for(auto bad:{R"({"version":1,"name":"X","screensaver":false})",
                  R"({"version":1,"name":"X","screensaver":{"clock":null}})",
                  R"({"version":1,"name":"X","screensaver":{"background":"#ffa"}})",
                  R"({"version":1,"name":"X","screensaver":{"clock":{"color":"#crimson"}}})",
                  R"({"version":1,"name":"X","screensaver":{"clock":{"size":0.49}}})",
                  R"({"version":1,"name":"X","screensaver":{"utc":{"size":2.1}}})",
                  R"({"version":1,"name":"X","screensaver":{"utc":{"font":""}}})",
                  R"({"version":1,"name":"X","screensaver":{"clock":{"font":"x\ny"}}})",
                  R"({"version":1,"name":"X","screensaver":{"labels":{"size":"1"}}})",
                  R"({"version":1,"name":"Broken"}suffix)",R"({"version":1,"name":"X","art":2})",
                  R"({"version":1,"name":"X","fields":{"number":{"font":"body","ink":"guide","size":999}}})",
                  R"({"version":1,"name":"X","layouts":{"*":["orbit"]}})",
                  R"({"version":1,"name":"X","colors":{"primary":"#12345X"}})",
                  R"({"version":1,"name":"X","art":{"side":[{"shape":"line","points":[1,2,3],"ink":"guide"}]}})",
                  R"({"version":1,"name":"X","art":{"bar":[{"shape":"line","points":[1,2,3,4],"ink":"paper","period":0}]}})"})
        CHECK(!parseSkin(bad,custom));
    CHECK(!parseSkin(std::string(65537,' '),custom) && !parseSkin(std::string(1000,'['),custom));
    CHECK(custom.name==L"Vector");
    CHECK(skins().size()>=8);
    const auto& quasar=skins()[Skin::Quasar];
    CHECK(quasar.name==L"Quasar" && quasar.key==L"Quasar.json" && quasar.quasar);
    CHECK(quasar.colors[Skin::Primary]==RGB(0,136,169) && quasar.colors[Skin::Guide]==RGB(255,68,0));
    CHECK(quasar.screensaver.background==0x111111 && quasar.screensaver.utc.color==0x61d9f8);
    CHECK(quasar.layouts[Aircraft][0]==Skin::Track && quasar.layouts[Satellites][0]==Skin::Track);
    const auto& scope=skins()[Skin::Jet];
    CHECK(scope.name==L"Jet" && scope.key==L"Jet.json" && scope.scope);
    CHECK(scope.colors[Skin::Primary]==RGB(255,255,255));
    CHECK(scope.colors[Skin::Guide]==RGB(35,255,209));
    CHECK(scope.screensaver.clock.font==L"Consolas" && scope.screensaver.utc.color==0x23ffd1);
    CHECK(scope.layouts[Aircraft][0]==Skin::Track);
    const auto& amp=skins()[Skin::Amp];
    CHECK(amp.name==L"Amp" && amp.key==L"Amp.json" && amp.amp);
    CHECK(amp.layouts[Aircraft][0]==Skin::Track && amp.colors[Skin::Primary]==RGB(32,250,56));
    CHECK(amp.screensaver.background==0x090a12 && amp.screensaver.clock.color==0x27ff48);
    CHECK(amp.art[Skin::ReadoutArt].size()==4);
    CHECK(parseSkin(R"({"version":1,"name":"Mixer","style":"amp"})",custom) && custom.amp);
    const auto& glass=skins()[Skin::FrutigerAero];
    CHECK(glass.key==L"Frutiger Aero.json" && glass.name==L"Frutiger Aero");
    CHECK(glass.aero && !glass.terminal && glass.colors[Skin::Primary]==RGB(80,233,255));
    CHECK(glass.layouts[Aircraft][0]==Skin::Track && glass.layouts[Satellites][0]==Skin::Track);
    CHECK(glass.screensaver.background==0x022b5e);
    CHECK(parseSkin(R"({"version":1,"name":"My skin","style":"aero"})",custom) && custom.aero);
    auto& polar=skins()[Skin::Polar];
    auto& tek=skins()[Skin::Techtronic];
    CHECK(polar.key==L"Polar.json" && polar.colors[Skin::Primary]==RGB(91,231,208));
    CHECK(polar.screensaver.background==0x091629 && polar.screensaver.clock.font==L"Bahnschrift");
    CHECK(tek.name==L"Techtronic" && tek.key==L"Techtronic.json" && tek.terminal && !polar.terminal);
    CHECK(tek.colors[Skin::Primary]==RGB(88,198,147) && tek.screensaver.background==0x020e09);
    CHECK(tek.screensaver.clock.font==L"seven-segment" && tek.screensaver.clock.color==0xc77769);
    CHECK(skins()[Skin::Evangelion].screensaver.background==0 && !skins()[Skin::Evangelion].terminal);
    CHECK(!skins()[Skin::Evangelion].art[Skin::PanelArt].empty());
    CHECK(skins()[Skin::Evangelion].layouts[Aircraft][0]==Skin::Track);
    CHECK(skins()[Skin::Evangelion].blocks.at(Aircraft).cells.size()==4);
    CHECK(!parseSkin(R"({"version":1,"name":"Bad","blocks":{"Moon":{"cells":{"PHASE":null}}}})",custom));

    Config c;c.skin=Skin::Evangelion;
    Model m;
    Panel p;p.focus=Quakes;m.instruments[Quakes].kind=Instrument::Map;
    CHECK(m.spanPlot(p,c));
    p.details.push_back({L"DEPTH",L"3.0",L"km"});
    CHECK(m.spanPlot(p,c));p.flip=true;CHECK(!m.spanPlot(p,c));
    p.flip=false;p.details[0].value=wstring(24,L'X');CHECK(!m.spanPlot(p,c));
    p.focus=Aprs;p.details.clear();p.details.push_back({L"AGE",L"4",L"min"});
    CHECK(!m.spanPlot(p,c));
    auto& l=m.layout;
    l.companions={{Cpu},{},{Tx}};
    CHECK(l.swapCompanions() && l.companions[0][0]==Tx && l.companions[2][0]==Cpu);
    l.companions={{Cpu}};CHECK(!l.swapCompanions());
    return true;
}

// Ported from testFlightGrid() in tests/test.cpp without FullMapView targets.
bool testFlightGridPure(){
    CHECK(!parseAircraft("not json").ok && !parseAircraft(R"({"ac":null})").ok);
    auto empty=parseAircraft(R"({"ac":[]})");
    CHECK(empty.ok && empty.planes.empty());
    auto mixed=parseAircraft(R"({"ac":[
        {"dst":2,"dir":0,"lat":35,"lon":139,"seen_pos":0.1,"flight":"  ANA242 ","track":43.2,"hex":"a012bc",
         "alt_baro":12475,"alt_geom":12600,"gs":318.4,"baro_rate":1152,"geom_rate":512},
        {"dst":1,"dir":90,"lat":35,"lon":139,"seen_pos":59},
        {"dst":0,"dir":18,"lat":35,"lon":139,"seen_pos":3,"alt_baro":"ground"},
        {"dst":0,"dir":50,"lat":35,"lon":139,"seen_pos":80},
        {"dst":22,"dir":75,"lat":35,"lon":139,"seen_pos":0},
        {"dst":1,"dir":5,"seen_pos":0}, {"lat":54,"lon":23},null
    ]})");
    CHECK(mixed.ok && mixed.planes.size()==2);
    CHECK(mixed.planes[0].call==L"—" && mixed.planes[0].track<0 && mixed.planes[0].bearing==90);
    CHECK(mixed.planes[1].call==L"ANA242" && mixed.planes[1].track==43.2);
    CHECK(std::abs(mixed.planes[1].miles-2.30156)<0.001);
    CHECK(!mixed.planes[0].altitudeFt && !mixed.planes[0].groundSpeedKt && !mixed.planes[0].verticalFpm);
    CHECK(mixed.planes[1].address==0xa012bc && !mixed.planes[0].address);
    CHECK(mixed.planes[1].altitudeFt==12475 && mixed.planes[1].groundSpeedKt==318 && mixed.planes[1].verticalFpm==1152);
    auto other=parseAircraft(R"({"ac":[
        {"dst":1,"dir":0,"lat":35,"lon":139,"seen_pos":1,"alt_geom":-100,"gs":0,"geom_rate":-640,"track":359.8},
        {"dst":2,"dir":0,"lat":35,"lon":139,"seen_pos":1,"alt_baro":"unknown","gs":-1,"baro_rate":1e20},
        {"dst":3,"dir":0,"lat":35,"lon":139,"seen_pos":1,"alt_baro":0,"baro_rate":0,"geom_rate":960}
    ]})");
    CHECK(other.planes.size()==3 && other.planes[0].altitudeFt==-100 && other.planes[0].groundSpeedKt==0);
    CHECK(other.planes[0].verticalFpm==-640 && other.planes[2].altitudeFt==0 && other.planes[2].verticalFpm==0);
    CHECK(!other.planes[1].altitudeFt && !other.planes[1].groundSpeedKt && !other.planes[1].verticalFpm);
    std::string many=R"({"ac":[)";
    for(int i=18;i>0;--i){
        if(i!=18)many+=",";
        many+=R"({"lat":35,"lon":139,"seen_pos":2,"dir":42,"dst":)"+std::to_string(i)+"}";
    }
    std::string sparse=R"({"ac":[)";
    for(int i=15;i>=1;--i){
        if(i<15)sparse+=",";
        sparse+=R"({"lat":35,"lon":139,"seen_pos":1,"dir":30,"dst":)"+std::to_string(5*i)+"}";
    }
    sparse+="]}";
    auto widened=parseAircraft(sparse,true);
    CHECK(widened.planes.size()==4 && widened.mapPlanes.size()==13);
    CHECK(widened.mapPlanes.back().miles>50 && widened.mapPlanes.back().miles<=FlightGrid::regionalRadius);
    CHECK(parseAircraft(sparse).mapPlanes.size()==4);
    CHECK(parseAircraft(many+"]}",true).mapPlanes.size()==18);
    {
        std::string busy=R"({"ac":[)";
        for(int i=1;i<=70;++i)busy+=R"({"lat":35,"lon":139,"seen_pos":1,"dir":45,"dst":)"+
            std::to_string(i/10.)+R"(,"flight":"JET)"+std::to_string(i)+R"("},)";
        busy+=R"({"lat":35,"lon":139,"seen_pos":1,"dir":22,"dst":17,"flight":"TKR413","t":"DC10","desc":"DC-10"},
            {"lat":35,"lon":139,"seen_pos":1,"dir":0,"dst":13,"flight":"N165","ownOp":"County Fire Department"},
            {"lat":35,"lon":139,"seen_pos":1,"dir":0,"dst":10,"flight":"TEST","dbFlags":3},
            {"lat":35,"lon":139,"seen_pos":1,"dir":0,"dst":1,"flight":"TKRX","dbFlags":2},
            {"lat":35,"lon":139,"seen_pos":1,"dir":0,"dst":14,"flight":"NOAA43"}]})";
        auto priority=parseAircraft(busy,true);
        auto dense=parseAircraft(busy,true,512);
        CHECK(dense.mapPlanes.size()==75 && dense.planes.size()==8);
        auto farPlane=R"({"ac":[{"lat":35,"lon":139,"seen_pos":1,"dir":45,"dst":165,"flight":"FAR"}]})";
        CHECK(parseAircraft(farPlane,true,40).mapPlanes.empty() && parseAircraft(farPlane,true,512).mapPlanes.size()==1);
        {
            Config opt;CHECK(!opt.governmentAircraftOnly);
            opt.setAllReadings(false);opt.setReading(Aircraft,true);opt.fullMap=true;
            Model data;auto& grid=data.air;
            grid.select(opt.place);
            grid.accept(priority,opt.place,1000);
            auto deadline=grid.refreshAt;
            opt.governmentAircraftOnly=true;grid.select(opt.place,true);
            CHECK(grid.refreshAt==deadline && grid.feed.planes.size()==3 && grid.feed.mapPlanes.size()==3);
            CHECK(grid.feed.planes.front().call==L"N165" && !priority.planes.front().government);
            CHECK(grid.feed.planes[1].call==L"TEST" && grid.feed.planes[2].call==L"NOAA43");
            CHECK(grid.feed.mapPlanes.size()==3);
            grid.accept(priority,opt.place,2000);
            CHECK(grid.feed.planes.size()==3 && grid.feed.mapPlanes.size()==3);
            grid.select(opt.place,false);
            CHECK(grid.feed.planes.size()==8 && grid.feed.mapPlanes.size()==64);
            grid.select(opt.place,true);
            grid.accept(parseAircraft(R"({"ac":[{"lat":35,"lon":139,"seen_pos":1,"dir":22,"dst":3,"flight":"TKR413","ownOp":"Private tanker company"}]})"),opt.place,3000);
            CHECK(grid.feed.planes.empty() && grid.feed.mapPlanes.empty() && grid.status(3001));
            grid.select(opt.place,false);CHECK(grid.feed.planes.size()==1);
        }
        CHECK(priority.mapPlanes.size()==64 && priority.planes.size()==8);
        CHECK(priority.planes[0].role==L"FIRE TANKER" && priority.planes[1].role==L"FIRE SERVICE");
        CHECK(priority.planes[2].role==L"MILITARY" && priority.planes[3].role==L"NOAA");
        CHECK(priority.planes[4].priority==AirPriority::Routine);
        Config view;view.setAllReadings(false);view.setReading(Aircraft,true);view.fullMap=true;
        CHECK(priority.planes[0].description(view,true)==L"FIRE TANKER · DC10");
        Model data;data.air.select(view.place);data.air.accept(priority,view.place,1000);
        for(int i=1;i<=3;++i){data.air.advance(1000+i*3000,false);CHECK(data.air.index==size_t(i));}
        CHECK(priority.mapPlanes.back().call==L"JET63");
        auto another=priority.planes.front();another.call=L"TKR199";another.miles=.05;
        data.air.feed.mapPlanes.push_back(another);
        CHECK(data.air.feed.mapPlanes.back().call==L"TKR199");
    }
    auto eight=parseAircraft(many+"]}");
    CHECK(eight.ok && eight.planes.size()==8 && eight.mapPlanes.size()==18);
    for(size_t i=0;i<eight.planes.size();++i)
        CHECK(std::abs(eight.planes[i].miles-(i+1)*1.150779448)<.001);
    Config c;
    FlightGrid grid;
    const Tick t=10000;
    grid.select(c.place);
    CHECK(!grid.due(t,false) && grid.due(t,true));
    grid.accept(eight,c.place,t);
    CHECK(!grid.due(t+9999,true,true) && grid.due(t+10000,true,true));
    CHECK(!grid.due(t+10000,false,true));
    CHECK(!grid.status(t) && !grid.due(t+299999,true) && !grid.due(t+300000,false));
    CHECK(grid.due(t+300000,true) && grid.status(t+300000));
    grid.advance(t+2999,false);CHECK(grid.index==0);
    for(int pass=0;pass<4;++pass){
        std::set<size_t> seen;
        for(int i=1;i<=8;++i){
            auto previous=grid.index;
            CHECK(seen.insert(previous).second);
            grid.advance(t+3000*(8*pass+i),false);
            CHECK(grid.index!=previous && grid.index<eight.planes.size());
        }
    }
    Place next{L"Paris",48.85,2.35};
    grid.select(next);
    grid.accept(eight,c.place,t);
    CHECK(grid.feed.planes.empty() && grid.due(t,true));
    grid.accept({},next,t);
    CHECK(grid.status(t) && !grid.due(t+299999,true));
    AircraftFeed limited;limited.retrySeconds=900;
    grid.accept(limited,next,t);
    grid.select(c.place);
    CHECK(!grid.due(t+899999,true) && grid.due(t+900000,true));
    c.mask=bit(Aircraft);
    Model model;model.update(c,{},t);
    CHECK(model.layout.focus==Aircraft && model.layout.side.empty() && model.layout.meter==Count && model.layout.graph==Count);
    model.air.accept(eight,c.place,t);
    model.layout.held=true;
    model.update(c,{},t+3000);
    CHECK(model.layout.focus==Aircraft && model.air.index!=0);
    c.mask=bit(Clock);model.update(c,{},t+4000);
    CHECK(model.layout.focus==Count);
    mixed.planes[0]=other.planes[0];
    for(auto dims:{Grid{400,1,1},Grid{400,2,1},Grid{400,1,2},Grid{400,3,2}}){
        Config view;
        Model live;
        live.layout.grid=dims;
        live.layout.held=true;
        live.showAircraft(t);
        live.air.select(view.place);
        live.air.accept(mixed,view.place,t);
        Sample data;
        for(auto id:{Cpu,Ram,Disk,Rx,Tx,Gpu,Idle,Audio})data[id].digits=L"1";
        auto flightPanel=[&]()->const Panel*{
            if(dims.capacity()==1)return &live.layout;
            for(auto& p:live.layout.panels)if(p.focus==Aircraft)return &p;
            return nullptr;
        };
        live.update(view,data,t);
        auto p=flightPanel();
        CHECK(p && p->side.empty() && p->details.size()==4);
        CHECK(p->details[0].value==L"-100" && p->details[1].value==L"0");
        CHECK(p->details[2].value==L"-640" && p->details[3].value==L"000");
        live.update(view,data,t+3000);
        p=flightPanel();
        CHECK(live.air.index==1 && p && p->details.size()==4 && p->side.empty());
        CHECK(p->details[0].value==L"12475" && p->details[1].value==L"318");
        CHECK(p->details[2].value==L"+1152" && p->details[3].value==L"043");
        live.update(view,data,t+FlightGrid::interval);
        CHECK(flightPanel() && flightPanel()->details.empty());
    }
    return true;
}

// Ported verbatim from testMarine() in tests/test.cpp.
bool testMarinePure(){
    const Place port{L"Test",0,0};
    const auto utc=parseLaunchTime(L"2026-12-16T10:00:00Z");
    CHECK(marineQueries({}).empty() && marineQueries(port).size()==1);
    CHECK(marineQueries({L"Dateline",0,179.9}).size()==2);
    CHECK(marineQueries({L"Polar",89.8,-35}).size()>1);
    CHECK(!parseMarine("{}",port,utc).ok);
    const std::string body=R"({"type":"FeatureCollection","features":[
      {"geometry":{"type":"Point","coordinates":[0.1,0]},"properties":{"kind":"vessel","source":"aishub","mmsi":111111111,"name":"  DAWN@@ ","callsign":"ALPHA","destination":"  PORT@ ","eta":"12-17 18:00","draught":9.8,"beam":31,"sog":12.4,"cog":359.9,"heading":3,"type":74,"length":218,"seen":"2026-12-16T09:58:20.8Z"}},
      {"geometry":{"type":"Point","coordinates":[0,0.2]},"properties":{"kind":"vessel","source":"aishub","mmsi":222222222,"name":"@@","callsign":" TEST ","sog":0,"cog":360,"heading":29,"type":52,"seen":"2026-12-16T09:45:00Z"}},
      {"geometry":{"type":"Point","coordinates":[0.3,0]},"properties":{"kind":"vessel","source":"aishub","mmsi":333333333,"sog":102.3,"cog":360,"heading":511,"type":0,"seen":"2026-12-16T09:59:50Z"}},
      {"geometry":{"type":"Point","coordinates":[0.4,0]},"properties":{"kind":"vessel","source":"aishub","mmsi":444444444,"sog":2.5,"nav_status":5,"seen":"2026-12-16T09:59:50Z"}},
      {"geometry":{"type":"Point","coordinates":[0,0]},"properties":{"kind":"vessel","source":"aishub","mmsi":501,"seen":"2026-12-16T08:59:59Z"}},
      {"geometry":{"type":"Point","coordinates":[0,0]},"properties":{"kind":"vessel","source":"other","mmsi":502,"seen":"2026-12-16T10:00:00Z"}},
      {"geometry":{"type":"Point","coordinates":[0,0]},"properties":{"kind":"station","source":"aishub","mmsi":503,"seen":"2026-12-16T10:00:00Z"}},
      {"geometry":{"type":"Point","coordinates":[0.65,0.65]},"properties":{"kind":"vessel","source":"aishub","mmsi":504,"seen":"2026-12-16T10:00:00Z"}}
    ]})";
    auto feed=parseMarine(body,port,utc);
    CHECK(feed.ok && feed.nearest.size()==4 && feed.moving.size()==1);
    const auto& ship=feed.moving.front();
    CHECK(ship.destination==L"PORT" && ship.callsign==L"ALPHA" && ship.draught==9.8 && ship.beam==31);
    Contact selected;shipDetails(selected,ship);
    CHECK(selected.glyph==Glyph::Cargo && selected.extraFields.size()>=4);
    CHECK(selected.extraFields[1].title==L"Reported ETA" && selected.extraFields[1].unit==L"UTC");
    CHECK(ship.call==L"DAWN" && ship.speed==12.4 && ship.length==218 && wstring(ship.category())==L"CARGO");
    CHECK(ship.miles>6.8 && ship.miles<7 && std::abs(ship.bearing-90)<.01);
    CHECK(feed.nearest[1].stationary && feed.nearest[1].call==L"TEST" && feed.nearest[1].track<0);
    const auto& unknown=feed.nearest[2];
    CHECK(unknown.call==L"333333333" && !unknown.category() && unknown.speed<0 && unknown.heading<0 && unknown.track<0);
    CHECK(feed.nearest[3].stationary);
    MarineFeed harbor;
    harbor.ok=true;
    for(unsigned i=25;i>0;--i){
        Vessel v{i,L"SHIP",double(i),30,40,i<=12?0.:3.,-1,35,30,i<=12};
        harbor.include(v);
        harbor.include(v);
    }
    CHECK(harbor.mapShips.size()==25 && harbor.mapMoving.size()==13);
    CHECK(harbor.nearest.size()==8 && harbor.nearest.front().mmsi==1 && harbor.nearest.back().mmsi==8);
    CHECK(harbor.moving.size()==8 && harbor.moving.front().mmsi==13 && harbor.moving.back().mmsi==20);
    MarineGrid sea;
    const Tick t=10000;
    sea.select(port,false);
    CHECK(!sea.due(t,false) && sea.due(t,true));
    sea.accept(harbor,port,t);
    sea.select(port,true);
    CHECK(sea.ships().front().mmsi==13 && !sea.due(t+299999,true) && !sea.due(t+300000,false));
    CHECK(!sea.due(t+59999,true,true) && sea.due(t+60000,true,true));
    CHECK(!sea.due(t+60000,false,true));
    CHECK(sea.due(t+300000,true) && sea.status(t+300000));
    Place next{L"Elsewhere",22,12};
    sea.select(next,true);
    sea.accept(feed,port,t);
    CHECK(sea.ships().empty() && sea.due(t,true));
    auto empty=parseMarine(R"({"type":"FeatureCollection","features":[]})",port,utc);
    CHECK(empty.ok);
    sea.accept(empty,next,t);
    CHECK(wstring(sea.status(t))==L"No moving vessels");
    sea.select(next,false);
    CHECK(wstring(sea.status(t))==L"No recent vessels");
    MarineFeed limited;limited.retrySeconds=900;
    sea.accept(limited,next,t);
    sea.select(port,false);
    CHECK(!sea.due(t+899999,true) && sea.due(t+900000,true));
    for(auto dims:{Grid{400,1,1},Grid{400,2,2}}){
        Config c;c.place=port;c.mask=bit(Marine)|bit(Cpu);
        Model m;
        m.layout.grid=dims;m.layout.held=true;
        m.showMarine(t);m.marine.select(port,false);m.marine.accept(feed,port,t);
        auto panel=[&]()->const Panel&{return dims.capacity()==1?m.layout:m.layout.panels.front();};
        Sample data;data[Cpu].digits=L"10";
        m.update(c,data,t);
        CHECK(m.layout.shows(Marine) && panel().focus==Marine && panel().side.empty());
        CHECK(panel().details.size()==4 && panel().details[0].value==L"12.4" && panel().details[1].value==L"000");
        CHECK(panel().details[2].value==L"218" && panel().details[3].value==L"CARGO");
        m.update(c,data,t+4000);
        CHECK(m.marine.index==1 && panel().details.size()==3 && panel().details[0].value==L"0.0");
        CHECK(panel().details[1].title==L"HEADING" && panel().details[2].value==L"TUG");
        m.update(c,data,t+8000);
        CHECK(m.marine.index==2 && panel().details.empty());
        c.hideStationary=true;m.update(c,data,t+9000);
        CHECK(m.marine.index==0 && panel().details.size()==4 && !m.marine.due(t+9000,true));
        m.update(c,data,t+MarineGrid::interval);
        CHECK(panel().details.empty());
        c.mask=bit(Cpu);m.update(c,data,t+MarineGrid::interval+1000);
        CHECK(!m.layout.shows(Marine));
    }
    return true;
}

// Ported verbatim from testLaunches() in tests/test.cpp.
bool testLaunchesPure(){
    const Tick t=parseLaunchTime(L"2030-05-05T14:00:00Z");
    CHECK(t!=0 && parseLaunchTime(L"2030-05-05T14:00:00.100+00:00")==t);
    CHECK(!parseLaunchTime(L"2030-02-31T00:00:00Z")&&!parseLaunchTime(L"no date"));
    CHECK(distanceMiles(0,0,0,7)<500 && distanceMiles(0,0,0,8)>500);
    CHECK(distanceMiles(0,-179,0,179)<140);
    CHECK(!parseLaunches("{}").ok && !parseLaunches("<html>").ok);
    auto feed=parseLaunches(R"({"results":[
        {"name":"Falcon 9 | Starlink","net":"2030-05-05T14:00:00Z","status":{"abbrev":"Go"},
         "launch_service_provider":{"name":"SpaceX"},"net_precision":{"abbrev":"MIN"},
         "pad":{"latitude":0,"longitude":7,"location":{"name":"Sample site, US"}}},
        {"name":"Demo | Flight 1","net":"2030-05-05T13:59:00Z","status":{"abbrev":"TBC"},
         "launch_service_provider":{"name":"Another"},"net_precision":{"abbrev":"MIN"},
         "pad":{"latitude":1,"longitude":0,"name":"Another site"}},
        {"net":"2030-05-05T13:59:00Z","status":{"abbrev":"Go"},"net_precision":{"abbrev":"MIN"},"pad":{}},
        {"net":"2030-05-05T13:59:00Z","status":{"abbrev":"Success"},"net_precision":{"abbrev":"MIN"},
         "pad":{"latitude":0,"longitude":0,"name":"Past"}}
    ]})");
    CHECK(feed.ok && feed.items.size()==2 && feed.items[0].provider==L"Another");
    LaunchTracker tr;
    tr.accept(feed,100);
    CHECK(tr.refreshAt==3600100);
    Config c;
    c.place={L"Example",0,0};
    c.launches=false;
    CHECK(!tr.display(c,100,t-601,true,false).visible());
    c.launches=true;
    auto first=tr.display(c,100,t-900,true,false);
    CHECK(tr.nearby==2 && !first.urgent && first.countdown==L"TENTATIVE");
    c.place={L"Other city",-45,120};
    CHECK(!tr.display(c,200,t-899,true,false).visible() && tr.nearby==0);
    c.place={L"Example",0,0};
    CHECK(tr.display(c,300,t-899,true,false).key==first.key && tr.nearby==2);
    CHECK(tr.display(c,20300,t-880,true,false).provider==L"SpaceX");
    CHECK(!tr.display(c,40300,t-860,true,false).visible());
    auto warning=tr.display(c,50000,t-600,true,true);
    CHECK(warning.urgent && warning.countdown==L"T−00:10:00" && warning.site.find(L"Sample site")==0);
    c.useUtc=true;
    auto zulu=tr.display(c,50000,t-600,true,true);
    CHECK(zulu.when.find(c.timeLabel(t))!=wstring::npos && zulu.countdown==warning.countdown);
    c.useUtc=false;
    CHECK(warning.when.find(c.timeLabel(t))!=wstring::npos);
    for(auto& locale:locales){
        c.language=languageFromCode(locale.code);
        auto translated=tr.display(c,50001,t-599,true,true);
        CHECK(translated.urgent && translated.provider==L"SpaceX" && !translated.when.empty());
        CHECK(translated.description==warning.description && translated.site.find(L"Sample site")==0);
        CHECK(translated.status.find(c.tr(L"GO"))!=wstring::npos);
    }
    c.language=Language::English;
    CHECK(!tr.display(c,51000,t,true,false).visible());
    c.spaceXOnly=true;
    CHECK(tr.display(c,52000,t-601,false,false).provider==L"SpaceX" && tr.nearby==1);
    c.launchRadius=250;
    CHECK(!tr.display(c,53000,t-59,true,false).visible());
    c.launchRadius=500;
    tr.feed.items[1].status=L"Hold";
    CHECK(tr.display(c,54000,t-30,true,false).countdown==L"ON HOLD");
    tr.feed.items[1].status=L"Go";tr.feed.items[1].precision=L"DAY";
    auto day=tr.display(c,55000,t-30,true,false);
    CHECK(!day.urgent && day.countdown==L"TIME TBD" && day.when==L"MAY 05 UTC");
    tr.feed.items[1].precision=L"MIN";
    tr.accept({},LaunchTracker::hour+200);
    auto cached=tr.display(c,LaunchTracker::hour+201,t-30,false,false);
    CHECK(!cached.urgent && cached.countdown==L"CACHED");
    CHECK(!tr.display(c,2*LaunchTracker::hour+200,t-30,false,false).visible());
    c.hideEmptyLaunches=false;
    CHECK(tr.display(c,2*LaunchTracker::hour+205,t-30,false,false).description==L"SCHEDULE OFFLINE");
    return true;
}

// Ported verbatim from testMusic() in tests/test.cpp.
bool testMusicPure(){
    CHECK(playbackTime(-1).empty() && playbackTime(0)==L"00:00" && playbackTime(93.7)==L"01:33");
    CHECK(playbackTime(3601)==L"1:00:01");
    using Band=LaunchTracker::Band;
    Config c;
    c.launches=false;
    LaunchTracker strip;
    const Tick t=100000,dwell=20000,utc=utcSeconds();
    auto choose=[&](Tick now,bool music,bool graph=true,bool held=false){
        auto launch=strip.display(c,now,utc,graph,held,music);
        return launch.visible()?Band::Launch:strip.band;
    };
    CHECK(choose(t,false)==Band::Graph);
    CHECK(choose(t+10,true,true,true)==Band::Graph);
    CHECK(choose(t+dwell+10,true)==Band::Music);
    CHECK(choose(t+2*dwell+10,true)==Band::Graph);
    CHECK(choose(t+3*dwell+10,true)==Band::Music);
    CHECK(choose(t+3*dwell+11,false)==Band::Graph);
    CHECK(choose(t+4*dwell,true,false)==Band::Music);
    c.nowPlaying=false;
    CHECK(choose(t+4*dwell+1,true)==Band::Graph);
    c.nowPlaying=true;c.launches=true;
    Launch event;event.utc=utc+3600;event.precision=L"MIN";event.status=L"Go";
    event.lat=c.place.lat;event.lon=c.place.lon;
    strip.accept({{event},true},t);
    CHECK(choose(t,true)==Band::Music);
    CHECK(choose(t+dwell,true)==Band::Launch);
    CHECK(choose(t+2*dwell,true)==Band::Graph);
    CHECK(choose(t+3*dwell,true)==Band::Music);
    auto warning=strip.display(c,t+3*dwell+500,event.utc-15,true,true,true);
    CHECK(warning.urgent && strip.band==Band::Launch);
    Model m;
    Sample data;
    data.song={L"Neon Overpass",L"Midnight Signal",93,264,.3f};
    for(int i=0;i<16;++i)m.update(c,data,t+i*1000);
    CHECK(m.levels.size()==12 && m.songSince==t);
    data.song.title=L"Second track";m.update(c,data,t+20000);
    CHECK(m.levels.size()==1 && m.songSince==t+20000);
    c.nowPlaying=false;m.update(c,data,t+21000);
    CHECK(m.levels.empty() && !m.sample.song.available());
    return true;
}

// Ported verbatim from testDrivesAndRates() in tests/test.cpp.
bool testDrivesAndRatesPure(){
    Reading full;full.value=99.9;
    CHECK(!full.lowSpace());
    full.volumeName=L"Backup";
    CHECK(full.lowSpace());
    full.value=95;CHECK(!full.lowSpace());
    full.value=95.01;CHECK(full.lowSpace());
    for(bool receive:{false,true}){
        Reading r;
        for(auto bytes:{0.,1.,999.,999.5,1000.,1234.,9995.,99950.,999500.,1e9,1e12}){
            traffic(r,bytes,receive);
            CHECK(std::count_if(r.digits.begin(),r.digits.end(),[](auto x){return x>=L'0'&&x<=L'9';})==3);
            CHECK(r.sideValue==r.digits && r.sideUnit==r.unit);
            if(bytes==1.)CHECK(r.digits==L"001");
            if(bytes==1234.)CHECK(r.digits==L"1.23");
            if(bytes==999500.)CHECK(r.digits==L"1.00" && r.unit==L"MB/s");
        }
    }
    Config c;c.mask=bit(Disk);c.shuffle=false;
    Sample sample{};
    for(auto key:{L"C:",L"D:",L"Z:"}){
        Reading r;r.shortName=key;r.volumeName=r.shortName+L" volume";r.digits=L"50";r.percent=true;
        sample.drives.push_back(r);
    }
    Model model;
    for(int i=0;i<7;i++){
        model.update(c,sample,1000+i*5000);
        CHECK(model.sample[Disk].volumeName==sample.drives[i%3].volumeName);
        model.update(c,sample,5999+i*5000);
        CHECK(model.sample[Disk].volumeName==sample.drives[i%3].volumeName);
    }
    model.layout.held=true;
    model.update(c,sample,150000);
    CHECK(model.sample[Disk].shortName==L"C:");
    sample.drives.erase(sample.drives.begin());
    model.update(c,sample,151000);
    CHECK(model.sample[Disk].shortName==L"D:");
    return true;
}

// Sensor/Cooling checks and strip-overflow model checks from testCooling().
bool testCoolingPure(){
    Cooling sensors;
    CHECK(!sensors.available() && sensors.visible(0).empty());
    sensors.temps={{L"GPU",48},{L"C:",37},{L"F:",42}};
    sensors.fans={{L"GPU F1",0,Sensor::RPM},{L"GPU F2",1230,Sensor::RPM}};
    auto shown=sensors.visible(0);
    CHECK(shown.size()==3 && shown[0].label==L"GPU" && shown[1].label==L"C:");
    CHECK(shown[2].value==0 && shown[2].unit==Sensor::RPM);
    shown=sensors.visible(1);
    CHECK(shown[0].label==L"GPU" && shown[1].label==L"F:" && shown[2].value==1230);
    Config units;units.fahrenheit=false;
    CHECK(shown[0].displayValue(units)==48 && wstring(shown[0].displayUnit(units))==L"°C");
    units.fahrenheit=true;
    CHECK(shown[0].displayValue(units)==118 && wstring(shown[0].displayUnit(units))==L"°F");
    CHECK(shown[1].displayValue(units)==108 && shown[1].value==42);
    CHECK(shown[2].displayValue(units)==1230 && wstring(shown[2].displayUnit(units))==L"RPM");
    Sensor fanSet{L"GPU SET",65,Sensor::Percent};
    CHECK(fanSet.displayValue(units)==65 && wstring(fanSet.displayUnit(units))==L"%");
    CHECK(sensors.fans[0].displayValue(units)==0);
    CHECK(Sensor::gpuWarning(92)==92 && Sensor::gpuWarning(0)==85);
    CHECK(Sensor::driveWarning(75,79,true)==75 && Sensor::driveWarning(77,68,true)==68);
    CHECK(Sensor::driveWarning(-32768,0,true)==70 && Sensor::driveWarning(0,32767,false)==60);
    for(int limit:{Sensor::cpuWarning,Sensor::gpuWarning(),Sensor::driveWarning(0,0,false)}){
        Sensor temp{L"Test",limit-1,Sensor::Celsius,limit};
        CHECK(!temp.highTemp());
        ++temp.value;
        CHECK(temp.highTemp() && temp.displayValue(units)==units.degrees(limit));
        temp.unit=Sensor::RPM;
        CHECK(!temp.highTemp());
    }
    auto hotDrive=sensors;
    hotDrive.temps.back().warningC=42;
    hotDrive.filter(defaults);
    CHECK(hotDrive.visible(0)[0].highTemp() && hotDrive.visible(1)[0].label==L"F:");
    auto fans=sensors;
    fans.filter(bit(Fans));
    CHECK(fans.temps.empty() && fans.visible(4).size()==2);
    auto temps=sensors;
    temps.filter(bit(Temperatures));
    CHECK(temps.fans.empty() && temps.visible(1).size()==3);

    using Band=LaunchTracker::Band;
    Config c;
    LaunchTracker tracker;
    const Tick t=100000,utc=utcSeconds();
    Launch event;event.lat=c.place.lat;event.lon=c.place.lon;
    event.utc=utc+3600;event.precision=L"MIN";event.status=L"Go";
    tracker.accept({{event},true},t);
    auto band=[&](Tick elapsed,bool held=false){
        tracker.display(c,t+elapsed,utc,true,held,true,true);
        return tracker.band;
    };
    CHECK(band(0)==Band::Music);
    CHECK(band(20000)==Band::Launch);
    CHECK(band(40000)==Band::Graph);
    CHECK(band(60000)==Band::Cooling && band(80000,true)==Band::Cooling);
    CHECK(tracker.display(c,t+80001,event.utc-20,true,true,true,true).urgent);
    CHECK(tracker.band==Band::Launch);
    LaunchTracker standalone;
    c.launches=false;
    standalone.display(c,t,utc,true,false,false,true);
    CHECK(standalone.band==Band::Cooling);
    standalone.display(c,t+1000,utc,true,true,false,false);
    CHECK(standalone.band==Band::Graph);
    c.launches=true;

    Sample data;
    data.cooling=sensors;
    data.adapter={L"Ethernet",L"192.168.1.2",L"1 Gbps",L"203.0.113.9"};
    data.song={L"Song",L"Artist",1,120,.2f};
    data.info.rows.resize(5);data.week.resize(7);
    for(auto id:{Cpu,Ram,Gpu,Rx,Tx,Audio}){
        data[id].digits=L"45";data[id].percent=id!=Rx && id!=Tx;
    }
    for(auto grid:{Grid{400,1,2},Grid{400,2,1},Grid{400,2,2},Grid{400,5,2}}){
        Model m;m.layout.grid=grid;
        m.strip.key=L"Example";m.strip.urgent=true;
        m.update(c,data,t);
        auto count=[&](bool Panel::*flag){
            return std::count_if(m.layout.strips.begin(),m.layout.strips.end(),[&](const auto& p){return p.*flag;});
        };
        const int capacity=grid.columns*grid.lanes();
        for(bool urgent:{false,true}){
            m.strip.urgent=urgent;
            int seen[5]={};
            vector<int> previous;
            for(unsigned step=0;step<21;++step){
                m.layout.overflowStep=step;
                m.arrange(c,t);
                int i=0,total=0;
                for(auto flag:{&Panel::launch,&Panel::cooling,&Panel::music,&Panel::network,&Panel::timeBar}){
                    int n=int(count(flag));CHECK(n<=1);
                    total+=n;seen[i++]+=n;
                }
                CHECK(total==std::min(5,capacity));
                if(urgent)CHECK(count(&Panel::launch)==1);
                if(capacity==4){
                    vector<int> current;
                    for(auto& p:m.layout.strips)
                        current.push_back(p.launch?1:p.cooling?2:p.music?3:p.network?4:5);
                    if(step){
                        int changes=0;
                        for(int j=0;j<capacity;++j)changes+=current[j]!=previous[j];
                        CHECK(changes==1);
                    }
                    previous=current;
                }
            }
            for(int n:seen)CHECK(n>0);
        }
        CHECK(int(m.layout.strips.size())<=grid.columns*grid.lanes());
        CHECK(m.coolingStep==0);
        m.update(c,data,t+5000);CHECK(m.coolingStep==1);
        c.mask&=~(bit(Temperatures)|bit(Fans));
        m.update(c,data,t+6000);
        CHECK(!m.sample.cooling.available() && !count(&Panel::cooling));
        c.mask=defaults;
    }
    for(bool top:{false,true}){
        Model m;m.layout.bands=top;m.showCooling=true;m.sample.cooling=sensors;
        Config only;only.mask=bit(Temperatures)|bit(Fans);
        m.arrange(only,t);
        Grid g=m.layout.grid;g.pack(m,only);
        CHECK(g.bodyRows()==0 && g.stripRows()==1);
    }
    return true;
}

// Ported from testSatellites() in tests/test.cpp. Cache files live in the
// system temp directory and system time is converted via platform/time.hpp.
bool testSatellitesPure(){
    const std::string header="OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,ARG_OF_PERICENTER,MEAN_ANOMALY,EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,MEAN_MOTION_DOT,MEAN_MOTION_DDOT\r\n";
    const std::string orbit=",1958-002B,2000-06-27T18:50:19.733568,10.82419157,.1859667,34.2682,348.7242,331.7664,19.3264,0,U,";
    const std::string end=",999,1,.28098E-4,0,0\r\n";
    OrbitCatalog catalog;
    auto utc=parseLaunchTime(L"2000-06-27T18:50:20Z");
    Place observer{L"Observer",0,149.9557},opposite{L"Opposite",0,-30};
    CHECK(catalog.load(header+"\"TEST, OBJECT\""+orbit+"5"+end)==1);
    CHECK(!catalog.load("error") && !catalog.load(header+"junk\n"));
    auto sky=catalog.predict(observer,utc);
    CHECK(sky.computed==utc && sky.objects.size()==1);
    const auto& sat=sky.objects[0];
    CHECK(sat.name==L"TEST, OBJECT" && sat.id==5 && !sat.purpose());
    auto unidentified=catalog.predict(observer,utc,false,true);
    CHECK(unidentified.computed==utc && unidentified.objects.empty() && unidentified.hideNorad);
    CHECK(std::abs(sat.miles-486.25)<1 && sat.elevation>89.7);
    CHECK(catalog.predict(opposite,utc).objects.empty());
    CHECK(!catalog.predict(observer,utc+8*86400).computed);
    auto many=header;
    for(int i=0;i<14;++i){
        auto line=orbit;
        line.replace(line.find("19.3264"),7,std::to_string(26.-i*.5));
        many+="STARLINK-1234"+line+std::to_string(100000+i)+end;
    }
    CHECK(catalog.load(many)==14);
    sky=catalog.predict(observer,utc);
    CHECK(sky.objects.size()==8 && sky.mapObjects.size()==14 && sky.objects.front().id==100013);
    CHECK(wstring(sky.objects[0].purpose())==L"BROADBAND");
    for(size_t i=1;i<8;++i)CHECK(sky.objects[i].miles>=sky.objects[i-1].miles);
    CHECK(catalog.predict(observer,utc+5).objects.size()==8);
    SatelliteGrid grid;
    grid.select(observer);
    grid.accept(sky,1000);
    CHECK(!grid.status(utc) && grid.status(utc+31));
    grid.advance(3999);CHECK(grid.index==0);
    grid.advance(4000);CHECK(grid.index==1);
    std::swap(sky.objects[0],sky.objects[1]);
    grid.accept(sky,6000);
    CHECK(grid.index==0 && grid.nextAt==utc+5);
    auto empty=catalog.predict(observer,utc,true);
    CHECK(empty.objects.empty() && empty.computed==utc);
    auto mixed=many;
    auto distant=orbit;
    distant.replace(distant.find("19.3264"),7,"30.0000");
    for(int i=0;i<12;++i)mixed+="FLOCK TEST"+distant+std::to_string(200000+i)+end;
    CHECK(catalog.load(mixed)==26);
    auto filtered=catalog.predict(observer,utc,true);
    CHECK(filtered.hideStarlink && filtered.objects.size()==8);
    for(auto& item:filtered.objects)CHECK(item.id>=200000 && wstring(item.purpose())==L"EARTH IMAGING");
    auto unfiltered=catalog.predict(observer,utc);
    CHECK(std::any_of(unfiltered.objects.begin(),unfiltered.objects.end(),[](auto& item){return item.id<200000;}));
    grid.select(observer,true);
    grid.accept(unfiltered,6100);
    CHECK(grid.sky.objects.empty());
    grid.accept(filtered,6200);
    CHECK(grid.sky.objects.size()==8);
    for(int i=0;i<12;++i)mixed+="UNKNOWN"+orbit+std::to_string(300000+i)+end;
    CHECK(catalog.load(mixed)==38);
    CHECK(!catalog.predict(observer,utc,true).objects.front().purpose());
    auto identified=catalog.predict(observer,utc,true,true);
    CHECK(identified.objects.size()==8 && identified.hideNorad && identified.hideStarlink);
    for(const auto& item:identified.objects)CHECK(item.purpose() && item.id>=200000 && item.id<300000);
    auto withStarlink=catalog.predict(observer,utc,false,true);
    CHECK(withStarlink.objects.size()==8 && withStarlink.objects.front().id<200000);
    grid.select(observer,true,true);
    grid.accept(filtered,6300);
    CHECK(grid.sky.objects.empty() && !grid.nextAt);
    grid.accept(identified,6400);
    CHECK(grid.sky.objects.size()==8 && grid.sky.hideNorad);
    grid.select(opposite);
    grid.accept(sky,6500);
    CHECK(!grid.sky.computed && grid.sky.objects.empty() && !grid.nextAt);

    static int attempts=0;
    static std::string response;
    attempts=0;response.clear();
    auto fake=[](){++attempts;return response;};
    auto path=tempPath(L"sky",L".csv");
    auto now=calendarFromFileTimeSeconds(utcSeconds());
    CHECK(now.wYear>=2024);
    auto current=orbit;
    char iso[64]{};
    std::snprintf(iso,sizeof(iso),"%04u-%02u-%02uT%02u:%02u:%02u",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
    current.replace(current.find("2000-"),19,iso);
    response=header+"TEST"+current+"123456"+end;
    OrbitCatalog first(fake);
    CHECK(first.poll(observer,path).computed && attempts==1);
    CHECK(first.poll(opposite,path,true).computed && attempts==1);
    CHECK(first.poll(observer,path,true,true).computed && attempts==1);
    OrbitCatalog restart(fake);
    CHECK(restart.poll(opposite,path).computed && attempts==1);
    CHECK(removeFile(path) && removeFile(path+L".retry"));
    response.clear();
    OrbitCatalog offline(fake);
    CHECK(!offline.poll(observer,path).computed && attempts==2);
    OrbitCatalog retry(fake);
    CHECK(!retry.poll(opposite,path,true).computed && attempts==2);
    CHECK(removeFile(path+L".retry"));

    Config config;
    config.mask=bit(Satellites);
    Model model;
    model.update(config,{},1000);
    CHECK(model.layout.focus==Satellites && model.layout.side.empty() && model.layout.graph==Count);
    config.mask=bit(Aircraft)|bit(Satellites);
    model.layout.grid=Grid{400,2};
    model.update(config,{},2000);
    CHECK(model.layout.shows(Satellites) && model.layout.shows(Aircraft));
    return true;
}

// Crew SGP4 tracking from testSpaceViews(), star charts from testSpaceViews()
// and testOrbitMap() (pure astronomy/SGP4, no map window or GDI+ surface).
bool testCrewOrbitsAndSkyPure(){
    Place tokyo{L"Tokyo",35.6895,139.6917};
    Tick day=parseLaunchTime(L"2026-12-16T00:00:00Z");
    OrbitCatalog catalog;
    CHECK(catalog.load(stationElements)==2);
    {
        auto t0=parseLaunchTime(L"2026-12-16T02:52:00Z");
        auto sky0=catalog.predict(tokyo,t0,false,false);
        CHECK(!sky0.mapObjects.empty() && sky0.mapObjects[0].id==25544 && bool(sky0.mapObjects[0].ahead));
    }
    auto t=day+10320;
    auto sky=catalog.predict(tokyo,t,true,true);
    auto iss=followStation(sky,t);
    CHECK(iss.station && iss.station->id==25544 && iss.fields.size()==4);
    auto& ground=iss.station->center;
    CHECK(std::abs(ground.lat-35.16)<.02 && std::abs(ground.lon-138.21)<.02);
    CHECK(std::abs(iss.station->altitudeKm-414.8)<1 && std::abs(iss.station->speedKmS-7.67)<.02);
    auto& trail=iss.station->track;
    CHECK(trail[16].east==0 && trail[16].north==0);
    CHECK(trail[15].east<0 && trail[17].east>0 && trail[17].north<0);
    CHECK(followStation(sky,t+14).station->id==25544);
    auto css=followStation(sky,t+15);
    CHECK(css.station && css.station->id==48274);
    CHECK(!followStation({},t).station && !followStation(sky,t+3601).station);
    CHECK(!followStation(catalog.predict(tokyo,t+9*86400),t+9*86400).station);
    auto cross=day+23310;
    auto wrap=followStation(catalog.predict(tokyo,cross),cross);
    CHECK(wrap.station && std::abs(wrap.station->center.lon)>179);
    for(auto& xy:wrap.station->track)CHECK(std::hypot(xy.east,xy.north)<1400);
    auto single=string(stationElements);
    CHECK(catalog.load(single.substr(0,single.find("CSS (TIANHE)")))==1);
    auto only=catalog.predict({L"Sydney",-33.8688,151.2093},t);
    CHECK(followStation(only,t+15).station->id==25544 && followStation(sky,t+15).station->id==48274);
    auto night=starChart(tokyo,day+15*3600);
    CHECK(night.sky && night.sky->sunAltitude<-60 && night.sky->stars.size()>90);
    CHECK(night.headline==L"NIGHT" && night.points.size()>=4);
    bool sirius=false,orion=false;
    for(auto& star:night.points){
        CHECK(star.lat>0 && star.lat<=90 && star.lon>=0 && star.lon<360 && star.fields.size()==4);
        if(star.name==L"Sirius"){
            sirius=true;
            CHECK(std::abs(star.lat-36.44)<.2 && std::abs(star.lon-166.12)<.2);
        }
    }
    std::set<wstring> groups;
    for(auto& figure:night.sky->figures){
        CHECK(groups.insert(figure.name).second);
        if(figure.name==L"Orion")orion=true;
        for(auto& [a,b]:figure.lines)CHECK(std::hypot(a.x,a.y)<=1.001 && std::hypot(b.x,b.y)<=1.001);
    }
    CHECK(sirius && orion);
    auto noon=starChart(tokyo,day+3*3600);
    CHECK(noon.headline==L"DAY" && noon.sky && noon.sky->sunAltitude>30);
    CHECK(!noon.points.empty() && noon.points.front().name==L"Sun");
    for(auto& pt:noon.points)CHECK(pt.name==L"Sun" || pt.name==L"Moon");
    CHECK(!starChart({},day).sky);

    auto local=starChart(tokyo,day+15*3600);
    auto world=worldSky(tokyo,day+15*3600);
    bool matched=false;
    for(auto& s:world.bright)if(wstring(s.name)==L"Sirius"){
        for(auto& star:local.points)if(star.name==s.name){
            double a=s.point.x*180*deg,b=-s.point.y*90*deg;
            CHECK(std::abs(-std::cos(a)*std::cos(b)-std::sin(star.lat*deg))<.005);
            CHECK(std::abs(std::sin(a)*std::cos(b)-std::cos(star.lat*deg)*std::sin(star.lon*deg))<.005);
            matched=true;
        }
    }
    CHECK(matched);

    Config c;c.setAllReadings(false);
    c.enabled.set(CrewStations);c.enabled.set(StarChart);
    Model m;m.layout.grid=Grid{400,2,1};m.layout.focus=CrewStations;m.viewUtc=t;
    m.layout.sources=m.sample.extraViews={CrewStations,StarChart};
    m.instruments[CrewStations]=iss;m.instruments[StarChart]=night;
    m.arrange(c);
    CHECK(m.layout.panels.size()==2);
    return true;
}

// Astronomy and clock checks from testInstruments() in tests/instruments.inc
// plus AQI category and UTC/local time label checks. ephemeris() and clocks()
// live in ephemeris.cpp and use astronomy engine math only.
bool testClocksAndEphemerisPure(){
    Config c;c.place={L"Los Angeles",34.052,-118.243};
    Tick time=unixBase+1797433951;
    Config initial;
    CHECK(initial.place.name==L"Tokyo" && initial.fahrenheit && !initial.tones && initial.priority);
    CHECK(initial.mode==AllMode && !initial.fullMap && initial.skin==Skin::Default);
    CHECK(initial.mask==((1u<<Count)-1) && initial.launches && initial.graph && initial.meter && initial.nowPlaying);
    CHECK(wstring(modes[AllMode])==L"Default");
    CHECK(initial.enabled.count()==std::size(channels)-29);
    for(auto id:{Broadcast,Aprs,PollutionMap,Metar,HamPass,Antipode,Towers,Position,
                 Fires,Lightning,Radar,GpsWeek,Locator,Repeater,HF,Ocean,Plants,Radiation,Water,
                 Sidereal,TrainsSky,Cables,RadioWx,Stations,Rail,Parks,Road,RoadCameras,Economies})CHECK(!initial.on(id));
    for(auto id:{Spectrum,Latency,LocalAI,TopApps,Ups,BatteryLife,Roads,Chokepoints,AirEmergency,
                 Disasters,NaturalEvents,WorldNews,LocalNews,ConflictNews,CyberNews,GoogleNews})CHECK(initial.on(id));
    CHECK(!c.on(Radar)&&c.on(Moon)&&c.on(Health));

    Model model;auto& views=model.instruments;
    clocks(views,c,parseLaunchTime(L"2000-01-01T12:00:00Z"));CHECK(views[Julian].headline==L"2451545.00000");
    clocks(views,c,time);ephemeris(views,c.place,time);
    CHECK(views[Locator].headline==L"DM04vb" && views[GpsWeek].fields.back().value==L"18");
    CHECK(views[Moon].phase>78&&views[Moon].phase<90 && views[Moon].fields.size()==4);
    CHECK(views[Sun].phase>1&&views[Sun].phase<8);
    const auto& orbits=views.at(Planets);
    const wchar_t* names[]={L"Mercury",L"Venus",L"Earth",L"Mars",L"Jupiter",L"Saturn",L"Uranus",L"Neptune"};
    CHECK(orbits.kind==Instrument::Planetary && orbits.points.size()==std::size(names));
    CHECK(orbits.stamp==time && orbits.pick(time+32)==0);
    Series elsewhere;
    ephemeris(elsewhere,{L"Sydney",-33.87,151.21},time);
    for(size_t i=0;i<orbits.points.size();++i){
        const auto& point=orbits.points[i];
        CHECK(point.name==names[i] && orbits.pick(time+i*4)==i);
        CHECK(point.lon>=0 && point.lon<360 && std::abs(point.lat)<8);
        CHECK(point.lon==elsewhere.at(Planets).points.at(i).lon);
        CHECK(point.fields.size()==4 && point.fields[0].unit==L"km/s" && point.fields[3].unit==L"min");
        if(i)CHECK(std::stod(point.subtitle)>std::stod(orbits.points[i-1].subtitle));
    }
    const auto& earth=orbits.points[2];
    CHECK(earth.lon>84 && earth.lon<86 && std::abs(earth.lat)<.01);
    CHECK(std::abs(std::stod(earth.subtitle)-.984)<.002 && std::abs(std::stod(earth.fields[0].value)-30.26)<.1);
    CHECK(earth.fields[2].value==L"0.00°" && std::abs(std::stod(earth.fields[3].value)-8.18)<.05);
    Series tomorrow;
    ephemeris(tomorrow,c.place,time+86400);
    CHECK(tomorrow.at(Planets).points[2].lon>earth.lon+.9 && tomorrow.at(Planets).points[2].lon<earth.lon+1.1);
    CHECK(views[Meteors].deadline>time && views[Declination].headline.find(L"E")!=wstring::npos);
    CHECK(views[Daylight].phase< -22);

    OrbitCatalog catalog;
    CHECK(catalog.load("OBJECT_NAME,OBJECT_ID,EPOCH,MEAN_MOTION,ECCENTRICITY,INCLINATION,RA_OF_ASC_NODE,ARG_OF_PERICENTER,MEAN_ANOMALY,EPHEMERIS_TYPE,CLASSIFICATION_TYPE,NORAD_CAT_ID,ELEMENT_SET_NO,REV_AT_EPOCH,BSTAR,MEAN_MOTION_DOT,MEAN_MOTION_DDOT\n"
        "ISS (ZARYA),1998-067A,2026-12-16T05:23:27.484224,15.49891222,.0007036,51.6313,119.1403,134.0570,226.0999,0,U,25544,999,59997,.96173365E-4,.5017E-4,0\n")==1);
    PassData passes;catalog.passes(c.place,time,passes);
    CHECK(passes.series.at(HamPass).deadline>time && !passes.series.at(TotalSats).empty());

    Config utc;utc.useUtc=true;
    CHECK(views[Sun].fields[1].text(utc).back()==L'Z' && views[Sun].fields[1].text(c).back()!=L'Z');
    auto instant=parseLaunchTime(L"2026-01-01T00:15:00Z");
    CHECK(!c.useUtc && utc.timeLabel(instant,true)==L"01/01 00:15Z");
    auto local=localCalendarFromFileTimeSeconds(instant);
    auto display=c.displayTime(instant);
    CHECK(display.wYear==local.wYear && display.wMonth==local.wMonth && display.wDay==local.wDay &&
          display.wHour==local.wHour && display.wMinute==local.wMinute);
    CHECK(c.timeLabel(instant,true)==format(L"%02d/%02d %02d:%02d",local.wMonth,local.wDay,local.wHour,local.wMinute));
    CHECK(calendarFromFileTimeSeconds(instant).wHour==0 && calendarFromFileTimeSeconds(instant).wMinute==15);

    for(int index:{0,50,51,100,101,150,151,200,201,300,301}){
        Instrument air;air.aqi=index;air.warning=(index>=151);
        CHECK(air.warning==(index>=151));
        CHECK(wstring(air.airCategory())==(index<=50?L"GOOD":index<=100?L"MODERATE":index<=150?L"SENSITIVE GROUPS":
             index<=200?L"UNHEALTHY":index<=300?L"VERY UNHEALTHY":L"HAZARDOUS"));
    }
    return true;
}

// Ported from testLocks() in tests/test.cpp.
bool testLocksPure(){
    Config c;c.setAllReadings(false);
    c.graph=c.meter=true;
    c.mask=bit(Audio)|bit(Cpu)|bit(Rx)|bit(Weather)|bit(Ram)|bit(Marine)|bit(Aircraft);
    Sample s;
    for(auto id:{Audio,Cpu,Ram,Rx,Weather}){
        s[id].digits=L"50";s[id].percent=id!=Weather && id!=Rx;
    }
    for(auto id:{Antipode,Position,Locator,Connectivity,Vram,Julian,GpsWeek,Sidereal,DiskIO,Latency,GpuWatts,CpuWatts})
        c.enabled.set(id);
    CHECK(c.toggleLock(Weather,1,2) && c.toggleLock(Antipode,1,2) && c.toggleLock(Audio,1,2));
    CHECK(!c.toggleLock(Aircraft,1,2) && !c.toggleLock(Position,1,2));
    CHECK(!c.wideReading(Weather) && c.wideReading(Audio));
    auto path=tempPath(L"locks");
    c.alertsOnly=true;c.topography=c.waterways=false;
    CHECK(saveConfig(path,c));
    Config restored;CHECK(loadConfig(path,restored) && restored.locks==c.locks && restored.alertsOnly);
    CHECK(!restored.topography && !restored.waterways);
    c.alertsOnly=false;c.topography=c.waterways=true;
    CHECK(removeFile(path));
    for(int cols:{1,2,4}){
        Model m;auto& l=m.layout;l.grid=Grid{400,cols,1};l.rng.seed(7);
        for(auto& spec:channels)if(c.on(spec.id))m.instruments[spec.id].headline=L"TEST";
        for(Tick t=1000;t<200000;t+=1000){
            m.update(c,s,t,true,t%11000==0);
            if(t%5000==0)m.shuffleOnce(c);
            CHECK(l.shows(Weather) && l.shows(Antipode) && l.shows(Audio));
            CHECK(std::any_of(l.strips.begin(),l.strips.end(),[](auto& b){return b.meter==Audio;}));
            for(auto& panel:l.panels)CHECK(!c.wideReading(panel.focus));
            CHECK(!c.wideReading(l.focus));
        }
        l.reveal(Position,201000);
        m.update(c,s,201000);
        CHECK(l.shows(Position) && c.locks[Antipode]);
        m.update(c,s,233000);
        CHECK(l.shows(Audio) && l.shows(Antipode));
    }
    c.setReading(Audio,false);CHECK(!c.locks[Audio]);
    c.selectMode(TimeMode);CHECK(c.locks.none());
    c.setAllReadings(false);c.enabled.set(Antipode);c.enabled.set(Position);
    Model m;m.layout.grid=Grid{400,1,1};
    m.instruments[Antipode].headline=L"12437";
    m.instruments[Position].headline=L"+35.0";
    m.update(c,{},1000);
    Grid g=m.layout.grid;g.pack(m,c);
    CHECK(g.bodyRows()==0 && g.stripRows()==2 && g.contentBottom()==99);
    CHECK(m.layout.shows(Antipode) && m.layout.shows(Position));
    return true;
}

// Pure layout/grid-fit/anchor/uniqueness checks from testGrid() and
// testCompactLayout() in tests/test.cpp (no Surface rendering).
bool testGridAndCompactLayoutPure(){
    Config c;c.shuffle=true;c.setReading(Satellites,true);
    for(int columns=1;columns<=maxGrid;++columns)for(int corner=0;corner<4;++corner)for(bool flip:{false,true}){
        Model m;
        m.layout.grid=Grid{400,columns,1,corner};m.layout.flip=flip;
        m.layout.focus=SystemInfo;m.sample.info.rows.resize(6);
        m.sample.week.resize(7);
        for(auto id:{Cpu,Ram,Rx,Tx,Disk,Gpu,Processes,Audio,Idle,Weather})m.sample[id].digits=L"1";
        Config fallback=c;fallback.graph=fallback.meter=false;
        m.arrange(fallback);
        CHECK(columns==1 || int(m.layout.panels.size())==columns);
        for(int i=0;i<columns;++i){
            Panel p=columns==1?static_cast<const Panel&>(m.layout):m.layout.panels[i];
            p.side={Cpu};
            float gap=p.flip?p.sideLeft()-p.mainLeft()-188:p.mainLeft()-p.sideLeft()-p.sideWidth();
            CHECK(gap==13);
            int physicalX=(corner&1)?columns-i-1:i;
            CHECK(p.left()==(physicalX?6.5f:14.f));
            CHECK(p.right()==(physicalX+1<columns?313.5f:306.f));
            CHECK(320-313.5f+6.5f==gap);
        }
    }
    c.columns=c.rows=10;
    Screen screen{L"",{-1920,-100,0,960},96,true};
    auto fitted=fitGrid(screen,c);
    CHECK(fitted.cell==400 && fitted.columns==4 && fitted.rows==3);
    screen.dpi=144;
    fitted=fitGrid(screen,c);
    CHECK(fitted.cell==600 && fitted.columns==3 && fitted.rows==2);
    CHECK(c.columns==10 && c.rows==10);
    CHECK(fitGrid({L"",{0,0,4000,4000},96,true},c).capacity()==100);
    Sample s{};
    for(auto id:{Cpu,Ram,Rx,Tx,Disk,Gpu,Processes,Audio,Idle,Weather}){
        s[id].digits=s[id].sideValue=L"35";
        s[id].percent=id==Cpu || id==Ram || id==Disk || id==Gpu || id==Audio;
    }
    s.info.rows.resize(8);s.week.resize(7);
    s.song={L"A title that is long enough to move across the entire music strip",L"Artist",3,155,.4f};
    const Tick t0=defaultNowMs();
    for(int corner=0;corner<4;++corner){
        Config minimal;
        minimal.mask=bit(Cpu)|bit(Gpu)|bit(Audio)|bit(Idle);
        minimal.meter=minimal.graph=false;
        Model bare;
        auto& layout=bare.layout;
        layout.grid=Grid{400,5,2,corner};
        bare.update(minimal,s,t0);
        CHECK(layout.panels.size()==4);
        for(int i=1;i<4;++i){
            auto x=[&](int j){return layout.grid.origin(j).x*320.f/400+layout.panels[j].mainLeft();};
            CHECK(std::abs(x(i)-x(i-1))==201);
        }
        auto box=anchor({0,0,1200,900},layout.grid.width(),layout.grid.visibleHeight(),corner,20);
        CHECK((corner&2)?box.bottom==880:box.top==20);
        auto rect=anchor(screen.work,800,400,corner,20);
        CHECK(rect.left==((corner&1)?-820:-1900) && rect.top==((corner&2)?540:-80));
    }
    for(int corner=0;corner<4;++corner){
        for(auto dimensions:{Grid{240,2,1,corner},Grid{240,1,2,corner},Grid{240,3,2,corner},Grid{240,10,10,corner}}){
            Model m;
            auto& l=m.layout;
            l.grid=dimensions;
            m.strip.key=L"launch";
            l.rng.seed(42);
            for(int k=0;k<32;++k){
                m.update(c,s,1000+3000*k,true,k>0);
                std::set<Metric> unique;
                auto claim=[&](Metric id){return id==Count || (c.on(id) && unique.insert(id).second);};
                int launches=0,music=0;
                for(auto& p:l.panels){
                    CHECK(claim(p.focus) && claim(p.meter) && claim(p.graph));
                    CHECK(p.side.size()<=4);
                    for(auto id:p.side)CHECK(claim(id));
                    launches+=p.launch;music+=p.music;
                }
                for(const auto& bar:l.strips){
                    CHECK(claim(bar.graph) && claim(bar.meter));
                    launches+=bar.launch;music+=bar.music;
                }
                CHECK(launches==1 && music==1 && (l.shows(Aircraft)||l.shows(Satellites)||l.shows(Marine)));
                CHECK(l.panels.size()<=size_t(dimensions.capacity()));
                if(dimensions.capacity()>=6){
                    size_t large=0;
                    for(auto id:{SystemInfo,Weekly,Weather,Aircraft,Satellites,Marine})large+=l.shows(id);
                    CHECK(large>=(dimensions.capacity()==6?5u:6u) && unique.size()==9+large);
                    CHECK(l.shows(Aircraft) && l.shows(Satellites) && l.shows(Marine));
                }
            }
            if(dimensions.rows==1){
                m.strip={};
                auto quiet=s;quiet.song={};
                m.update(c,quiet,99000);
                CHECK(l.strips.size()==4);
            }
            Config sparse;sparse.setAllReadings(false);sparse.mask=bit(Cpu);
            m.strip={};
            Sample cpu{};cpu[Cpu]=s[Cpu];
            m.update(sparse,cpu,101000);
            CHECK(l.panels.size()==1 && l.panels[0].focus==Cpu && l.strips.empty());
            Grid packed=m.layout.grid;packed.pack(m,sparse);
            CHECK(packed.contentBottom()==184);
            sparse.mask=bit(Clock);
            m.update(sparse,{},102000);
            packed=m.layout.grid;packed.pack(m,sparse);
            CHECK(l.strips.size()==1 && l.strips.front().timeBar);
            CHECK(!packed.bodyRows() && packed.contentBottom()<=58);
            sparse.mask=0;
            m.update(sparse,{},103000);
            packed=m.layout.grid;packed.pack(m,sparse);
            CHECK(packed.contentBottom()==8);
        }
    }

    // Selected grid is a ceiling; body and strip spans meet with no gaps.
    for(int cols=1;cols<=maxGrid;++cols)for(int rows=1;rows<=maxGrid;++rows){
        if(cols*rows==1)continue;
        Config cfg;cfg.selectMode(TrafficMode);
        Model m;
        auto& layout=m.layout;
        layout.grid=Grid{321,cols,rows};
        for(int count:{1,cols*rows}){
            layout.panels.resize(count);
            layout.panels.front().focus=Marine;
            for(int bars=0;bars<=std::min(6,cols*layout.grid.lanes());++bars){
                layout.strips.resize(bars);
                for(bool shuffle:{false,true}){
                    layout.arrangeStacks(shuffle);
                    Grid g=layout.grid;
                    g.pack(m,cfg.active());
                    CHECK(g.bodyRows()==(count+cols-1)/cols);
                    CHECK(g.stripRows()==(bars+cols-1)/cols);
                    CHECK(g.visibleHeight()<=g.height());
                    int deepest=0;
                    for(int x=0;x<cols;x++){
                        vector<std::pair<int,int>> spans;
                        for(int y=0;y<g.bodyRows();++y)
                            spans.emplace_back(g.bodyTop(y,x),g.bodyTop(y,x)+176);
                        for(int i=0;i<g.stripRows(x);++i)
                            spans.emplace_back(g.laneTop(i,x),g.laneBottom(i,x));
                        std::sort(spans.begin(),spans.end());
                        CHECK(spans.front().first<=8);
                        for(size_t k=1;k<spans.size();++k)CHECK(spans[k-1].second==spans[k].first);
                        deepest=std::max(deepest,spans.back().second);
                    }
                    CHECK(deepest==g.contentBottom());
                }
            }
        }
    }
    return true;
}

// Stack movement and shuffle invariants from testStacks() without Surface.
bool testStacksPure(){
    Config c;c.shuffle=true;c.mask=bit(Cpu)|bit(Ram)|bit(Gpu)|bit(Audio)|bit(Adapter)|bit(Temperatures);
    c.graph=c.meter=false;
    Sample data;
    for(auto id:{Cpu,Ram,Gpu,Audio}){
        data[id].digits=L"40";data[id].value=40;data[id].percent=true;
        data[id].title=names[id];data[id].unit=L"%";
    }
    data[Ram].capacityGiB=32;
    data.cooling.temps={{L"GPU",88,Sensor::Celsius,85}};
    data.adapter={L"Wi-Fi",L"192.168.1.42",L"100 Mbps",L"203.0.113.27"};
    data.song={L"A long scrolling title for the movement check",L"Artist",1,200,.4f};
    for(bool automatic:{false,true})for(int size:{1,2}){
        Config opts=c;opts.shuffle=automatic;
        Model m;auto& l=m.layout;l.rng.seed(52);
        l.grid=Grid{400,size,size};m.strip.key=L"launch";
        m.update(opts,data,1000);m.update(opts,data,2000);
        l.held=true;
        for(int pass=0;pass<4;pass++){
            const auto order=l.order,stripOrder=l.stripOrder;
            const auto side=l.side,sources=l.sources;
            const bool flip=l.flip;
            const auto focus=l.focus;
            const Tick moveAt=l.moveAt,focusAt=l.focusAt;
            m.shuffleOnce(opts);
            CHECK(l.held && opts.shuffle==automatic && l.focus==focus && l.sources==sources);
            CHECK(l.moveAt==moveAt && l.focusAt==focusAt);
            if(size==1)CHECK(side!=l.side && l.flip!=flip);
            else CHECK(l.order!=order && l.stripOrder!=stripOrder);
            const auto placed=l.order,bars=l.stripOrder;
            const auto companions=l.side;
            const auto stacks=l.grid.stacks.before;
            m.update(opts,data,3000+pass*1000);
            CHECK(l.order==placed && l.stripOrder==bars && l.side==companions && l.grid.stacks.before==stacks);
        }
        if(!automatic){
            const auto placed=l.order,bars=l.stripOrder;
            bool flip=l.flip;
            l.held=false;
            for(Tick tick=7000;tick<45000;tick+=1000)m.update(opts,data,tick);
            CHECK(l.order==placed && l.stripOrder==bars && l.flip==flip);
        }
    }
    for(int corner=0;corner<4;++corner){
        Model m;auto& l=m.layout;l.rng.seed(57);
        l.grid=Grid{321,2,2,corner};m.strip.key=L"launch";
        m.update(c,data,1000);m.update(c,data,2000);
        CHECK(l.grid.stacks.strips==4 && l.panels.size()==4 && l.strips.size()==4);
        const auto order=l.order,stripOrder=l.stripOrder;
        auto starts=l.grid.stacks.before;
        CHECK(m.update(c,data,6000));
        CHECK(l.order==order && l.stripOrder==stripOrder && l.grid.stacks.before==starts);
        CHECK(std::count(l.reversed.begin(),l.reversed.end(),true)==1);
        CHECK(m.update(c,data,11000) && l.order!=order);
        CHECK(m.update(c,data,16000));
        int moved=0;
        for(int x=0;x<2;++x)for(int i=0;i<2;++i)moved+=l.grid.beforeLane(i,x)!=starts[x][i];
        CHECK(moved==1);
        const auto frozen=l.grid.stacks.before;
        const auto sides=l.reversed;
        l.held=true;m.update(c,data,90000);
        CHECK(l.grid.stacks.before==frozen && l.reversed==sides);
        l.held=false;
        int horizontal=0,vertical=0;
        for(Tick t=91000;t<=1891000;t+=1000){
            auto before=l.order;
            m.update(c,data,t);
            if(before==l.order)continue;
            vector<int> changed;
            for(int i=0;i<4;++i)if(l.order[i]!=before[i])changed.push_back(i);
            CHECK(changed.size()==2);
            if(changed[0]/2==changed[1]/2)++horizontal;
            else {CHECK(changed[0]%2==changed[1]%2);++vertical;}
        }
        CHECK(horizontal>vertical && vertical>0);
        c.shuffle=false;
        m.update(c,data,1892000);
        CHECK(!l.grid.stacks.strips && std::count(l.reversed.begin(),l.reversed.end(),true)==0);
        c.shuffle=true;
    }
    for(int cols=1;cols<=maxGrid;++cols)for(int rows=2;rows<=maxGrid;++rows){
        Layout l;l.rng.seed(23);l.grid=Grid{400,cols,rows};
        l.panels.resize(l.grid.capacity());
        l.strips.resize(std::min(cols*l.grid.lanes(),std::max(4,cols)));
        l.arrangeStacks(true);
        for(int n=0;n<30;++n){
            l.moveStrip();
            for(int x=0;x<cols;++x){
                int body=0,lane=0,y=8;
                while(body<rows || lane<l.grid.lanes()){
                    if(lane<l.grid.lanes() && l.grid.beforeLane(lane,x)==body){
                        CHECK(l.grid.laneTop(lane,x)==y);
                        y+=50;++lane;
                    }else{
                        CHECK(body<rows && l.grid.bodyTop(body,x)==y);
                        y+=176;++body;
                    }
                }
                CHECK(y==l.grid.contentBottom());
            }
        }
    }
    return true;
}

// Ported from testMapAlerts() in tests/test.cpp without MapWindow/FullMapView.
bool testMapAlertsPure(){
    const Tick utc=1800000000;
    Contact p;p.name=L"Skywarn net";
    CHECK(alertObject(Repeater,p,utc) && alertObject(Aprs,p,100));
    CHECK(responseSymbol(L'/',L'P') && !responseSymbol(L'\\',L'P'));
    p.name=L"Weather";p.subtitle=L"Emergency test";p.utc=utc;
    CHECK(!alertObject(Aprs,p,utc));
    p.subtitle=L"Flash flood";
    CHECK(alertObject(Aprs,p,utc) && !alertObject(Aprs,p,utc+900));
    p.subtitle=L"NO DISTRESS";CHECK(!alertObject(Aprs,p,utc));
    CHECK(!alertObject(Alerts,p,utc) && alertObject(Alerts,p,utc-1));
    CHECK(!alertObject(Quakes,p,utc));p.strength=4.5;
    CHECK(alertObject(Quakes,p,utc) && alertObject(Wildfires,p,utc));
    p.name=L"Fire train";CHECK(alertObject(Rail,p,utc));
    p.name=L"Bridge";CHECK(!alertObject(Road,p,utc));
    p.name=L"TC - Collision";CHECK(alertObject(Road,p,utc));
    p.name=L"GOES";p.subtitle=L"weather satellite";
    CHECK(!alertObject(Satellites,p,utc));p.subtitle=L"COSPAS SARSAT";
    CHECK(alertObject(Satellites,p,utc));

    Config c;
    c.fullMap=true;c.setAllReadings(false);c.hideStationary=false;c.governmentAircraftOnly=false;
    for(auto id:{Aircraft,Marine,Repeater,Quakes})c.setReading(id,true);
    Model m;m.viewUtc=utc;
    m.air.select(c.place);m.air.feed.ok=true;m.air.stamp=utc;
    m.air.feed.planes={{L"ROUTINE",1,90,46,1200,130,500},{L"ALERT",2,90,46,1200,130,500}};
    m.air.feed.planes.back().squawk=L"7700";
    m.marine.select(c.place,false);m.marine.feed.ok=true;m.marine.stamp=utc;
    m.marine.feed.include({55,L"MARINE RESCUE",3,180,0,0,0,0,0,true});
    m.marine.feed.include({56,L"FERRY",5,180,0,0,0,0,0,true});
    auto& radio=m.instruments[Repeater];radio.kind=Instrument::Map;
    Contact rpt;rpt.name=L"Repeater";rpt.miles=4;rpt.bearing=90;
    radio.points.push_back(rpt);rpt.name=L"ARES";radio.mapExtras.push_back(rpt);
    c.alertsOnly=true;m.prepareCards(c);
    CHECK(m.cardFlights().size()==1 && m.cardShips().size()==1);
    CHECK(m.card(Repeater).points.size()==1 && m.card(Repeater).points[0].name==L"ARES");
    m.air.feed.planes.back().squawk.clear();
    m.prepareCards(c);
    CHECK(m.cardFlights().empty());
    m.air.feed.planes.back().squawk=L"7700";
    c.alertsOnly=false;m.prepareCards(c);
    CHECK(m.cardFlights().size()==2 && m.card(Repeater).points[0].name==L"Repeater");
    return true;
}

// Config defaults, save/load round trips and legacy migrations from main()
// in tests/test.cpp. Uses temp files and UTF-8 stdio instead of _wfopen/Win32.
bool testConfigPersistenceAndMigration(){
    Config c;
    CHECK(c.launches && !c.spaceXOnly && c.launchRadius==500 && c.hideEmptyLaunches);
    for(int i=0;i<Count;i++)CHECK(c.on(Metric(i)));
    CHECK(!c.tones);
    c.launches=true;c.spaceXOnly=true;c.launchRadius=750;c.hideEmptyLaunches=false;
    CHECK(320*c.scale/100==400 && c.color==orange && c.place.name==L"Tokyo" && c.on(Weather));
    CHECK(c.place.region==L", JP" && c.fahrenheit);
    CHECK(distanceMiles(c.place.lat,c.place.lon,35.6895,139.6917)<.1);
    CHECK(c.switchSeconds==20);
    auto path=tempPath(L"config");

    {
        Config saved,restored;
        saved.place={L"Los Angeles",34.0522,-118.2437,L", California, US"};
        saved.windowDensity=40;
        saved.setReading(Satellites,false);
        CHECK(saveConfig(path,saved) && loadConfig(path,restored));
        CHECK(restored.place.name==L"Los Angeles" && restored.windowDensity==40 && !restored.on(Satellites));
        restored.selectMode(AllMode);
        CHECK(restored.place.name==L"Los Angeles" && restored.windowDensity==40 && restored.on(Satellites));
    }
    {
        CHECK(writeText(path,R"({"skin":"Quasar.json","monitor":"screen A","brightness":91,"fullMap":true,"mapHighlights":7})"));
        Config original,restored;
        CHECK(loadConfig(path,original));
        CHECK(original.screenSaver.skin==Skin::Quasar && original.screenSaver.color==original.skinPrimary());
        CHECK(original.screenSaver.scale==150 && original.scale==125);
        original.screenSaver.skin=Skin::Default;original.screenSaver.color=original.screenSaver.skinPrimary();
        CHECK(saveConfig(path,original) && loadConfig(path,restored));
        CHECK(restored.screenSaver.skin==Skin::Default && restored.skin==Skin::Quasar);
        CHECK(original.screenSaver.fullMap && original.screenSaver.brightness==91 && original.screenSaver.monitor==L"screen A");
        auto& saver=original.screenSaver;
        saver.skin=Skin::Polar;saver.color=RGB(7,8,9);saver.monitor=L"screen B";saver.brightness=67;
        saver.shuffle=true;saver.animate=false;saver.fullMap=false;saver.mapHighlights=4;saver.switchSeconds=45;saver.scale=100;
        CHECK(saveConfig(path,original) && loadConfig(path,restored));
        auto view=restored.saverView();
        CHECK(view.skin==Skin::Polar && view.color==RGB(7,8,9) && view.monitor==L"screen B" && view.brightness==67);
        CHECK(view.shuffle && !view.animate && !view.fullMap && view.mapHighlights==4 && view.switchSeconds==45 && view.scale==100);
        CHECK(restored.skin==Skin::Quasar && restored.fullMap && restored.mapHighlights==7 && restored.monitor==L"screen A");
        CHECK(view.place.name==restored.place.name && view.mask==restored.mask && view.enabled==restored.enabled);
    }
    for(auto value:{24*60,48*60,72*60}){
        Config age,restored;age.windowMinutes=value;
        CHECK(saveConfig(path,age) && loadConfig(path,restored));
        CHECK(restored.windowMinutes==value && restored.reportAge()==60ull*value);
    }
    {
        constexpr Mode legacy[]{AllMode,SystemMode,SpaceMode,AllMode,EnvironmentMode,TrafficMode,
            TrafficMode,RadioMode,TrafficMode,EnvironmentMode,SpaceMode,NetworkMode,HardwareMode,AllMode,TimeMode};
        for(unsigned i=0;i<std::size(legacy);++i){
            char buf[96];
            std::snprintf(buf,sizeof(buf),R"({"operationMode":%u,"instruments":{"UTC clock":false}})",i);
            CHECK(writeText(path,buf));
            Config before;
            CHECK(loadConfig(path,before) && before.windowed && before.mode==legacy[i] && !before.on(Zulu) && !before.useUtc);
        }
        Config selection,restored;
        CHECK(writeText(path,R"({"mask":0,"explicitReadings":true,"instruments":{"Cruise ships":true},"lockedReadings":{"Cruise ships":true}})"));
        CHECK(loadConfig(path,restored) && restored.on(Marine) && restored.locks[Marine] && !restored.on(Parks));
        restored.setReading(Marine,false);CHECK(saveConfig(path,restored) && loadConfig(path,restored) && !restored.on(Marine));

        for(int id:{3,13}){
            char head[128];
            std::snprintf(head,sizeof(head),R"({"operationMode":%d,"windowed":false,"windowGroups":%d,)",id,2048+(id==3?512:256));
            CHECK(writeText(path,std::string(head)+R"("explicitReadings":true,"instruments":{"Passenger trains":true,"Airport weather":false,"Reservoirs":true,"Quake count":false},"lockedReadings":{"Passenger trains":true,"Reservoirs":true}})"));
            Config migrated;
            CHECK(loadConfig(path,migrated) && migrated.mode==AllMode && !migrated.windowed);
            CHECK(migrated.on(Rail) && !migrated.on(Metar) && migrated.on(Water) && !migrated.on(TotalQuakes));
            CHECK(migrated.locks[Rail] && migrated.locks[Water] && (migrated.windowGroups&(1u<<InfrastructureMode)));
            CHECK(migrated.windowGroups&(1u<<(id==3?TrafficMode:NetworkMode)));
            CHECK(saveConfig(path,migrated) && loadConfig(path,restored) && !restored.windowed);
            CHECK(restored.windowGroups==migrated.windowGroups && restored.locks==migrated.locks);
        }
        {
            std::string body;
            {
                char head[160];
                std::snprintf(head,sizeof(head),R"({"operationMode":13,"readingCount":%d,"readings":0,"explicitReadings":true,)",int(Count));
                body+=head;
                body+=R"("graph":false,"meter":false,"launches":false,"nowPlaying":false,"instruments":{)";
            }
            bool comma=false;
            for(auto& ch:channels)if(ch.id<PcPower){
                bool on=ch.id==TotalPlanes || ch.id==TotalSats || ch.id==TotalQuakes ||
                        ch.id==Cables || ch.id==Water || ch.id==PowerGrid || ch.id==Renewables || ch.id==Outages;
                if(comma)body+=",";
                body+="\""+json::utf8(ch.name)+"\":"+(on?"true":"false");
                comma=true;
            }
            body+="}}";
            CHECK(writeText(path,body));
            CHECK(loadConfig(path,restored) && restored.mode==AllMode);
            CHECK(!restored.on(Outages) && !restored.on(PowerGrid) && !restored.on(Renewables) && restored.on(Cables));
        }
        selection.selectMode(InfrastructureMode);
        CHECK(saveConfig(path,selection) && loadConfig(path,restored));
        CHECK(restored.mode==InfrastructureMode && restored.on(PcPower) && restored.on(EnergyUse));
        // A concurrent reader with an open handle must not block atomic save.
        {
            const auto nativePath=json::utf8(path);
            FILE* reader=std::fopen(nativePath.c_str(),"rb");
            CHECK(reader!=nullptr);
            selection.setAllReadings(false);
            CHECK(saveConfig(path,selection));
            CHECK(std::fclose(reader)==0);
        }
        for(int i=0;i<ModeCount;++i){
            selection.mode=Mode(i);
            CHECK(saveConfig(path,selection) && loadConfig(path,restored));
            CHECK(restored.mode==i && !restored.anyReading() && !restored.publicIp);
        }
        selection.enabled.set(Moon);
        CHECK(saveConfig(path,selection) && loadConfig(path,restored));
        CHECK(restored.mask==0 && restored.enabled==selection.enabled);
        selection.setAllReadings(true);
        CHECK(saveConfig(path,selection) && loadConfig(path,restored));
        CHECK(restored.enabled==selection.enabled && restored.mask==selection.mask && restored.publicIp);
        Config first;first.selectMode(TrafficMode);
        first.enabled.set(Moon);first.mask&=~bit(Marine);first.mask|=bit(Clock);
        first.selectMode(SpaceMode);first.mask|=bit(Cpu);
        CHECK(saveConfig(path,first) && loadConfig(path,restored));
        CHECK(restored.mode==SpaceMode && restored.on(Cpu) && restored.on(Dsn));
        restored.selectMode(TrafficMode);
        CHECK(!restored.on(Moon) && restored.on(Aircraft) && restored.on(Marine) && !restored.timeEnabled());
        CHECK(restored.on(FlightRestrictions) && restored.on(Marine));
        restored.setReading(Marine,false);
        CHECK(saveConfig(path,restored) && loadConfig(path,restored));
        CHECK(restored.on(FlightRestrictions) && !restored.on(Marine));
        restored.setAllReadings(false);
        CHECK(saveConfig(path,restored) && loadConfig(path,restored));
        CHECK(!restored.on(FlightRestrictions) && !restored.on(Marine));
        restored.selectMode(AllMode);
        CHECK(restored.enabled==defaultChannels() && restored.mask==defaults && !restored.publicIp);
        CHECK(!restored.on(Fires) && restored.on(Wildfires));
        restored.setReading(Fires,true);
        CHECK(saveConfig(path,restored) && loadConfig(path,restored) && restored.on(Fires));
        restored.selectMode(SpaceMode);
        CHECK(!restored.on(Cpu) && !restored.on(Marine) && restored.launches);
        for(int i=0;i<ModeCount;i++){
            Config def;def.selectMode(Mode(i));
            restored.selectMode(Mode(i));
            restored.setAllReadings(false);
            restored.selectMode(Mode(i));
            CHECK(restored.enabled==def.enabled && restored.mask==def.mask && restored.publicIp==def.publicIp);
            CHECK(restored.launches==def.launches && restored.nowPlaying==def.nowPlaying);
        }
        CHECK(writeText(path,R"({"operationMode":6,"readingCount":22,"readings":1,"modeReadings":{"2":{"CPU":true}}})"));
        restored.fullMap=true;restored.mapHighlights=14;
        CHECK(loadConfig(path,restored) && restored.mode==TrafficMode && restored.on(Cpu));
        CHECK(!restored.fullMap && restored.mapHighlights==8);
        restored.selectMode(SpaceMode);
        CHECK(!restored.on(Cpu) && restored.on(Satellites) && restored.launches);
    }
    {
        Config custom,restored;
        custom.launches=false;custom.nowPlaying=false;custom.mask=bit(Battery)|bit(Cpu);
        custom.fahrenheit=true;
        custom.publicIp=false;
        custom.enabled.flip(Moon);custom.enabled.set(Latency);custom.mode=SpaceMode;custom.useUtc=true;custom.fullMap=true;
        custom.radioModes=6;custom.radioBands=2;custom.priority=false;custom.tones=true;
        custom.governmentAircraftOnly=true;custom.mapHighlights=24;
        CHECK(saveConfig(path,custom) && loadConfig(path,restored));
        CHECK(restored.enabled==custom.enabled && restored.mode==SpaceMode && restored.useUtc && restored.fullMap && !restored.priority && restored.tones);
        CHECK(restored.radioModes==6 && restored.radioBands==2);
        CHECK(restored.governmentAircraftOnly && restored.mapHighlights==24);
        CHECK(restored.fahrenheit && !restored.publicIp && !restored.on(Adapter));
        custom.fahrenheit=false;
        CHECK(!restored.launches && !restored.nowPlaying && restored.mask==custom.mask);
        custom.mask=defaults & ~bit(Fans);
        CHECK(saveConfig(path,custom) && loadConfig(path,restored) && restored.mask==custom.mask);
        CHECK(!restored.fahrenheit);
        custom.mask=defaults & ~bit(SystemInfo);
        CHECK(saveConfig(path,custom) && loadConfig(path,restored) && !restored.on(SystemInfo));
        custom.mask=defaults & ~bit(Weekly);
        CHECK(saveConfig(path,custom) && loadConfig(path,restored) && restored.mask==custom.mask);
        custom.mask=defaults & ~(bit(Satellites)|bit(LocalDate)|bit(Marine));
        custom.marineMap=false;custom.hideStationary=true;
        custom.place={L"Paris",48.85,2.35};custom.hideStarlink=true;custom.hideNorad=true;
        custom.aircraftMap=false;
        CHECK(saveConfig(path,custom) && loadConfig(path,restored) && restored.mask==custom.mask);
        CHECK(restored.place.name==L"Paris" && restored.hideStarlink && restored.hideNorad);
        CHECK(!restored.aircraftMap && restored.satelliteMap);
        CHECK(!restored.on(Marine) && !restored.marineMap && restored.hideStationary);
        custom.aircraftMap=true;custom.satelliteMap=false;
        custom.mask=defaults & ~bit(Aircraft);
        custom.place={L"Berlin",52.52,13.405,L", DE"};
        CHECK(saveConfig(path,custom) && loadConfig(path,restored) && !restored.on(Aircraft));
        CHECK(restored.aircraftMap && !restored.satelliteMap);
        CHECK(restored.place.name==L"Berlin" && restored.place.region==L", DE" &&
              restored.place.lon==13.405);
        CHECK(writeText(path,R"({"readings":8127})"));
        CHECK(loadConfig(path,restored) && restored.mask==((defaults | bit(Satellites)) & ~bit(Battery)));
        CHECK(writeText(path,R"({"readings":1})"));
        CHECK(loadConfig(path,restored) && !restored.wantsWeather());
    }
    CHECK(c.skin==Skin::Default && c.language==Language::English);
    {
        Config prefs,saved;
        CHECK(writeText(path,R"({"skin":"Tektronix.json","primaryBGR":123456,"useSkinPrimary":false})"));
        CHECK(loadConfig(path,saved) && saved.skin==Skin::Techtronic && saved.color==123456);
        CHECK(saved.selectedSkin().key==L"Techtronic.json");
        CHECK(writeText(path,R"({"skin":"Scope.json","primaryBGR":238941,"useSkinPrimary":false})"));
        CHECK(loadConfig(path,saved) && saved.skin==Skin::Jet && saved.color==238941);
        CHECK(saved.selectedSkin().key==L"Jet.json");
        Skin legacy;
        CHECK(parseSkin(R"({"version":1,"name":"Retro","style":"scope"})",legacy) && legacy.scope);
        for(auto idx:{Skin::Polar,Skin::Techtronic,Skin::FrutigerAero,Skin::Amp,Skin::Jet,Skin::Quasar}){
            prefs.skin=idx;prefs.color=prefs.skinPrimary();
            CHECK(saveConfig(path,prefs) && loadConfig(path,saved));
            CHECK(saved.skin==idx && saved.color==prefs.color);
        }
        prefs.skin=Skin::Evangelion;
        for(auto color:{prefs.skinPrimary(),orange,RGB(36,129,215)}){
            prefs.color=color;
            CHECK(saveConfig(path,prefs) && loadConfig(path,saved));
            CHECK(saved.skin==prefs.skin && saved.color==color);
        }
        for(bool legacy:{true,false}){
            char buf[160];
            std::snprintf(buf,sizeof(buf),R"({"skin":"evangelion","primaryBGR":%lu%s})",
                static_cast<unsigned long>(legacy?orange:RGB(45,123,65)),
                legacy?"":R"(,"useSkinPrimary":true)");
            CHECK(writeText(path,buf));
            CHECK(loadConfig(path,saved) && saved.color==prefs.skinPrimary());
        }
    }
    CHECK(languageFromCode(L"unsupported")==Language::English);
    for(auto& locale:locales){
        Config prefs;
        prefs.language=languageFromCode(locale.code);
        CHECK(wstring(prefs.locale().code)==locale.code);
        for(auto skin:{Skin::Default,Skin::Evangelion}){
            prefs.skin=skin;
            Config saved;
            CHECK(saveConfig(path,prefs) && loadConfig(path,saved));
            CHECK(saved.skin==prefs.skin && saved.language==prefs.language);
            Sample data{};
            traffic(data[Rx],1234,true);
            data[Weather].title=L"WEATHER";data[Weather].detail=L"CLOUDY";data[Weather].digits=L"10";
            Model display;
            display.update(saved,data,1000);
            CHECK(display.sample[Rx].title==saved.tr(L"RECEIVE") && display.sample[Rx].digits==L"1.23");
            CHECK(display.sample[Weather].detail==saved.tr(L"CLOUDY"));
            if(saved.language!=Language::English){
                CHECK(display.sample[Rx].title!=L"RECEIVE" && wstring(saved.tr(L"Settings"))!=L"Settings");
                CHECK(wstring(saved.tr(L"CAUTION"))!=L"CAUTION");
            }
        }
    }
    CHECK(removeFile(path));
    return true;
}

// Ported from testRename()'s preference half in tests/test.cpp: legacy
// EvangelionHUD migration, copy-only-when-missing app data, and first-save
// creation of missing parent directories (e.g. XDG config home).
bool testPreferencesMigrationPure(){
    static unsigned counter=0;
    const auto root=std::filesystem::temp_directory_path()/
        ("norad-core-test-prefs-"+std::to_string(processSeed())+"-"+std::to_string(counter++));
    std::error_code ec;
    std::filesystem::remove_all(root,ec);
    CHECK(std::filesystem::create_directories(root,ec));
    const auto oldBase=(root/L"EvangelionHUD").wstring();
    const auto newBase=(root/L"norad-at-home").wstring();
    const auto oldFile=oldBase+L".json",newFile=newBase+L".json";
    Config original,imported;
    original.selectMode(InfrastructureMode);original.columns=4;
    CHECK(saveConfig(oldFile,original));
    CHECK(saveConfig(oldBase+L".energy.json",original));
    CHECK(restorePreferences(newFile,newFile,imported)==newFile);
    CHECK(imported.mode==InfrastructureMode && imported.columns==4);
    CHECK(loadConfig(newBase+L".energy.json",imported) && imported.columns==4);
    // A newer profile is never overwritten by legacy files.
    imported.columns=5;
    CHECK(saveConfig(newFile,imported));
    Config newer;
    CHECK(restorePreferences(newFile,L"",newer)==newFile && newer.columns==5);
    CHECK(loadConfig(oldFile,newer) && newer.columns==4);
    // While the new file is missing, an existing legacy file stays untouched.
    CHECK(std::filesystem::remove(std::filesystem::path(newFile),ec));
    Config migrated;
    CHECK(restorePreferences(newFile,L"",migrated)==newFile);
    CHECK(migrated.mode==InfrastructureMode && migrated.columns==4);
    CHECK(loadConfig(oldFile,migrated) && migrated.columns==4);
    // Saving creates missing parent directories (XDG config home on first run).
    const auto nested=(root/L"nested"/L"deeper"/L"norad-at-home.json").wstring();
    Config nestedOut,nestedIn;
    nestedOut.columns=3;nestedOut.corner=2;
    CHECK(saveConfig(nested,nestedOut) && loadConfig(nested,nestedIn));
    CHECK(nestedIn.columns==3 && nestedIn.corner==2);
    std::filesystem::remove_all(root,ec);
    return true;
}

// M4a: platform-neutral path provider, weather/place parsing, caches and
// HttpClient-backed transport. No network access is needed.
class FakeHttpClient final : public HttpClient {
public:
    std::vector<HttpRequest> requests;
    std::vector<HttpResponse> replies;
    size_t next = 0;
    HttpResponse fetch(const HttpRequest& request) override {
        requests.push_back(request);
        if (next >= replies.size()) return {};
        return replies[next++];
    }
};

class TempPaths final : public Paths {
public:
    explicit TempPaths(std::wstring root) : root_(std::move(root)) {}
    std::wstring configDir() const override { return root_ + L"/config"; }
    std::wstring dataDir() const override { return root_ + L"/data"; }
    std::wstring cacheDir() const override { return root_ + L"/cache"; }
private:
    std::wstring root_;
};

bool testM4aParsingCacheAndPaths(){
    CHECK(parseAddress("203.0.113.42\r\n", false) == L"203.0.113.42");
    CHECK(parseAddress("2001:db8::a", true) == L"2001:db8::a");
    CHECK(parseAddress("2001:DB8::A", true) == L"2001:db8::a");
    CHECK(parseAddress("2001:db8::1", false).empty());
    CHECK(parseAddress("123.1.1.256", false).empty());
    CHECK(parseAddress("<html>", true).empty());
    CHECK(parseAddress(std::string("1.1.1.1\0x", 9), false).empty());
    CHECK(reportUrl(L"https://example.com/a"));
    CHECK(!reportUrl(L"http://example.com/a"));
    CHECK(!reportUrl(L"https://example.local/a"));
    CHECK(streetVersion(R"({"tiles":["https://tiles.openfreemap.org/planet/20261201/{z}/{x}/{y}.pbf"]})") ==
          L"/planet/20261201/");
    CHECK(streetVersion(R"({"tiles":["https://evil.example/planet/x/{z}"]})").empty());

    const std::string weatherBody = R"({
        "current":{"temperature_2m":18.5,"weather_code":2},
        "daily":{
            "time":["2026-12-28","2026-12-29"],
            "temperature_2m_min":[9.2,10.1],
            "temperature_2m_max":[19.1,20.3],
            "precipitation_probability_max":[10,35],
            "weather_code":[2,61]
        }
    })";
    auto forecastReport = parseWeather(weatherBody);
    CHECK(forecastReport.error.empty() && forecastReport.weather.fetched != 0);
    CHECK(std::abs(forecastReport.weather.temp - 18.5) < 0.001);
    CHECK(forecastReport.weather.sky == L"CLOUDY" && forecastReport.weather.currentCode == 2);
    CHECK(forecastReport.weather.rain == 10 && forecastReport.weather.days.size() == 2);
    CHECK(forecastReport.weather.days[1].date.wYear == 2026 && forecastReport.weather.days[1].rain == 35);
    CHECK(parseWeather("{}").error == L"Forecast unavailable");
    CHECK(parseWeather("not json").weather.fetched == 0);

    const std::string citiesBody = R"({"results":[
        {"name":"São Paulo","latitude":-23.55,"longitude":-46.63,"admin1":"São Paulo","country_code":"BR","feature_code":"PPL"},
        {"name":"Pico","latitude":1,"longitude":2,"feature_code":"PK"},
        {"name":"Mariposa","latitude":37.48,"longitude":-119.97,"admin1":"California","country_code":"US","feature_code":"PPLA3"}
    ]})";
    auto reply = search::decodeCities(citiesBody, L"São Paulo, Brazil");
    CHECK(!reply.failed && reply.results.size() == 2);
    CHECK(reply.results[0].place.name == L"São Paulo" && reply.results[0].rank == 0);
    CHECK(reply.results[0].place.region == L", BR");
    auto places = parsePlaces(citiesBody);
    CHECK(places.matches.size() == 3 && places.error.empty());
    CHECK(parsePlaces("{}").error == L"No match. Try a city and country code.");
    CHECK(search::fold(L"S\u00c3O-PAULO") == search::fold(L"sao paulo"));

    const auto root = std::filesystem::temp_directory_path() /
        ("norad-core-m4a-" + std::to_string(processSeed()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root, ec);
    TempPaths provider(root.wstring());
    setPaths(&provider);
    CHECK(settingsPath(true) == root.wstring() + L"/config/norad-at-home.json");
    CHECK(paths()->dataDir() == root.wstring() + L"/data");
    Config config;
    config.columns = 4;
    CHECK(saveConfig(settingsPath(true), config));
    Config loaded;
    CHECK(loadConfig(settingsPath(true), loaded) && loaded.columns == 4);
    setPaths(nullptr);

    Place place{L"Tokyo", 35.6895, 139.6917, L", JP"};
    WeatherCache cache;
    const Tick now = 1000000;
    cache.accept(parseWeather(weatherBody).weather, now);
    CHECK(cache.data.fetched == now && cache.attempted == now);
    const auto cachePath = (root / "weather.json").wstring();
    CHECK(cache.save(cachePath, place));
    WeatherCache restored;
    CHECK(restored.load(cachePath, place, now + 30) && restored.data.fetched == now);
    CHECK(restored.data.days.size() == 2);
    WeatherCache wrongPlace;
    CHECK(!wrongPlace.load(cachePath, Place{L"Osaka", 34.7, 135.5}, now + 30));
    CHECK(!restored.load(cachePath, place, now + 24 * WeatherCache::hour + 1));

    Config display;
    display.fahrenheit = false;
    display.place = place;
    Sample sample{};
    applyWeather(sample, restored.data, display, now + 120);
    CHECK(sample[Weather].digits == L"19" && sample[Weather].unit == L"°C");
    CHECK(sample.week.size() == 2 && !sample.cachedWeek && sample.weatherCode == 2);
    applyWeather(sample, restored.data, display, now + WeatherCache::hour + 10);
    CHECK(sample[Weather].detail == L"OLD 60m" && sample.cachedWeek);

    auto energyPath = (root / "energy.json").wstring();
    {
        EnergyMeter meter;
        meter.load(energyPath);
        meter.date = 20261228;
        meter.wh[1].day = 1.25;
        meter.wh[1].month = 12.5;
        meter.dirty = true;
        meter.save();
    }
    {
        EnergyMeter meter;
        meter.load(energyPath);
        CHECK(meter.date == 20261228 && std::abs(meter.wh[1].day - 1.25) < 0.001);
    }
    std::filesystem::remove_all(root, ec);
    return true;
}

const std::string& weatherBodyForTest(){
    static const std::string body = R"({"current":{"temperature_2m":18.5,"weather_code":2},
        "daily":{"time":["2026-12-28"],"temperature_2m_min":[9.2],"temperature_2m_max":[19.1],
        "precipitation_probability_max":[10],"weather_code":[2]}})";
    return body;
}
const std::string& citiesBodyForTest(){
    static const std::string body = R"({"results":[{"name":"Tokyo","latitude":35.6895,
        "longitude":139.6917,"admin1":"Tokyo","country_code":"JP","feature_code":"PPL"}]})";
    return body;
}
bool testM4aHttpTransport(){
    FakeHttpClient fake;
    setHttpClient(&fake);
    fake.replies.push_back({200, "feed", {}, {}, 0});
    CHECK(downloadFeed(L"news.google.com", L"/rss/search?q=x") == "feed");
    CHECK(fake.requests.size() == 1);
    CHECK(fake.requests[0].url == L"https://news.google.com/rss/search?q=x");
    CHECK(fake.requests[0].timeoutMs == 2200);
    CHECK(fake.requests[0].maxBytes == 1024 * 1024);
    CHECK(!fake.requests[0].followRedirects);
    CHECK(fake.requests[0].userAgent.rfind(L"norad-at-home/", 0) == 0);

    fake.replies.push_back({200, "rss", {}, {}, 0});
    CHECK(downloadFeed(L"example.com", L"/feed/") == "rss");
    CHECK(fake.requests.back().maxBytes == 768 * 1024);
    CHECK(fake.requests.back().timeoutMs == 2200);
    fake.replies.push_back({200, "alerts", {}, {}, 0});
    CHECK(downloadFeed(L"api.weather.gov", L"/alerts/active") == "alerts");
    CHECK(fake.requests.back().maxBytes == 16 * 1024 * 1024);
    CHECK(fake.requests.back().timeoutMs == 10000);

    fake.replies.push_back({200, "orbits", {}, {}, 0});
    CHECK(fetchOrbits() == "orbits");
    CHECK(fake.requests.back().url == L"https://celestrak.org/NORAD/elements/gp.php?GROUP=active&FORMAT=csv");
    CHECK(fake.requests.back().maxBytes == 8 * 1024 * 1024);
    CHECK(fake.requests.back().timeoutMs == 6000);

    unsigned retry = 0;
    fake.replies.push_back({200, "lookup", {}, {}, 0});
    CHECK(downloadLookup(L"example.com", L"/lookup", retry) == "lookup");
    CHECK(fake.requests.back().maxBytes == 1024 * 1024);
    CHECK(fake.requests.back().timeoutMs == 10000);

    fake.replies.push_back({200, citiesBodyForTest(), {}, {}, 0});
    auto places = searchPlaces(L"Mariposa, CA");
    CHECK(places.matches.size() == 1 && places.matches[0].name == L"Tokyo");
    CHECK(fake.requests.back().url.rfind(L"https://geocoding-api.open-meteo.com/v1/search?", 0) == 0);
    CHECK(fake.requests.back().url.find(L"Mariposa%2C%20CA") != wstring::npos);
    CHECK(fake.requests.back().maxBytes == 262144);

    fake.replies.push_back({200, citiesBodyForTest(), {}, {}, 0});
    auto cities = search::cities(L"Tokyo", Language::English);
    CHECK(cities.results.size() == 1 && cities.results[0].place.name == L"Tokyo");
    CHECK(fake.requests.back().timeoutMs == 2200);

    fake.replies.push_back({200, weatherBodyForTest(), {}, {}, 0});
    auto weather = forecast(Place{L"Tokyo", 35.6895, 139.6917});
    CHECK(weather.error.empty() && weather.weather.days.size() == 1);
    CHECK(fake.requests.back().url.rfind(L"https://api.open-meteo.com/v1/forecast?latitude=35.6895&longitude=139.6917", 0) == 0);

    // Provider backoff: 429 with Retry-After blocks the next call for that host.
    unsigned delay = 0;
    fake.replies.push_back({429, {}, {}, {}, 120});
    CHECK(downloadLookup(L"retry.example", L"/a", delay).empty());
    CHECK(delay == 300);
    const size_t sent = fake.requests.size();
    CHECK(downloadLookup(L"retry.example", L"/b", delay).empty());
    CHECK(fake.requests.size() == sent && delay > 0 && delay <= 300);

    // A 200 response above maxBytes is rejected.
    fake.replies.push_back({200, std::string(64, 'x'), {}, {}, 0});
    unsigned tileRetry = 0;
    CHECK(terrainData(1, 2, 3, tileRetry).size() == 64);
    fake.replies.push_back({200, std::string(513 * 1024, 'x'), {}, {}, 0});
    CHECK(terrainData(1, 2, 3, tileRetry).empty());
    CHECK(fake.requests.back().maxBytes == 512 * 1024);
    CHECK(fake.requests.back().timeoutMs == 2200);

    fake.replies.push_back({200, "{\"ac\":[]}", {}, {}, 0});
    Place center{L"Tokyo", 35.6895, 139.6917};
    auto planes = fetchMapAircraft(center, true, 0);
    CHECK(planes.ok && planes.planes.empty());
    CHECK(fake.requests.back().url.rfind(L"https://api.adsb.lol/v2/point/35.6895/139.6917/", 0) == 0);
    CHECK(fake.requests.back().maxBytes == 1024 * 1024);
    CHECK(fake.requests.back().timeoutMs == 6000);

    fake.replies.push_back({200, "{\"results\":[]}", {}, {}, 0});
    auto launches = fetchLaunches(true);
    CHECK(launches.items.empty());
    CHECK(fake.requests.back().url.rfind(L"https://lldev.thespacedevs.com/2.3.0/launches/upcoming/", 0) == 0);
    CHECK(fake.requests.back().timeoutMs == 45000);
    CHECK(fake.requests.back().maxBytes == 3 * 1024 * 1024);

    setHttpClient(nullptr);
    return true;
}

bool testM4PlatformFeedsAndProviders(){
    // Bundled resources and portable parsers/decoders used by the neutral feeds.
    const auto world=resourceData(3);
    CHECK(world.size()>4 && world.compare(0,4,"HUD1")==0);
    CHECK(resourceData(999).empty());
    const auto airports=tile('a');
    CHECK(!airports.empty() && airports.find('\t')!=std::string::npos);

    auto xml=parseXml("<rss><channel><item><title>A &amp; B &#x2605;</title></item></channel></rss>");
    CHECK(xml && xml->name==L"rss" && xml->children.size()==1);
    CHECK(xml && xml->children[0]->name==L"channel" &&
          xml->children[0]->children[0]->name==L"item" &&
          xml->children[0]->children[0]->children[0]->text==L"A & B \u2605");

    static const char png64[] =
        "iVBORw0KGgoAAAANSUhEUgAAAQAAAAEACAYAAABccqhmAAACYUlEQVR42u3UIQEAAAjAMDQaTf+WUIAGTKzAxSOrB/gpRAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAMAARAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAMAARAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAMAAhAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAAAMADAAwAMAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwAAAAwAMADAAwADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAAADAAwAMADAAIDLAtA8EnZ7enSuAAAAAElFTkSuQmCC";
    auto b64=[](char ch)->int{
        if(ch>='A'&&ch<='Z')return ch-'A';
        if(ch>='a'&&ch<='z')return ch-'a'+26;
        if(ch>='0'&&ch<='9')return ch-'0'+52;
        return ch=='/'?63:ch=='+'?62:-1;
    };
    std::string png;
    int acc=0,bits=0;
    for(const char* p=png64;*p && *p!='=';++p){
        int v=b64(*p);
        if(v<0)continue;
        acc=(acc<<6)|v;bits+=6;
        if(bits>=8){bits-=8;png.push_back(char((acc>>bits)&0xff));}
    }
    auto rgba=decodePngRgba(png,256,256);
    CHECK(rgba.size()==256u*256u && rgba[0]==0xFF1E140Au);

    const Tick now=utcSeconds();
    FakeHttpClient fake;
    setHttpClient(&fake);
    {
        Config newsConfig;
        newsConfig.setAllReadings(false);
        newsConfig.setReading(GoogleNews,true);
        newsConfig.place=Place{L"Tokyo",35.6895,139.6917,L", JP"};
        newsConfig.language=Language::English;
        newsConfig.sparseNews=false;
        auto day=calendarFromFileTimeSeconds(now);
        static const wchar_t* months[]={L"Jan",L"Feb",L"Mar",L"Apr",L"May",L"Jun",
                                        L"Jul",L"Aug",L"Sep",L"Oct",L"Nov",L"Dec"};
        auto rss=std::string("<rss version=\"2.0\"><channel><title>Test</title><item>")
            +"<title>Tokyo storm warning issued - Example News</title>"
            +"<link>https://news.google.com/rss/articles/CBMi123</link>"
            +"<pubDate>Mon, "+json::utf8(format(L"%02d %ls %04d %02d:%02d:%02d GMT",
                day.wDay,months[std::clamp(int(day.wMonth),1,12)-1],day.wYear,
                day.wHour,day.wMinute,day.wSecond))+"</pubDate>"
            +"<source url=\"https://example.com\">Example News</source>"
            +"<description>Warning in Tokyo.</description></item></channel></rss>";
        fake.replies.push_back(HttpResponse{200,rss,{}, {}, 0});
        auto views=getViews(GoogleNews,newsConfig,now,downloadFeed);
        CHECK(views.count(GoogleNews) && !views[GoogleNews].points.empty());
        CHECK(views[GoogleNews].points.front().name.find(L"Tokyo storm warning")!=wstring::npos);
    }
    {
        Config radarConfig;
        radarConfig.setAllReadings(false);
        radarConfig.setReading(Radar,true);
        radarConfig.place=Place{L"Tokyo",35.6895,139.6917,L", JP"};
        auto stamp=(long long)(now-unixBase)-120;
        fake.replies.push_back(HttpResponse{200,std::string("{\"radar\":{\"past\":[{\"time\":")
            +std::to_string((long long)stamp)+",\"path\":\"/v2/radar/abc123\"}]}}",{}, {}, 0});
        fake.replies.push_back(HttpResponse{200,png,{}, {}, 0});
        auto views=getViews(Radar,radarConfig,now,downloadFeed);
        CHECK(views.count(Radar) && views[Radar].frames.size()==1);
        CHECK(views[Radar].frames[0].size()==256u*256u);
        CHECK(views[Radar].frames[0][0]==0xFF1E140Au);
    }
    {
        auto ms=(long long)(now-unixBase)*1000;
        std::string body="<dsn><timestamp>"+std::to_string(ms)+
            "</timestamp><station friendlyName=\"Goldstone\"/><dish name=\"DSS-14\""
            " azimuthAngle=\"120\" elevationAngle=\"45\" activity=\"Telemetry\">"
            "<downSignal active=\"true\" signalType=\"data\" spacecraft=\"Voyager 1\""
            " band=\"X\" dataRate=\"1000\" power=\"-120\"/></dish></dsn>";
        auto card=readDsn(body,now);
        CHECK(card.links.size()==1 && card.links[0].station==L"Goldstone" &&
              card.links[0].craft==L"Voyager 1" && card.links[0].receiving);
    }

    {
        Config local;
        local.setAllReadings(false);
        local.setReading(Spectrum,true);
        LocalReader reader;
        auto views=reader.read(local,now,Spectrum,nullptr);
        CHECK(views.count(Spectrum) && views[Spectrum].headline==L"N/A");
        CHECK(views[Spectrum].legend==L"UNAVAILABLE");
    }

    auto summary=querySystemSummary(L"");
    CHECK(!summary.rows.empty());
    CHECK(std::any_of(summary.rows.begin(),summary.rows.end(),[](const auto& row){
        return row.key==L"OS" && !row.value.empty();
    }));
    Sampler sampler;
    const unsigned mask=bit(Cpu)|bit(Ram)|bit(Disk)|bit(Processes)|bit(SystemInfo)|
        bit(Uptime)|bit(Adapter)|bit(Temperatures)|bit(Fans)|bit(Gpu);
    auto first=sampler.poll(mask,L"",false,false);
    (void)first;
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    auto second=sampler.poll(mask,L"",false,false);
    CHECK(second[Ram].unit==L"%" && second[Ram].digits!=L"N/A" && !second[Ram].digits.empty());
    CHECK(second[Disk].digits!=L"N/A" && !second[Disk].digits.empty());
    CHECK(second[Processes].digits!=L"N/A" && !second[Processes].digits.empty());
    CHECK(second[Uptime].digits!=L"N/A" && !second[Uptime].digits.empty());
    CHECK(second[Cpu].digits!=L"N/A" && !second[Cpu].digits.empty());
    CHECK(second.adapter.localIp.empty() || !second.adapter.name.empty());
    // Every populated temperature/fan sensor must be a real reading, never 0°C.
    for(const auto& sensor:second.cooling.temps) CHECK(sensor.value>0);
    setHttpClient(nullptr);
    return true;
}

bool testMapSelectionPure(){
    Config source;
    source.windowed=true;
    source.skin=Skin::Quasar;
    source.color=rgb(12,34,56);
    source.brightness=61;
    source.fullMap=false;
    source.browsingMap=false;
    source.windowAspect=1.25;
    source.windowDensity=77;
    source.windowMinutes=33;
    source.place=Place{L"Home",35.0,139.0,L"JP"};
    source.setAllReadings(false);
    source.setReading(Aircraft,true);
    source.setReading(Marine,true);
    source.setReading(Roads,true);
    source.setReading(Cpu,true);

    MapSelectionState state;
    state.window=true;
    state.focus=Aircraft;
    state.radius=42;
    state.density=99;
    state.minutes=45;
    state.home=source.place;
    state.location=Place{L"Panned",36.0,140.0,L"JP"};
    state.newsTown=Place{L"News",37.0,141.0,L"JP"};
    state.plotAspect=16.0/9.0;

    Config map=mapSelection(source,state);
    CHECK(map.fullMap && map.browsingMap);
    CHECK(map.skin==Skin::Default && map.color==orange && map.brightness==100);
    CHECK(map.windowRadius==42);
    CHECK(std::abs(map.windowAspect-16.0/9.0)<1e-9);
    CHECK(map.place.name==L"Panned" && map.mapPanned);
    CHECK(map.newsTown.name==L"News");
    CHECK(map.windowDensity==99 && map.windowMinutes==45);
    CHECK(map.readingOn(Aircraft) && map.readingOn(Roads));
    CHECK(!map.readingOn(Marine)); // Solo keeps the focused layer and Roads.
    CHECK(!map.readingOn(Cpu));    // Non-map readings never leak into the map.
    CHECK(mapSelectionSupports(LaunchBar));
    CHECK(mapSelectionSupports(Aircraft));
    CHECK(!mapSelectionSupports(Orbitals));
    CHECK(!mapSelectionSupports(Juno));
    CHECK(!mapSelectionSupports(Planets));

    // Invalid plot rectangles preserve the source aspect.
    MapSelectionState noPlot=state;
    noPlot.plotAspect=0;
    CHECK(mapSelection(source,noPlot).windowAspect==1.25);

    // No window: retain source density/minutes, and no valid focus means the
    // ordinary multi-source selection instead of solo mode.
    MapSelectionState background=state;
    background.window=false;
    background.focus=Count;
    Config normal=mapSelection(source,background);
    CHECK(normal.windowDensity==source.windowDensity);
    CHECK(normal.windowMinutes==source.windowMinutes);
    CHECK(normal.readingOn(Aircraft) && normal.readingOn(Marine) && normal.readingOn(Roads));

    // The readings-grid branch remains distinct from the map branch.
    MapSelectionState readings=state;
    readings.readings=true;
    readings.readingColumns=3;
    readings.readingRows=2;
    Config cards=mapSelection(source,readings);
    CHECK(!cards.fullMap && !cards.browsingMap && !cards.shuffle);
    CHECK(cards.columns==3 && cards.rows==2 && cards.corner==0);
    CHECK(!cards.readingOn(Roads) && !cards.readingOn(RoadCameras));
    CHECK(cards.color==rgb(239,238,240));
    return true;
}

} // namespace

int main(){
    struct Case { const char* name; bool (*run)(); };
    const Case cases[]={
        {"skins_parse_and_rules",testSkinsPure},
        {"aircraft_feed_and_grid",testFlightGridPure},
        {"marine_feed_and_grid",testMarinePure},
        {"launches_parse_and_strip",testLaunchesPure},
        {"music_and_launch_bands",testMusicPure},
        {"drives_and_rates",testDrivesAndRatesPure},
        {"cooling_and_strip_overflow",testCoolingPure},
        {"satellites_sgp4_and_cache",testSatellitesPure},
        {"crew_orbits_and_star_charts",testCrewOrbitsAndSkyPure},
        {"clocks_and_ephemeris",testClocksAndEphemerisPure},
        {"locks_and_layout",testLocksPure},
        {"grid_fit_and_compact_layout",testGridAndCompactLayoutPure},
        {"stacks_and_shuffle",testStacksPure},
        {"map_alerts_and_cards",testMapAlertsPure},
        {"config_persistence_and_migration",testConfigPersistenceAndMigration},
        {"preferences_migration_and_dirs",testPreferencesMigrationPure},
        {"m4a_parsing_cache_and_paths",testM4aParsingCacheAndPaths},
        {"m4a_http_transport",testM4aHttpTransport},
        {"m4_platform_feeds_and_providers",testM4PlatformFeedsAndProviders},
        {"map_selection_pure",testMapSelectionPure},
    };
    int failed=0;
    for(const auto& c:cases){
        const bool ok=c.run();
        std::cout<<(ok?"[PASS] ":"[FAIL] ")<<c.name<<std::endl;
        if(!ok)++failed;
    }
    std::cout<<(std::size(cases)-failed)<<"/"<<std::size(cases)<<" core fixture groups passed."<<std::endl;
    return failed?1:0;
}
