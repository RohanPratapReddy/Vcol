// values.hpp: what glue for a library in C or C++ needs to be an add-on of Vcol (.dmp/design/addon-libraries.md). `vcol addon attach NAME --cpp HEADER --lib DIR` writes host.cpp
// from the words of the user (functions.json: which functions, which types) and builds it with the user's compiler behind the locks of utils/versioning/external/code.
// A header says too little for Vcol to guess: which number is the length of which array, who frees memory. So C and C++ always need words; nothing is called that has none.
// It speaks the messages of addon-functions.md section 6 on the standard input and output. An exception of the library makes that one row an error; a crash ends this process only.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>
#include <unistd.h>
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
template <> inline bool Args::get<bool>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); return c[k].data[r] != 0; }
template <> inline std::string Args::get<std::string>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); uint32_t a = r32(c[k].offs + 4 * size_t(r)), b = r32(c[k].offs + 4 * size_t(r) + 4); return std::string((const char *)c[k].body + a, b - a); }
template <> inline std::vector<double> Args::get<std::vector<double>>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); uint32_t a = r32(c[k].offs + 4 * size_t(r)), b = r32(c[k].offs + 4 * size_t(r) + 4); std::vector<double> v((b - a) / 8); if (!v.empty()) std::memcpy(v.data(), c[k].body + a, v.size() * 8); return v; }
template <> inline std::vector<int64_t> Args::get<std::vector<int64_t>>(size_t k) const { if (none(k)) throw std::invalid_argument("blank"); uint32_t a = r32(c[k].offs + 4 * size_t(r)), b = r32(c[k].offs + 4 * size_t(r) + 4); std::vector<int64_t> v((b - a) / 8); if (!v.empty()) std::memcpy(v.data(), c[k].body + a, v.size() * 8); return v; }
template <> inline std::optional<double> Args::get<std::optional<double>>(size_t k) const { if (none(k)) return std::nullopt; return get<double>(k); }

/* a number on its way into a parameter of the library: exactly, or an error of its row. Written as x0, x1 .. in the glue, so that `int f(int)` never gets a cut int64_t */
template <class V> struct Num {
    V v;
    template <class T, class = std::enable_if_t<std::is_arithmetic_v<T>>> operator T() const {
        if constexpr (std::is_same_v<T, V>) return v;
        else if constexpr (std::is_same_v<T, bool>) { if (v != 0 && v != 1) throw std::out_of_range("neither 0 nor 1, and the library takes yes or no"); return v != 0; }
        else if constexpr (std::is_floating_point_v<V> && std::is_floating_point_v<T>) return T(v);      /* a float has fewer digits: that is the library's own choice */
        else if constexpr (std::is_floating_point_v<V>) { if (!(v == std::floor(v)) || v < -9007199254740992.0 || v > 9007199254740992.0) throw std::invalid_argument("not a whole number, and the library takes one"); return Num<int64_t>{int64_t(v)}.operator T(); }
        else if constexpr (std::is_floating_point_v<T>) { if (v > (int64_t(1) << std::numeric_limits<T>::digits) || v < -(int64_t(1) << std::min(62, std::numeric_limits<T>::digits))) throw std::out_of_range("too large to be exact in the number the library takes"); return T(v); }
        else { if ((std::is_unsigned_v<T> && v < 0) || (sizeof(T) < sizeof(V) && (v < V(std::numeric_limits<T>::min()) || v > V(std::numeric_limits<T>::max())))) throw std::out_of_range("out of the range of the whole number the library takes"); return T(v); }
    }
};
template <class T> struct Way { using type = T &; static T &of(T &x) { return x; } };
template <> struct Way<int64_t> { using type = Num<int64_t>; static type of(int64_t x) { return {x}; } };
template <> struct Way<double> { using type = Num<double>; static type of(double x) { return {x}; } };
/* calls the library with checked numbers; where it is a template or has several meanings, with the values as they are, which then have to fit without a doubt */
struct Probe {};                                                      /* only a template takes this: there a Num would become the type of the template itself */
template <class A> constexpr bool number = !std::is_same_v<typename Way<A>::type, A &>;
template <class F, size_t K, class... A, size_t... I> constexpr bool takes_all(std::index_sequence<I...>) { return std::is_invocable_v<F, std::conditional_t<K == I, Probe, typename Way<A>::type>...>; }
template <class F, class... A, size_t... K> constexpr bool is_template(std::index_sequence<K...>) { return ((number<A> && takes_all<F, K, A...>(std::index_sequence_for<A...>{})) || ...) || ((number<A> || ...) && std::is_invocable_v<F, std::conditional_t<number<A>, Probe, typename Way<A>::type>...>); }
template <class F, class... A> decltype(auto) call(F f, A &...a) { if constexpr (std::is_invocable_v<F, typename Way<A>::type...> && !is_template<F, A...>(std::index_sequence_for<A...>{})) return f(Way<A>::of(a)...); else return f(a...); }
inline const char *cstr(const std::string &s) { if (s.find('\0') != std::string::npos) throw std::invalid_argument("a text with a zero inside, which C cannot take"); return s.c_str(); }

