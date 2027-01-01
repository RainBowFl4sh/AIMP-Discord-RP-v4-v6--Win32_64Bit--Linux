// Online cover search. Query variants never change AIMP's tags, the cache key or the Discord text.
#include "cover.h"
#include "util.h"
#include "web.h"

#include <algorithm>
#include <cwchar>

namespace {

std::wstring Quoteless(const std::wstring& s) {
    std::wstring c = util::ReplaceAll(s, L"\"", L" ");
    return util::Trim(c);
}
std::wstring Enc(const std::string& s) { return util::FromUtf8(util::UrlEncode(s)); }

using util::JsonAfter;
using util::JsonNumber;
std::string Https(std::string u) {
    if (u.rfind("http://", 0) == 0) u = "https://" + u.substr(7);
    return u;
}

// Compare in one script. A second spelling covers common alternatives (ё/е, й/i, х/h).
std::wstring Latin(const std::wstring& text, bool alt = false) {
    static const wchar_t* const ru[] = {
        L"a", L"b", L"v", L"g", L"d", L"e", L"zh", L"z", L"i", L"y", L"k",
        L"l", L"m", L"n", L"o", L"p", L"r", L"s", L"t", L"u", L"f", L"kh",
        L"ts", L"ch", L"sh", L"shch", L"", L"y", L"", L"e", L"yu", L"ya"
    };
    std::wstring out;
    for (wchar_t ch : text) {
        wchar_t c = util::LowerChar(ch);
        if (c == L'ё') out += alt ? L"e" : L"yo";
        else if (alt && c == L'й') out += L'i';
        else if (alt && c == L'х') out += L'h';
        else if (alt && c == L'ц') out += L'c';
        else if (c == L'і') out += L'i';
        else if (c == L'ї') out += L"yi";
        else if (c == L'є') out += L"ye";
        else if (c == L'ґ') out += L'g';
        else if (c >= L'а' && c <= L'я') out += ru[c - L'а'];
        else out += ch;
    }
    if (alt && out != text) out = util::ReplaceAll(out, L"ks", L"x");
    return out;
}

// Inverse transliteration is ambiguous. Use it only to request possible hits, never
// as evidence of a match. Keep words outside the transliteration alphabet unchanged.
std::wstring Cyrillic(const std::wstring& text) {
    static const std::pair<const wchar_t*, wchar_t> multi[] = {
        {L"shch", L'щ'}, {L"zh", L'ж'}, {L"kh", L'х'}, {L"ts", L'ц'}, {L"ch", L'ч'},
        {L"sh", L'ш'}, {L"yu", L'ю'}, {L"ya", L'я'}, {L"yo", L'ё'}
    };
    const auto lower = util::Lower(text);
    static const std::wstring letters = L"abvgdeziklmnoprstuf";
    static const std::wstring ru = L"абвгдезиклмнопрстуф";
    std::wstring out;
    for (size_t i = 0; i < lower.size();) {
        wchar_t c = lower[i];
        if (c < L'a' || c > L'z') {
            if (c >= 0x80) return text;
            out += c;
            ++i;
            continue;
        }
        bool matched = false;
        for (const auto& pair : multi) {
            const size_t n = std::wcslen(pair.first);
            if (lower.compare(i, n, pair.first) != 0) continue;
            out += pair.second;
            i += n;
            matched = true;
            break;
        }
        if (matched) continue;
        if (c == L'x') out += L"кс";
        else if (c == L'h') out += L'х';
        else if (c == L'y') {
            out += i && std::wcschr(L"aeiou", lower[i - 1]) ? L'й' : L'ы';
        } else {
            auto pos = letters.find(c);
            if (pos == std::wstring::npos) return text;
            out += ru[pos];
        }
        ++i;
    }
    return out;
}

std::wstring Key(const std::wstring& text) {
    std::wstring out;
    auto lower = util::Lower(text);
    lower = util::ReplaceAll(lower, L"и\u0306", L"й");
    lower = util::ReplaceAll(lower, L"е\u0308", L"ё");
    for (wchar_t c : lower)
        if ((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') ||
            (c >= 0x80 && c != 0xa0 && !(c >= 0x2000 && c <= 0x206f))) out += c;
    return out;
}

int Similarity(const std::wstring& a, const std::wstring& b) {
    const auto x = Key(a), y = Key(b);
    if (x.empty() || y.empty()) return 0;
    if (x == y) return 3;
    const auto u = Latin(x), v = Latin(y);
    if (u.empty() || v.empty()) return 0;
    if (u == v) return 2;
    // The same Cyrillic spelling can use either ks/x and kh/h across catalogues.
    const auto compact = [](const std::wstring& word) {
        return util::ReplaceAll(util::ReplaceAll(word, L"ks", L"x"), L"kh", L"h");
    };
    if (Latin(x, true) == v || Latin(y, true) == u) return 1;
    return u.size() >= 3 && v.size() >= 3 && compact(u) == compact(v) ? 1 : 0;
}

using Artists = std::vector<std::wstring>;
Artists SplitArtists(std::wstring text) {
    for (wchar_t& c : text)
        if (c == L',' || c == L'&' || c == L'、' || c == L'＆') c = L';';
    for (const auto sep : {L" feat. ", L" feat ", L" ft. ", L" ft ", L" featuring ", L" x ", L" / "}) {
        const auto lower = util::Lower(text);
        const size_t n = std::wcslen(sep);
        for (size_t i = 0; (i = lower.find(sep, i)) != std::wstring::npos; i += n)
            std::fill_n(text.begin() + i, n, L';');
    }
    Artists parts;
    for (const auto& s : util::Split(text, L';')) {
        auto part = util::Trim(s);
        if (!part.empty()) parts.push_back(part);
    }
    return parts;
}

// A service may list just the main artist. Never accept a mere substring.
int CreditScore(const Artists& wanted, const Artists& found) {
    if (wanted.empty() || found.empty()) return 0;
    if (wanted.size() != found.size()) {
        if (std::min(wanted.size(), found.size()) != 1) return 0;
        const auto& group = wanted.size() > 1 ? wanted : found;
        const auto& solo = wanted.size() > 1 ? found.front() : wanted.front();
        for (const auto& name : group)
            if (Similarity(solo, name)) return 1;
        return 0;
    }
    std::vector<bool> used(found.size());
    int score = 3;
    for (const auto& name : wanted) {
        int best = 0;
        size_t index = 0;
        for (size_t i = 0; i < found.size(); ++i) {
            if (used[i]) continue;
            int match = Similarity(name, found[i]);
            if (match > best) { best = match; index = i; }
        }
        if (!best) return 0;
        used[index] = true;
        score = std::min(score, best);
    }
    return 3 + score;
}

std::wstring BaseTitle(const std::wstring& title, bool album) {
    auto lower = util::Lower(title);
    if (album) {
        for (auto suffix : {L" - single", L" – single", L" (single)", L" - ep", L" (ep)"}) {
            size_t pos = lower.rfind(suffix);
            if (pos != std::wstring::npos && pos + std::wcslen(suffix) == lower.size())
                return util::Trim(title.substr(0, pos));
        }
    }
    for (auto marker : {L" (feat.", L" [feat.", L" (ft.", L" [ft.", L" feat. ", L" ft. "}) {
        size_t pos = lower.find(marker);
        if (pos == std::wstring::npos) continue;
        // Don't lose a version after a credit, e.g. "Song (feat. A) (Remix)".
        size_t end = lower.find_first_of(L")]", pos);
        if (end != std::wstring::npos) return util::Trim(title.substr(0, pos) + title.substr(end + 1));
        return util::Trim(title.substr(0, pos));
    }
    return title;
}

struct Query {
    bool album;
    std::string artist, name;    // search spelling
    Artists credits;             // always check results against the original tags
    std::wstring title;
    std::wstring release;        // album tag, possibly the single's title
    bool freeText;               // Deezer's strict field search misses some exact matches
    bool deezerOnly;             // identical terms already tried by the other services
};

std::vector<Query> Queries(const TrackInfo& t) {
    std::vector<Query> out;
    auto add = [&](bool album, bool original) {
        auto artist = Quoteless(album ? t.albumArtist : t.artist);
        if (artist.empty()) artist = Quoteless(album ? t.artist : t.albumArtist);
        auto title = Quoteless(album ? t.album : t.title);
        auto credits = SplitArtists(artist);
        if (credits.empty() || title.empty()) return;
        auto put = [&](const std::wstring& who, const std::wstring& what) {
            if (who.empty() || what.empty()) return;
            auto a = util::ToUtf8(who), b = util::ToUtf8(what);
            bool duplicate = false;
            for (const auto& prev : out) {
                if (prev.album != album || prev.artist != a || prev.name != b) continue;
                if (prev.freeText) return;
                duplicate = true;
            }
            out.push_back({album, a, b, credits, title, Quoteless(t.album), !original, duplicate});
        };
        if (original) { put(artist, title); return; }
        // One lead artist works with all delimiters. Don't enumerate artist permutations.
        const auto& lead = credits.front();
        auto base = BaseTitle(title, album);
        put(lead, base);
        auto who = Latin(lead), what = Latin(base);
        if (who == lead) who = Cyrillic(lead);
        if (what == base) what = Cyrillic(base);
        // A track can have either or both fields transliterated. Limit extra album
        // searches when we already have a title to try, particularly for plain English tags.
        if (album && !t.title.empty()) {
            put(Latin(lead), Latin(base));
            return;
        }
        put(lead, what);
        put(who, base);
        put(who, what);
        const auto alt = Latin(lead, true);
        if (alt != lead && alt != who) put(alt, base);
    };
    add(true, true);
    add(false, true);
    add(false, false);
    add(true, false);
    return out;
}

// Spotify's track may contain album.name and album.artists before its own fields.
// Locate the requested member at depth one, skipping strings and nested objects.
std::string Member(const std::string& object, const std::string& key) {
    const std::string token = "\"" + key + "\"";
    int depth = 0;
    for (size_t i = 0; i < object.size(); ++i) {
        char c = object[i];
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        else if (c == '"') {
            if (depth == 1 && object.compare(i, token.size(), token) == 0) {
                size_t colon = object.find_first_not_of(" \n\r\t", i + token.size());
                if (colon != std::string::npos && object[colon] == ':') return object.substr(i);
            }
            while (++i < object.size() && object[i] != '"')
                if (object[i] == '\\') ++i;
        }
    }
    return {};
}

using util::JsonGetString;
using util::JsonObjects;
std::string Field(const std::string& object, const std::string& key) {
    return JsonGetString(Member(object, key), key);
}

std::string ArtistList(const std::string& object, const std::string& key) {
    std::string names;
    for (const auto& a : JsonObjects(Member(object, key), key)) {
        auto name = Field(a, "name");
        if (name.empty()) name = JsonAfter(a, "\"artist\"", "name");
        if (!names.empty()) names += ";";
        names += name;
    }
    return names;
}

struct BestHit {
    const Query& q;
    int score = 0;
    std::string url{};

    void Consider(const std::string& artist, const std::string& title, const std::string& image,
                  const std::string& release = {}) {
        if (image.empty() || image.size() > 256) return;
        auto found = util::FromUtf8(title);
        int name = Similarity(q.title, found);
        if (!name && Similarity(BaseTitle(q.title, q.album), BaseTitle(found, q.album))) name = 1;
        if (!name) return;
        int credit = CreditScore(q.credits, SplitArtists(util::FromUtf8(artist)));
        if (!credit) return;
        // The same song can have album and single artwork. Honour the album tag first,
        // including "Title - Single". With no album tag, prefer the self-titled single.
        const auto album = BaseTitle(util::FromUtf8(release), true);
        int edition = 0;
        if (!q.album && !album.empty()) {
            if (Similarity(BaseTitle(q.release, true), album)) edition = 2;
            else if (Similarity(BaseTitle(q.title, false), album)) edition = 1;
        }
        int rank = (edition == 2 ? 64 : 0) + credit * 8 + name * 2 + (edition == 1);
        if (rank <= score) return;
        score = rank;
        url = Https(image);
    }
};

enum class Source { Spotify, Deezer, Itunes, Bandcamp, Discogs, MusicBrainz };

std::string Choose(Source source, const Query& q, const std::string& json) {
    BestHit best{q};
    switch (source) {
    case Source::Deezer:
        for (const auto& hit : JsonObjects(json, "data")) {
            auto cover = JsonGetString(hit, "cover_xl");
            if (cover.empty()) cover = JsonGetString(hit, "cover_big");
            if (cover.find("/cover//") != std::string::npos) continue;
            best.Consider(JsonAfter(hit, "\"artist\"", "name"), Field(hit, "title"), cover,
                          JsonAfter(hit, "\"album\"", "title"));
        }
        break;
    case Source::Itunes:
        for (const auto& hit : JsonObjects(json, "results")) {
            auto art = JsonGetString(hit, "artworkUrl100");
            size_t p = art.find("100x100");
            if (p != std::string::npos) art.replace(p, 7, "600x600");
            best.Consider(JsonGetString(hit, "artistName"), JsonGetString(hit, q.album ? "collectionName" : "trackName"), art,
                          JsonGetString(hit, "collectionName"));
        }
        break;
    case Source::Bandcamp:
        for (const auto& hit : JsonObjects(json, "results")) {
            auto img = JsonGetString(hit, "img");
            size_t us = img.rfind('_'), dot = img.rfind('.');
            if (us == std::string::npos || dot == std::string::npos || dot < us) continue;
            best.Consider(JsonGetString(hit, "band_name"), Field(hit, "name"), img.substr(0, us) + "_10" + img.substr(dot),
                          JsonGetString(hit, "album_name"));
        }
        break;
    case Source::Discogs:
        for (const auto& hit : JsonObjects(json, "results")) {
            auto img = JsonGetString(hit, "cover_image");
            auto release = JsonGetString(hit, "title");
            size_t dash = release.find(" - ");
            if (dash == std::string::npos || img.find("spacer.gif") != std::string::npos) continue;
            auto who = release.substr(0, dash);
            // Discogs appends a numeric suffix to disambiguate artists.
            auto n = who.rfind(" (");
            if (n != std::string::npos && who.back() == ')' && who.find_first_not_of("0123456789", n + 2) == who.size() - 1)
                who.resize(n);
            // The track filter is applied by Discogs. Results only expose the release name.
            best.Consider(who, q.album ? release.substr(dash + 3) : util::ToUtf8(q.title), img, release.substr(dash + 3));
        }
        break;
    case Source::Spotify:
        for (const auto& hit : JsonObjects(json, "items")) {
            const auto album = Member(hit, "album");
            best.Consider(ArtistList(hit, "artists"), Field(hit, "name"), JsonAfter(hit, "\"images\"", "url"),
                          Field(album, "name"));
        }
        break;
    case Source::MusicBrainz:
        for (const auto& hit : JsonObjects(json, q.album ? "release-groups" : "recordings")) {
            if (JsonNumber(hit, "score") < 90) continue;
            std::string id = q.album ? Field(hit, "id") : JsonAfter(hit, "\"releases\"", "id");
            if (id.empty()) continue;
            std::string path = q.album ? "release-group/" : "release/";
            best.Consider(ArtistList(hit, "artist-credit"), Field(hit, "title"), "https://coverartarchive.org/" + path + id,
                          JsonAfter(hit, "\"releases\"", "title"));
        }
        if (!best.url.empty() && !web::Cancelled()) {
            auto art = web::Request(L"GET", util::FromUtf8(best.url), {L"Accept: application/json"}, {});
            if (art.status != 200) return {};
            auto img = JsonAfter(art.body, "\"thumbnails\"", "500");
            if (img.empty()) img = JsonAfter(art.body, "\"thumbnails\"", "large");
            return Https(img);
        }
        return {};
    }
    return best.url;
}

std::string Base64(const std::string& in) {
    static const char* t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += t[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = (uint8_t)in[i] << 16;
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += "==";
    } else if (i + 2 == in.size()) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
        o += t[v >> 18]; o += t[(v >> 12) & 63]; o += t[(v >> 6) & 63]; o += '=';
    }
    return o;
}

std::mutex   g_spMu;
std::string  g_spToken;
std::wstring g_spFor;
uint64_t     g_spExpires = 0;

std::string SpotifyToken(const std::wstring& id, const std::wstring& secret, bool forceNew) {
    std::lock_guard<std::mutex> lk(g_spMu);
    if (web::Cancelled()) return {};
    std::wstring who = id + L":" + secret;
    if (!forceNew && !g_spToken.empty() && g_spFor == who && util::TickMs() < g_spExpires) return g_spToken;
    g_spToken.clear();
    web::Response r = web::Request(L"POST", L"https://accounts.spotify.com/api/token",
                                   {L"Authorization: Basic " + util::FromUtf8(Base64(util::ToUtf8(who))),
                                    L"Content-Type: application/x-www-form-urlencoded"},
                                   "grant_type=client_credentials");
    if (r.status != 200) {
        util::Log(L"Spotify token request failed (HTTP %d)", r.status);
        return std::string();
    }
    g_spToken = util::JsonGetString(r.body, "access_token");
    long long sec = JsonNumber(r.body, "expires_in");
    g_spExpires = util::TickMs() + (uint64_t)((sec > 120 ? sec - 60 : 3000) * 1000);
    g_spFor = who;
    return g_spToken;
}

// a phrase in MusicBrainz' (Lucene) search: '"' is removed already (Quoteless), a '\\' would escape the closing quote
std::string Phrase(const std::string& s) { return "\"" + util::ToUtf8(util::ReplaceAll(util::FromUtf8(s), L"\\", L"\\\\")) + "\""; }

// MusicBrainz has a low request limit. Send alternatives in one Lucene expression.
std::string MusicBrainz(const std::vector<Query>& queries) {
    const auto& original = queries.front();
    std::string lucene;
    for (const auto& q : queries) {
        if (q.deezerOnly || q.album != original.album) continue;
        if (!lucene.empty()) lucene += " OR ";
        lucene += std::string(q.album ? "(releasegroup:" : "(recording:") + Phrase(q.name) +
                  " AND artist:" + Phrase(q.artist) + ")";
    }
    std::wstring endpoint = original.album ? L"release-group" : L"recording";
    auto url = L"https://musicbrainz.org/ws/2/" + endpoint + L"/?fmt=json&limit=5&query=" + Enc(lucene);
    if (web::Cancelled()) return {};
    auto r = web::Request(L"GET", url, {L"Accept: application/json"}, {});
    return r.status == 200 && !web::Cancelled() ? Choose(Source::MusicBrainz, original, r.body) : std::string();
}

web::Response Search(Source source, const Query& q, const Config& cfg) {
    const std::string text = q.artist + " " + q.name;
    switch (source) {
    case Source::Deezer: {
        const auto term = q.freeText ? text : "artist:\"" + q.artist + (q.album ? "\" album:\"" : "\" track:\"") + q.name + "\"";
        std::wstring entity = q.album ? L"album" : L"track";
        return web::Get(L"https://api.deezer.com/search/" + entity + L"?limit=5&q=" + Enc(term));
    }
    case Source::Itunes: {
        std::wstring entity = q.album ? L"album" : L"song";
        return web::Get(L"https://itunes.apple.com/search?media=music&limit=5&entity=" + entity + L"&term=" + Enc(text));
    }
    case Source::Bandcamp: {
        std::string body = "{\"search_text\":\"" + util::JsonEscape(text) + "\",\"search_filter\":\"" +
                           (q.album ? "a" : "t") + "\",\"full_page\":false,\"fan_id\":null}";
        return web::Request(L"POST", L"https://bandcamp.com/api/bcsearch_public_api/1/autocomplete_elastic",
                            {L"Content-Type: application/json"}, body);
    }
    case Source::Discogs:
        return web::Get(L"https://api.discogs.com/database/search?type=release&per_page=5&artist=" + Enc(q.artist) +
                        (q.album ? L"&release_title=" : L"&track=") + Enc(q.name) + L"&token=" + Enc(util::ToUtf8(cfg.discogsToken)));
    case Source::Spotify: {
        std::wstring entity = q.album ? L"album" : L"track";
        auto term = (q.album ? "album:" : "track:") + q.name + " artist:" + q.artist;
        auto url = L"https://api.spotify.com/v1/search?limit=5&type=" + entity + L"&q=" + Enc(term);
        for (int attempt = 0; attempt < 2 && !web::Cancelled(); ++attempt) {
            auto token = SpotifyToken(cfg.spotifyId, cfg.spotifySecret, attempt > 0);
            if (token.empty() || web::Cancelled()) break;
            auto r = web::Request(L"GET", url, {L"Authorization: Bearer " + util::FromUtf8(token)}, {});
            if (r.status != 401) return r;
        }
        break;
    }
    case Source::MusicBrainz: break;   // batched separately
    }
    return {};
}

}  // namespace

