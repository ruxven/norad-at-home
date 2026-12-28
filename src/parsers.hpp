#pragma once
#include "instruments.hpp"
namespace hud {
// Pure feed readers shared by data.cpp (network wrappers) and parsers.cpp.
int flightRadius(bool regional,int density);
AircraftFeed readAircraft(const string& body,bool regional,int density,const Place* origin);
MarineFeed readMarine(const string& body,const Place& center,Tick utc,const vector<unsigned>* cruise,
    size_t capacity=mapFeedLimit,int radius=MarineGrid::radius,bool searchOnly=false);
}
