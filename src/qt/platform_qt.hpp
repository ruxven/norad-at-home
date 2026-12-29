#pragma once

// Minimal Win32 compatibility for the shared rendering code when it is
// compiled into the Qt backend. The legacy Windows build continues to use
// the real platform headers through platform_types.hpp.
#include "platform_types.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwctype>
#include <string>

#ifndef _WIN32
using BYTE = unsigned char;
using WORD = std::uint16_t;
using DWORD = std::uint32_t;
using UINT = unsigned int;
using BOOL = int;
using LONG = std::int32_t;
using ULONG = std::uint32_t;
using ULONGLONG = unsigned long long;
using UINT_PTR = std::uintptr_t;
using WPARAM = std::uintptr_t;
using LPARAM = std::intptr_t;
using LRESULT = std::intptr_t;
using HWND = void*;
using HINSTANCE = void*;
using HMODULE = void*;
using HBITMAP = void*;
using HGDIOBJ = void*;
using HBRUSH = void*;
using HFONT = void*;
using HANDLE = void*;

#ifndef WM_APP
#define WM_APP 0x8000
#endif
#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef TRUE
#define TRUE 1
#endif

inline int MulDiv(int value,int numerator,int denominator) {
    if(!denominator)return 0;
    return int((static_cast<long long>(value)*numerator +
                (denominator>0?denominator/2:-denominator/2))/denominator);
}
inline unsigned long long GetTickCount64() {
    return static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}
inline wchar_t* CharUpperBuffW(wchar_t* text,DWORD count) {
    for(DWORD i=0;i<count && text[i];++i)text[i]=wchar_t(std::towupper(text[i]));
    return text;
}
inline wchar_t* CharLowerBuffW(wchar_t* text,DWORD count) {
    for(DWORD i=0;i<count && text[i];++i)text[i]=wchar_t(std::towlower(text[i]));
    return text;
}
inline int _wtoi(const wchar_t* text) {
    if(!text)return 0;
    int sign=1,value=0;
    while(*text==L' ' || *text==L'\t')++text;
    if(*text==L'-'){sign=-1;++text;}
    else if(*text==L'+')++text;
    while(*text>=L'0' && *text<=L'9')value=value*10+int(*text++-L'0');
    return sign*value;
}
inline int _wcsicmp(const wchar_t* a,const wchar_t* b) {
    if(a==b)return 0;
    if(!a)return -1;
    if(!b)return 1;
    while(*a && *b){
        const wchar_t ca=wchar_t(std::towlower(*a)),cb=wchar_t(std::towlower(*b));
        if(ca!=cb)return ca<cb?-1:1;
        ++a;++b;
    }
    return *a?*b?0:1:-1;
}
// The Qt build formats the short weekday used by the forecast rows. The
// rendering goldens use the Gregorian date fields, not the host locale.
inline int GetDateFormatEx(const wchar_t*,DWORD,const CalendarTime* date,
                          const wchar_t* pattern,wchar_t* out,int count,const void*) {
    if(!date || !pattern || !out || count<=0)return 0;
    static const wchar_t* shortDays[]={L"Sun",L"Mon",L"Tue",L"Wed",L"Thu",L"Fri",L"Sat"};
    static const wchar_t* longDays[]={L"Sunday",L"Monday",L"Tuesday",L"Wednesday",
                                      L"Thursday",L"Friday",L"Saturday"};
    const wchar_t* text=nullptr;
    if(std::wcscmp(pattern,L"ddd")==0)text=shortDays[date->wDayOfWeek%7];
    else if(std::wcscmp(pattern,L"dddd")==0)text=longDays[date->wDayOfWeek%7];
    else return 0;
    const int length=int(std::wcslen(text));
    if(length+1>count)return 0;
    std::wmemcpy(out,text,length+1);
    return length+1;
}
inline bool PtInRect(const RECT* r,POINT p) {
    return r && p.x>=r->left && p.x<r->right && p.y>=r->top && p.y<r->bottom;
}
inline bool IsRectEmpty(const RECT* r) {
    return !r || r->right<=r->left || r->bottom<=r->top;
}
inline bool IntersectRect(RECT* out,const RECT* a,const RECT* b) {
    if(!out || !a || !b)return false;
    out->left=std::max(a->left,b->left);
    out->top=std::max(a->top,b->top);
    out->right=std::min(a->right,b->right);
    out->bottom=std::min(a->bottom,b->bottom);
    if(IsRectEmpty(out)){*out=RECT{};return false;}
    return true;
}
inline bool UnionRect(RECT* out,const RECT* a,const RECT* b) {
    if(!out || !a || !b)return false;
    out->left=std::min(a->left,b->left);
    out->top=std::min(a->top,b->top);
    out->right=std::max(a->right,b->right);
    out->bottom=std::max(a->bottom,b->bottom);
    return true;
}
#endif