CoverResult LookupOnline(const TrackInfo& t, const Config& cfg) {
    if (web::Cancelled()) return {};
    const auto queries = Queries(t);
    if (queries.empty()) return {};
    struct Provider { Source source; bool enabled; const char* name; };
    const Provider sources[] = {
        {Source::Spotify, cfg.srcSpotify && !cfg.spotifyId.empty() && !cfg.spotifySecret.empty(), "Spotify"},
        {Source::Deezer, cfg.srcDeezer, "Deezer"},
        {Source::Itunes, cfg.srcItunes, "iTunes"},
        {Source::Bandcamp, cfg.srcBandcamp, "Bandcamp"},
        {Source::Discogs, cfg.srcDiscogs && !cfg.discogsToken.empty(), "Discogs"},
        {Source::MusicBrainz, cfg.srcMusicBrainz, "MusicBrainz"},
    };
    for (const auto& p : sources) {
        if (!p.enabled) continue;
        if (web::Cancelled()) return {};
        std::string url;
        if (p.source == Source::MusicBrainz) {
            url = MusicBrainz(queries);
        } else {
            for (const auto& q : queries) {
                if (q.deezerOnly && p.source != Source::Deezer) continue;
                if (web::Cancelled()) return {};
                auto r = Search(p.source, q, cfg);
                if (web::Cancelled()) return {};
                if (r.status != 200) break;    // no retries on network errors or rate limits
                url = Choose(p.source, q, r.body);
                if (!url.empty()) break;
            }
        }
        if (!url.empty() && url.size() <= 256 && !web::Cancelled()) {
            util::Log(L"Cover found on %ls", util::FromUtf8(p.name).c_str());
            CoverResult result;
            result.url = url;
            result.source = p.name;
            return result;
        }
    }
    return {};
}
