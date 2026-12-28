#include "map-search.hpp"
#include "parsers.hpp"
#include "json_util.hpp"
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include <mutex>
#include <picojson.h>

namespace hud {
using std::string;
using Json=picojson::value;
// These addresses arrive as data from external services. Never pass a
// custom protocol, credentials, a port or a file path to the Windows shell.
bool reportUrl(const wstring& url){
    if(url.rfind(L"https://",0)!=0 || url.size()>2048)return false;
    for(auto ch:url)if(ch<=32 || ch==127 || ch==L'\\' || ch==L'"' || iswspace(ch))return false;
    auto host=url.substr(8,url.find_first_of(L"/?#",8)-8);
    auto dot=host.rfind(L'.');
    if(!dot || dot==wstring::npos || dot+2>=host.size() || host.size()>253 || host.find(L"..")!=wstring::npos)return false;
    CharLowerBuffW(host.data(),DWORD(host.size()));
    if(host.compare(dot,wstring::npos,L".local")==0 || host.compare(dot,wstring::npos,L".localhost")==0)return false;
    for(size_t i=0;i<host.size();++i){
        auto ch=host[i];
        if(ch>=L'a' && ch<=L'z')continue;
        if(i>dot || (!(ch>=L'0' && ch<=L'9') && ch!=L'.' && ch!=L'-'))return false;
    }
    return true;
}
void openReport(HWND owner,const wstring& url){
    if(reportUrl(url))ShellExecuteW(owner,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
static string utf8(const wstring& s){
    int n=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    string buf(n,'\0');
    if(n)WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),buf.data(),n,nullptr,nullptr);
    return buf;
}
static wstring wide(const string& s){
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    wstring buf(n,0);
    if(n)MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),buf.data(),n);
    return buf;
}
static double num(const Json& obj,const char* key,double fallback){
    const auto& v=obj.get(key);
    return v.is<double>() && std::isfinite(v.get<double>()) ? v.get<double>():fallback;
}
static wstring str(const Json& obj,const char* key){
    const auto& v=obj.get(key);
    return v.is<string>()?wide(v.get<string>()).substr(0,120):wstring();
}

