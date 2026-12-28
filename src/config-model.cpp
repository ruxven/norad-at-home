#include "instruments.hpp"
#include "platform/strings.hpp"
#include <set>

namespace hud {
Channels defaultChannels(){
    Channels result;
    for(auto& ch:channels)result.set(ch.id);
    // First run and Default share one preset. Category modes still include every member.
    for(auto id:{Broadcast,Aprs,PollutionMap,Metar,HamPass,Antipode,Towers,Position,
                 Fires,Lightning,Radar,GpsWeek,Locator,Repeater,HF,Ocean,Plants,Radiation,Water,
                 Sidereal,TrainsSky,Cables,RadioWx,Stations,Rail,Parks,
                 Road,RoadCameras,Economies})result.reset(id);
    return result;
}
bool inMode(Mode mode,Metric id){
    if(mode==AllMode)return true;
    if(extra(id))return mode==groupModes[channel(id).group];
    switch(id){
    case Cpu:case Ram:case Gpu:case Disk:case SystemInfo:case Processes:case Audio:case Idle:case Battery:
        return mode==SystemMode;
    case Temperatures:case Fans:return mode==HardwareMode;
    case Rx:case Tx:case Adapter:return mode==NetworkMode;
    case Aircraft:case Marine:return mode==TrafficMode;
    case Satellites:return mode==SpaceMode;
    case Weather:case Weekly:return mode==EnvironmentMode;
    case Clock:case LocalDate:case Uptime:return mode==TimeMode;
    default:return false;
    }
}
const wchar_t* readingName(Metric id){
    if(id<Count)return names[id];
    if(extra(id))return channel(id).name;
    switch(id){
        case LaunchBar:return L"Rocket launches";
        case MusicBar:return L"Now playing";
        case GraphBar:return L"History graph";
        case MeterBar:return L"Segment meter";
        default:return L"";
    }
}
bool Config::readingOn(Metric id) const{
    switch(id){
        case LaunchBar:return launches;
        case MusicBar:return nowPlaying;
        case GraphBar:return graph;
        case MeterBar:return meter;
        default:return on(id);
    }
}
void Config::setReading(Metric id,bool value){
    if(!value)locks.reset(id);
    switch(id){
        case LaunchBar:launches=value;break;
        case MusicBar:nowPlaying=value;break;
        case GraphBar:graph=value;break;
        case MeterBar:meter=value;break;
        default:
            if(extra(id))enabled.set(id,value);
            else if(value)mask|=bit(id);
            else mask&=~bit(id);
    }
}
bool Config::wideReading(Metric id) const{
    if(id>EndMetric || compactInstrument(id))return true;
    if(id==Adapter || barGroup(id)==Clock || barGroup(id)==Temperatures)return true;
    // A labelled drive has a free-space line which neither chart can replace.
    return id<=Idle && id!=Disk && (graph || (meter &&
        (id==Cpu || id==Gpu || id==Ram || id==Audio || id==Battery)));
}
bool Config::toggleLock(Metric id,int cells,int bars){
    if(!readingOn(id))return false;
    if(locks[id]){locks.reset(id);return true;}
    ReadingSet taken;
    bool wide=wideReading(id);
    for(int i=0;i<ReadingEnd;i++)if(locks[i] && wideReading(Metric(i))==wide)
        taken.set(barGroup(Metric(i)));
    if(!taken[barGroup(id)] && int(taken.count())>=(wide?bars:cells))return false;
    locks.set(id);return true;
}
void Config::setAllReadings(bool on){
    locks.reset();
    mask=on?(1u<<Count)-1:0;
    enabled.reset();
    if(on)for(const auto& ch:channels)enabled.set(ch.id);
    launches=nowPlaying=graph=meter=publicIp=on;
}
void Config::limitToCategory(){
    if(mode==AllMode)return;
    for(int i=0;i<Count;i++)if(!inMode(mode,Metric(i)))mask&=~bit(Metric(i));
    for(auto& ch:channels)if(!inMode(mode,ch.id))enabled.reset(ch.id);
    if(mode!=SpaceMode)launches=false;
    if(mode!=SystemMode)nowPlaying=graph=meter=false;
    if(mode!=NetworkMode)publicIp=false;
}
void Config::selectMode(Mode next){
    if(next<AllMode || next>=ModeCount)return;
    // An explicit selection resets the switches, even for the current mode.
    // Startup restores the saved active switches without selecting a mode.
    mode=next;
    if(mode==AllMode){
        const Config initial;
        locks.reset();
        mask=initial.mask;enabled=initial.enabled;
        launches=initial.launches;nowPlaying=initial.nowPlaying;
        graph=initial.graph;meter=initial.meter;publicIp=initial.publicIp;
        topography=initial.topography;waterways=initial.waterways;
        return;
    }
    setAllReadings(true);
    limitToCategory();
}
Config Config::active() const{
    // Switches are the actual selection. The category only seeds a new mode.
    Config result=*this;
    if(!on(Satellites))result.satelliteMap=false;
    if(!on(Aircraft))result.aircraftMap=false;
    if(!on(Marine))result.marineMap=false;
    if(!on(Adapter))result.publicIp=false;
    return result;
}
wstring fromBytes(string_view s){
    s=s.substr(0,320);
#ifdef _WIN32
    wchar_t buffer[321]{};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),buffer,320);
    wstring v(buffer,n);
