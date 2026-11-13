#pragma once
// ─── Content provider abstraction ─────────────────────────────────────────────
// Backends with genuinely different shapes, which is what this interface has
// to absorb:
//
//   Pornhub — yt-dlp. Search is `--flat-playlist` and returns only id/title/url,
//             so metadata needs a second pass. mpv resolves the stream itself
//             (--ytdl=yes) because the site serves HLS whose segment URLs go
//             stale if pre-resolved.
//   MissAV  — native (src/missav.cpp). Search is a signed JSON API; detail is
//             one page fetch. Yields a direct HLS manifest URL, so mpv gets it
//             with --ytdl=no and no yt-dlp is involved at all. Both its CDNs
//             hotlink-protect, so playback and thumbnails need site headers.
//   XVideos  — native (src/xvideos.cpp). Search is the site's own result page,
//             which already carries thumbnails and lengths; detail is one page
//             fetch yielding an HLS manifest. Nothing is protected: stock
//             libcurl, mpv and ffmpeg all read it as is.

#include "types.h"
#include "pornhub.h"
#include "missav.h"
#include "xvideos.h"
#include "http.h"
#include "hls_proxy.h"
#include "search_options.h"
#include "log.h"
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <memory>
#include <sys/types.h>
#include <unistd.h>

namespace ytui {

// Browser User-Agent for image CDNs that reject non-browser fetches. Same
// literal as Thumbnails::kUserAgent in thumbs.h.
inline constexpr const char* kBrowserUserAgent =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/122.0.0.0 Safari/537.36";

class Provider {
public:
    virtual ~Provider() = default;

    virtual const char* name() const = 0;
    virtual std::vector<Video> search(const std::string& query, int max_results,
                                      const std::string& cookie_args) = 0;

    // Sort and filters for the following search() and its search_more()
    // pages. Options outside caps() are ignored. Default: as before.
    void set_search_options(const SearchOptions& o) { options_ = o; }
    const SearchOptions& search_options() const { return options_; }
    virtual SearchCaps search_caps() const = 0;

    // The next `count` results of the most recent search() (infinite scroll).
    // Empty when there are no more. Blocking; same thread rules as search().
    virtual std::vector<Video> search_more(int count, const std::string& cookie_args) = 0;

    // True when search() already returns thumbnails/durations, making the
    // background enrichment pass unnecessary.
    virtual bool search_is_complete() const = 0;

    // Background metadata pass. Blocking — call from a worker thread.
    // on_spawn receives a child pid when the implementation forks one, so the
    // caller can kill it to cancel; implementations with no child never call it.
    virtual void enrich(const std::vector<std::string>& urls,
                        const std::string& cookie_args,
                        const std::function<void(Video)>& on_item,
                        const std::function<void(pid_t)>& on_spawn,
                        const std::atomic<bool>& cancel) = 0;

    // Make `v` playable, fetching if needed. Blocking, called at play time.
    // Returns false if no playable URL could be produced.
    virtual bool resolve_playback(Video& v) = 0;

    // What mpv should be handed, and how.
    virtual std::string play_url(const Video& v) const = 0;
    virtual bool direct_stream() const = 0;              // true -> --ytdl=no
    virtual std::vector<std::string> mpv_args() const = 0;

    // Referer this provider's image CDN expects.
    virtual const char* thumb_referer() const = 0;

    // Raw HTTP headers a non-mpv player (ffmpeg/GStreamer) must send to the
    // stream CDN. Empty when the stream needs none.
    virtual std::vector<std::string> stream_headers() const = 0;
    // User-Agent the thumbnail CDN expects (paired with thumb_referer()).
    virtual const char* thumb_user_agent() const = 0;

    // Uploader/channel page, or "" if the provider has no such concept.
    virtual std::string channel_url(const Video& v) const = 0;

    static std::unique_ptr<Provider> make(const std::string& name);
    static bool valid(const std::string& name) {
        return name == "pornhub" || name == "missav" || name == "xvideos";
    }

protected:
    SearchOptions options_;
};

// ─── Pornhub (yt-dlp) ─────────────────────────────────────────────────────────
class PornhubProvider : public Provider {
public:
    const char* name() const override { return "pornhub"; }

