#include "instruments.hpp"
#include "platform/xml.hpp"
#include "platform/text.hpp"

namespace hud {
namespace {
wstring nodeText(const XmlNode& node){
    wstring value=node.text;
    for(auto& child:node.children)value+=child->text;
    return value;
}
double number(const wstring& s){
    wchar_t* end=nullptr;
    double n=wcstod(s.c_str(),&end);
    return !s.empty() && !*end && std::isfinite(n)?n:NAN;
}
}
Instrument readDsn(const string& xml,Tick utc){
    if(xml.empty() || xml.size()>256*1024)return {};
    auto root=parseXml(xml);
    if(!root || root->name!=L"dsn")return {};
    Instrument card;
    card.kind=Instrument::Dish;
    wstring station;
    DsnLink dish;
    for(auto& childPtr:root->children){
        const auto& child=*childPtr;
        if(child.name==L"timestamp"){
            double ms=number(nodeText(child));
            if(!(ms>0 && ms<5e12))return {};
            card.stamp=unixBase+Tick(ms/1000);
            continue;
        }
        dish={};
        if(child.name==L"station"){
            station=child.attrValue(L"friendlyName");
            continue;
        }
        if(child.name!=L"dish" || station.empty())continue;
        auto activity=child.attrValue(L"activity");
        if(!activity.empty() && activity.find(L"Telemetry")==wstring::npos)continue;
        dish.azimuth=number(child.attrValue(L"azimuthAngle"));
        dish.elevation=number(child.attrValue(L"elevationAngle"));
        if(!(dish.azimuth>=0 && dish.azimuth<=360 && dish.elevation>=0 && dish.elevation<=90))continue;
        dish.station=station;
        dish.dish=child.attrValue(L"name");
        if(dish.dish.empty())continue;
        for(auto& signalPtr:child.children){
            const auto& signal=*signalPtr;
            const bool rx=signal.name==L"downSignal";
            if(!rx && signal.name!=L"upSignal")continue;
            if(signal.attrValue(L"active")!=L"true" || signal.attrValue(L"signalType")==L"none")continue;
            auto link=dish;
            link.craft=signal.attrValue(L"spacecraft");
            link.band=signal.attrValue(L"band");
            if(link.craft.empty() || link.craft==L"DSN" || link.craft.size()>24 || link.band.size()>8)continue;
            if(std::any_of(card.links.begin(),card.links.end(),[&](const auto& item){
                return item.dish==link.dish && item.craft==link.craft && item.band==link.band && item.receiving==rx;
            }))continue;
            link.receiving=rx;link.transmitting=!rx;
            double rate=number(signal.attrValue(L"dataRate")),power=number(signal.attrValue(L"power"));
            if(rate>0 && rate<1e12)link.rate=rate;
            if(rx && power<0 && power> -300)link.power=power;
            if(!rx && power>0 && power<1000)link.power=power;
            if(link.power)link.history.push_back(link.power);
            if(card.links.size()>=64)return {};
            card.links.push_back(std::move(link));
        }
    }
    if(card.stamp>utc+120 || card.stamp+600<=utc)return {};
    // A craft can use different bands for TX and RX. Keep each downlink and
    // show the return path once, retaining standalone uplinks when present.
    vector<DsnLink> links;
    for(auto& link:card.links){
        bool paired=false;
        for(auto& other:card.links)if(other.dish==link.dish && other.craft==link.craft &&
            other.receiving!=link.receiving){paired=true;break;}
        if(paired && !link.receiving)continue;
        if(paired)link.transmitting=true;
        links.push_back(link);
    }
    card.links=std::move(links);
    return card;
}
void appendDsnHistory(Instrument& current,const Instrument& previous){
    if(current.stamp<previous.stamp || current.stamp-previous.stamp>600)return;
    for(auto& a:current.links)for(const auto& b:previous.links){
        if(a.dish!=b.dish || a.craft!=b.craft || a.band!=b.band || a.receiving!=b.receiving || !a.power)continue;
        a.history=b.history;
        if(current.stamp!=previous.stamp || a.history.empty())a.history.push_back(a.power);
        if(a.history.size()>24)a.history.erase(a.history.begin());
        break;
    }
}
} // namespace hud
