// Fake HTTP only: run the same query generation, JSON handling and automatic selection as the plugin.
#include "cover.h"
#include "util.h"
#include "web.h"

#include <cstdio>

#ifdef _WIN32
HINSTANCE g_hModule = nullptr;
#endif

namespace {
int calls = 0, checks = 0, failures = 0;
bool cancelled = false;
std::function<web::Response(std::string)> reply;
void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) { ++failures; std::printf("FAILED: %s\n", what); }
}
std::string Find(const Config& cfg, const TrackInfo& t, std::string json, std::string require = {}) {
    calls = 0;
    reply = [&](std::string url) -> web::Response {
        if (url.find("accounts.spotify.com") != std::string::npos) return {200, R"json({"access_token":"fake"})json"};
        if (url == "https://coverartarchive.org/release/123")
            return {200, R"json({"images":[{"thumbnails":{"500":"https://ok"}}]})json"};
        if (url.find(require) == std::string::npos) return {200, "{}"};
        return {200, json};
    };
    return LookupOnline(t, cfg).url;
}
}  // namespace

namespace web {
bool Cancelled() { return cancelled; }
Response Request(const std::wstring&, const std::wstring& url, const std::vector<std::wstring>&, const std::string& body, size_t) {
    ++calls;
    return reply(util::ToUtf8(url) + body);
}
}  // namespace web

