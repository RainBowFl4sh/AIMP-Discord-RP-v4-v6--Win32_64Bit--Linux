#include "cover.h"

#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#include <objidl.h>
#include <shlwapi.h>
using std::min;   // gdiplus.h expects these when NOMINMAX is defined
using std::max;
#include <gdiplus.h>
#endif

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <functional>
#include <random>
#include <vector>

#include "util.h"
#include "web.h"

namespace {

using Bytes = std::vector<uint8_t>;

// ---------------------------------------------------------------- small helpers

uint32_t BE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint32_t SyncSafe(const uint8_t* p) {
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) | ((uint32_t)(p[2] & 0x7F) << 7) | (p[3] & 0x7F);
}

bool ReadAt(FILE* f, uint64_t off, size_t len, Bytes& out) {
    if (!util::Seek64(f, off, SEEK_SET)) return false;
    out.resize(len);
    return len == 0 || fread(out.data(), 1, len, f) == len;
}

bool LooksLikeImage(const Bytes& b) { return util::LooksLikeImage(b.data(), b.size()); }
bool IsJpegOrPng(const Bytes& b) {
    return b.size() > 4 && ((b[0] == 0xFF && b[1] == 0xD8) || memcmp(b.data(), "\x89PNG", 4) == 0);
}

Bytes Unsync(const Bytes& in) {
    Bytes out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        out.push_back(in[i]);
        if (in[i] == 0xFF && i + 1 < in.size() && in[i + 1] == 0x00) ++i;
    }
    return out;
}

// ---------------------------------------------------------------- ID3v2 (MP3 & friends)

bool ExtractId3(FILE* f, Bytes& art) {
    Bytes h;
    if (!ReadAt(f, 0, 10, h) || memcmp(h.data(), "ID3", 3) != 0) return false;
    int ver = h[3];
    if (ver < 2 || ver > 4) return false;
    uint8_t flags = h[5];
    uint32_t size = SyncSafe(&h[6]);
    if (size == 0 || size > (48u << 20)) return false;

    Bytes tag;
    if (!ReadAt(f, 10, size, tag)) return false;
    if ((flags & 0x80) && ver < 4) tag = Unsync(tag);

    size_t pos = 0;
    if ((flags & 0x40) && ver >= 3 && tag.size() >= 4) {  // extended header
        pos = (ver == 4) ? SyncSafe(tag.data()) : (size_t)BE32(tag.data()) + 4;
    }

    int best = -1;
    const size_t hdr = (ver == 2) ? 6 : 10;
    while (pos + hdr <= tag.size()) {
        const uint8_t* fh = &tag[pos];
        if (fh[0] == 0) break;  // padding
        std::string id;
        uint32_t fsz;
        if (ver == 2) {
            id.assign((const char*)fh, 3);
            fsz = ((uint32_t)fh[3] << 16) | ((uint32_t)fh[4] << 8) | fh[5];
        } else {
            id.assign((const char*)fh, 4);
            fsz = (ver == 4) ? SyncSafe(fh + 4) : BE32(fh + 4);
        }
        uint16_t fflags = (ver >= 3) ? (uint16_t)((fh[8] << 8) | fh[9]) : 0;
        size_t dpos = pos + hdr;
        if (dpos + fsz > tag.size()) break;
        pos = dpos + fsz;

        if (!((ver == 2 && id == "PIC") || (ver >= 3 && id == "APIC"))) continue;

        Bytes data(tag.begin() + dpos, tag.begin() + dpos + fsz);
        size_t p = 0;
        if (ver == 4) {
            if (fflags & 0x0002) data = Unsync(data);
            if (fflags & 0x0001) p += 4;  // data length indicator
        }
        if (p + 1 > data.size()) continue;
        uint8_t enc = data[p++];
        if (ver == 2) {
            p += 3;  // image format "JPG"/"PNG"
        } else {
            while (p < data.size() && data[p]) ++p;  // MIME type
            ++p;
        }
        if (p >= data.size()) continue;
        uint8_t ptype = data[p++];
        if (enc == 0 || enc == 3) {                  // description, 1 byte terminator
            while (p < data.size() && data[p]) ++p;
            ++p;
        } else {                                     // UTF-16, 2 byte terminator
            while (p + 1 < data.size() && !(data[p] == 0 && data[p + 1] == 0)) p += 2;
            p += 2;
        }
        if (p >= data.size()) continue;

        int prio = (ptype == 3) ? 2 : (ptype == 0 ? 1 : 0);  // front cover > other > anything
        if (prio > best) {
            Bytes img(data.begin() + p, data.end());
            if (LooksLikeImage(img)) {
                art = std::move(img);
                best = prio;
                if (prio == 2) break;
            }
        }
    }
    return best >= 0;
}

