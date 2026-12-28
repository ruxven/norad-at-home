// Check the text that will be shown, not the language of the UI or the
// country being viewed. The Windows build used Microsoft's offline ELS
// detector; the platform-neutral build uses script/wording heuristics and
// never sends article text anywhere.
namespace newsLanguage {
enum class Match { Unknown, English, Other };

Match tag(wstring code){
    code.resize(std::min(code.size(),code.find_first_of(L"-_")));
    lowerInPlace(code);
    if(code.empty() || code==L"und" || code==L"mul")return Match::Unknown;
    return code==L"en" || code==L"eng" || code==L"english"?Match::English:Match::Other;
}

bool english(const wstring& text){
    if(text.empty())return false;
    // Reject clearly non-Latin scripts first. The old ELS detector recognised
    // these reliably; treating them as Unknown would let a short foreign
    // title pass the English word heuristic below only rarely, but rejecting
    // them keeps the local feed filter conservative.
    bool latin=false;
    for(auto ch:text){
        if((ch>=L'A'&&ch<=L'Z')||(ch>=L'a'&&ch<=L'z')||(ch>=0x00c0&&ch<=0x02af))latin=true;
        if(ch>=0x0370 && isAlphaW(ch))return false;
    }
    if(!latin)return false;
    return contains(words(text),{L"THE",L"WITH",L"FROM",L"AFTER",L"BEFORE",L"NEAR",L"OVER",
        L"UNDER",L"BETWEEN",L"DURING",L"INTO",L"AGAINST",L"THROUGH",L"WITHOUT",L"SAYS",
        L"REPORT",L"REPORTS",L"WARNING",L"FORECAST",L"EVACUATION",L"WINS",L"ANNOUNCES",
        L"BEGINS",L"OPENS",L"CLOSES",L"RESIDENTS",L"OFFICIALS",L"REPAIRS",L"COUNCIL",
        L"NEW",L"POLICE",L"FIRE",L"WEATHER",L"ROAD",L"STRIKE",L"COURT",L"PLAN",L"CITY",
        L"STATE",L"COUNTRY",L"WORLD",L"LOCAL",L"TODAY",L"YEAR",L"DAY",L"WEEK"});
}

// A cluster can link to coverage in several languages. Require an English
// majority or tie among tagged sources, and retain the original links.
bool eligible(const J& story){
    if(tag(str(story,"language"))==Match::Other)return false;
    unsigned english=0,other=0;
    for(auto& article:arr(at(story,"articles"))){
        auto kind=tag(str(article,"language"));
        if(kind==Match::English)++english;
        if(kind==Match::Other)++other;
    }
    // A single mislabeled outlet in a foreign-language cluster isn't
    // enough evidence. Untagged stories still have to pass the text test.
    return english>=other;
}
}
