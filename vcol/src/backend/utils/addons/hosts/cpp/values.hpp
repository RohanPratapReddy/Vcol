// values.hpp: what glue for a library in C or C++ needs to be an add-on of Vcol (.dmp/design/addon-libraries.md). `vcol addon attach NAME --cpp HEADER --lib DIR` writes host.cpp
// from the words of the user (functions.json: which functions, which types) and builds it with the user's compiler behind the locks of utils/versioning/external/code.
// A header says too little for Vcol to guess: which number is the length of which array, who frees memory. So C and C++ always need words; nothing is called that has none.
// It speaks the messages of addon-functions.md section 6 on the standard input and output. An exception of the library makes that one row an error; a crash ends this process only.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace vh {
enum : uint8_t { NUMBER = 1, WHOLE, DECIMAL, TEXT, YESNO, DATE, TIME, BYTES, LIST };
struct In { const char *name; uint8_t kind, inner; const char *def; bool rep; };
struct Col { uint8_t kind = 0, inner = 0; uint32_t rows = 0; const uint8_t *blank = nullptr, *data = nullptr, *offs = nullptr, *body = nullptr;
    bool none(uint32_t r) const { return blank && (blank[r / 8] >> (r % 8) & 1); } };
struct Out { uint8_t kind, inner; std::vector<uint8_t> blank, data, body; std::vector<uint32_t> offs{0}; uint32_t rows = 0;
    void hole() { if (blank.size() * 8 <= rows) blank.push_back(0); blank[rows / 8] |= uint8_t(1u << (rows % 8)); size_t s = size(kind); if (s) data.insert(data.end(), s, 0); else offs.push_back(uint32_t(body.size())); rows++; }
    static size_t size(uint8_t k) { return k == YESNO ? 1 : k == DECIMAL ? 16 : (k == NUMBER || k == WHOLE || k == DATE || k == TIME) ? 8 : 0; }
    void fixed(const void *p, size_t n) { if (blank.size() * 8 <= rows) blank.push_back(0); data.insert(data.end(), (const uint8_t *)p, (const uint8_t *)p + n); rows++; }
    void piece(const void *p, size_t n) { if (blank.size() * 8 <= rows) blank.push_back(0); body.insert(body.end(), (const uint8_t *)p, (const uint8_t *)p + n); offs.push_back(uint32_t(body.size())); rows++; } };
struct Args {
    const std::vector<Col> &c; uint32_t r;
    template <class T> T get(size_t k) const;
    bool none(size_t k) const { return k >= c.size() || c[k].none(r); }
};
inline uint64_t r64(const uint8_t *p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
inline uint32_t r32(const uint8_t *p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
template <> inline double Args::get<double>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); double d; std::memcpy(&d, c[k].data + 8 * size_t(r), 8); return d; }
template <> inline int64_t Args::get<int64_t>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); return int64_t(r64(c[k].data + 8 * size_t(r))); }
template <> inline int Args::get<int>(size_t k) const { int64_t v = get<int64_t>(k); if (v != int(v)) throw std::out_of_range("too large for an int"); return int(v); }
template <> inline bool Args::get<bool>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); return c[k].data[r] != 0; }
template <> inline std::string Args::get<std::string>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); uint32_t a = r32(c[k].offs + 4 * size_t(r)), b = r32(c[k].offs + 4 * size_t(r) + 4); return std::string((const char *)c[k].body + a, b - a); }
template <> inline std::vector<double> Args::get<std::vector<double>>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); uint32_t a = r32(c[k].offs + 4 * size_t(r)), b = r32(c[k].offs + 4 * size_t(r) + 4); std::vector<double> v((b - a) / 8); if (!v.empty()) std::memcpy(v.data(), c[k].body + a, v.size() * 8); return v; }
template <> inline std::optional<double> Args::get<std::optional<double>>(size_t k) const { if (none(k)) return std::nullopt; return get<double>(k); }

inline void put(Out &o, double v) { o.fixed(&v, 8); }
inline void put(Out &o, int64_t v) { if (o.kind == NUMBER) { double d = double(v); o.fixed(&d, 8); } else o.fixed(&v, 8); }
inline void put(Out &o, int v) { put(o, int64_t(v)); }
inline void put(Out &o, long long v) { put(o, int64_t(v)); }
inline void put(Out &o, bool v) { uint8_t b = v; o.fixed(&b, 1); }
inline void put(Out &o, const std::string &v) { o.piece(v.data(), v.size()); }
inline void put(Out &o, const char *v) { if (!v) o.hole(); else o.piece(v, std::strlen(v)); }
inline void put(Out &o, const std::vector<double> &v) { o.piece(v.data(), v.size() * 8); }
template <class T> inline void put(Out &o, const std::optional<T> &v) { if (v) put(o, *v); else o.hole(); }

struct Fn { const char *name; std::vector<In> in; uint8_t out, out_inner; void (*call)(const Args &, Out &); };