    std::vector<Video> search(const std::string& q, int n,
                              const std::string& cookies) override {
        auto r = backend_.search(q, n, cookies, 0, options_);
        query_ = q;
        opts_  = options_;   // pages continue with what page 1 used
        next_  = (int)r.size();
        return r;
    }
    SearchCaps search_caps() const override {
        SearchCaps c;
        c.sort_newest = c.sort_longest = c.sort_most_viewed = c.sort_top_rated = true;
        c.duration = true;
        // The site's 10/20/30-minute steps, as a lower bound, an upper bound
        // or both.
        for (int lo : {0, 10, 20, 30})
            for (int hi : {0, 10, 20, 30})
                if ((lo || hi) && (hi == 0 || lo < hi)) c.duration_ranges.emplace_back(lo, hi);
        c.hd_only = true;
        return c;
    }
    // yt-dlp pages the site's search itself; asking for a later slice of the
    // same playlist is all paging takes.
    std::vector<Video> search_more(int count, const std::string& cookies) override {
        if (query_.empty()) return {};
        auto r = backend_.search(query_, count, cookies, next_, opts_);
        next_ += (int)r.size();
        return r;
    }
    bool search_is_complete() const override { return false; }   // flat stubs only

    void enrich(const std::vector<std::string>& urls, const std::string& cookies,
                const std::function<void(Video)>& on_item,
                const std::function<void(pid_t)>& on_spawn,
                const std::atomic<bool>& cancel) override {
        backend_.enrich(urls, cookies, on_item, on_spawn, cancel);
    }

    // Nothing to do: mpv drives yt-dlp just-in-time.
    bool resolve_playback(Video& v) override { return !v.url.empty(); }
    std::string play_url(const Video& v) const override { return v.url; }
    bool direct_stream() const override { return false; }
    std::vector<std::string> mpv_args() const override { return {}; }
    const char* thumb_referer() const override { return "https://www.pornhub.com/"; }
    std::vector<std::string> stream_headers() const override { return {}; }
    const char* thumb_user_agent() const override { return kBrowserUserAgent; }

    std::string channel_url(const Video& v) const override {
        // The extractor gives an uploader name, not an opaque channel id.
        return v.channel.empty() ? "" : "https://www.pornhub.com/users/" + v.channel;
    }

private:
    Pornhub       backend_;
    std::string   query_;
    SearchOptions opts_;
    int         next_ = 0;   // index of the first result not yet fetched
};

// ─── MissAV (native) ──────────────────────────────────────────────────────────
class MissavProvider : public Provider {
public:
    const char* name() const override { return "missav"; }

    std::vector<Video> search(const std::string& q, int n,
                              const std::string&) override {
        auto r = backend_.search(q, n, options_);
        // Recombee is asked for item properties; whether it returns them is its
        // decision, so this is measured per search rather than assumed.
        complete_ = !r.empty();
        for (const auto& v : r)
            if (v.thumbnail_url.empty()) { complete_ = false; break; }
        return r;
    }
    std::vector<Video> search_more(int count, const std::string&) override {
        return backend_.search_more(count);
    }
    SearchCaps search_caps() const override {
        SearchCaps c;
        c.uncensored = true;
        c.duration = true;
        c.english_subtitles = true;
        return c;
    }
    bool search_is_complete() const override { return complete_; }

    // No child process: each item is one HTTPS GET on a keep-alive handle.
    // Cancellation is checked between items, bounded by the 30s HTTP timeout.
    void enrich(const std::vector<std::string>& urls, const std::string&,
                const std::function<void(Video)>& on_item,
                const std::function<void(pid_t)>&,
                const std::atomic<bool>& cancel) override {
        // One Http for the whole slice: the connection to missav.ws is reused
        // across every item, which is the entire point of not shelling out.
        Http http;
        http.impersonate(MissAV::impersonate_target());
        for (const auto& u : urls) {
            if (cancel.load()) return;
            auto v = backend_.get_video(u, &http);
            if (v && on_item) on_item(*v);
        }
    }

    bool resolve_playback(Video& v) override {
        if (!v.stream_url.empty()) return true;   // enrichment already got it

        // Only reached when the entry was never enriched — played straight from
        // a fresh search, or replayed from history/a playlist (which store the
        // page URL only).
        //
        // Retried, because a single attempt is not reliable here: missav rate
        // limits, and the enrichment workers may be mid-sweep against the same
        // host. A transient 403 must not surface to the user as a hard failure.
        // Runs on the UI thread, so the timeout is shortened and the attempts
        // bounded — worst case is ~25s, and the common failure (an immediate
        // 403) retries in well under a second.
        if (!resolve_http_) {
            resolve_http_ = std::make_unique<Http>();
            resolve_http_->impersonate(MissAV::impersonate_target());
            resolve_http_->set_timeout(10);
        }
        for (int attempt = 1; attempt <= 3; attempt++) {
            if (attempt > 1) usleep(300000 * (useconds_t)(attempt - 1));
            auto full = backend_.get_video(v.url, resolve_http_.get());
            if (full && !full->stream_url.empty()) {
                v.stream_url = full->stream_url;
                if (v.thumbnail_url.empty()) v.thumbnail_url = full->thumbnail_url;
                if (v.duration.empty())      v.duration      = full->duration;
                if (attempt > 1)
                    Log::write("[missav] resolve succeeded on attempt %d", attempt);
                return true;
            }
            Log::write("[missav] resolve attempt %d/3 failed for %s",
                       attempt, v.url.c_str());
        }
        return false;
    }

