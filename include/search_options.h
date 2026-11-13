#pragma once
// ─── Search sort and filters ──────────────────────────────────────────────────
// What a front end may ask of a provider's search, and what each provider can
// actually do. The sites differ a lot:
//
//   Pornhub  URL parameters on its search page, which yt-dlp keeps while it
//            pages: o=mr|lg|mv|tr (sort), hd=1, min_duration / max_duration
//            (minutes, in steps of 10/20/30 only).
//   MissAV   Recombee search takes a ReQL filter over item properties
//            (is_uncensored_leak, duration, has_english_subtitle, ...). Paging
//            ("next items") keeps it. It has no sort: results are ranked by
//            relevance, and its booster did not visibly change that.
//   XVideos  URL parameters on its search page, kept on every page:
//            sort=uploaddate|length|views|rating, quality=hd (720p and up),
//            and durf= for length, which is one of five fixed buckets
//            (1-3, 3-10, 10-20 minutes, over 10, over 20).
//
// The default-constructed options mean "as before": relevance, no filters.

#include <string>
#include <utility>
#include <vector>

namespace ytui {

struct SearchOptions {
    enum class Sort { Relevance, Newest, Longest, MostViewed, TopRated };
    enum class Uncensored { Any, Only, Exclude };

    Sort       sort = Sort::Relevance;
    Uncensored uncensored = Uncensored::Any;
    int  min_minutes = 0;          // 0 = no lower bound
    int  max_minutes = 0;          // 0 = no upper bound
    bool english_subtitles = false;
    bool hd_only = false;

    bool is_default() const {
        return sort == Sort::Relevance && uncensored == Uncensored::Any &&
               min_minutes == 0 && max_minutes == 0 && !english_subtitles && !hd_only;
    }
};

// Which of the options a provider honours; a UI disables the rest.
struct SearchCaps {
    bool sort_newest = false, sort_longest = false;
    bool sort_most_viewed = false, sort_top_rated = false;
    bool uncensored = false;
    bool duration = false;
    // The (min, max) minute bounds the site can express, 0 meaning unbounded.
    // Empty: any bounds (MissAV). Pornhub knows 10/20/30 minutes only;
    // XVideos has fixed buckets that a min/max pair names exactly.
    std::vector<std::pair<int, int>> duration_ranges;
    bool english_subtitles = false;
    bool hd_only = false;
};

} // namespace ytui