inline void w8(std::string &s, uint8_t v) { s.push_back(char(v)); }
inline void w32(std::string &s, uint32_t v) { char b[4]; std::memcpy(b, &v, 4); s.append(b, 4); }
inline void wtext(std::string &s, const char *t) { w32(s, uint32_t(std::strlen(t))); s.append(t); }
inline void send(uint8_t kind, const std::string &body) {
    size_t at = 0;
    do { size_t n = std::min(body.size() - at, size_t(1) << 20); bool more = at + n < body.size(); std::string h; w8(h, uint8_t(kind | (more ? 128 : 0))); h.append(3, '\0'); w32(h, uint32_t(n)); std::fwrite(h.data(), 1, h.size(), stdout); std::fwrite(body.data() + at, 1, n, stdout); at += n; } while (at < body.size());
    std::fflush(stdout);
}
inline bool receive(uint8_t &kind, std::string &body) {
    body.clear();
    for (;;) { unsigned char h[8]; if (std::fread(h, 1, 8, stdin) != 8) return false; uint32_t n = r32(h + 4); size_t at = body.size(); body.resize(at + n); if (n && std::fread(&body[at], 1, n, stdin) != n) return false; kind = h[0] & 127; if (!(h[0] & 128)) return true; }
}
inline std::string describe(const char *name, const char *version, const char *licence, const Fn *f, size_t n) {
    std::string s; w32(s, 2); wtext(s, name); wtext(s, version); wtext(s, licence); w32(s, 0); w32(s, 0); w32(s, 0); wtext(s, ""); w32(s, uint32_t(n));
    for (size_t k = 0; k < n; k++) {
        wtext(s, f[k].name); w32(s, uint32_t(f[k].in.size()));
        for (const In &i : f[k].in) { wtext(s, i.name); w8(s, i.kind); w8(s, i.inner); w8(s, i.def ? 1 : 0); wtext(s, i.def ? i.def : ""); w8(s, i.rep); w8(s, 0); wtext(s, ""); }
        w8(s, f[k].out); w8(s, f[k].out_inner); w8(s, 1); w8(s, 1); w8(s, 0); wtext(s, "");
    }
    return s;
}
inline int main(int argc, char **argv, const char *name, const char *version, const char *licence, const Fn *f, size_t n) {
    std::string about = describe(name, version, licence, f, n), w = argc > 1 ? argv[1] : "";
    if (w == "describe") { send(64, about); return 0; }
    if (w == "check") return 0;
    if (w == "look") { std::printf("{\"ready\":["); for (size_t k = 0; k < n; k++) std::printf("%s{\"call\":\"%s\",\"name\":\"%s\",\"from\":\"word\"}", k ? "," : "", f[k].name, f[k].name); std::printf("],\"word\":[],\"not\":[]}"); return 0; }
    if (w != "serve") { std::fprintf(stderr, "this is glue of Vcol for a library in C or C++\n"); return 2; }
    uint8_t kind; std::string b;
    while (receive(kind, b)) {
        if (kind == 1) { send(65, about); continue; }
        if (kind != 8 || b.size() < 12) { std::string e; w8(e, 1); wtext(e, "this add-on has only functions"); send(67, e); continue; }
        const uint8_t *p = (const uint8_t *)b.data(); uint32_t index = r32(p), rows = r32(p + 4), count = uint32_t(p[8] | p[9] << 8); size_t at = 12;
        if (index >= n) return 1;
        std::vector<Col> cols(count);
        for (Col &c : cols) {                                         // the port in Rust has checked every length already; this only finds the parts
            c.kind = p[at]; uint8_t flags = p[at + 1]; c.inner = p[at + 2]; c.rows = r32(p + at + 4); at += 8;
            if (flags & 1) { c.blank = p + at; at += (c.rows + 7) / 8; }
            size_t s = Out::size(c.kind);
            if (s) { c.data = p + at; at += s * c.rows; } else { c.offs = p + at; at += 4 * (size_t(c.rows) + 1); c.body = p + at; at += r32(c.offs + 4 * size_t(c.rows)); }
        }
        Out o; o.kind = f[index].out; o.inner = f[index].out_inner;
        for (uint32_t r = 0; r < rows; r++) {
            size_t before = o.rows;
            try { f[index].call(Args{cols, r}, o); }
            catch (const std::exception &e) { if (o.rows == before) o.hole(); std::string m; w32(m, r); std::string t = e.what(); wtext(m, t.substr(0, 200).c_str()); send(74, m); }
            catch (...) { if (o.rows == before) o.hole(); std::string m; w32(m, r); wtext(m, "an exception without a text"); send(74, m); }
        }
        std::string col; w8(col, 1); w8(col, 0);                      // u16: one column
        bool any = false; for (uint8_t x : o.blank) any |= x != 0;
        w8(col, o.kind); w8(col, any); w8(col, o.inner); w8(col, 0); w32(col, o.rows);
        if (any) { o.blank.resize((o.rows + 7) / 8); col.append((const char *)o.blank.data(), o.blank.size()); }
        if (Out::size(o.kind)) col.append((const char *)o.data.data(), o.data.size()); else { for (uint32_t x : o.offs) w32(col, x); col.append((const char *)o.body.data(), o.body.size()); }
        send(73, col);
    }
    return 0;
}
}  // namespace vh
