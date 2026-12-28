#include "hud.hpp"

namespace hud {

// These are display warnings. Discard missing fields and driver sentinels.
int Sensor::gpuWarning(int reported){
    return reported>=50 && reported<=125?reported:85;
}
int Sensor::driveWarning(int warning,int over,bool solidState){
    auto valid=[](int v){return v>=35 && v<=110;};
    if(valid(warning))return valid(over)?std::min(warning,over):warning;
    if(valid(over))return over;
    return solidState?70:60;
}
void Cooling::filter(unsigned mask){
    if(!(mask&bit(Temperatures)))temps.clear();
    // The first slot stays visible while the other sensors cycle.
    auto alert=std::find_if(temps.begin(),temps.end(),[](const Sensor& s){return s.highTemp();});
    if(alert!=temps.end() && alert!=temps.begin())std::rotate(temps.begin(),alert,alert+1);
    if(!(mask&bit(Fans)))fans.clear();
}

vector<Sensor> Cooling::visible(size_t step) const {
    // Reserve space for both kinds. Keep the first temperature (CPU package
    // or GPU) fixed when another slot can cycle through the remaining ones.
    vector<Sensor> result;
    auto take=[&](const vector<Sensor>& values,size_t slots){
        if(!slots || values.empty())return;
        const auto fixed=std::min(slots-1,values.size()-1);
        for(size_t i=0;i<fixed;++i)result.push_back(values[i]);
        result.push_back(values[fixed+step%(values.size()-fixed)]);
    };
    take(temps,fans.empty()?3:2);
    take(fans,3-result.size());
    return result;
}

void traffic(Reading& r,double bytes,bool down){
    double rate=bytes;
    wstring unit=L"B/s";
    for(auto u:{L"KB/s",L"MB/s",L"GB/s",L"TB/s"}){
        if(rate<999.5)break;
        rate/=1000;unit=u;
    }
    r.title=down?L"RECEIVE":L"SEND";r.shortName=down?L"RX":L"TX";
    // Three numeral slots at every scale. The decimal moves between slots
    // and a rounded 1000 promotes the value to the next unit.
    r.value=bytes;
    if(unit==L"B/s")r.digits=format(L"%03d",int(std::round(rate)));
    else if(std::round(rate*100)<1000)r.digits=format(L"%.2f",rate);
    else if(std::round(rate*10)<1000)r.digits=format(L"%.1f",rate);
    else r.digits=format(L"%.0f",rate);
    r.unit=unit;
    r.sideTitle=down?L"RX / DOWN":L"TX / UP";r.sideValue=r.digits;r.sideUnit=unit;
    r.detail=L"ADAPTER";r.note=L"TOTAL";
}

} // namespace hud
