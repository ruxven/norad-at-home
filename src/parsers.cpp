#include "instruments.hpp"
#include "parsers.hpp"
#include "platform/strings.hpp"
#include <picojson.h>

namespace hud {
using Json=picojson::value;
using std::string;

namespace {
#ifdef _WIN32
wstring wide(const string& s){
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    wstring buf(n,0);
    if(n)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),buf.data(),n);
    return buf;
}
#else
wstring wide(const string& s){return wideFromUtf8(s);}
#endif
double num(const Json& obj,const char* key,double fallback){
    const auto& v=obj.get(key);
    return v.is<double>() && std::isfinite(v.get<double>()) ? v.get<double>():fallback;
}
wstring str(const Json& obj,const char* key){
    const auto& v=obj.get(key);
    return v.is<string>()?wide(v.get<string>()).substr(0,120):wstring();
}
}

// Higher density widens the same point request. Keep the usual small
// panel selection independent of the larger map sample.
int flightRadius(bool regional,int density){
    if(!regional)return FlightGrid::radius;
    return FlightGrid::regionalReach(density);
}
AircraftFeed readAircraft(const string& body,bool regional,int density,const Place* origin){
    const size_t capacity=density?maxDensity:mapFeedLimit;
    Json root;
    if(!picojson::parse(root,body).empty()||!root.is<picojson::object>())return {};
    const auto& list=root.get("ac");
    if(!list.is<picojson::array>())return {};
    AircraftFeed result;
    result.ok=true;
    for(const auto& row:list.get<picojson::array>()){
        if(!row.is<picojson::object>()||str(row,"alt_baro")==L"ground")continue;
        // The point endpoint gives distance in nautical miles and bearing
        // clockwise from true north. Track describes travel, not position.
        const double lat=num(row,"lat",999),lon=num(row,"lon",999),age=num(row,"seen_pos",-1);
        if(age<0 || age>(origin?searchLifetime:density?3600:60) || std::abs(lat)>90 || std::abs(lon)>180)continue;
        // Identifier queries give absolute coordinates without dst/dir.
        const double miles=origin?distanceMiles(origin->lat,origin->lon,lat,lon):num(row,"dst",-1)*1.150779448;
        const double bearing=origin?bearingTo(*origin,lat,lon):num(row,"dir",-1);
        if(miles<0 || (!origin && miles>flightRadius(regional,density)) || bearing<0 || bearing>360)continue;
        auto track=num(row,"track",-1);
        if(track<0||track>360)track=-1;
        auto call=str(row,"flight");
        call.erase(std::remove_if(call.begin(),call.end(),[](wchar_t ch){
            return ch<=L' '||ch>126;
        }),call.end());
        if(call.empty() && origin)call=str(row,"r");
        if(call.empty() && origin)call=str(row,"hex");
        if(call.empty())call=L"—";
        auto reading=[&](const char* key,int low,int high)->std::optional<int>{
            const auto n=num(row,key,low-1);
            if(n<low || n>high)return std::nullopt;
            return int(std::round(n));
        };
        Flight plane{call.substr(0,8),miles,bearing,track};
        auto hex=str(row,"hex");
        // readsb prefixes non-ICAO transponder addresses with '~'. Keep
        // them in their own namespace so their tracks never join ICAO fixes.
        const bool alternate=hex.size()==7 && hex.front()==L'~';
        if(alternate)hex.erase(0,1);
        if(hex.size()==6 && hex.find_first_not_of(L"0123456789abcdefABCDEF")==wstring::npos)
            plane.address=unsigned(std::wcstoul(hex.c_str(),nullptr,16))|(alternate?0x1000000u:0u);
        plane.age=unsigned(std::round(age));
        plane.altitudeFt=reading("alt_baro",-2000,120000);
        if(!plane.altitudeFt)plane.altitudeFt=reading("alt_geom",-2000,120000);
        plane.groundSpeedKt=reading("gs",0,2500);
        plane.verticalFpm=reading("baro_rate",-30000,30000);
        if(!plane.verticalFpm)plane.verticalFpm=reading("geom_rate",-30000,30000);
        int flags=reading("dbFlags",0,65535).value_or(0);
        plane.category=str(row,"category").substr(0,2);
        plane.registration=str(row,"r").substr(0,16);
        auto squawk=str(row,"squawk");
        if(squawk.size()==4)plane.squawk=squawk;
        auto signal=str(row,"emergency");
        for(auto value:{L"general",L"lifeguard",L"minfuel",L"nordo",L"unlawful",L"downed"})
            if(signal==value)plane.emergency=signal;
        plane.airspeed=reading("tas",1,2500);
        plane.selectedAltitude=reading("nav_altitude_mcp",0,65000);
        if(!plane.selectedAltitude)plane.selectedAltitude=reading("nav_altitude_fms",0,65000);
        plane.identify(str(row,"ownOp"),str(row,"desc"),str(row,"t"),(flags&1)!=0);
        // The compact flight panel ranks by role. In a busy windowed
        // query, sample across the full response before discarding rows.
        auto nearer=[](const Flight& a,const Flight& b){return a.miles<b.miles;};
        auto insert=[&](vector<Flight>& list,size_t limit,auto first){
            auto pos=std::upper_bound(list.begin(),list.end(),plane,first);
            if(pos==list.end() && list.size()>=limit)return;
            list.insert(pos,plane);
            if(list.size()>limit)list.pop_back();
        };
        if(miles<=FlightGrid::radius)insert(result.planes,FlightGrid::limit,Flight::first);
        if(density && !origin)result.mapPlanes.push_back(plane);
        else insert(result.mapPlanes,capacity,nearer);
        if(plane.government){
            if(miles<=FlightGrid::radius)insert(result.alternatePlanes,FlightGrid::limit,Flight::first);
            if(density && !origin)result.alternateMap.push_back(plane);
            else insert(result.alternateMap,capacity,nearer);
        }
    }
    for(auto* list:{&result.mapPlanes,&result.alternateMap}){
        auto& all=*list;
        if(density && !origin){
            if(all.size()>capacity){
                auto reach=flightRadius(regional,density);
                MapArea area(capacity,reach,reach);
                std::stable_sort(all.begin(),all.end(),[](const Flight& a,const Flight& b){
                    if(a.emergencyCode()!=b.emergencyCode())return a.emergencyCode();
                    if(a.age/30!=b.age/30)return a.age/30<b.age/30;
                    return MapArea::shuffle(a.address)<MapArea::shuffle(b.address);
                });
                MapArea::spread(all,[&](const Flight& f){return area.polar(f.miles,f.bearing);});
                all.resize(capacity);
            }
            std::stable_sort(all.begin(),all.end(),[](auto& a,auto& b){return a.miles<b.miles;});
        }
        if(regional && !density){
            size_t local=std::count_if(all.begin(),all.end(),[](const Flight& f){return f.miles<=FlightGrid::radius;});
            if(all.size()>std::max(local,FlightGrid::contextLimit))all.resize(std::max(local,FlightGrid::contextLimit));
        }
    }
    return result;
}
AircraftFeed parseAircraft(const string& body,bool regional,int density){
    return readAircraft(body,regional,density,nullptr);
}

