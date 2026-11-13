#pragma once
// ─── Native XVideos provider ──────────────────────────────────────────────────
// No yt-dlp, and unlike MissAV no curl-impersonate: the site, its image CDN and
// its stream CDN all answer stock libcurl, with no Referer or fingerprint check.
//
//   SEARCH  The site's search page, scraped. Every result block carries id,
//           title, thumbnail, length, resolution, uploader and views, so no
//           per-video fetch is needed. yt-dlp has no extractor for these
//           pages, which is why search is native at all.
//   DETAIL  One page fetch: <meta> tags, the page's JSON and the player's
//           html5player.setVideoHLS() call, which holds the master playlist.
//   PLAY    That master playlist, read by the player directly. Its URL carries
//           a token that expires after a few hours, so it is taken from the
//           page again for every play rather than kept.
//
// Search parameters were checked against the live site and EchterAlsFake's
// unofficial-api-for-xvideos (AGPL-3.0). No code is taken from it.
//
// BUILD: needs libcurl only.

#include "types.h"
#include "search_options.h"
#include <string>
#include <vector>
#include <set>
#include <utility>
#include <optional>

namespace ytui {

class XVideos {
public:
    // First `max_results` results for `query`. Later pages through
    // search_more() continue with the same query and options.
    std::vector<Video> search(const std::string& query, int max_results = 20,
                              const SearchOptions& opts = {});

    // The next `count` results of the last search(). Empty when exhausted.
    std::vector<Video> search_more(int count);

    // Search page URL; `page` counts from 0.
    static std::string search_url(const std::string& query, const SearchOptions& opts,
                                  int page);

    // The site filters length by fixed buckets only. These are the (min, max)
    // minute pairs it can express (0 = unbounded); any other pair is ignored.
    static std::vector<std::pair<int, int>> duration_ranges();

    // Full metadata + the HLS master playlist URL for one video page.
    // Pass an Http to reuse its connection across a batch.
    std::optional<Video> get_video(const std::string& url, class Http* http = nullptr);

    // ── exposed for the --xvideos-test harness ───────────────────────────────
    // Result blocks of one search page.
    static std::vector<Video> parse_search(const std::string& page);
    // "29 min", "7 h 22 min", "77 sec" -> seconds (0 if unparseable).
    static int parse_length(const std::string& s);

    static const char* referer();
    static const char* user_agent();

    static constexpr const char* kSite = "https://www.xvideos.com";

private:
    // Hand out `count` results, fetching further pages as needed.
    std::vector<Video> take(int count);

    std::string   query_;
    SearchOptions opts_;
    int  next_page_ = 0;
    bool exhausted_ = false;
    std::vector<Video>    pending_;   // fetched, not yet handed out
    // Past its last page the site serves the last page again, so a page that
    // adds nothing new is the end.
    std::set<std::string> seen_;
};

} // namespace ytui