// ---------------------------------------------------------------- FLAC

bool ExtractFlac(FILE* f, Bytes& art) {
    Bytes h;
    if (!ReadAt(f, 0, 4, h) || memcmp(h.data(), "fLaC", 4) != 0) return false;
    uint64_t pos = 4;
    int best = -1;
    for (;;) {
        Bytes bh;
        if (!ReadAt(f, pos, 4, bh)) break;
        bool last = (bh[0] & 0x80) != 0;
        int type = bh[0] & 0x7F;
        uint32_t len = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | bh[3];
        pos += 4;
        if (type == 6 && len > 32 && len < (48u << 20)) {
            Bytes b;
            if (!ReadAt(f, pos, len, b)) break;
            size_t p = 0;
            auto need = [&](size_t n) { return p + n <= b.size(); };
            if (need(8)) {
                uint32_t ptype = BE32(&b[p]); p += 4;
                uint32_t mlen = BE32(&b[p]); p += 4;
                if (need(mlen + 4)) {
                    p += mlen;
                    uint32_t dlen = BE32(&b[p]); p += 4;
                    if (need((size_t)dlen + 20)) {
                        p += dlen + 16;  // description + width/height/depth/colors
                        uint32_t plen = BE32(&b[p]); p += 4;
                        if (need(plen)) {
                            int prio = (ptype == 3) ? 2 : (ptype == 0 ? 1 : 0);
                            Bytes img(b.begin() + p, b.begin() + p + plen);
                            if (prio > best && LooksLikeImage(img)) {
                                art = std::move(img);
                                best = prio;
                            }
                        }
                    }
                }
            }
            if (best == 2) return true;
        }
        pos += len;
        if (last) break;
    }
    return best >= 0;
}

// ---------------------------------------------------------------- MP4 / M4A ("covr" atom)

struct Atom {
    uint64_t start = 0, body = 0, end = 0;
    char     type[5] = {0};
};

bool NextAtom(FILE* f, uint64_t pos, uint64_t limit, Atom& a) {
    Bytes h;
    if (pos + 8 > limit || !ReadAt(f, pos, 8, h)) return false;
    uint64_t size = BE32(h.data());
    uint64_t hdr = 8;
    memcpy(a.type, &h[4], 4);
    a.type[4] = 0;
    if (size == 1) {
        Bytes e;
        if (!ReadAt(f, pos + 8, 8, e)) return false;
        size = ((uint64_t)BE32(e.data()) << 32) | BE32(&e[4]);
        hdr = 16;
    } else if (size == 0) {
        size = limit - pos;
    }
    if (size < hdr || pos + size > limit) return false;
    a.start = pos;
    a.body = pos + hdr;
    a.end = pos + size;
    return true;
}

bool FindAtom(FILE* f, uint64_t from, uint64_t to, const char* type, Atom& out) {
    uint64_t pos = from;
    Atom a;
    while (NextAtom(f, pos, to, a)) {
        if (strcmp(a.type, type) == 0) { out = a; return true; }
        pos = a.end;
    }
    return false;
}

bool ExtractMp4(FILE* f, Bytes& art) {
    Bytes h;
    if (!ReadAt(f, 4, 4, h) || memcmp(h.data(), "ftyp", 4) != 0) return false;
    if (!util::Seek64(f, 0, SEEK_END)) return false;
    uint64_t fsize = (uint64_t)util::Tell64(f);

    Atom moov, udta, meta, ilst, covr;
    if (!FindAtom(f, 0, fsize, "moov", moov)) return false;
    if (!FindAtom(f, moov.body, moov.end, "udta", udta)) return false;
    if (!FindAtom(f, udta.body, udta.end, "meta", meta)) return false;
    if (!FindAtom(f, meta.body + 4, meta.end, "ilst", ilst)) return false;  // meta is a "full box": skip 4 bytes
    if (!FindAtom(f, ilst.body, ilst.end, "covr", covr)) return false;

    uint64_t pos = covr.body;
    Atom d;
    while (NextAtom(f, pos, covr.end, d)) {
        if (strcmp(d.type, "data") == 0 && d.end > d.body + 8) {
            size_t len = (size_t)(d.end - d.body - 8);
            if (len < (48u << 20)) {
                Bytes img;
                if (ReadAt(f, d.body + 8, len, img) && LooksLikeImage(img)) {
                    art = std::move(img);
                    return true;
                }
            }
        }
        pos = d.end;
    }
    return false;
}

