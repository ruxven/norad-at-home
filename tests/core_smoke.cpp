#include "hud.hpp"
#include <cstdio>
#include <iostream>

#define CHECK(test) do{if(!(test)){std::cerr<<"core_smoke failed at line "<<__LINE__<<": "<<#test<<std::endl;return 1;}}while(false)

int main(){
    using namespace hud;
    // 1. color helpers
    CHECK(rgb(1,2,3) == 0x00030201u);
    CHECK(getR(rgb(10,20,30)) == 10);
    CHECK(getG(rgb(10,20,30)) == 20);
    CHECK(getB(rgb(10,20,30)) == 30);
    // 2. enums/ranges
    CHECK(Count == 22);
    CHECK(EndMetric > Count);
    CHECK(ReadingEnd > EndMetric);
    // 3. mode/group tables
    CHECK(ModeCount == 11);
    CHECK(groupModes[RadioGroup] == RadioMode);
    // 4. reading classification
    CHECK(barGroup(LocalDate) == Clock);
    CHECK(barGroup(Uptime) == Clock);
    CHECK(barGroup(Fans) == Temperatures);
    CHECK(barGroup(Cpu) == Cpu);
    CHECK(compactInstrument(Antipode));
    CHECK(!compactInstrument(Weather));
    CHECK(mapOnly(RoadCameras));
    CHECK(!mapOnly(Weather));
    // 5. channel table
    CHECK(std::size(channels) == size_t(EndMetric-Count-1));
    CHECK(channel(Repeater).group == RadioGroup);
    // 6. bit helper
    CHECK(bit(Cpu) == 1u);
    CHECK(bit(Ram) == 2u);
    // 7. grid sizing
    Grid g{320,2,2};
    CHECK(g.width() == 640);
    CHECK(g.visibleHeight() > 0);
    // 8. place validity
    Place p; CHECK(!p.valid());
    p = {L"Tokyo", 35.6, 139.7}; CHECK(p.valid());
    // 9. format helper
    CHECK(format(L"%d-%s", 7, L"x") == std::wstring(L"7-x"));
    // 10. string basics
    CHECK(wstring(L"ok").size() == 2);
    std::puts("core_smoke_ok");
    return 0;
}
