#pragma once
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "strings.hpp"

namespace hud {
// Small read-only XML DOM used by neutral feed parsers. It supports the
// subset emitted by RSS, FAA TFR and NASA DSN feeds: elements, attributes,
// text/CDATA, comments, processing instructions and standard/numeric entities.
struct XmlNode {
    std::wstring name;      // local name
    std::wstring qname;     // original qualified name
    std::map<std::wstring, std::wstring> attrs;
    std::vector<std::unique_ptr<XmlNode>> children;
    std::wstring text;      // direct text/CDATA content

    const std::wstring* attr(const wchar_t* key) const {
        auto it = attrs.find(key);
        return it == attrs.end() ? nullptr : &it->second;
    }
    std::wstring attrValue(const wchar_t* key) const {
        auto it = attrs.find(key);
        return it == attrs.end() ? std::wstring{} : it->second;
    }
};

inline std::wstring xmlDecodeEntities(const std::wstring& raw) {
    std::wstring out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != L'&') { out.push_back(raw[i]); continue; }
        auto semi = raw.find(L';', i + 1);
        if (semi == std::wstring::npos || semi - i > 12) { out.push_back(raw[i]); continue; }
        auto entity = raw.substr(i + 1, semi - i - 1);
        bool decoded = true;
        if (entity == L"amp") out.push_back(L'&');
        else if (entity == L"lt") out.push_back(L'<');
        else if (entity == L"gt") out.push_back(L'>');
        else if (entity == L"quot") out.push_back(L'"');
        else if (entity == L"apos") out.push_back(L'\'');
        else if (!entity.empty() && entity[0] == L'#') {
            unsigned long code = 0;
            try {
                size_t used = 0;
                const bool hex = entity.size() > 1 && (entity[1] == L'x' || entity[1] == L'X');
                const auto digits = entity.substr(hex ? 2 : 1);
                if (digits.empty()) decoded = false;
                else {
                    code = std::stoul(digits, &used, hex ? 16 : 10);
                    if (used != digits.size() || code > 0x10ffff) decoded = false;
                }
            } catch (...) { decoded = false; }
            if (decoded) {
                if (sizeof(wchar_t) == 2 && code >= 0x10000) {
                    code -= 0x10000;
                    out.push_back(wchar_t(0xd800 + (code >> 10)));
                    out.push_back(wchar_t(0xdc00 + (code & 0x3ff)));
                } else out.push_back(wchar_t(code));
            }
        } else decoded = false;
        if (decoded) i = semi;
        else out.push_back(raw[i]);
    }
    return out;
}

class XmlParser {
public:
    explicit XmlParser(const std::string& bytes) {
        // Input comes from HTTP feeds and is converted strictly; invalid byte
        // sequences terminate parsing instead of leaking replacement glyphs.
        text = wideFromUtf8(bytes);
    }
    std::unique_ptr<XmlNode> parse() {
        auto root = std::make_unique<XmlNode>();
        root->name = L"#document";
        std::vector<XmlNode*> stack{root.get()};
        size_t pos = 0;
        const size_t n = text.size();
        while (pos < n) {
            if (text[pos] != L'<') {
                size_t end = text.find(L'<', pos);
                if (end == std::wstring::npos) end = n;
                if (stack.size() > 1) stack.back()->text += xmlDecodeEntities(text.substr(pos, end - pos));
                pos = end;
                continue;
            }
            if (text.compare(pos, 4, L"<!--") == 0) {
                auto end = text.find(L"-->", pos + 4);
                if (end == std::wstring::npos) return nullptr;
                pos = end + 3;
                continue;
            }
            if (text.compare(pos, 9, L"<![CDATA[") == 0) {
                auto end = text.find(L"]]>", pos + 9);
                if (end == std::wstring::npos) return nullptr;
                if (stack.size() > 1) stack.back()->text += text.substr(pos + 9, end - pos - 9);
                pos = end + 3;
                continue;
            }
            if (text.compare(pos, 2, L"<?") == 0) {
                auto end = text.find(L"?>", pos + 2);
                if (end == std::wstring::npos) return nullptr;
                pos = end + 2;
                continue;
            }
            if (text.compare(pos, 2, L"<!") == 0) {
                auto end = text.find(L'>', pos + 2);
                if (end == std::wstring::npos) return nullptr;
                pos = end + 1;
                continue;
            }
            if (text.compare(pos, 2, L"</") == 0) {
                auto end = text.find(L'>', pos + 2);
                if (end == std::wstring::npos) return nullptr;
                auto name = text.substr(pos + 2, end - pos - 2);
                if (stack.size() > 1 && stack.back()->qname == name) stack.pop_back();
                pos = end + 1;
                continue;
            }
            auto end = text.find(L'>', pos + 1);
            if (end == std::wstring::npos) return nullptr;
            std::wstring inside = text.substr(pos + 1, end - pos - 1);
            bool selfClose = false;
            if (!inside.empty() && inside.back() == L'/') { selfClose = true; inside.pop_back(); }
            size_t i = 0;
            while (i < inside.size() && !isSpaceChar(inside[i])) ++i;
            if (i == 0) { pos = end + 1; continue; }
            auto node = std::make_unique<XmlNode>();
            node->qname = inside.substr(0, i);
            auto colon = node->qname.find(L':');
            node->name = colon == std::wstring::npos ? node->qname : node->qname.substr(colon + 1);
            while (i < inside.size()) {
                while (i < inside.size() && isSpaceChar(inside[i])) ++i;
                size_t keyStart = i;
                while (i < inside.size() && !isSpaceChar(inside[i]) && inside[i] != L'=') ++i;
                if (i == keyStart) { ++i; continue; }
                auto key = inside.substr(keyStart, i - keyStart);
                while (i < inside.size() && isSpaceChar(inside[i])) ++i;
                if (i >= inside.size() || inside[i] != L'=') {
                    node->attrs[key] = L"";
                    continue;
                }
                ++i;
                while (i < inside.size() && isSpaceChar(inside[i])) ++i;
                if (i >= inside.size()) break;
                wchar_t quote = inside[i];
                if (quote != L'"' && quote != L'\'') {
                    size_t valStart = i;
                    while (i < inside.size() && !isSpaceChar(inside[i])) ++i;
                    node->attrs[key] = xmlDecodeEntities(inside.substr(valStart, i - valStart));
                    continue;
                }
                ++i;
                size_t valStart = i;
                while (i < inside.size() && inside[i] != quote) ++i;
                node->attrs[key] = xmlDecodeEntities(inside.substr(valStart, i - valStart));
                if (i < inside.size()) ++i;
            }
            XmlNode* raw = node.get();
            stack.back()->children.push_back(std::move(node));
            if (!selfClose) stack.push_back(raw);
            pos = end + 1;
        }
        if (root->children.empty()) return nullptr;
        return std::move(root->children.front());
    }
    bool ok = true;
private:
    std::wstring text;
    static bool isSpaceChar(wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n'; }
};

inline std::unique_ptr<XmlNode> parseXml(const std::string& bytes) {
    if (bytes.empty()) return nullptr;
    XmlParser parser(bytes);
    return parser.parse();
}
} // namespace hud