// Sniffs the container instead of trusting the file extension.
bool ExtractEmbedded(const std::wstring& path, Bytes& art) {
    FILE* f = util::OpenFile(path, "rb");
    if (!f) return false;
    Bytes head;
    bool ok = false;
    if (ReadAt(f, 0, 12, head)) {
        if (memcmp(head.data(), "ID3", 3) == 0)                ok = ExtractId3(f, art);
        else if (memcmp(head.data(), "fLaC", 4) == 0)          ok = ExtractFlac(f, art);
        else if (memcmp(&head[4], "ftyp", 4) == 0)             ok = ExtractMp4(f, art);
    }
    fclose(f);
    return ok;
}

// ---------------------------------------------------------------- folder images

bool ReadWholeFile(const std::wstring& path, size_t maxSize, Bytes& out) {
    FILE* f = util::OpenFile(path, "rb");
    if (!f) return false;
    util::Seek64(f, 0, SEEK_END);
    long long size = util::Tell64(f);
    bool ok = size > 0 && (unsigned long long)size <= maxSize && ReadAt(f, 0, (size_t)size, out);
    fclose(f);
    return ok;
}

bool FindFolderImage(const std::wstring& dir, const std::wstring& names, Bytes& out) {
    static const wchar_t* exts[] = {L"jpg", L"jpeg", L"png", L"bmp", L"gif"};
    if (dir.empty()) return false;
    for (const auto& raw : util::Split(names, L';')) {
        std::wstring name = util::Trim(raw);
        if (name.empty()) continue;
        for (const wchar_t* ext : exts) {
            std::wstring p = dir + util::kPathSep + name + L"." + ext;
            if (!util::IsRegularFile(p)) continue;
            if (ReadWholeFile(p, 15u << 20, out) && LooksLikeImage(out)) return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- GDI+ : square 512x512 JPEG

#ifdef _WIN32

ULONG_PTR  g_gdipToken = 0;
std::mutex g_gdipMutex;

bool EnsureGdip() {
    std::lock_guard<std::mutex> lk(g_gdipMutex);
    if (g_gdipToken) return true;
    Gdiplus::GdiplusStartupInput in;
    if (Gdiplus::GdiplusStartup(&g_gdipToken, &in, nullptr) != Gdiplus::Ok) {
        g_gdipToken = 0;
        return false;
    }
    return true;
}

bool JpegClsid(CLSID* clsid) {
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (!size) return false;
    std::vector<uint8_t> buf(size);
    auto* enc = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buf.data());
    if (Gdiplus::GetImageEncoders(num, size, enc) != Gdiplus::Ok) return false;
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(enc[i].MimeType, L"image/jpeg") == 0) { *clsid = enc[i].Clsid; return true; }
    }
    return false;
}

Bytes ToJpeg(const Bytes& in, int target) {
    Bytes out;
    if (!EnsureGdip()) return out;
    IStream* ms = SHCreateMemStream(in.data(), (UINT)in.size());
    if (!ms) return out;
    {
        Gdiplus::Bitmap src(ms);
        if (src.GetLastStatus() == Gdiplus::Ok && src.GetWidth() > 0 && src.GetHeight() > 0) {
            int w = (int)src.GetWidth(), h = (int)src.GetHeight();
            int side = std::min(w, h);
            int sx = (w - side) / 2, sy = (h - side) / 2;  // centered square crop
            Gdiplus::Bitmap dst(target, target, PixelFormat24bppRGB);
            {
                Gdiplus::Graphics g(&dst);
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.DrawImage(&src, Gdiplus::Rect(0, 0, target, target), sx, sy, side, side, Gdiplus::UnitPixel);
            }
            CLSID clsid;
            if (JpegClsid(&clsid)) {
                Gdiplus::EncoderParameters ep;
                ULONG quality = 88;
                ep.Count = 1;
                ep.Parameter[0].Guid = Gdiplus::EncoderQuality;
                ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong;
                ep.Parameter[0].NumberOfValues = 1;
                ep.Parameter[0].Value = &quality;
                IStream* os = nullptr;
                if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &os))) {
                    if (dst.Save(os, &clsid, &ep) == Gdiplus::Ok) {
                        STATSTG st = {};
                        HGLOBAL hg = nullptr;
                        if (SUCCEEDED(os->Stat(&st, STATFLAG_NONAME)) && SUCCEEDED(GetHGlobalFromStream(os, &hg))) {
                            void* p = GlobalLock(hg);
                            if (p) {
                                out.assign((uint8_t*)p, (uint8_t*)p + st.cbSize.LowPart);
                                GlobalUnlock(hg);
                            }
                        }
                    }
                    os->Release();
                }
            }
        }
    }  // bitmaps must die before the stream they read from
    ms->Release();
    return out;
}