inline void want(bool ok) { if (!ok) throw std::logic_error("the library gave another type than the one described"); }
inline bool utf8(const char *p, size_t n) {
    const unsigned char *s = (const unsigned char *)p;
    for (size_t k = 0; k < n;) { unsigned c = s[k]; size_t l = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0; if (!l || k + l > n) return false;
        for (size_t z = 1; z < l; z++) if ((s[k + z] & 0xC0) != 0x80) return false;
        if (l > 2 && ((c == 0xE0 && s[k + 1] < 0xA0) || (c == 0xED && s[k + 1] > 0x9F) || (c == 0xF0 && s[k + 1] < 0x90) || (c == 0xF4 && s[k + 1] > 0x8F))) return false;
        k += l; }
    return true;
}
/* the text of an error: at most 200 bytes, never cut inside a letter, always UTF-8 */
inline std::string said(std::string t) { if (t.size() > 200) { size_t n = 200; while (n && ((unsigned char)t[n] & 0xC0) == 0x80) n--; t.resize(n); } if (!utf8(t.data(), t.size())) for (char &c : t) if ((unsigned char)c >= 0x80) c = '?'; for (char &c : t) if (!c) c = ' '; return t; }
template <class T, class = std::enable_if_t<std::is_arithmetic_v<T>>> inline void put(Out &o, T v) {
    if (o.kind == YESNO) { want(std::is_same_v<T, bool>); uint8_t b = v != 0; o.fixed(&b, 1); }
    else if (o.kind == NUMBER) { want(!std::is_same_v<T, bool>); double d; if constexpr (std::is_floating_point_v<T>) d = double(v); else { if (v > (T)0 && uint64_t(v) > uint64_t(1) << 53) throw std::out_of_range("too large to be an exact number"); if constexpr (std::is_signed_v<T>) if (int64_t(v) < -(int64_t(1) << 53)) throw std::out_of_range("too large to be an exact number"); d = double(v); } o.fixed(&d, 8); }
    else if (o.kind == WHOLE) {
        want(!std::is_same_v<T, bool>); int64_t w;
        if constexpr (std::is_floating_point_v<T>) { if (!(v == std::floor(v)) || v < T(-9007199254740992.0) || v > T(9007199254740992.0)) throw std::out_of_range("the result is no whole number, and one was described"); w = int64_t(v); }
        else { if (v > (T)0 && uint64_t(v) > uint64_t(INT64_MAX)) throw std::out_of_range("too large for a whole number of 64 bits"); w = int64_t(v); }
        o.fixed(&w, 8);
    } else want(false);
}
inline void put(Out &o, const std::string &v) { want(o.kind == TEXT); if (!utf8(v.data(), v.size())) throw std::invalid_argument("the result is a text that is not UTF-8"); o.piece(v.data(), v.size()); }
inline void put(Out &o, const char *v) { if (!v) o.hole(); else put(o, std::string(v)); }
inline void put(Out &o, const std::vector<double> &v) { want(o.kind == LIST && o.inner == NUMBER); o.piece(v.data(), v.size() * 8); }
inline void put(Out &o, const std::vector<int64_t> &v) { want(o.kind == LIST && o.inner == WHOLE); o.piece(v.data(), v.size() * 8); }
template <class T> inline void put(Out &o, const std::optional<T> &v) { if (v) put(o, *v); else o.hole(); }

struct Fn { const char *name; std::vector<In> in; uint8_t out, out_inner; void (*call)(const Args &, Out &); };

inline void w8(std::string &s, uint8_t v) { s.push_back(char(v)); }
inline void w32(std::string &s, uint32_t v) { char b[4]; std::memcpy(b, &v, 4); s.append(b, 4); }
inline void wtext(std::string &s, const char *t) { w32(s, uint32_t(std::strlen(t))); s.append(t); }
/* the messages keep the standard input and output for themselves: what a library prints goes to the standard error, which Vcol notes, and what it reads is empty */
inline FILE *from = nullptr, *to = nullptr;
inline bool take_pipe() {
    int o = dup(1), i = dup(0), p[2]; if (o < 0 || i < 0 || pipe(p)) return false;
    std::fflush(stdout); close(p[1]); if (dup2(2, 1) < 0 || dup2(p[0], 0) < 0) return false;
    close(p[0]); to = fdopen(o, "wb"); from = fdopen(i, "rb"); return to && from;
}
inline void send(uint8_t kind, const std::string &body) {
    size_t at = 0;
    do { size_t n = std::min(body.size() - at, size_t(1) << 20); bool more = at + n < body.size(); std::string h; w8(h, uint8_t(kind | (more ? 128 : 0))); h.append(3, '\0'); w32(h, uint32_t(n)); std::fwrite(h.data(), 1, h.size(), to); std::fwrite(body.data() + at, 1, n, to); at += n; } while (at < body.size());
    std::fflush(to);
}
inline bool receive(uint8_t &kind, std::string &body) {
    body.clear();
    for (;;) { unsigned char h[8]; if (std::fread(h, 1, 8, from) != 8) return false; uint32_t n = r32(h + 4); size_t at = body.size(); body.resize(at + n); if (n && std::fread(&body[at], 1, n, from) != n) return false; kind = h[0] & 127; if (!(h[0] & 128)) return true; }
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
    if ((w == "describe" || w == "serve") && !take_pipe()) return 1;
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
            catch (const std::exception &e) { if (o.rows == before) o.hole(); std::string m; w32(m, r); wtext(m, said(e.what()).c_str()); send(74, m); }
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
