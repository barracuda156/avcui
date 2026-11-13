#include "xvideos.h"
#include "http.h"
#include "html.h"
#include "log.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <iterator>

using json = nlohmann::json;

namespace ytui {

using html::between;
using html::fmt_duration;
using html::meta_content;
using html::unescape;

static constexpr const char* kUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";

// The site localises its labels ("Views") and may machine-translate titles by
// Accept-Language; English keeps both as the uploader wrote them.
static std::vector<std::string> page_headers() {
    return {
        std::string("User-Agent: ") + kUserAgent,
        std::string("Referer: ") + XVideos::kSite + "/",
        "Accept: text/html,application/xhtml+xml",
        "Accept-Language: en-US,en;q=0.9",
    };
}

// Length buckets ("durf") the search page offers.
struct LengthBucket { int min, max; const char* durf; };
static const LengthBucket kBuckets[] = {
    {  0,  3, "1-3min"     },
    {  3, 10, "3-10min"    },
    { 10, 20, "10-20min"   },
    { 10,  0, "10min_more" },
    { 20,  0, "20min_more" },
};

const char* XVideos::referer()    { return "https://www.xvideos.com/"; }
const char* XVideos::user_agent() { return kUserAgent; }

std::vector<std::pair<int, int>> XVideos::duration_ranges() {
    std::vector<std::pair<int, int>> out;
    for (const auto& b : kBuckets) out.emplace_back(b.min, b.max);
    return out;
}

std::string XVideos::search_url(const std::string& query, const SearchOptions& opts, int page) {
    std::string url = std::string(kSite) + "/?k=" + Http::url_encode(query);
    if (page > 0) url += "&p=" + std::to_string(page);

    switch (opts.sort) {
        case SearchOptions::Sort::Newest:     url += "&sort=uploaddate"; break;
        case SearchOptions::Sort::Longest:    url += "&sort=length";     break;
        case SearchOptions::Sort::MostViewed: url += "&sort=views";      break;
        case SearchOptions::Sort::TopRated:   url += "&sort=rating";     break;
        default: break;
    }
    for (const auto& b : kBuckets)
        if (opts.min_minutes == b.min && opts.max_minutes == b.max) {
            url += std::string("&durf=") + b.durf;
            break;
        }
    // "hd" is 720p and up; the site's other step is 1080p and up.
    if (opts.hd_only) url += "&quality=hd";
    return url;
}

int XVideos::parse_length(const std::string& s) {
    int total = 0;
    size_t i = 0;
    while (i < s.size()) {
        if (!isdigit((unsigned char)s[i])) { i++; continue; }
        int n = 0;
        while (i < s.size() && isdigit((unsigned char)s[i])) n = n * 10 + (s[i++] - '0');
        while (i < s.size() && s[i] == ' ') i++;
        std::string unit;
        while (i < s.size() && isalpha((unsigned char)s[i])) unit += s[i++];
        if (unit == "h")                        total += n * 3600;
        else if (unit == "min")                 total += n * 60;
        else if (unit == "sec" || unit == "s")  total += n;
    }
    return total;
}

// "/video.<eid>/<slug>" -> "<eid>"; older "/video<number>/<slug>" -> "<number>".
static std::string id_from_url(const std::string& url) {
    size_t v = url.find("/video");
    if (v == std::string::npos) return "";
    v += 6;
    if (v < url.size() && url[v] == '.') v++;
    size_t end = url.find_first_of("/?#", v);
    return url.substr(v, end == std::string::npos ? std::string::npos : end - v);
}

std::vector<Video> XVideos::parse_search(const std::string& page) {
    std::vector<Video> out;
    static const std::string kBlock = "<div id=\"video_";

    // Results sit in the "mozaique" grid; anything above it is navigation.
    size_t pos = page.find("class=\"mozaique");
    pos = page.find(kBlock, pos == std::string::npos ? 0 : pos);
    while (pos != std::string::npos) {
        size_t next = page.find(kBlock, pos + kBlock.size());
        std::string b = page.substr(pos, next == std::string::npos ? 8192 : next - pos);
        pos = next;

        Video v;
        v.id = between(b, kBlock, "\"");

        size_t t = b.find("<p class=\"title\">");
        if (t == std::string::npos) continue;
        std::string href = unescape(between(b, "href=\"", "\"", t));
        if (href.rfind("/video", 0) != 0) continue;   // ad or promo tile
        v.url   = std::string(kSite) + href;
        v.title = unescape(between(b, "title=\"", "\"", t));
        if (v.id.empty()) v.id = id_from_url(href);
        if (v.id.empty() || v.title.empty()) continue;

        v.thumbnail_url = between(b, "data-src=\"", "\"");
        v.quality       = html::text(between(b, "<span class=\"video-hd-mark\">", "</span>"));

        std::string len = html::text(between(b, "<span class=\"duration\">", "</span>"));
        v.duration_seconds = parse_length(len);
        if (v.duration_seconds > 0) v.duration = len;

        // The uploader's name, inside a link to their page.
        size_t name = b.find("<span class=\"name\">");
        if (name != std::string::npos) {
            v.channel = html::text(between(b, "<span class=\"name\">", "</span>"));
            size_t a = b.rfind("<a href=\"/", name);
            std::string ch = a == std::string::npos ? "" : between(b, "<a href=\"/", "\"", a);
            if (ch.rfind("video", 0) != 0) v.channel_id = ch;
        }

        // "<span class="sprfluous"> - </span> 458.8k <span class="sprfluous">Views</span>"
        size_t views = b.find("<span class=\"sprfluous\">Views</span>");
        if (views != std::string::npos) {
            size_t open = b.rfind("</span>", views);
            if (open != std::string::npos) {
                std::string n = html::text(b.substr(open + 7, views - open - 7));
                if (!n.empty() && isdigit((unsigned char)n[0])) v.view_count = n;
            }
        }
        out.push_back(std::move(v));
    }
    return out;
}

std::vector<Video> XVideos::search(const std::string& query, int max_results,
                                   const SearchOptions& opts) {
    query_ = query;
    opts_  = opts;
    next_page_ = 0;
    exhausted_ = query.empty();
    pending_.clear();
    seen_.clear();
    return take(max_results);
}

std::vector<Video> XVideos::search_more(int count) {
    return take(count);
}

std::vector<Video> XVideos::take(int count) {
    if (count <= 0) return {};

    Http http;   // one connection for however many pages this needs
    while ((int)pending_.size() < count && !exhausted_) {
        std::string url = search_url(query_, opts_, next_page_);
        auto r = http.get(url, page_headers());
        if (!r.ok()) {
            Log::write("[xvideos] search page %d -> HTTP %ld", next_page_, r.status);
            break;   // not marked exhausted: a later call may retry the page
        }
        next_page_++;

        auto page = parse_search(r.body);
        size_t added = 0;
        for (auto& v : page)
            if (seen_.insert(v.id).second) {
                pending_.push_back(std::move(v));
                added++;
            }
        Log::write("[xvideos] %s -> %zu results, %zu new", url.c_str(), page.size(), added);
        if (added == 0) exhausted_ = true;
    }

    size_t n = std::min(pending_.size(), (size_t)count);
    std::vector<Video> out(std::make_move_iterator(pending_.begin()),
                           std::make_move_iterator(pending_.begin() + n));
    pending_.erase(pending_.begin(), pending_.begin() + n);
    return out;
}

std::optional<Video> XVideos::get_video(const std::string& url, Http* shared) {
    if (url.empty()) return std::nullopt;

    Http own;
    Http& http = shared ? *shared : own;
    auto r = http.get(url, page_headers());
    if (!r.ok()) {
        Log::write("[xvideos] detail %s -> HTTP %ld%s", url.c_str(), r.status,
                   r.status == 404 ? " (deleted?)" : "");
        return std::nullopt;
    }
    const std::string& page = r.body;

    Video v;
    v.url = url;
    v.id  = id_from_url(url);
    v.title = meta_content(page, "og:title");
    if (v.title.empty()) v.title = unescape(between(page, "setVideoTitle('", "')"));
    v.thumbnail_url = meta_content(page, "og:image");
    v.duration_seconds = atoi(meta_content(page, "og:duration").c_str());
    v.duration = fmt_duration(v.duration_seconds);
    std::string heading = between(page, "<h2 class=\"page-title\">", "</h2>");
    v.quality  = html::text(between(heading, "<span class=\"video-hd-mark\">", "</span>"));

    std::string date = between(page, "\"uploadDate\": \"", "\"");
    if (date.size() >= 10) v.upload_date = date.substr(0, 10);

    // The page's own JSON: uploader slug and tags.
    std::string up = between(page, "\"uploader_url\":\"", "\"");
    for (size_t p; (p = up.find("\\/")) != std::string::npos; ) up.erase(p, 1);
    if (!up.empty() && up[0] == '/') up.erase(0, 1);
    v.channel_id = up;
    std::string uploader = between(page, "class=\"main-uploader\">", "</li>");
    size_t name = uploader.find("<span class=\"name\">");
    if (name != std::string::npos) {
        std::string label = uploader.substr(name);
        v.channel = html::text(label.substr(0, label.find("<span class=\"user-subscribe\"")));
    }
    if (v.channel.empty()) v.channel = v.channel_id;

    std::string tags = between(page, "\"video_tags\":[", "]");
    if (!tags.empty()) {
        try {
            for (const auto& t : json::parse("[" + tags + "]"))
                if (t.is_string()) v.tags += (v.tags.empty() ? "" : ", ") + t.get<std::string>();
        } catch (const std::exception&) {}
    }

    // The HLS master; the progressive MP4s are the fallback the player also has.
    v.stream_url = between(page, "setVideoHLS('", "'");
    if (v.stream_url.empty()) v.stream_url = between(page, "setVideoUrlHigh('", "'");
    if (v.stream_url.empty()) v.stream_url = between(page, "setVideoUrlLow('", "'");

    if (v.title.empty()) {
        Log::write("[xvideos] no title for %s — page layout changed?", url.c_str());
        return std::nullopt;
    }
    Log::write("[xvideos] detail ok: '%s' dur=%s stream=%s", v.title.c_str(),
               v.duration.c_str(), v.stream_url.empty() ? "MISSING" : "ok");
    return v;
}

} // namespace ytui