#else
// Linux: no resizing - JPEG / PNG covers are uploaded as they are (see Resolve)
Bytes ToJpeg(const Bytes&, int) { return Bytes(); }
#endif

std::string Https(std::string u) {
    if (u.rfind("http://", 0) == 0) u = "https://" + u.substr(7);
    return u;
}
const char* ImageExt(const Bytes& b) { return (b.size() > 4 && memcmp(b.data(), "\x89PNG", 4) == 0) ? "png" : "jpg"; }

std::string Multipart(const std::string& boundary, const std::vector<std::pair<std::string, std::string>>& fields,
                      const std::string& fileField, const Bytes& file) {
    std::string body;
    for (auto& f : fields)
        body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + f.first + "\"\r\n\r\n" + f.second + "\r\n";
    // a random name: x0.at refuses "cover.jpg" ("403 File type not allowed.", October 2026)
    static std::mt19937 rng(std::random_device{}() ^ (uint32_t)util::TickMs());
    std::string name;
    for (int i = 0; i < 10; ++i) name += "abcdefghijklmnopqrstuvwxyz0123456789"[rng() % 36];
    std::string ext = ImageExt(file);
    body += "--" + boundary + "\r\nContent-Disposition: form-data; name=\"" + fileField + "\"; filename=\"" + name + "." + ext +
            "\"\r\nContent-Type: image/" + (ext == "png" ? "png" : "jpeg") + "\r\n\r\n";
    body.append(reinterpret_cast<const char*>(file.data()), file.size());
    body += "\r\n--" + boundary + "--\r\n";
    return body;
}

// ---------------------------------------------------------------- upload hosts (local covers)

std::string CatboxUpload(const Bytes& image) {
    std::string boundary = "----AIMPDiscordRPC" + std::to_string(util::TickMs());
    std::string body = Multipart(boundary, {{"reqtype", "fileupload"}, {"userhash", ""}}, "fileToUpload", image);
    web::Response r = web::Request(L"POST", L"https://catbox.moe/user/api.php",
                                   {L"Content-Type: multipart/form-data; boundary=" + util::FromUtf8(boundary),
                                    L"Accept: */*"},
                                   body);
    std::string url = util::ToUtf8(util::Trim(util::FromUtf8(r.body)));
    if (url.rfind("http://", 0) == 0) url.insert(4, 1, 's');
    if (r.status != 200 || url.rfind("https://", 0) != 0 || url.find_first_of(" <\r\n") != std::string::npos) {
        std::wstring answer = util::FromUtf8(url.substr(0, 120));   // e.g. catbox's error message
        for (wchar_t& ch : answer)
            if (ch < 32) ch = L' ';
        util::Log(L"catbox upload failed (HTTP %d, %u bytes sent): %ls", r.status, (unsigned)image.size(),
                  answer.empty() ? L"no answer" : answer.c_str());
        // what the server said about itself (redirect target, length, ...) - helps to find the cause
        for (const std::wstring& line : util::Split(util::FromUtf8(r.headers), L'\n')) {
            const std::wstring t = util::Trim(line), k = util::Lower(t);
            for (const wchar_t* name : {L"location:", L"server:", L"content-length:", L"content-type:", L"cf-ray:",
                                        L"retry-after:", L"x-error"})
                if (k.rfind(name, 0) == 0) util::Log(L"  catbox: %ls", t.substr(0, 160).c_str());
        }
        return std::string();
    }
    return url;
}

