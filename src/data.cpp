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
void openReport(HWND owner,const wstring& url){
    if(reportUrl(url))ShellExecuteW(owner,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
}
using json::loadObject;
using json::saveObject;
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
    for(unsigned char ch:json::utf8(city)){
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
}