static Place location(const Json& obj){
    return {str(obj,"name"), num(obj,"latitude",999),num(obj,"longitude",999),str(obj,"region")};
}
using json::loadObject;
using json::saveObject;
// Copy only app data from the same directory. Never overwrite a new profile
// or touch the old files, so older portable copies remain usable.
wstring restorePreferences(const wstring& portable,const wstring& local,Config& c){
    auto legacy=[](const wstring& file){
        return file.substr(0,file.find_last_of(L"\\/")+1)+L"EvangelionHUD";
    };
    auto plain=[](const wstring& file){
        DWORD a=GetFileAttributesW(file.c_str());
        return a!=INVALID_FILE_ATTRIBUTES && !(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
    };
    if(!local.empty()){
        auto prefix=local.substr(0,local.find_last_of(L'.'));
        for(auto suffix:{L".weather.json",L".satellites.csv",L".satellites.csv.retry",L".energy.json"}){
            auto dest=prefix+suffix,old=legacy(local)+suffix;
            if(!plain(dest) && plain(old))CopyFileW(old.c_str(),dest.c_str(),TRUE);
        }
    }
    for(auto file:{portable,local})if(!file.empty() && loadConfig(file,c))return file;
    for(auto file:{portable,local})if(!file.empty()){
        auto old=legacy(file)+L".json";
        if(!plain(old) || !loadConfig(old,c))continue;
        if(CopyFileW(old.c_str(),file.c_str(),TRUE))return file;
        if(file!=local && !local.empty() && CopyFileW(old.c_str(),local.c_str(),TRUE))return local;
        return file;
    }
    c.color=c.skinPrimary();
    return portable;
}
void EnergyMeter::load(const wstring& file){
    path=file;
    Json data;
    if(!loadObject(path,data))return;
    auto stamp=num(data,"date",0);
    if(!(stamp>=20000101 && stamp<=99991231))return;
    date=unsigned(stamp);
    for(unsigned i=1;i<wh.size();++i){
        auto& row=data.get(std::to_string(i));
        if(!row.is<picojson::object>())continue;
        double day=num(row,"day",0),month=num(row,"month",0);
        if(day>=0 && month>=day && month<=1e8){wh[i].day=day;wh[i].month=month;}
    }
}
void EnergyMeter::save(){
    if(path.empty() || !dirty)return;
    picojson::object data;
    data["date"]=Json(double(date));
    for(unsigned i=1;i<wh.size();++i){
        picojson::object totals;
        totals["day"]=Json(wh[i].day);totals["month"]=Json(wh[i].month);
        data[std::to_string(i)]=Json(totals);
    }
    if(saveObject(path,data))dirty=false;
}

static wstring sky(int code){
    if(code==0)return L"CLEAR";
    if(code==1)return L"FAIR";
    if(code<=3)return L"CLOUDY";
    if(code<=48)return L"FOG";
    if(code<=57)return L"DRIZZLE";
    if(code<=67)return L"RAIN";
    if(code<=77||code==85||code==86)return L"SNOW";
    if(code<=82)return L"SHOWERS";
    return L"STORM";
}
static Report readPlaces(const string& body,bool citiesOnly){
    Report r;
    Json obj;
    if(picojson::parse(obj,body).empty()&&obj.is<picojson::object>()){
        const auto& hits=obj.get("results");
        if(hits.is<picojson::array>())for(const auto& hit:hits.get<picojson::array>()){
            if(!hit.is<picojson::object>())continue;
            if(citiesOnly){
                // Open-Meteo also returns peaks, dams and other landmarks.
                // Keep those in the atlas under their own symbols.
                auto code=str(hit,"feature_code");
                if(!code.empty() && code.rfind(L"PPL",0)!=0)continue;
            }
            auto p=location(hit);
            if(!p.valid())continue;
            auto area=str(hit,"admin1"),country=str(hit,"country_code");
            // Keep the actual name separate from the search result's region.
            p.region=(area.empty()||area==p.name?L"":L", "+area)+(country.empty()?L"":L", "+country);
            r.matches.push_back(std::move(p));
        }
    }
    if(r.matches.empty())r.error=L"No match. Try a city and country code.";
    return r;
}
Report parsePlaces(const string& body){return readPlaces(body,false);}

search::Reply search::decodeCities(const string& body,const wstring& query){
    if(body.empty())return {{},0,true};
    auto name=fold(query.substr(0,query.find(L',')));
    auto places=readPlaces(body,true);
    Reply reply;
    for(auto& place:places.matches){
        Result hit{std::move(place),City};
        auto key=fold(hit.place.name);
        hit.rank=key==name?0:key.rfind(name,0)==0?3:6;
        reply.results.push_back(std::move(hit));
    }
    return reply;
}

Report parseWeather(const string& body){
    Report r;
    r.error=L"Forecast unavailable";
    Json obj;
    if(!picojson::parse(obj,body).empty()||!obj.is<picojson::object>())return r;
    const auto& current=obj.get("current");
    const auto& daily=obj.get("daily");
    if(!current.is<picojson::object>()||!daily.is<picojson::object>())return r;
    auto numberAt=[&](const char* key,size_t index){
        const auto& v=daily.get(key);
        if(!v.is<picojson::array>()||index>=v.get<picojson::array>().size()||!v.get(index).is<double>())return 999.;
        double value=v.get(index).get<double>();
        return std::isfinite(value)?value:999.;
    };
    auto chance=[&](size_t i){
        double x=numberAt("precipitation_probability_max",i);
        return x>=0&&x<=100?int(std::round(x)):-1;
    };
    double temp=num(current,"temperature_2m",999), code=num(current,"weather_code",999);
    double lo=numberAt("temperature_2m_min",0),hi=numberAt("temperature_2m_max",0);
    if(std::abs(temp)>110 || std::abs(lo)>110 || std::abs(hi)>110 || hi<lo || code<0 || code>99)return r;
    r.weather={temp,lo,hi,chance(0),sky(int(code)),utcSeconds()};
    r.weather.currentCode=int(code);
    r.weather.source=body;
    const auto& dates=daily.get("time");
    if(dates.is<picojson::array>()){
        const auto& times=dates.get<picojson::array>();
        Tick previous=0;
        for(size_t i=0;i<std::min<size_t>(7,times.size());++i){
            if(!times[i].is<string>()||times[i].get<string>().size()!=10)continue;
            // Use city-local calendar dates exactly as returned, with no PC time-zone shift.
            auto stamp=parseLaunchTime(wide(times[i].get<string>())+L"T00:00:00Z");
            if(!stamp||stamp<=previous)continue;
            Tick ticks=stamp*10000000ULL;
            FILETIME ft{DWORD(ticks),DWORD(ticks>>32)};
            ForecastDay day;
            if(!FileTimeToSystemTime(&ft,&day.date))continue;
            day.low=numberAt("temperature_2m_min",i);day.high=numberAt("temperature_2m_max",i);
            if(std::abs(day.low)>110||std::abs(day.high)>110||day.low>day.high)continue;
            auto condition=numberAt("weather_code",i);
            day.code=condition>=0&&condition<=99?int(condition):-1;
            day.rain=chance(i);
            r.weather.days.push_back(day);
            previous=stamp;
        }
    }
    r.error.clear();return r;
}

void WeatherCache::accept(WeatherData result,Tick utc){
    attempted=utc;
    if(result.fetched){
        data=std::move(result);
        data.fetched=utc;
    }else if(data.fetched && utc>=data.fetched+24*hour)data={};
}

bool WeatherCache::save(const wstring& path,const Place& place) const {
    picojson::object obj;
    obj["location"]=Json(utf8(format(L"%.4f,%.4f",place.lat,place.lon)));
    obj["attempted"]=Json(double(attempted));
    obj["fetched"]=Json(double(data.fetched));
    obj["response"]=Json(data.source);
    return saveObject(path,obj);
}

bool WeatherCache::load(const wstring& path,const Place& place,Tick utc){
    Json obj;
    if(!loadObject(path,obj)||str(obj,"location")!=format(L"%.4f,%.4f",place.lat,place.lon))return false;
    auto tried=num(obj,"attempted",0),received=num(obj,"fetched",0);
    if(tried<=0 || tried>utc || utc-tried>=24*hour || received<0 || received>tried)return false;
    auto& response=obj.get("response");
    WeatherData restored;
    if(received>0 && utc-received<24*hour){
        if(!response.is<string>())return false;
        restored=parseWeather(response.get<string>()).weather;
        if(!restored.fetched)return false;
        restored.fetched=Tick(received);
    }
    data=std::move(restored);attempted=Tick(tried);
    return true;
}

// Fixed HTTPS endpoints only. Never block the tray thread or allow a redirect
// to send a location to a different service.
static string download(const wchar_t* host,const wstring& path,bool schedule=false,unsigned* retrySeconds=nullptr,size_t cap=0,bool quick=false){
    const bool orbit=!wcscmp(host,L"celestrak.org");
    const bool marine=!wcscmp(host,L"ais.openwaters.io");
    // Share provider backoff across concurrent workers, including search
    // and cruise lookups. No lock is held while waiting on the network.
    static std::mutex gate;
    static std::map<wstring,Tick> blocked;
    static std::array<Tick,19> vesselCalls{};
    {
        std::lock_guard<std::mutex> lock(gate);
        auto now=utcSeconds();
        if(auto until=blocked[host];until>now){
            if(retrySeconds)*retrySeconds=unsigned(until-now);
            return {};
        }
        if(marine && path.rfind(L"/v1/vessels?",0)==0){
            auto slot=std::min_element(vesselCalls.begin(),vesselCalls.end());
            if(now<*slot+60)return {};
            *slot=now;
        }
    }
    const size_t limit=cap?cap:orbit?8*1024*1024:marine?4*1024*1024:schedule?3*1024*1024:retrySeconds?1024*1024:262144;
    using Handle=std::unique_ptr<void,decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(L"norad-at-home/1.11 (https://github.com/ChrisToumanian/norad-at-home)",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
    if(!session)return {};
    // Assembling the 100-event global schedule can take tens of seconds.
    // This call runs on the dedicated launch worker, independent of weather.
    const bool slow=cap && (!wcscmp(host,L"www.adsb.lol") || !wcscmp(host,L"ssd-api.jpl.nasa.gov") ||
                              !wcscmp(host,L"api.ioda.inetintel.cc.gatech.edu"));
    if(quick)WinHttpSetTimeouts(session.get(),1200,1300,1200,2200);
    else WinHttpSetTimeouts(session.get(),4000,4000,5000,schedule?45000:slow?35000:cap?10000:6000);
    Handle conn(WinHttpConnect(session.get(),host,INTERNET_DEFAULT_HTTPS_PORT,0),WinHttpCloseHandle);
    if(!conn)return {};
    const bool trains=!wcscmp(host,L"rata.digitraffic.fi") && path==L"/api/v2/graphql/graphql";
    Handle req(WinHttpOpenRequest(conn.get(),trains?L"POST":L"GET",path.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
    if(!req)return {};
    DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req.get(),WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy));
    if(schedule||retrySeconds||orbit||cap){
        DWORD compression=WINHTTP_DECOMPRESSION_FLAG_GZIP;
        WinHttpSetOption(req.get(),WINHTTP_OPTION_DECOMPRESSION,&compression,sizeof(compression));
    }
    const wchar_t* headers=trains?L"Content-Type: application/json\r\nDigitraffic-User: ZIPFX/NORAD-at-home\r\n":nullptr;
    DWORD bytes=trains?sizeof(railQuery)-1:0;
    if(!WinHttpSendRequest(req.get(),headers,trains?DWORD(-1):0,trains?const_cast<char*>(railQuery):nullptr,bytes,bytes,0) ||
       !WinHttpReceiveResponse(req.get(),nullptr))return {};
    DWORD status=0,len=sizeof(status);
    if(!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&len,nullptr))return {};
    if(status==429 || status==503){
        DWORD delay=0;len=sizeof(delay);
        if(!WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&delay,&len,nullptr)){
            SYSTEMTIME date{};len=sizeof(date);
            FILETIME file{};
            if(WinHttpQueryHeaders(req.get(),WINHTTP_QUERY_RETRY_AFTER|WINHTTP_QUERY_FLAG_SYSTEMTIME,nullptr,&date,&len,nullptr)
               && SystemTimeToFileTime(&date,&file)){
                ULARGE_INTEGER ticks{};ticks.LowPart=file.dwLowDateTime;ticks.HighPart=file.dwHighDateTime;
                auto seconds=ticks.QuadPart/10000000;
                auto now=utcSeconds()+11644473600ULL;
                if(seconds>now)delay=DWORD(std::min<Tick>(seconds-now,MAXDWORD));
            }
        }
        if(status==429 || delay){
            delay=std::max<DWORD>(status==429?300:1,delay);
            if(retrySeconds)*retrySeconds=delay;
            std::lock_guard<std::mutex> lock(gate);
            blocked[host]=std::max(blocked[host],utcSeconds()+delay);
        }
    }
    if(status!=200)return {};
    string data;
    char block[4096];
    DWORD n=0;
    const auto deadline=quick?GetTickCount64()+4000:0;
    while(data.size()<limit && (!deadline || GetTickCount64()<deadline)){
        if(!WinHttpReadData(req.get(),block,sizeof(block),&n))return {};
        if(!n){
            recordReceipt(host,path,data.size());
            return data;
        }
        data.append(block,n);
    }
    return {};
}
string wikiData(const wstring& path,unsigned& retry){
    return download(L"www.wikidata.org",path,false,&retry,3*1024*1024,true);
}
string downloadLookup(const wchar_t* host,const wstring& path,unsigned& retry){
    return download(host,path,false,&retry,1024*1024);
}
// TileJSON points at a versioned path. Accept only the version, keeping
// every request on the same HTTPS host.
wstring streetVersion(const string& json){
    picojson::value root;
    if(!picojson::parse(root,json).empty() || !root.is<picojson::object>())return {};
    auto& tiles=root.get("tiles");
    if(!tiles.is<picojson::array>() || tiles.get<picojson::array>().empty())return {};
    auto& first=tiles.get<picojson::array>().front();
    if(!first.is<string>())return {};
    auto& url=first.get<string>();
    string prefix="https://tiles.openfreemap.org/planet/";
    if(url.rfind(prefix,0))return {};
    auto end=url.find('/',prefix.size());
    if(end==string::npos || end==prefix.size() || end>prefix.size()+80)return {};
    auto key=url.substr(prefix.size(),end-prefix.size());
    if(key.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_.")!=string::npos ||
       key.front()=='.')return {};
    return L"/planet/"+fromBytes(key)+L"/";
}
string terrainData(int z,int x,int y,unsigned& retry){
    auto path=format(L"/elevation-tiles-prod/terrarium/%d/%d/%d.png",z,x,y);
    return download(L"s3.amazonaws.com",path,false,&retry,512*1024,true);
}
string streetData(const wstring& path,unsigned& retry){
    return download(L"tiles.openfreemap.org",path,false,&retry,3*1024*1024,true);
}
string downloadFeed(const wchar_t* host,const wstring& path){
    // Fixed provider allowlist at call sites. Never follow externally supplied URLs.
    if(!wcscmp(host,L"news.google.com"))return download(host,path,false,nullptr,1024*1024,true);
    if(path==L"/feed/" || path==L"/news/local-news/feed/" || path==L"/local/rss2.0.xml" ||
       path==L"/news/local-news.rss")return download(host,path,false,nullptr,768*1024,true);
    const bool fire=!wcscmp(host,L"firms.modaps.eosdis.nasa.gov");
    return download(host,path,false,nullptr,((fire || !wcscmp(host,L"api.weather.gov"))?16u:4u)*1024*1024);
}
wstring fetchAddress(bool ipv6){
    return parseAddress(download(ipv6?L"api6.ipify.org":L"api.ipify.org",L"/"),ipv6);
}
std::string fetchOrbits(){
    return download(L"celestrak.org",L"/NORAD/elements/gp.php?GROUP=active&FORMAT=csv");
}
string search::requestData(Metric type,const wstring& path,unsigned& retry){
    return download(type==Aircraft?L"api.adsb.lol":L"ais.openwaters.io",path,false,&retry,524288,true);
}
AircraftFeed search::flightPositions(const string& body,const Place& center){
    return readAircraft(body,true,maxDensity,&center);
}
AircraftFeed fetchAircraft(Place center,bool regional){
    return fetchMapAircraft(center,regional,0);
}
AircraftFeed fetchMapAircraft(Place center,bool regional,int density){
    if(!center.valid())return {};
    // Widen an existing request rather than making a second API call.
    double miles=flightRadius(regional,density);
    auto path=format(L"/v2/point/%.4f/%.4f/%d",center.lat,center.lon,int(std::ceil(miles/1.150779448)));
    unsigned delay=0;
    auto feed=parseAircraft(download(L"api.adsb.lol",path,false,&delay,density?4*1024*1024:0),regional,density);
    feed.retrySeconds=delay;
    return feed;
}
MarineFeed search::vesselPositions(const string& body,const Place& center,Tick utc){
    return readMarine(body,center,utc,nullptr,50,12438,true);
}
MarineFeed fetchMarine(Place center){
    return fetchMapMarine(center,mapFeedLimit);
}
MarineFeed fetchMapMarine(Place center,size_t capacity,int radius){
    MarineFeed all;
    for(const auto& path:marineQueries(center,radius)){
        unsigned retry=0;
        auto body=download(L"ais.openwaters.io",path,false,&retry);
        if(body.empty()){MarineFeed failed;failed.retrySeconds=retry;return failed;}
        auto part=readMarine(body,center,utcSeconds(),nullptr,capacity,radius);
        if(!part.ok)return {};
        if(!all.ok)all=std::move(part);
        else{
            for(auto& ship:part.mapShips)all.include(ship,capacity);
            for(auto& ship:part.mapMoving)all.include(ship,capacity);
        }
    }
    return all;
}
LaunchFeed fetchLaunches(bool development){
    // One anonymous global schedule page. No user location is sent to LL2.
    auto host=development?L"lldev.thespacedevs.com":L"ll.thespacedevs.com";
    return parseLaunches(download(host,L"/2.3.0/launches/upcoming/?mode=normal&format=json&limit=100&ordering=net&hide_recent_previous=true",true));
}
static wstring placePath(const wstring& city,Language language,unsigned count){
    wstring url=L"/v1/search?count="+std::to_wstring(count)+L"&language="+locales[size_t(language)].code+L"&name=";
    for(unsigned char ch:utf8(city)){
        if((ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')||ch=='-')url+=wchar_t(ch);
        else url+=format(L"%%%02X",unsigned(ch));
    }
    return url;
}
search::Reply search::cities(const wstring& query,Language language){
    if(query.empty())return {};
    unsigned retry=0;
    auto body=download(L"geocoding-api.open-meteo.com",placePath(query,language,40),false,&retry,262144,true);
    auto reply=decodeCities(body,query);
    reply.retry=retry;
    return reply;
}
Report searchPlaces(wstring city,Language language){
    auto body=download(L"geocoding-api.open-meteo.com",placePath(city,language,10));
    if(body.empty())return {{},{},L"Search failed. Check your internet connection."};
    return parsePlaces(body);
}
Report forecast(Place p){
    wstring path=format(L"/v1/forecast?latitude=%.4f&longitude=%.4f",p.lat,p.lon);
    path+=L"&current=temperature_2m,weather_code&daily=weather_code,temperature_2m_min,temperature_2m_max,precipitation_probability_max&timezone=auto&forecast_days=7";
    return parseWeather(download(L"api.open-meteo.com",path));
}
void applyWeather(Sample& out,const WeatherData& data,const Config& c,Tick utc){
    auto& r=out[Weather];
    r={};out.week.clear();out.cachedWeek=false;out.weatherCode=-1;
    if(!c.wantsWeather() || !data.fetched || utc<data.fetched)return;
    const auto age=utc-data.fetched;
    if(c.on(Weekly) && age<24*WeatherCache::hour){
        out.week=data.days;
        out.cachedWeek=age>=WeatherCache::hour;
    }
    if(!c.on(Weather)||age>=2*WeatherCache::hour)return;
    r.title=L"WEATHER";r.shortName=L"WX";
    out.weatherCode=data.currentCode;
    r.value=c.degrees(data.temp);r.digits=std::to_wstring(int(r.value));
    r.unit=c.temperatureUnit();
    r.detail=data.sky;
    if(age>=WeatherCache::hour)r.detail=format(c.tr(L"OLD %llum"),age/60);
    r.note=format(L"%d° / %d°",c.degrees(data.low),c.degrees(data.high));
    if(data.rain>=0)r.note+=format(L"   %d%%",data.rain);
}
}