MarineFeed readMarine(const string& body,const Place& center,Tick utc,const vector<unsigned>* cruise,size_t capacity,int radius,bool searchOnly){
    Json root;
    if(!center.valid() || !picojson::parse(root,body).empty() || !root.is<picojson::object>() ||
       str(root,"type")!=L"FeatureCollection" || !root.get("features").is<picojson::array>())return {};
    MarineFeed result;
    result.ok=true;
    auto& records=root.get("features").get<picojson::array>();
    bool broad=capacity==maxDensity && records.size()>capacity && !searchOnly && !cruise;
    std::map<unsigned,Vessel> fleet;
    for(const auto& feature:records){
        if(!feature.is<picojson::object>())continue;
        const auto& props=feature.get("properties");
        const auto& geom=feature.get("geometry");
        if(!props.is<picojson::object>() || str(props,"kind")!=L"vessel" ||
           !geom.is<picojson::object>() || str(geom,"type")!=L"Point" ||
           !geom.get("coordinates").is<picojson::array>())continue;
        const auto& xy=geom.get("coordinates").get<picojson::array>();
        if(xy.size()<2 || !xy[0].is<double>() || !xy[1].is<double>())continue;
        double lon=xy[0].get<double>(),lat=xy[1].get<double>();
        if(!(std::abs(lat)<=90 && std::abs(lon)<=180))continue;
        auto id=num(props,"mmsi",0);
        if(id<1 || id>999999999 || std::floor(id)!=id)continue;
        auto seen=parseLaunchTime(str(props,"seen"));
        // Only an explicit search may return a dated last position. Keep
        // the regular moving layers and cruise survey on their live policy.
        if(!seen || seen>utc+60 || seen+(searchOnly?searchLifetime:marineLifetime)<utc)continue;
        Vessel ship;
        auto source=str(props,"source");
        if(source!=L"aishub"){
            if(!searchOnly)continue;
            if(source.rfind(L"station:",0)==0 && source.size()>8)ship.source=ShipSource::Volunteer;
            else if(source==L"kystverket")ship.source=ShipSource::Kystverket;
            else if(source==L"barentswatch")ship.source=ShipSource::BarentsWatch;
            else if(source==L"digitraffic")ship.source=ShipSource::Digitraffic;
            else continue;
        }
        ship.mmsi=unsigned(id);ship.seen=seen;
        ship.miles=distanceMiles(center.lat,center.lon,lat,lon);
        if(cruise){
            if(std::find(cruise->begin(),cruise->end(),ship.mmsi)==cruise->end())continue;
        }else if(ship.miles>radius)continue;
        constexpr double rad=3.14159265358979323846/180;
        double phi=center.lat*rad,d=(lon-center.lon)*rad,t=lat*rad;
        ship.bearing=std::atan2(std::sin(d)*std::cos(t),
              std::cos(phi)*std::sin(t)-std::sin(phi)*std::cos(t)*std::cos(d))/rad;
        if(ship.bearing<0)ship.bearing+=360;
        for(auto key:{"name","callsign"}){
            ship.call=str(props,key).substr(0,40);
            for(auto& ch:ship.call)if(ch<32)ch=L' ';
            auto first=ship.call.find_first_not_of(L" @");
            if(first!=wstring::npos){
                ship.call=ship.call.substr(first,ship.call.find_last_not_of(L" @")-first+1);
                break;
            }
            ship.call.clear();
        }
        if(ship.call.empty())ship.call=format(L"%09u",ship.mmsi);
        auto speed=num(props,"sog",-1),course=num(props,"cog",-1),heading=num(props,"heading",-1);
        if(speed>=0 && speed<102.3)ship.speed=speed;
        if(course>=0 && course<360)ship.track=course;
        if(heading>=0 && heading<360)ship.heading=heading;
        auto length=num(props,"length",0),type=num(props,"type",0),nav=num(props,"nav_status",-1);
        if(length>=1 && length<=1022)ship.length=int(std::round(length));
        if(type>=1 && type<=99 && std::floor(type)==type)ship.type=int(type);
        auto clean=[&](const char* key,size_t limit){
            auto value=str(props,key).substr(0,limit);
            for(auto& ch:value)if(ch<32)ch=L' ';
            auto first=value.find_first_not_of(L" @");
            return first==wstring::npos?wstring{}:value.substr(first,value.find_last_not_of(L" @")-first+1);
        };
        ship.destination=clean("destination",40);ship.eta=clean("eta",16);
        ship.flag=clean("flag",3);ship.callsign=clean("callsign",12);
        auto beam=num(props,"beam",0),draft=num(props,"draught",0),imo=num(props,"imo",0);
        if(beam>0 && beam<=126)ship.beam=int(std::round(beam));
        if(draft>0 && draft<25.5)ship.draught=draft;
        if(imo>=1000000 && imo<=9999999 && std::floor(imo)==imo)ship.imo=unsigned(imo);
        if(nav>=0 && nav<15 && std::floor(nav)==nav)ship.nav=int(nav);
        ship.stationary=nav==1 || nav==5 || nav==6 || (ship.speed>=0 && ship.speed<1);
        if(cruise && (ship.type<60 || ship.type>69))continue;
        if(broad){
            auto& latest=fleet[ship.mmsi];
            if(latest.seen<ship.seen)latest=std::move(ship);
        }else result.include(ship,capacity);
    }
    if(broad){
        MapArea area(capacity,radius,radius);
        vector<const Vessel*> ships;
        for(auto& entry:fleet)ships.push_back(&entry.second);
        std::stable_sort(ships.begin(),ships.end(),[](auto a,auto b){
            if(a->seen/300!=b->seen/300)return a->seen>b->seen;
            return MapArea::shuffle(a->mmsi)<MapArea::shuffle(b->mmsi);
        });
        auto sample=[&](vector<Vessel>& list,vector<Vessel>& nearby){
            auto order=ships;
            MapArea::spread(order,[&](auto s){return area.polar(s->miles,s->bearing);});
            order.resize(std::min(order.size(),capacity));
            auto nearer=[](auto a,auto b){return a->miles<b->miles;};
            std::sort(order.begin(),order.end(),nearer);
            for(auto s:order)list.push_back(*s);
            auto count=std::min(ships.size(),MarineGrid::limit);
            std::partial_sort(ships.begin(),ships.begin()+count,ships.end(),nearer);
            for(size_t i=0;i<count;++i)nearby.push_back(*ships[i]);
        };
        sample(result.mapShips,result.nearest);
        ships.erase(std::remove_if(ships.begin(),ships.end(),[](auto s){return s->stationary || s->speed<1;}),ships.end());
        sample(result.mapMoving,result.moving);
    }
    return result;
}
MarineFeed parseMarine(const string& body,const Place& center,Tick utc,size_t capacity){
    return readMarine(body,center,utc,nullptr,capacity);
}
MarineFeed parseCruiseReports(const string& body,const Place& center,Tick utc,const vector<unsigned>& ids){
    return readMarine(body,center,utc,&ids);
}

