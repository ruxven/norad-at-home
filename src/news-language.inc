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
    auto normalized=words(text);
    // Score recognizable English and non-English function words instead of
    // letting one shared word (French/Spanish "police", German "in", ...)
    // decide the language. A scoreless Latin phrase (for example the excerpt
    // "Arts & music") is accepted, matching the old Windows ELS detector's
    // handling of short English text.
    auto count=[&](std::initializer_list<const wchar_t*> phrases){
        unsigned n=0;
        for(auto phrase:phrases)
            if(normalized.find(wstring(L" ")+phrase+L" ")!=wstring::npos)++n;
        return n;
    };
    const unsigned english=count({L"THE",L"WITH",L"FROM",L"AFTER",L"BEFORE",L"NEAR",L"OVER",
        L"UNDER",L"BETWEEN",L"DURING",L"INTO",L"AGAINST",L"THROUGH",L"WITHOUT",L"SAYS",
        L"REPORT",L"REPORTS",L"WARNING",L"FORECAST",L"EVACUATION",L"WINS",L"ANNOUNCES",
        L"BEGINS",L"OPENS",L"CLOSES",L"RESIDENTS",L"OFFICIALS",L"REPAIRS",L"COUNCIL",
        L"NEW",L"POLICE",L"FIRE",L"WEATHER",L"ROAD",L"STRIKE",L"COURT",L"PLAN",L"CITY",
        L"STATE",L"COUNTRY",L"WORLD",L"LOCAL",L"TODAY",L"YEAR",L"DAY",L"WEEK",
        L"IN",L"ON",L"AT",L"OF",L"AND",L"TO",L"FOR",L"IS",L"ARE",L"WAS",L"WERE",
        L"BY",L"AS",L"BUT",L"OR",L"NOT",L"ITS",L"HAS",L"HAVE",L"THIS",L"THAT"});
    const unsigned foreign=count({
        // Spanish
        L"EL",L"LA",L"LAS",L"LOS",L"UN",L"UNA",L"UNOS",L"UNAS",L"DE",L"DEL",L"EN",
        L"Y",L"QUE",L"POR",L"PARA",L"CON",L"ES",L"SON",L"SE",L"SU",L"SUS",L"AL",L"LO",
        L"COMO",L"PERO",L"LE",L"YA",L"ESTE",L"ESTA",L"ENTRE",L"CUANDO",L"MUY",L"SIN",
        L"SOBRE",L"TAMBIEN",L"HASTA",L"HAY",L"DONDE",L"DESDE",L"TODO",L"NOS",L"NI",
        L"CONTRA",L"OTROS",L"ESE",L"ESO",L"ESTOS",L"ESTAS",L"ELLOS",L"ELLAS",
        L"ALGUNOS",L"ALGUNAS",L"OTRO",L"OTRA",L"MUCHO",L"MUCHOS",L"NADA",L"POCO",L"CADA",
        // French
        L"LE",L"LES",L"DES",L"DU",L"UNE",L"ET",L"EST",L"SONT",L"DANS",L"POUR",L"PAR",
        L"SUR",L"AVEC",L"SANS",L"AU",L"AUX",L"CE",L"CES",L"CETTE",L"IL",L"ELLE",L"ILS",
        L"ELLES",L"NOUS",L"VOUS",L"JE",L"TU",L"QUI",L"QUOI",L"DONT",L"MAIS",L"OU",
        L"DONC",L"PAS",L"PLUS",L"PLUSIEURS",L"RUES",L"FERME",
        // Portuguese and Italian
        L"OS",L"AS",L"UM",L"UMA",L"DO",L"DA",L"DOS",L"DAS",L"EM",L"NO",L"NA",L"NAS",
        L"SEU",L"SUA",L"MAIS",L"MAS",L"AO",L"AOS",L"NAO",L"IL",L"GLI",L"DI",L"DELLA",
        L"DEI",L"DEGLI",L"DELLE",L"TRA",L"FRA",L"SUL",L"SULLA",L"ED",L"CHE",L"CHI",
        L"CUI",L"NON",L"SI",L"ESSERE",L"AVERE",L"HA",L"HANNO",L"DAL",L"DALLA",L"NEL",
        L"NELLA",L"ALLA",
        // German and Dutch
        L"DER",L"DIE",L"DAS",L"DEN",L"DEM",L"EIN",L"EINE",L"EINEN",L"EINEM",L"EINER",
        L"UND",L"IM",L"IST",L"SIND",L"WAR",L"MIT",L"VON",L"ZU",L"ZUM",L"ZUR",L"FUR",
        L"AUF",L"AUS",L"BEI",L"NACH",L"UBER",L"UNTER",L"NICHT",L"SICH",L"ALS",L"AUCH",
        L"ER",L"SIE",L"WIR",L"IHR",L"ICH",L"DU",L"MAN",L"WIRD",L"WURDE",L"HABEN",L"HAT",
        L"HATTE",L"DURCH",L"GEGEN",L"OHNE",L"UM",L"HET",L"VAN",L"OP",L"VOOR",L"NAAR",
        L"AAN",L"OM",L"TE",L"DAT",L"DIE",L"DIT",L"DEZE",L"NIET",L"GEEN",L"HEEFT",
        L"HEBBEN",L"WORDT",L"WORDEN",L"BIJ",L"UIT",L"OVER",L"ONDER",L"TUSSEN",L"DOOR",
        L"TEGEN",L"ZONDER",L"MAAR",L"OF",L"DAN",L"TOCH",L"OOK",L"NOG",L"AL"});
    return english>=foreign;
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
