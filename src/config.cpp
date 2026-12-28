#include "instruments.hpp"
#include "json_util.hpp"
#include "platform/platform.hpp"
#include <filesystem>
#include <system_error>

namespace hud {
using namespace json;

// Keep persisted IDs independent of category order, including the old themed presets.
static constexpr int modeIds[]{0,1,15,11,6,7,2,4,14,16,17};
static_assert(std::size(modeIds)==ModeCount);
// The original window stored expansion bits by category index. Keep
// those file positions stable even when categories are merged or reordered.
static constexpr int sidebarBits[]{0,1,2,3,4,5,6,7,10,11,12};
static_assert(std::size(sidebarBits)==ModeCount);
static Mode savedMode(int id){
    switch(id){
    case 3:case 13:return AllMode;      // Retired Local and Global. Keep saved switches.
    case 5:case 8:return TrafficMode;   // Marine, Aviation
    case 9:return EnvironmentMode;      // Weather
    case 10:return SpaceMode;           // Astronomy
    case 12:return HardwareMode;        // Power
    }
    for(int i=0;i<ModeCount;i++)if(modeIds[i]==id)return Mode(i);
    return AllMode;
}
static void loadDisplay(const Json& obj,DisplayOptions& c,int initialScale){
    auto integer=[&](const char* key,int def,int lo,int hi){
        auto val=num(obj,key,def);
        return val>=lo&&val<=hi?int(val):def;
    };
    auto flag=[&](const char* key,bool& v){if(obj.get(key).is<bool>())v=obj.get(key).get<bool>();};
    c.skin=Skin::Default;
    auto key=str(obj,"skin");
    if(!key.empty()){
        const auto& list=skins();
        if(auto old=legacySkin(key))key=list[old].key;
        for(size_t i=0;i<list.size();++i)if(list[i].key==key){c.skin=i;break;}
    }
    // Earlier settings used orange as a sentinel. Keep literal orange available
    // as a user override and follow edits to the skin when no override is set.
    c.color=integer("primaryBGR",c.skinPrimary(),0,0xffffff);
    bool useSkinPrimary=c.color==orange;
    flag("useSkinPrimary",useSkinPrimary);
    if(useSkinPrimary)c.color=c.skinPrimary();
    c.brightness=integer("brightness",100,20,100);
    c.scale=integer("scale",initialScale,75,200);
    if(std::find(std::begin(scales),std::end(scales),c.scale)==std::end(scales))c.scale=initialScale;
    auto interval=num(obj,"switchSeconds",defaultSwitchSeconds);
    auto match=std::find(std::begin(switchIntervals),std::end(switchIntervals),interval);
    c.switchSeconds=match==std::end(switchIntervals)?defaultSwitchSeconds:*match;
    c.monitor=str(obj,"monitor");
    flag("shuffle",c.shuffle);flag("animate",c.animate);
    c.fullMap=obj.get("fullMap").is<bool>() && obj.get("fullMap").get<bool>();
    c.mapHighlights=integer("mapHighlights",int(mapHighlightLimit),1,int(mapFeedLimit));
}

bool loadConfig(const wstring& path, Config& c){
    Json obj;
    if(!loadObject(path,obj))return false;
    auto integer=[&](const char* key,int def,int lo,int hi){
        auto val=num(obj,key,def);
        return val>=lo&&val<=hi?int(val):def;
    };
    auto flag=[&](const char* key,bool& v){if(obj.get(key).is<bool>())v=obj.get(key).get<bool>();};
    loadDisplay(obj,c,defaultScale);
    if(obj.get("screenSaver").is<picojson::object>()){
        loadDisplay(obj.get("screenSaver"),c.screenSaver,defaultSaverScale);
    }else{
        // Import the previous monitor, brightness and timing without coupling
        // a first-time screen saver selection to the desktop skin.
        c.screenSaver=c;
        c.screenSaver.scale=defaultSaverScale;
        if(c.skin!=Skin::Quasar){
            c.screenSaver.skin=Skin::Quasar;
            c.screenSaver.color=c.screenSaver.skinPrimary();
        }
    }
    c.language=languageFromCode(str(obj,"language"));
    c.mask=integer("readings",c.mask,0,(1<<Count)-1);
    // Upgrade the former default selection without expanding a custom selection.
    auto savedCount=num(obj,"readingCount",0);
    constexpr unsigned legacyDefaults=(bit(SystemInfo)-1) & ~bit(Battery);
    if(savedCount<=SystemInfo && c.mask==legacyDefaults)c.mask|=bit(SystemInfo);
    if(savedCount<=Weekly && c.on(Weather))c.mask|=bit(Weekly);
    if(savedCount<=Aircraft)c.mask|=bit(Aircraft);
    if(savedCount<=Satellites && c.on(Aircraft))c.mask|=bit(Satellites);
    if(savedCount<=LocalDate && (c.on(Clock)||c.on(Uptime)))c.mask|=bit(LocalDate);
    if(savedCount<=Temperatures && (c.on(Cpu)||c.on(Gpu)||c.on(Disk)))c.mask|=bit(Temperatures)|bit(Fans);
    if(savedCount<=Adapter && (c.on(Rx)||c.on(Tx)))c.mask|=bit(Adapter);
    if(savedCount<=Marine && c.on(Aircraft))c.mask|=bit(Marine);
    flag("publicIp",c.publicIp);
    c.corner=integer("corner",0,0,3);
    c.margin=integer("margin",20,0,120);
    c.columns=integer("columns",1,1,maxGrid);
    c.rows=integer("rows",1,1,maxGrid);
    c.windowed=true;c.windowMaximized=false;
    flag("windowed",c.windowed);flag("windowMaximized",c.windowMaximized);
    c.windowDensity=integer("windowDensity",defaultDensity,10,maxDensity);
    int minutes=integer("windowMinutes",defaultReportMinutes,5,maxReportMinutes);
    if(std::find(std::begin(reportMinutes),std::end(reportMinutes),minutes)!=std::end(reportMinutes))
        c.windowMinutes=minutes;
    c.windowDisplay=str(obj,"windowDisplay");
    c.windowLeft=integer("windowLeft",0,-32768,32768);
    c.windowTop=integer("windowTop",0,-32768,32768);
    auto groups=unsigned(integer("windowGroups",0,0,0x1fff));
    c.windowGroups=0;
    for(int i=0;i<ModeCount;++i)if(groups&(1u<<sidebarBits[i]))c.windowGroups|=1u<<i;
    if(groups&(1u<<8))c.windowGroups|=(1u<<NetworkMode)|(1u<<InfrastructureMode); // Global maps
    if(groups&(1u<<9))c.windowGroups|=(1u<<TrafficMode)|(1u<<EnvironmentMode); // Local maps
    c.windowWidth=integer("windowWidth",1400,810,16384);
    c.windowHeight=integer("windowHeight",866,520,16384);
    flag("nowPlaying",c.nowPlaying);
    flag("launches",c.launches);flag("spaceXOnly",c.spaceXOnly);flag("hideEmptyLaunches",c.hideEmptyLaunches);
    auto radius=num(obj,"launchRadius",500);
    c.launchRadius=std::find(std::begin(launchRadii),std::end(launchRadii),radius)!=std::end(launchRadii)?int(radius):500;
    flag("graph",c.graph);flag("meter",c.meter);flag("fahrenheit",c.fahrenheit);
    flag("hideStarlink",c.hideStarlink);
    flag("hideNorad",c.hideNorad);
    flag("aircraftMap",c.aircraftMap);
    flag("governmentAircraftOnly",c.governmentAircraftOnly);
    flag("satelliteMap",c.satelliteMap);
    flag("marineMap",c.marineMap);
    flag("hideStationary",c.hideStationary);
    flag("alertsOnly",c.alertsOnly);
    flag("topography",c.topography);flag("waterways",c.waterways);
    flag("eventPriority",c.priority);flag("instrumentTones",c.tones);
    flag("useUtc",c.useUtc);
    const int modeId=integer("operationMode",0,0,17);
    c.mode=savedMode(modeId);
    c.radioModes=integer("radioModes",15,1,15);
    c.radioBands=integer("radioBands",7,1,7);
    if(obj.get("instruments").is<picojson::object>()){
        const auto& flags=obj.get("instruments");
        if(c.mode!=AllMode || modeId==3 || modeId==13 || !c.mask)
            for(int i=PcPower;i<=SolarPotential;++i)c.enabled.reset(i);
        // Fold cruise-only configurations into the existing Marine traffic switch.
        if(flags.get("Cruise ships").is<bool>() && flags.get("Cruise ships").get<bool>())c.setReading(Marine,true);
        // Older profiles may predate these feeds. The new Default preset should
        // only opt users in on first run or when they explicitly select it.
        for(auto id:{Quakes,Road,Lightning,Rail,Outages,Parks,Chokepoints,AirEmergency,
                     Disasters,NaturalEvents,WorldNews,LocalNews,ConflictNews,CyberNews})c.enabled.reset(id);
        // Older Traffic and Default presets gain the maps. Saved per-reading
        // flags below still take precedence over these initial values.
        bool traffic=c.mode==TrafficMode && (c.mask&(bit(Aircraft)|bit(Marine)));
        if(!traffic && !(c.mode==AllMode && c.mask)){
            c.enabled.reset(FlightRestrictions);
        }
        // Preserve older custom selections outside the two relevant presets.
        if((c.mode!=AllMode && c.mode!=SpaceMode) || (!c.mask && !c.launches && !c.meter && !c.graph && !c.nowPlaying)){
            c.enabled.reset(CrewStations);c.enabled.reset(StarChart);
        }
        // Respect a previous Clear all when upgrading from an earlier version.
        if(!c.mask && !c.graph && !c.meter && !c.launches && !c.nowPlaying){
            c.enabled.reset(Dsn);c.enabled.reset(Juno);c.enabled.reset(Wildfires);
        }
        for(auto& spec:channels){
            const auto& v=spec.id==Zulu && !flags.get("24-hour clock").is<bool>()?
                flags.get("UTC clock"):spec.id==Rail && !flags.get("Trains").is<bool>()?
                flags.get("Passenger trains"):flags.get(utf8(spec.name));
            if(v.is<bool>())c.enabled[spec.id]=v.get<bool>();
        }
        // Existing local-news users gain the personal RSS reader once.
        // A saved switch, Clear all and unrelated presets stay intact.
        if(!flags.get("Google News").is<bool>())
            c.enabled.set(GoogleNews,(c.mode==AllMode || c.mode==NewsMode) && c.on(LocalNews));
        // The former Highway traffic switch controlled both markers and roads.
        if(!flags.get("Highway incidents").is<bool>() && flags.get("Highway traffic").is<bool>())
            c.enabled.set(Road,flags.get("Highway traffic").get<bool>());
        if(!flags.get("Roads").is<bool>())c.enabled.set(Roads,c.on(Road));
        if(!flags.get("Traffic cams").is<bool>() && flags.get("Road cameras").is<bool>())
            c.enabled.set(RoadCameras,flags.get("Road cameras").get<bool>());
        // Older configurations gain Orbitals only if they followed the
        // stations already. The two choices are independent after that.
        if(!flags.get("Orbitals").is<bool>())c.enabled.set(Orbitals,c.on(CrewStations));
        // Keep custom modes and Clear all intact when an older file lacks the map.
        if(!flags.get("Air pollution map").is<bool>())
            c.enabled.set(PollutionMap,(c.mode==AllMode || c.mode==EnvironmentMode) &&
                          c.enabled[AirQuality] && (c.mask || c.mode==EnvironmentMode));
        // Move existing presets with their categories, but keep custom switches.
        if(!flags.get("PC power").is<bool>() &&
           (c.mode==NetworkMode || modeId==13 || c.mode==HardwareMode)){
            Config old;old.selectMode(c.mode);
            // Recognize the exact pre-Energy presets, including the former
            // Global group. A customized selection stays untouched.
            if(modeId==13){
                old.setAllReadings(false);
                for(auto id:{TotalQuakes,TotalPlanes,TotalSats,Cables,Water})old.setReading(id,true);
            }
            if(c.mode==NetworkMode)old.setReading(Cables,false);
            old.enabled.set(Outages,modeId==13);
            for(auto id:{PowerGrid,Renewables})old.enabled.set(id,modeId==13);
            for(auto id:{CpuWatts,GpuWatts,BatteryLife,Ups})old.enabled.set(id,c.mode==HardwareMode);
            if(c.mask==old.mask && c.enabled==old.enabled && !c.launches && !c.graph && !c.meter && !c.nowPlaying){
                if(modeId==13){
                    for(auto id:{Outages,PowerGrid,Renewables})c.setReading(id,false);
                }else c.selectMode(c.mode);
            }
        }
    }
    // v1.5.0 stored the active switches at the top level alongside extra
    // mode profiles. Ignore those profiles, but preserve the active session.
    bool explicitReadings=obj.get("modeReadings").is<picojson::object>();
    flag("explicitReadings",explicitReadings);
    if(!explicitReadings)c.limitToCategory();
    auto& locks=obj.get("lockedReadings");
    if(locks.is<picojson::object>())for(int i=0;i<ReadingEnd;i++){
        auto id=Metric(i);
        if(!c.readingOn(id))continue;
        if(mapOnly(id))continue;
        const auto& flag=id==Road && !locks.get("Highway incidents").is<bool>()?
            locks.get("Highway traffic"):id==Rail && !locks.get("Trains").is<bool>()?
            locks.get("Passenger trains"):locks.get(utf8(readingName(id)));
        if(flag.is<bool>() && flag.get<bool>())c.locks.set(id);
    }
    if(c.on(Marine) && locks.is<picojson::object>() && locks.get("Cruise ships").is<bool>() &&
       locks.get("Cruise ships").get<bool>())c.locks.set(Marine);
    // The original top-level weather location is now shared by all four
    // readings. Fall back to an older tracker location if it was missing.
    auto p=location(obj);
    for(auto key:{"aircraftLocation","launchLocation"}){
        if(p.valid())break;
        if(obj.get(key).is<picojson::object>())p=location(obj.get(key));
    }
    if(p.valid())c.place=p;
    return true;
}
static void saveDisplay(picojson::object& obj,const DisplayOptions& c){
    obj["skin"]=Json(utf8(c.theme()?c.theme()->key:L"default"));
    obj["primaryBGR"]=Json(double(c.color));
    obj["useSkinPrimary"]=Json(c.color==c.skinPrimary());
    obj["brightness"]=Json(double(c.brightness));
    obj["scale"]=Json(double(c.scale));
    obj["switchSeconds"]=Json(double(c.switchSeconds));
    obj["monitor"]=Json(utf8(c.monitor));obj["shuffle"]=Json(c.shuffle);
    obj["animate"]=Json(c.animate);obj["fullMap"]=Json(c.fullMap);
    obj["mapHighlights"]=Json(double(c.mapStopLimit()));
}

bool saveConfig(const wstring& path,const Config& c){
    if(path.empty())return false;
    picojson::object obj;
    saveDisplay(obj,c);
    picojson::object screenSaver;
    saveDisplay(screenSaver,c.screenSaver);
    obj["screenSaver"]=Json(screenSaver);
    obj["language"]=Json(utf8(c.locale().code));
    obj["readings"]=Json(double(c.mask));obj["readingCount"]=Json(double(Count));
    obj["corner"]=Json(double(c.corner));obj["margin"]=Json(double(c.margin));
    obj["columns"]=Json(double(c.columns));obj["rows"]=Json(double(c.rows));
    obj["windowed"]=Json(c.windowed);obj["windowMaximized"]=Json(c.windowMaximized);
    obj["windowDensity"]=Json(double(c.windowDensity));
    obj["windowMinutes"]=Json(double(c.windowMinutes));
    obj["windowDisplay"]=Json(utf8(c.windowDisplay));
    obj["windowLeft"]=Json(double(c.windowLeft));obj["windowTop"]=Json(double(c.windowTop));
    unsigned groups=0;
    for(int i=0;i<ModeCount;++i)if(c.windowGroups&(1u<<i))groups|=1u<<sidebarBits[i];
    obj["windowGroups"]=Json(double(groups));
    obj["windowWidth"]=Json(double(c.windowWidth));obj["windowHeight"]=Json(double(c.windowHeight));
    obj["nowPlaying"]=Json(c.nowPlaying);
    obj["launches"]=Json(c.launches);obj["spaceXOnly"]=Json(c.spaceXOnly);
    obj["hideEmptyLaunches"]=Json(c.hideEmptyLaunches);obj["launchRadius"]=Json(double(c.launchRadius));
    obj["graph"]=Json(c.graph);obj["meter"]=Json(c.meter);obj["fahrenheit"]=Json(c.fahrenheit);
    obj["publicIp"]=Json(c.publicIp);
    obj["name"]=Json(utf8(c.place.name));obj["latitude"]=Json(c.place.lat);obj["longitude"]=Json(c.place.lon);
    obj["region"]=Json(utf8(c.place.region));
    obj["hideStarlink"]=Json(c.hideStarlink);
    obj["hideNorad"]=Json(c.hideNorad);
    obj["aircraftMap"]=Json(c.aircraftMap);
    obj["governmentAircraftOnly"]=Json(c.governmentAircraftOnly);
    obj["satelliteMap"]=Json(c.satelliteMap);
    obj["marineMap"]=Json(c.marineMap);
    obj["hideStationary"]=Json(c.hideStationary);
    obj["alertsOnly"]=Json(c.alertsOnly);
    obj["topography"]=Json(c.topography);obj["waterways"]=Json(c.waterways);
    obj["eventPriority"]=Json(c.priority);obj["instrumentTones"]=Json(c.tones);
    obj["useUtc"]=Json(c.useUtc);
    obj["operationMode"]=Json(double(modeIds[c.mode]));
    obj["radioModes"]=Json(double(c.radioModes));obj["radioBands"]=Json(double(c.radioBands));
    picojson::object readings;
    for(auto& spec:channels)readings[utf8(spec.name)]=Json(bool(c.enabled[spec.id]));
    obj["instruments"]=Json(readings);
    picojson::object locks;
    for(int i=0;i<ReadingEnd;i++)if(c.locks[i] && c.readingOn(Metric(i)))
        locks[utf8(readingName(Metric(i)))]=Json(true);
    obj["lockedReadings"]=Json(locks);
    obj["explicitReadings"]=Json(true);
    return saveObject(path,obj);
}

// Copy only app data from the same directory. Never overwrite a new profile
// or touch the old files, so older portable copies remain usable.
wstring restorePreferences(const wstring& portable,const wstring& local,Config& c){
    auto legacy=[](const wstring& file){
        return file.substr(0,file.find_last_of(L"\\/")+1)+L"EvangelionHUD";
    };
    auto plain=[](const wstring& file){
        std::error_code ec;
        const auto status=std::filesystem::symlink_status(std::filesystem::path(file),ec);
        return !ec && std::filesystem::is_regular_file(status);
    };
    auto copyNew=[](const wstring& from,const wstring& to){
        std::error_code ec;
        return std::filesystem::copy_file(std::filesystem::path(from),std::filesystem::path(to),
                                          std::filesystem::copy_options::none,ec) && !ec;
    };
    const auto previous=legacySettingsPath();
    const bool hasPrevious=!previous.empty() && previous!=local && previous!=portable;
    if(!local.empty()){
        auto prefix=local.substr(0,local.find_last_of(L'.'));
        for(auto suffix:{L".weather.json",L".satellites.csv",L".satellites.csv.retry",L".energy.json"}){
            auto dest=prefix+suffix,old=legacy(local)+suffix;
            if(!plain(dest) && plain(old))copyNew(old,dest);
            if(hasPrevious){
                auto legacyPrefix=previous.substr(0,previous.find_last_of(L'.'));
                auto prev=legacyPrefix+suffix;
                if(!plain(dest) && plain(prev))copyNew(prev,dest);
            }
        }
    }
    for(auto file:{portable,local})if(!file.empty() && loadConfig(file,c))return file;
    for(auto file:{portable,local})if(!file.empty()){
        auto old=legacy(file)+L".json";
        if(!plain(old) || !loadConfig(old,c))continue;
        if(copyNew(old,file))return file;
        if(file!=local && !local.empty() && copyNew(old,local))return local;
        return file;
    }
    if(hasPrevious && plain(previous) && loadConfig(previous,c)){
        if(!local.empty() && copyNew(previous,local))return local;
        return previous;
    }
    c.color=c.skinPrimary();
    return portable;
}

} // namespace hud