LaunchFeed parseLaunches(const string& body){
    Json root;
    if(!picojson::parse(root,body).empty()||!root.is<picojson::object>())return {};
    auto& list=root.get("results");
    if(!list.is<picojson::array>())return {};
    LaunchFeed result;
    auto text=[](const Json& obj,const char* key){return obj.is<picojson::object>()?str(obj,key):wstring();};
    for(const auto& row:list.get<picojson::array>()){
        if(!row.is<picojson::object>())continue;
        Launch event;
        event.utc=parseLaunchTime(str(row,"net"));
        auto& pad=row.get("pad");
        if(!event.utc||!pad.is<picojson::object>())continue;
        event.lat=num(pad,"latitude",999);event.lon=num(pad,"longitude",999);
        if(std::abs(event.lat)>90||std::abs(event.lon)>180)continue;
        event.site=text(pad.get("location"),"name");
        if(event.site.empty())event.site=str(pad,"name");
        if(event.site.empty())continue;
        event.site=event.site.substr(0,event.site.find(L','));
        event.status=text(row.get("status"),"abbrev");
        event.precision=text(row.get("net_precision"),"abbrev");
        if(event.status!=L"Go"&&event.status!=L"TBC"&&event.status!=L"TBD"&&event.status!=L"Hold")continue;
        if(event.precision!=L"MIN"&&event.precision!=L"SEC"&&event.precision!=L"HR"&&
           event.precision!=L"DAY"&&event.precision!=L"AM"&&event.precision!=L"PM")continue;
        auto& provider=row.get("launch_service_provider");
        event.provider=text(provider,"name");
        if(event.provider.size()>15 && !text(provider,"abbrev").empty())event.provider=text(provider,"abbrev");
        auto& rocket=row.get("rocket");
        if(rocket.is<picojson::object>())event.vehicle=text(rocket.get("configuration"),"name");
        event.mission=text(row.get("mission"),"name");
        auto name=str(row,"name");
        auto separator=name.find(L" | ");
        if(event.vehicle.empty())event.vehicle=name.substr(0,separator);
        if(event.mission.empty() && separator!=wstring::npos)event.mission=name.substr(separator+3);
        result.items.push_back(std::move(event));
    }
    std::stable_sort(result.items.begin(),result.items.end(),[](const Launch& a,const Launch& b){return a.utc<b.utc;});
    result.ok=true;
    return result;
}
} // namespace hud
