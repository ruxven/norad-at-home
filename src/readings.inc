// Shared labels, units and formatting for samples from both operating systems.
bool PublicAddress::select(const AdapterInfo& adapter,Tick now){
    if(id==adapter.id && local==adapter.localIp)return false;
    id=adapter.id;local=adapter.localIp;address.clear();due=now;
    return true;
}
void PublicAddress::accept(wstring value,Tick now){
    address=std::move(value);
    due=now+(address.empty()?5:30)*60000;
}

static wstring decimal(double x){
    return x>=99.95? format(L"%.0f",x) : format(L"%.1f",x);
}
static void percent(Reading& r,double value,const wchar_t* name,const wchar_t* key,
                    wstring detail,wstring note){
    r.title=name;r.shortName=key;r.unit=L"%";r.percent=true;
    r.value=std::clamp(value,0.,100.);
    r.digits=format(L"%.0f",r.value);
    r.detail=detail;r.note=note;r.sideTitle=name;r.sideValue=r.digits;r.sideUnit=L"%";
}