    // The stream CDN refuses any TLS fingerprint but a browser's, which mpv and
    // ffmpeg cannot present — so the player reads the manifest and segments
    // through the loopback proxy, which fetches them impersonating one and
    // adds the Referer/Origin the CDN also wants. No player headers needed.
    std::string play_url(const Video& v) const override {
        return HlsProxy::wrap(v.stream_url, MissAV::http_headers(),
                              MissAV::impersonate_target());
    }
    bool direct_stream() const override { return true; }
    std::vector<std::string> mpv_args() const override { return {}; }
    const char* thumb_referer() const override { return MissAV::referer(); }
    std::vector<std::string> stream_headers() const override { return {}; }
    const char* thumb_user_agent() const override { return MissAV::user_agent(); }
    std::string channel_url(const Video&) const override { return ""; }

private:
    MissAV backend_;
    bool   complete_ = false;
    // Keep-alive handle for the interactive resolve path. UI-thread only —
    // enrich() runs on workers and builds its own, so this is never shared.
    std::unique_ptr<Http> resolve_http_;
};

// ─── XVideos (native) ─────────────────────────────────────────────────────────
class XvideosProvider : public Provider {
public:
    const char* name() const override { return "xvideos"; }

    std::vector<Video> search(const std::string& q, int n,
                              const std::string&) override {
        return backend_.search(q, n, options_);
    }
    std::vector<Video> search_more(int count, const std::string&) override {
        return backend_.search_more(count);
    }
    SearchCaps search_caps() const override {
        SearchCaps c;
        c.sort_newest = c.sort_longest = c.sort_most_viewed = c.sort_top_rated = true;
        c.duration = true;
        c.duration_ranges = XVideos::duration_ranges();
        c.hd_only = true;
        return c;
    }
    // Every result block carries thumbnail, length and uploader.
    bool search_is_complete() const override { return true; }

    // Only reached for rows missing details, which search does not produce.
    void enrich(const std::vector<std::string>& urls, const std::string&,
                const std::function<void(Video)>& on_item,
                const std::function<void(pid_t)>&,
                const std::atomic<bool>& cancel) override {
        Http http;
        for (const auto& u : urls) {
            if (cancel.load()) return;
            auto v = backend_.get_video(u, &http);
            if (v && on_item) on_item(*v);
        }
    }

    // Always from the page, even when `v` already has a stream URL: its token
    // expires within hours, so one kept from an earlier play may be refused.
    bool resolve_playback(Video& v) override {
        if (!resolve_http_) {
            resolve_http_ = std::make_unique<Http>();
            resolve_http_->set_timeout(10);
        }
        for (int attempt = 1; attempt <= 2; attempt++) {
            auto full = backend_.get_video(v.url, resolve_http_.get());
            if (full && !full->stream_url.empty()) {
                v.stream_url = full->stream_url;
                if (v.thumbnail_url.empty()) v.thumbnail_url = full->thumbnail_url;
                if (v.duration_seconds <= 0) {
                    v.duration_seconds = full->duration_seconds;
                    v.duration         = full->duration;
                }
                if (v.channel.empty()) {
                    v.channel    = full->channel;
                    v.channel_id = full->channel_id;
                }
                return true;
            }
            Log::write("[xvideos] resolve attempt %d/2 failed for %s", attempt, v.url.c_str());
        }
        return false;
    }

    // The manifest goes to the player unproxied: the CDN checks nothing.
    std::string play_url(const Video& v) const override { return v.stream_url; }
    bool direct_stream() const override { return true; }
    std::vector<std::string> mpv_args() const override { return {}; }
    const char* thumb_referer() const override { return XVideos::referer(); }
    std::vector<std::string> stream_headers() const override { return {}; }
    const char* thumb_user_agent() const override { return XVideos::user_agent(); }
    std::string channel_url(const Video& v) const override {
        return v.channel_id.empty() ? "" : std::string(XVideos::kSite) + "/" + v.channel_id;
    }

private:
    XVideos backend_;
    // Keep-alive handle for the resolve path; enrich() builds its own.
    std::unique_ptr<Http> resolve_http_;
};

inline std::unique_ptr<Provider> Provider::make(const std::string& name) {
    if (name == "missav") return std::make_unique<MissavProvider>();
    if (name == "xvideos") return std::make_unique<XvideosProvider>();
    return std::make_unique<PornhubProvider>();
}

} // namespace ytui
