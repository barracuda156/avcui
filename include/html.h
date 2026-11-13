#pragma once
// ─── HTML scraping helpers ────────────────────────────────────────────────────
// Shared by the native providers that read video pages (MissAV, XVideos).
// Deliberately string scanning rather than std::regex: libstdc++'s regex
// recurses per character and can exhaust the stack on a full page.

#include <string>
#include <cstdio>

namespace ytui {
namespace html {

// Encode a Unicode code point as UTF-8.
inline void append_utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
        out += (char)cp;
    } else if (cp < 0x800) {
        out += (char)(0xC0 | (cp >> 6));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += (char)(0xE0 | (cp >> 12));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        out += (char)(0xF0 | (cp >> 18));
        out += (char)(0x80 | ((cp >> 12) & 0x3F));
        out += (char)(0x80 | ((cp >> 6) & 0x3F));
        out += (char)(0x80 | (cp & 0x3F));
    }
}

// HTML entity decode: named plus NUMERIC forms.
//
// Numeric matters here. Titles come back with &#039; — zero-padded decimal —
// which a fixed table of "&#39;" misses entirely, and the raw entity then shows
// up in the UI. Any &#N; / &#xN; is handled rather than enumerated.
inline std::string unescape(const std::string& in) {
    struct Ent { const char* name; const char* rep; };
    static const Ent ents[] = {
        {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""},
        {"&apos;", "'"}, {"&nbsp;", " "},
    };

    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ) {
        if (in[i] != '&') { out += in[i++]; continue; }

        size_t semi = in.find(';', i);
        if (semi == std::string::npos || semi - i > 10) { out += in[i++]; continue; }
        std::string ent = in.substr(i, semi - i + 1);

        if (ent.size() > 3 && ent[1] == '#') {
            unsigned cp = 0;
            bool ok = false;
            if (ent[2] == 'x' || ent[2] == 'X')
                ok = sscanf(ent.c_str() + 3, "%x", &cp) == 1;
            else
                ok = sscanf(ent.c_str() + 2, "%u", &cp) == 1;
            if (ok && cp) { append_utf8(out, cp); i = semi + 1; continue; }
        }

        bool matched = false;
        for (const auto& e : ents) {
            if (ent == e.name) { out += e.rep; i = semi + 1; matched = true; break; }
        }
        // &amp; last: decoding it early would let "&amp;lt;" become "<".
        if (!matched && ent == "&amp;") { out += '&'; i = semi + 1; matched = true; }
        if (!matched) out += in[i++];
    }
    return out;
}

// Locate the <meta> element whose property/name is `key`, then read its
// content="". Done by bounding the tag rather than with one big regex, because
// attribute order is not guaranteed and content may itself contain '>' escapes.
inline std::string meta_content(const std::string& page, const std::string& key) {
    size_t search_from = 0;
    while (true) {
        size_t k = page.find(key, search_from);
        if (k == std::string::npos) return "";
        search_from = k + key.size();

        size_t open = page.rfind("<meta", k);
        if (open == std::string::npos) continue;
        size_t close = page.find('>', k);
        if (close == std::string::npos) return "";
        // The key must belong to THIS tag, not an earlier one.
        if (close < k || open > k) continue;

        std::string tag = page.substr(open, close - open);
        size_t c = tag.find("content=");
        if (c == std::string::npos) continue;
        c += 8;
        if (c >= tag.size()) continue;
        char q = tag[c];
        if (q != '"' && q != '\'') continue;
        size_t end = tag.find(q, c + 1);
        if (end == std::string::npos) continue;
        return unescape(tag.substr(c + 1, end - c - 1));
    }
}

// The text between the first `open` at or after `from` and the next `close`,
// or "" when either is missing.
inline std::string between(const std::string& s, const std::string& open,
                           const std::string& close, size_t from = 0) {
    size_t a = s.find(open, from);
    if (a == std::string::npos) return "";
    a += open.size();
    size_t b = s.find(close, a);
    if (b == std::string::npos) return "";
    return s.substr(a, b - a);
}

// Visible text of a markup fragment: tags dropped, entities decoded,
// whitespace runs collapsed and trimmed.
inline std::string text(const std::string& fragment) {
    std::string raw;
    bool in_tag = false;
    for (char c : fragment) {
        if (c == '<') in_tag = true;
        else if (c == '>') { in_tag = false; raw += ' '; }
        else if (!in_tag) raw += c;
    }
    std::string out;
    for (char c : unescape(raw)) {
        bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        if (!space) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

inline std::string fmt_duration(int secs) {
    if (secs <= 0) return "";
    int h = secs / 3600, m = (secs % 3600) / 60, s = secs % 60;
    char buf[32];
    if (h > 0) snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    else       snprintf(buf, sizeof(buf), "%d:%02d", m, s);
    return buf;
}

} // namespace html
} // namespace ytui