// x0.at: no account; keeps files from days (big) to months (small - covers are small). Answer: the file's URL.
std::string X0Upload(const Bytes& image) {
    std::string boundary = "----AIMPDiscordRPC" + std::to_string(util::TickMs());
    std::string body = Multipart(boundary, {}, "file", image);
    web::Response r = web::Request(L"POST", L"https://x0.at/",
                                   {L"Content-Type: multipart/form-data; boundary=" + util::FromUtf8(boundary)}, body);
    std::string url = util::ToUtf8(util::Trim(util::FromUtf8(r.body)));
    if (r.status != 200 || url.rfind("https://", 0) != 0 || url.find_first_of(" <\r\n") != std::string::npos) {
        std::wstring answer = util::FromUtf8(url.substr(0, 120));   // e.g. "403 Forbidden File type not allowed."
        for (wchar_t& ch : answer)
            if (ch < 32) ch = L' ';
        util::Log(L"x0.at upload failed (HTTP %d): %ls", r.status, answer.empty() ? L"no answer" : answer.c_str());
        return std::string();
    }
    return url;
}

// Is the uploaded picture really there? (catbox.moe once answered every request for a file with 0 bytes.)
// Only the first bytes are fetched; a plain GET because x0.at answers HEAD requests with 404.
bool ImageReachable(const std::string& url) {
    web::Response r = web::Request(L"GET", util::FromUtf8(url), {L"Range: bytes=0-63"}, std::string(), 8u << 20);
    Bytes head(r.body.begin(), r.body.begin() + std::min<size_t>(r.body.size(), 64));
    return (r.status == 200 || r.status == 206) && LooksLikeImage(head);
}

std::string ImgurUpload(const Bytes& image, const std::wstring& clientId) {
    std::string boundary = "----AIMPDiscordRPC" + std::to_string(util::TickMs());
    std::string body = Multipart(boundary, {}, "image", image);
    std::vector<std::wstring> headers = {
        L"Authorization: Client-ID " + clientId,
        L"Content-Type: multipart/form-data; boundary=" + util::FromUtf8(boundary),
    };
    web::Response r = web::Request(L"POST", L"https://api.imgur.com/3/image", headers, body);
    if (r.status != 200) {
        util::Log(L"Imgur upload failed (HTTP %d)", r.status);
        return std::string();
    }
    return Https(util::JsonGetString(r.body, "link"));
}

// ---------------------------------------------------------------- cache key

// the local picture of a track that would be uploaded: from the tags (own reader, else what AIMP read), else the
// image in the track's folder. 'from' = "embedded" / "folder".
bool LocalArt(const TrackInfo& t, const Config& cfg, Bytes& art, const char*& from) {
    art.clear();
    from = "embedded";
    if (t.fileName.empty() || util::IsUrl(t.fileName)) return false;
    if (cfg.srcEmbedded) ExtractEmbedded(t.fileName, art);
    if (art.empty() && cfg.srcEmbedded && t.art && LooksLikeImage(*t.art)) art = *t.art;   // read by AIMP
    if (art.empty() && cfg.srcFolder && FindFolderImage(util::DirName(t.fileName), cfg.coverNames, art)) from = "folder";
    return !art.empty();
}