#else
    wstring v=wideFromUtf8(string(s));
#endif
    for(auto& ch:v)if(ch<32)ch=' ';
    return v;
}
wstring remaining(Tick t,Tick utc){
    auto n=t>utc?t-utc:0;
    return n>=86400?format(L"%llud %02lluh",n/86400,n/3600%24):
                      format(L"%02llu:%02llu:%02llu",n/3600,n/60%60,n%60);
}
bool mapSource(Metric id){
    switch(id){
        case Aircraft:case Marine:case Satellites:case CrewStations:case Orbitals:case Juno:case Planets:case Repeater:
        case Broadcast:case RadioWx:case Aprs:case Towers:case Quakes:case Fires:
        case Wildfires:case Lightning:case Radar:case Volcano:case Ocean:case Radiation:
        case Outages:case Cables:case Water:case Rail:case Road:case Stations:case Alerts:
        case Metar:case Plants:case FlightRestrictions:case Parks:case PollutionMap:
        case Roads:case RoadCameras:case Chokepoints:case AirEmergency:case Disasters:case NaturalEvents:case Economies:case WorldNews:case LocalNews:case ConflictNews:case CyberNews:case GoogleNews:
            return true;
        default:return false;
    }
}
// Inverse of the map's azimuthal equidistant projection. A drag moves
// the center in the opposite direction to the pixels under the pointer.
std::pair<double,double> coordinatesAtOffset(const Place& origin,double east,double north){
    const double miles=std::hypot(east,north);
    if(miles<1e-9)return {origin.lat,origin.lon};
    double a=origin.lat*deg,d=miles/3958.76;
    double s=std::sin(d),z=std::cos(d),x=east/miles,y=north/miles;
    double lat=std::asin(std::clamp(std::sin(a)*z+std::cos(a)*s*y,-1.,1.))/deg;
    double lon=std::remainder(origin.lon+std::atan2(x*s,std::cos(a)*z-std::sin(a)*s*y)/deg,360.);
    return {lat,lon};
}
Place offsetPlace(const Place& origin,double east,double north){
    if(std::hypot(east,north)<1e-9)return origin;
    auto [lat,lon]=coordinatesAtOffset(origin,east,north);
    return {format(L"%.3f°%lc  %.3f°%lc",std::abs(lat),lat<0?L'S':L'N',
                   std::abs(lon),lon<0?L'W':L'E'),lat,lon};
}
void relocateReport(const Place& from,const Place& to,double& miles,double& bearing){
    double angle=bearing*deg;
    auto [lat,lon]=coordinatesAtOffset(from,miles*std::sin(angle),miles*std::cos(angle));
    miles=distanceMiles(to.lat,to.lon,lat,lon);
    bearing=bearingTo(to,lat,lon);
}

const wchar_t* Instrument::airCategory() const{
    if(aqi<0)return L"";
    if(aqi<=50)return L"GOOD";
    if(aqi<=100)return L"MODERATE";
    if(aqi<=150)return L"SENSITIVE GROUPS";
    if(aqi<=200)return L"UNHEALTHY";
    if(aqi<=300)return L"VERY UNHEALTHY";
    return L"HAZARDOUS";
}
size_t Instrument::pick(Tick utc,int* firstLine) const{
    if(firstLine)*firstLine=-1;
    const size_t count=links.empty()?highlightCount():links.size();
    if(!count)return 0;
    if(kind!=Map && deadline && utc<=deadline+30)return 0;
    Tick elapsed=utc>=stamp?utc-stamp:0;
    if(!points.empty() && points.front().aprs){
        // One timeline drives the marker, caption, packet text and telemetry.
        auto duration=[](const Contact& p){return p.aprs?p.aprs->duration():Tick(4);};
        Tick cycle=0;
        for(size_t i=0;i<count;++i)cycle+=duration(points[i]);
        elapsed%=cycle;
        for(size_t i=0;i<count;++i){
            const auto& pt=points[i];
            auto seconds=duration(pt);
            if(elapsed<seconds){
                if(firstLine && pt.aprs)*firstLine=pt.aprs->firstLine(elapsed);
                return i;
            }
            elapsed-=seconds;
        }
    }
    if(kind==Table && !points.empty() && !points.front().sources.empty())return size_t(elapsed/18)%count;
    return size_t(elapsed/4)%count;
}
} // namespace hud