// Synthetic metadata only. No account, local library or network access required.
int main() {
    Config cfg;
    cfg.srcItunes = cfg.srcBandcamp = cfg.srcMusicBrainz = false;
    TrackInfo t;
    t.artist = L"РУВВА41 & Тило42";
    t.title = L"Тема53";
    const std::string hits = R"json({"data":[
        {"artist":{"name":"Ruvva41"},"title":"Other","cover_xl":"https://wrong"},
        {"artist":{"name":"Ruvva41"},"title":"Tema53","cover_big":"https://partial"},
        {"artist":{"name":"Tilo42, Ruvva41"},"title":"Tema53","album":{"title":"Other","cover_xl":"https://ok"}}
    ]})json";
    Check(Find(cfg, t, hits) == "https://ok" && calls == 1, "full credits beat partial, order and delimiters differ");
    Check(Find(cfg, t, hits, util::UrlEncode("ruvva41 tema53")) == "https://ok" && calls <= 5,
          "server only finds Latin title and lead artist");
    Check(Find(cfg, t, hits, util::UrlEncode("ruvva41 Тема53")) == "https://ok", "Latin artist only");
    Check(Find(cfg, t, hits, util::UrlEncode("РУВВА41 tema53")) == "https://ok", "Latin title only");
    Check(t.artist == L"РУВВА41 & Тило42" && t.title == L"Тема53", "original tags preserved");
    for (auto artist : {L"Тило42;Рувва41", L"Рувва41,  Тило42", L"Рувва41 feat. Тило42", L"Ruvva41 & Tilo42", L"Тило42 ft. Ruvva41"}) {
        t.artist = artist;
        Check(Find(cfg, t, hits) == "https://ok", "credit separator");
    }
    t.artist = L"Ruvva41";
    t.title = L"Tema53";
    const auto russian = R"json({"data":[{"artist":{"name":"Рувва41"},"title":"ТЕМА53","cover_big":"https://ok"}]})json";
    Check(Find(cfg, t, russian) == "https://ok", "Latin tags and Cyrillic response");
    Check(Find(cfg, t, R"json({"data":[{"artist":{"name":"Ruvva41"},"title":"Tema53 (Remix)","cover_xl":"https://wrong"},
        {"artist":{"name":"Ruvva41noid"},"title":"Tema53","cover_xl":"https://wrong"},
        {"artist":{"name":"Ruvva41"},"title":"Tema53"},{"artist":{"name":"Other"},"cover_xl":"https://wrong"}]})json").empty(),
          "no partial words, wrong versions or mixing JSON objects");
    t.artist = L"Рувва41 & Тило42";
    t.title = L"Тема53";
    Check(Find(cfg, t, russian) == "https://ok", "only main artist returned");
    Check(Find(cfg, t, R"json({"data":[{"artist":{"name":"Ruvva41, Other"},"title":"Tema53","cover_xl":"https://wrong"}]})json").empty(),
          "conflicting guests");
    // Simulate a strict search miss followed by a free-text hit with two releases.
    t.artist = L"samplegroup71 & группа72";
    t.title = L"тест73";
    const auto releases = R"json({"data":[
        {"artist":{"name":"Samplegroup71"},"title":"тест73","album":{"title":"сборник74","cover_xl":"https://album"}},
        {"artist":{"name":"Samplegroup71"},"title":"тест73","album":{"title":"тест73","cover_xl":"https://single"}}
    ]})json";
    const auto term = "/track?limit=5&q=" + util::UrlEncode("samplegroup71 тест73");
    for (auto tag : {L"", L"тест73", L"тест73 - Single", L"тест73 (Single)", L"test73"}) {
        t.album = tag;
        Check(Find(cfg, t, releases, term) == "https://single", "prefer matching single");
    }
    t.album = L"сборник74";
    Check(Find(cfg, t, releases, term) == "https://album", "honour album tag");
    t.album.clear();
    t.title = L"test73";
    Check(Find(cfg, t, releases, term) == "https://single", "search Cyrillic title from Latin, keep original artist");
    t.artist = L"Ruvva41";
    t.title = L"Tema53";
    Check(Find(cfg, t, russian, util::UrlEncode("рувва41 тема53")) == "https://ok", "Cyrillic-only search results");
    t.artist = L"Рувва41 & Тило42";
    t.title = L"Тема53";
    cfg.srcDeezer = false;
    cfg.srcItunes = true;
    Check(Find(cfg, t, R"json({"results":[{"artistName":"Tilo42; Ruvva41","trackName":"Tema53 (feat. Tilo42)","artworkUrl100":"https://a/100x100"}]})json")
        == "https://a/600x600", "iTunes song");
    t.artist = L"Рувва41; Группа75";
    t.title = L"Макет Седьмой";
    Check(Find(cfg, t, R"json({"results":[{"artistName":"RUVVA41 & Группа75","trackName":"Макет Седьмои\u0306","artworkUrl100":"https://ok"}]})json")
          == "https://ok", "mixed-script credits and decomposed Cyrillic");
    t.artist = L"Фикс Хемо81";
    t.title = L"Тесты82";
    const auto versions = R"json({"results":[
        {"artistName":"FIX HEMO81","trackName":"Тесты82 (Акустика)","artworkUrl100":"https://wrong"},
        {"artistName":"FIX HEMO81","trackName":"Тесты82","artworkUrl100":"https://ok"}]})json";
    Check(Find(cfg, t, versions, util::UrlEncode("fix hemo81 Тесты82")) == "https://ok", "alternate spelling ks/x and kh/h");
    t.artist = L"Fiks Khemo81";
    t.title = L"Testy82";
    Check(Find(cfg, t, versions) == "https://ok", "different Latin conventions");
    t.artist = L"Рувва41";
    t.title = L"Образец83";
    Check(Find(cfg, t, R"json({"results":[
        {"artistName":"RUVVA41","trackName":"ОБРАЗЕЦ83 (Piano)","artworkUrl100":"https://wrong"},
        {"artistName":"RUVVA41","trackName":"ОБРАЗЕЦ83","artworkUrl100":"https://ok"}]})json")
          == "https://ok", "skip the piano version");
    t.albumArtist = L"Ёвва84";
    t.album = L"Письмо85";
    Check(Find(cfg, t, R"json({"results":[{"artistName":"Evva84","collectionName":"Pismo85 - Single","artworkUrl100":"https://ok"}]})json",
               util::UrlEncode("yovva84 pismo85")) == "https://ok", "album artist, soft sign, yo/e, suffix");
    t = TrackInfo{};
    t.artist = L"Рувва41 & Тило42";
    t.title = L"Тема53";
    cfg.srcItunes = false;
    cfg.srcSpotify = true;
    cfg.spotifyId = cfg.spotifySecret = L"cancel-test";
    calls = 0;
    reply = [](std::string) {
        cancelled = true;
        return web::Response{200, R"json({"access_token":"fake"})json"};
    };
    Check(LookupOnline(t, cfg).url.empty() && calls == 1, "stop between token and Spotify search");
    cancelled = false;
    cfg.spotifyId = cfg.spotifySecret = L"fake";
    Check(Find(cfg, t, R"json({"tracks":{"items":[{"album":{"artists":[{"name":"Other"}],"images":[{"url":"https://ok"}],"name":"Album"},
          "artists":[{"name":"Tilo42"},{"name":"Ruvva41"}],"name":"Tema53"}]}})json") == "https://ok", "Spotify nested artist fields");
    cfg.srcSpotify = false;
    cfg.srcBandcamp = true;
    Check(Find(cfg, t, R"json({"auto":{"results":[{"name":"Tema53","band_name":"Ruvva41 & Tilo42","img":"http://a/p_3.jpg"}]}})json")
          == "https://a/p_10.jpg", "Bandcamp");
    cfg.srcBandcamp = false;
    cfg.srcDiscogs = true;
    cfg.discogsToken = L"fake";
    Check(Find(cfg, t, R"json({"results":[{"title":"Ruvva41 (2) - Album","cover_image":"https://ok"}]})json", "&track=") == "https://ok",
          "Discogs track on a different album");
    cfg.srcDiscogs = false;
    cfg.srcMusicBrainz = true;
    Check(Find(cfg, t, R"json({"recordings":[{"score":98,"artist-credit":[{"name":"Ruvva41"}],"releases":[{"id":"123"}],"title":"Tema53"}]})json",
               util::UrlEncode("recording:\"tema53\"")) == "https://ok" && calls == 2, "MusicBrainz batch and cover archive");
    calls = 0;
    reply = [](std::string) {
        cancelled = true;
        return web::Response{200, R"json({"recordings":[{"score":99,"title":"Tema53",
            "artist-credit":[{"name":"Ruvva41"}],"releases":[{"id":"123"}]}]})json"};
    };
    Check(LookupOnline(t, cfg).url.empty() && calls == 1, "stop before Cover Art Archive");
    cancelled = false;
    cfg.srcMusicBrainz = false;
    cfg.srcDeezer = true;
    calls = 0;
    reply = [](std::string) { return web::Response{429,{}}; };
    Check(LookupOnline(t, cfg).url.empty() && calls == 1, "stop on rate limit");
    calls = 0;
    reply = [](std::string) { cancelled = true; return web::Response{200,"{}"}; };
    Check(LookupOnline(t, cfg).url.empty() && calls == 1, "stop on track change");
    calls = 0;
    Check(LookupOnline(t, cfg).url.empty() && calls == 0, "already cancelled");
    cancelled = false;
    cfg.srcItunes = true;
    reply = [&](std::string) {
        if (calls == 1) return web::Response{200, R"({"data":[]})"};
        cancelled = true;
        return web::Response{200, hits};
    };
    Check(LookupOnline(t, cfg).url.empty() && calls == 2, "discard stale fallback and stop before next provider");
    cancelled = false;
    calls = 0;
    reply = [](std::string) { return web::Response{200, "{}"}; };
    t = TrackInfo{};
    Check(LookupOnline(t, cfg).url.empty() && calls == 0, "no queries without metadata");
    std::printf("cover search: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