// fingerprint of a local picture (FNV-1a, hex): an uploaded cover is uploaded again when the picture changed
std::string Print(const Bytes& b) {
    uint64_t h = 1469598103934665603ull;
    for (uint8_t c : b) h = (h ^ c) * 1099511628211ull;
    char buf[24];
    snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

// lower case as before 1.6.5 (A-Z only): the keys of covers cached by older versions stay the same
std::wstring KeyLower(std::wstring s) {
    for (wchar_t& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::string KeyOf(const TrackInfo& t) {
    std::wstring key;
    std::wstring a = KeyLower(t.albumArtist.empty() ? t.artist : t.albumArtist);
    if (!t.album.empty())
        key = L"a|" + a + L"|" + KeyLower(t.album);
    else if (!t.fileName.empty() && !util::IsUrl(t.fileName))
        key = L"f|" + KeyLower(t.fileName);
    else
        key = L"t|" + KeyLower(t.artist) + L"|" + KeyLower(t.title);
    char buf[24];
    snprintf(buf, sizeof buf, "%016llx", (unsigned long long)util::Fnv1a(key));
    return buf;
}

}  // namespace

// ================================================================== CoverResolver

CoverResolver::CoverResolver() {
    path_ = config::DataDir() + util::kPathSep + L"DiscordRPC_covers.tsv";
    LoadCache();
}

// one line per cover: key <TAB> url [<TAB> source [<TAB> unix time [<TAB> fingerprint of the uploaded picture]]]
void CoverResolver::LoadCache() {
    std::lock_guard<std::mutex> lk(mu_);
    std::string data;
    if (!util::ReadFileBytes(path_, data, 8u << 20)) return;
    std::vector<std::string> lines;
    for (size_t pos = 0; pos < data.size();) {
        size_t nl = data.find('\n', pos);
        std::string line = data.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? data.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
        lines.push_back(line);
        size_t tab2 = line.find('\t', tab + 1);
        CoverResult r;
        r.url = line.substr(tab + 1, tab2 == std::string::npos ? std::string::npos : tab2 - tab - 1);
        if (tab2 != std::string::npos) {
            size_t tab3 = line.find('\t', tab2 + 1);
            r.source = line.substr(tab2 + 1, tab3 == std::string::npos ? std::string::npos : tab3 - tab2 - 1);
            if (tab3 != std::string::npos) {
                r.stored = atoll(line.c_str() + tab3 + 1);
                size_t tab4 = line.find('\t', tab3 + 1);
                if (tab4 != std::string::npos) r.print = line.substr(tab4 + 1);
            }
        }
        cache_[line.substr(0, tab)] = r;
    }
    if (lines.size() > 3000) {   // keep the file small: rewrite it with the newest 2000 entries
        std::string out;
        for (size_t i = lines.size() - 2000; i < lines.size(); ++i) out += lines[i] + "\n";
        util::WriteFileBytes(path_, out);
    }
}

void CoverResolver::StoreCache(const std::string& key, const CoverResult& r) {
    std::lock_guard<std::mutex> lk(mu_);
    cache_[key] = r;
    negative_.erase(key);
    if (FILE* f = util::OpenFile(path_, "ab")) {
        std::string line = key + "\t" + r.url + "\t" + r.source + "\t" + std::to_string(r.stored);
        if (!r.print.empty()) line += "\t" + r.print;
        line += "\n";
        fwrite(line.data(), 1, line.size(), f);
        fclose(f);
    }
}

void CoverResolver::ClearCache() {
    std::lock_guard<std::mutex> lk(mu_);
    cache_.clear();
    negative_.clear();
    util::RemoveFile(path_);
}

void CoverResolver::Forget(const TrackInfo& t) {
    std::lock_guard<std::mutex> lk(mu_);
    cache_.erase(KeyOf(t));
    negative_.erase(KeyOf(t));
}

bool CoverResolver::Reachable(const std::string& url) { return ImageReachable(url); }

bool CoverResolver::ReadsTags(const std::wstring& path) {
    FILE* f = util::OpenFile(path, "rb");
    if (!f) return false;
    Bytes head;
    const bool ok = ReadAt(f, 0, 12, head) && (memcmp(head.data(), "ID3", 3) == 0 || memcmp(head.data(), "fLaC", 4) == 0 ||
                                               memcmp(&head[4], "ftyp", 4) == 0);
    fclose(f);
    return ok;
}

CoverResult CoverResolver::PeekCache(const TrackInfo& t) {
    std::string key = KeyOf(t);
    std::lock_guard<std::mutex> lk(mu_);
    auto it = cache_.find(key);
    return it == cache_.end() ? CoverResult() : it->second;
}

CoverResult CoverResolver::Resolve(const TrackInfo& t, const Config& cfg, bool verify) {
    if (!cfg.coverEnabled) return CoverResult();
    const std::string key = KeyOf(t);
    {
        std::lock_guard<std::mutex> lk(mu_);
        auto it = cache_.find(key);
        // an uploaded cover older than 3 days is checked once per session: upload hosts delete files (x0.at
        // after a while) or break (catbox.moe); a dead link is looked up / uploaded again.
        // verify (cover of the next track, prepared in advance): every cached cover is checked once per session -
        // the link still delivers a picture, and an uploaded one is still the picture of the file / folder
        const bool uploaded = it != cache_.end() && it->second.source.find('|') != std::string::npos;
        const bool old = it != cache_.end() && !checked_[key] &&
                         (verify || (uploaded && util::UnixTime() - it->second.stored > 3 * 86400));
        if (it != cache_.end() && !old) return it->second;
        if (old) {
            const CoverResult cached = it->second;
            checked_[key] = true;
            mu_.unlock();
            bool alive = true;
            if (uploaded && !cached.print.empty()) {
                Bytes art;
                const char* from = nullptr;
                if (LocalArt(t, cfg, art, from) && Print(art) != cached.print) {
                    util::Log(L"The cover of this album changed - uploading it again");
                    alive = false;
                }
            }
            if (alive) alive = ImageReachable(cached.url);
            mu_.lock();
            if (alive) return cached;
            if (web::Cancelled()) {   // not checked after all: next time again
                checked_.erase(key);
                CoverResult r;
                r.cancelled = true;
                return r;
            }
            util::Log(L"Cached cover is gone or changed (%ls) - looking it up again", util::FromUtf8(cached.url).c_str());
            cache_.erase(key);
        }
        auto n = negative_.find(key);
        if (n != negative_.end() && util::TickMs() - n->second < 10ull * 60 * 1000) return CoverResult();
    }

    CoverResult res;

    // a) local cover (tags / folder) -> public upload host
    auto uploadLocal = [&]() -> CoverResult {
        CoverResult r;
        if (cfg.uploadHost == 0 || !(cfg.srcEmbedded || cfg.srcFolder)) return r;
        Bytes art;
        const char* from = "embedded";
        if (!LocalArt(t, cfg, art, from)) return r;
        Bytes upload = ToJpeg(art, 512);
        if (upload.empty() && IsJpegOrPng(art) && art.size() <= (5u << 20)) upload = art;  // GDI+ failed / Linux: raw
        if (upload.empty()) return r;
        // the chosen host first; if it fails (or delivers nothing), x0.at / catbox.moe stand in.
        // A host that failed is skipped for 30 minutes.
        static std::mutex hostMu;
        static std::map<int, uint64_t> failedAt;
        int order[3] = {cfg.uploadHost, cfg.uploadHost == 3 ? 1 : 3, -1};
        if (cfg.uploadHost == 2 && cfg.imgurClientId.empty()) order[0] = 3, order[1] = 1;
        for (int host : order) {
            if (host <= 0 || web::Cancelled()) continue;
            {
                std::lock_guard<std::mutex> lk(hostMu);
                auto f = failedAt.find(host);
                if (f != failedAt.end() && util::TickMs() - f->second < 30ull * 60 * 1000) continue;
            }
            const char* name = host == 2 ? "Imgur" : host == 3 ? "x0.at" : "catbox.moe";
            std::string url;
            {   // an upload once started is finished (and checked): stopping it halfway would only upload it twice
                web::CancelScope finish{std::function<bool()>()};
                url = host == 2 ? ImgurUpload(upload, cfg.imgurClientId)
                    : host == 3 ? X0Upload(upload) : CatboxUpload(upload);
                if (!url.empty() && !ImageReachable(url)) {
                    util::Log(L"%ls: the uploaded cover cannot be loaded (%ls) - not used",
                              util::FromUtf8(name).c_str(), util::FromUtf8(url).c_str());
                    url.clear();
                }
            }
            if (url.empty()) {
                std::lock_guard<std::mutex> lk(hostMu);
                failedAt[host] = util::TickMs();
                continue;
            }
            r.url = url;
            r.source = std::string(from) + "|" + name;
            r.print = Print(art);
            util::Log(L"Cover uploaded to %ls: %ls", util::FromUtf8(name).c_str(), util::FromUtf8(url).c_str());
            break;
        }
        return r;
    };

    if (cfg.preferLocal) res = uploadLocal();
    if (res.url.empty()) res = LookupOnline(t, cfg);
    if (res.url.empty() && !cfg.preferLocal) res = uploadLocal();
    if (res.url.size() > 256) res.url.clear();  // Discord limit for image keys / URLs

    if (res.url.empty() && web::Cancelled()) {   // stopped for something more urgent: not "nothing found"
        res = CoverResult();
        res.cancelled = true;
        return res;
    }
    if (!res.url.empty()) {
        res.stored = util::UnixTime();
        StoreCache(key, res);
    } else {
        res.source.clear();
        std::lock_guard<std::mutex> lk(mu_);
        negative_[key] = util::TickMs();
    }
    return res;
}

bool CoverResolver::EnsureImaging() {
#ifdef _WIN32
    return EnsureGdip();
#else
    return true;
#endif
}

void CoverResolver::ShutdownImaging() {
#ifdef _WIN32
    std::lock_guard<std::mutex> lk(g_gdipMutex);
    if (g_gdipToken) {
        Gdiplus::GdiplusShutdown(g_gdipToken);
        g_gdipToken = 0;
    }
#endif
}
