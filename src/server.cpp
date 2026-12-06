#include "server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

#include "crypto.hpp"

namespace aether::server {

namespace {

using namespace std::chrono_literals;

std::atomic<bool> g_stop{false};
constexpr size_t kMaxClients = 64;
constexpr size_t kMaxMessage = 256 * 1024;
constexpr int64_t kMaxStep = 2'000'000;
constexpr uint64_t kLengthCap = 2'000'000;
constexpr uint64_t kFusionCycles = 50'000;
constexpr size_t kFusionMaxText = 256;

// ---------------------------------------------------------------------------
// JSON-Hilfen
// ---------------------------------------------------------------------------
std::string utf8_sanitize(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        const auto c = static_cast<unsigned char>(in[i]);
        size_t len = 0;
        uint32_t cp = 0;
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        } else if ((c >> 5) == 0x6) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c >> 4) == 0xE) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c >> 3) == 0x1E) {
            len = 4;
            cp = c & 0x07;
        }
        bool ok = len > 0 && i + len <= in.size();
        for (size_t k = 1; ok && k < len; ++k) {
            const auto cc = static_cast<unsigned char>(in[i + k]);
            if ((cc >> 6) != 0x2) ok = false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (ok) {
            if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
                (cp >= 0xD800 && cp <= 0xDFFF))
                ok = false;
        }
        if (ok) {
            out.append(in.substr(i, len));
            i += len;
        } else {
            out.append("\xEF\xBF\xBD");  // U+FFFD
            ++i;
        }
    }
    return out;
}

std::string js(std::string_view raw) {
    const std::string s = utf8_sanitize(raw);
    std::string o = "\"";
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            case '<': o += "\\u003c"; break;  // nie als HTML interpretierbar
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    o += buf;
                } else {
                    o.push_back(ch);
                }
        }
    }
    o.push_back('"');
    return o;
}

std::string num(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

std::string hex64(uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

// ---------------------------------------------------------------------------
// Socket-Hilfen
// ---------------------------------------------------------------------------
bool send_all(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const uint8_t*>(data);
    while (len > 0) {
        const ssize_t n = ::send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool recv_all(int fd, void* data, size_t len) {
    auto* p = static_cast<uint8_t*>(data);
    while (len > 0) {
        const ssize_t n = ::recv(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---------------------------------------------------------------------------
// Statische Dateien
// ---------------------------------------------------------------------------
struct StaticFile {
    std::string body;
    std::string type;
};
std::map<std::string, StaticFile> g_files;

void load_static(const std::string& dir) {
    const std::vector<std::pair<std::string, std::string>> files = {
        {"index.html", "text/html; charset=utf-8"},
        {"app.js", "text/javascript; charset=utf-8"},
        {"style.css", "text/css; charset=utf-8"},
        {"favicon.svg", "image/svg+xml"},
    };
    for (const auto& [name, type] : files) {
        std::ifstream f(dir + "/" + name, std::ios::binary);
        if (!f) {
            std::fprintf(stderr, "[http] WARNUNG: %s/%s fehlt\n", dir.c_str(), name.c_str());
            continue;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        g_files["/" + name] = {ss.str(), type};
    }
    if (g_files.count("/index.html")) g_files["/"] = g_files["/index.html"];
}

const char* kSecurityHeaders =
    "X-Content-Type-Options: nosniff\r\n"
    "Referrer-Policy: same-origin\r\n"
    "Cross-Origin-Opener-Policy: same-origin\r\n"
    "Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "
    "connect-src 'self' wss: ws:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'; object-src 'none'\r\n";

void http_respond(int fd, int status, const std::string& reason, const std::string& type, const std::string& body,
                  bool head_only) {
    std::ostringstream h;
    h << "HTTP/1.1 " << status << " " << reason << "\r\n"
      << "Content-Type: " << type << "\r\n"
      << "Content-Length: " << body.size() << "\r\n"
      << "Cache-Control: no-cache\r\n"
      << kSecurityHeaders << "Connection: close\r\n\r\n";
    const std::string hs = h.str();
    send_all(fd, hs.data(), hs.size());
    if (!head_only) send_all(fd, body.data(), body.size());
}

// ---------------------------------------------------------------------------
// Client / Sitzung
// ---------------------------------------------------------------------------
struct Client {
    int fd = -1;
    std::mutex write_mu;
    std::atomic<bool> alive{true};

    std::mutex mu;  // schützt alles darunter
    chronos::VM vm;
    uint64_t max_cycle = 0;
    bool length_capped = false;
    bool vm_dirty = false;
    std::string tab = "chaos";
    bool watching = false;
    uint64_t msg_window_start = 0;
    int msg_count = 0;

    bool send_text(const std::string& payload) {
        uint8_t hdr[10];
        size_t hl = 0;
        hdr[hl++] = 0x81;  // FIN + Text
        const size_t n = payload.size();
        if (n < 126) {
            hdr[hl++] = static_cast<uint8_t>(n);
        } else if (n <= 0xFFFF) {
            hdr[hl++] = 126;
            hdr[hl++] = static_cast<uint8_t>(n >> 8);
            hdr[hl++] = static_cast<uint8_t>(n);
        } else {
            hdr[hl++] = 127;
            for (int i = 7; i >= 0; --i) hdr[hl++] = static_cast<uint8_t>(static_cast<uint64_t>(n) >> (8 * i));
        }
        std::lock_guard lk(write_mu);
        if (!alive.load()) return false;  // unter dem Lock prüfen: fd könnte sonst schon geschlossen sein
        if (!send_all(fd, hdr, hl) || !send_all(fd, payload.data(), payload.size())) {
            kill();
            return false;
        }
        return true;
    }
    void send_control(uint8_t opcode, const std::string& payload) {
        uint8_t hdr[2] = {static_cast<uint8_t>(0x80 | opcode), static_cast<uint8_t>(std::min<size_t>(payload.size(), 125))};
        std::lock_guard lk(write_mu);
        if (!alive.load()) return;
        send_all(fd, hdr, 2);
        send_all(fd, payload.data(), hdr[1]);
    }
    void kill() {
        if (alive.exchange(false)) ::shutdown(fd, SHUT_RDWR);
    }
};

std::mutex g_clients_mu;
std::vector<std::shared_ptr<Client>> g_clients;
Context* g_ctx = nullptr;

// ---------------------------------------------------------------------------
// Nachrichten
// ---------------------------------------------------------------------------
std::string hello_json(const Context& c) {
    const auto& fp = c.fingerprint;
    const auto pin = c.harvester.pin_info();
    std::string o = "{\"t\":\"hello\",\"examples\":[";
    bool first = true;
    for (const auto& ex : chronos::examples()) {
        if (!first) o += ",";
        first = false;
        o += "{\"id\":" + js(ex.id) + ",\"title\":" + js(ex.title) + ",\"src\":" + js(ex.source) + "}";
    }
    o += "],\"fp\":{\"vendor\":" + js(fp.vendor) + ",\"brand\":" + js(fp.brand) + ",\"signature\":" + js(fp.signature) +
         ",\"silicon_id\":" + js(crypto::hex(fp.silicon_id.data(), 64)) +
         ",\"timing_sig\":" + js(crypto::hex(fp.timing_sig.data(), 64)) + ",\"stability\":" + num(fp.timing_stability) +
         ",\"runs\":" + std::to_string(fp.timing_runs) + ",\"details\":[";
    for (size_t i = 0; i < fp.details.size(); ++i) o += (i ? "," : "") + js(fp.details[i]);
    o += "],\"timing\":[";
    for (size_t i = 0; i < fp.timing_names.size(); ++i)
        o += std::string(i ? "," : "") + "{\"name\":" + js(fp.timing_names[i]) + ",\"ticks\":" + num(fp.timing_features[i]) + "}";
    o += "]},\"pin\":{\"pinned\":" + std::string(pin.pinned ? "true" : "false") + ",\"cores\":[" +
         std::to_string(pin.core[0]) + "," + std::to_string(pin.core[1]) + "],\"note\":" + js(pin.note) + "}";
    o += ",\"tsc_ghz\":" + num(c.harvester.ticks_per_ns());
    const auto& st = c.selftest;
    o += ",\"selftest\":{\"ok\":" + std::string(st.ok ? "true" : "false") + ",\"cycles\":" + std::to_string(st.cycles) +
         ",\"ms\":" + num(st.ms) + ",\"h0\":" + js(st.hash_start) + ",\"h1\":" + js(st.hash_mid) + ",\"h2\":" +
         js(st.hash_end) + ",\"message\":" + js(st.message) + "}";
    o += ",\"vault_key_id\":" + js(c.vault.key_id());
    o += ",\"limits\":{\"fusion_text\":" + std::to_string(kFusionMaxText) + ",\"step\":" + std::to_string(kMaxStep) + "}}";
    return o;
}

std::string vm_json(Client& cl) {
    const auto& vm = cl.vm;
    std::string o = "{\"t\":\"vm\",\"loaded\":" + std::string(vm.loaded() ? "true" : "false") +
                    ",\"pc\":" + std::to_string(vm.pc()) + ",\"line\":" + std::to_string(vm.current_line()) +
                    ",\"cycle\":" + std::to_string(vm.cycle()) + ",\"max\":" + std::to_string(cl.max_cycle) +
                    ",\"capped\":" + (cl.length_capped ? "true" : "false") + ",\"halted\":" +
                    (vm.halted() ? "true" : "false") + ",\"fault\":" + js(vm.fault()) + ",\"regs\":[";
    const auto& r = vm.regs();
    for (size_t i = 0; i < r.size(); ++i) o += std::string(i ? "," : "") + "\"" + hex64(r[i]) + "\"";
    // Heatmap: 1024 Zellen à 64 Byte, Wert = gesetzte Bits / 2 (0..255)
    const auto& mem = vm.memory();
    std::array<uint8_t, 1024> heat{};
    for (size_t cell = 0; cell < 1024; ++cell) {
        unsigned pop = 0;
        for (size_t k = 0; k < 64; k += 8) {
            uint64_t w;
            std::memcpy(&w, mem.data() + cell * 64 + k, 8);
            pop += static_cast<unsigned>(__builtin_popcountll(w));
        }
        heat[cell] = static_cast<uint8_t>(std::min(255u, pop / 2));
    }
    o += "],\"heat\":\"" + crypto::base64_encode(heat.data(), heat.size()) + "\"";
    o += ",\"mem\":\"" + crypto::base64_encode(mem.data(), 512) + "\"}";
    return o;
}

std::string err_json(const std::string& t, const std::string& msg) {
    return "{\"t\":" + js(t) + ",\"ok\":false,\"error\":" + js(msg) + "}";
}

// Läuft vorwärts bis HALT (max. Cap), merkt sich die Länge und spult sofort zurück.
// Dient zugleich als Umkehrbarkeits-Prüfung des geladenen Programms.
bool measure_length(Client& cl, std::string& error) {
    const auto h0 = cl.vm.state_hash();
    const int64_t n = cl.vm.step(static_cast<int64_t>(kLengthCap));
    std::string fault = cl.vm.fault();
    cl.length_capped = !cl.vm.halted() && fault.empty();
    if (!fault.empty()) {
        error = fault + " (nach " + std::to_string(n) + " Takten)";
        return false;
    }
    cl.vm.step(-n);
    if (cl.vm.state_hash() != h0) {
        error = "Rückspulen nach Längenmessung nicht bitgenau – Programm abgelehnt";
        return false;
    }
    cl.max_cycle = static_cast<uint64_t>(n);
    return true;
}

void set_tab(Client& cl, const std::string& tab) {
    cl.tab = tab;
    const bool want = tab == "chaos";
    if (want && !cl.watching) g_ctx->harvester.add_watcher();
    if (!want && cl.watching) g_ctx->harvester.remove_watcher();
    cl.watching = want;
    cl.vm_dirty = true;
}

void handle_message(Client& cl, const std::string& msg) {
    auto& ctx = *g_ctx;
    const size_t nl = msg.find('\n');
    const std::string head = msg.substr(0, nl);
    const std::string payload = nl == std::string::npos ? std::string{} : msg.substr(nl + 1);
    std::istringstream hs(head);
    std::string cmd;
    hs >> cmd;

    if (cmd == "TAB") {
        std::string tab;
        hs >> tab;
        if (tab != "chaos" && tab != "vm" && tab != "fusion") return;
        std::lock_guard lk(cl.mu);
        set_tab(cl, tab);
        return;
    }
    if (cmd == "RNG") {
        long n = 32;
        hs >> n;
        n = std::clamp<long>(n, 1, 4096);
        std::vector<uint8_t> buf(static_cast<size_t>(n));
        const auto t0 = std::chrono::steady_clock::now();
        if (!ctx.harvester.read(buf.data(), buf.size(), 4000)) {
            cl.send_text(err_json("rng", "Harvester liefert gerade nicht genug Entropie"));
            return;
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        cl.send_text("{\"t\":\"rng\",\"ok\":true,\"n\":" + std::to_string(n) + ",\"ms\":" + num(ms) + ",\"hex\":\"" +
                     crypto::hex(buf.data(), buf.size()) + "\"}");
        return;
    }
    if (cmd == "VENC") {
        std::string error;
        auto r = ctx.vault.encrypt(payload, error);
        cl.send_text(r ? "{\"t\":\"venc\",\"ok\":true,\"data\":" + js(*r) + "}" : err_json("venc", error));
        return;
    }
    if (cmd == "VDEC") {
        std::string error;
        auto r = ctx.vault.decrypt(payload, error);
        cl.send_text(r ? "{\"t\":\"vdec\",\"ok\":true,\"text\":" + js(*r) + "}" : err_json("vdec", error));
        return;
    }
    if (cmd == "ASM" || cmd == "FUSION") {
        std::string source = payload;
        int blocks = 0, rounds = 0;
        size_t text_len = 0;
        if (cmd == "FUSION") {
            if (payload.empty()) {
                cl.send_text(err_json("fusion", "Bitte einen Text eingeben"));
                return;
            }
            if (payload.size() > kFusionMaxText) {
                cl.send_text(err_json("fusion", "Text zu lang (max. " + std::to_string(kFusionMaxText) + " Byte)"));
                return;
            }
            text_len = payload.size();
            source = chronos::fusion_source(std::vector<uint8_t>(payload.begin(), payload.end()), kFusionCycles, blocks,
                                            rounds);
        }
        const char* tname = cmd == "FUSION" ? "fusion" : "asm";
        auto as = chronos::assemble(source);
        if (!as.ok) {
            cl.send_text("{\"t\":\"" + std::string(tname) + "\",\"ok\":false,\"error\":" + js(as.error) +
                         ",\"line\":" + std::to_string(as.error_line) + "}");
            return;
        }
        uint64_t seed = 0;
        if (!ctx.harvester.read(reinterpret_cast<uint8_t*>(&seed), sizeof(seed), 4000)) {
            cl.send_text(err_json(tname, "Harvester liefert keinen Silicon-Seed für R_SILICON"));
            return;
        }
        std::lock_guard lk(cl.mu);
        cl.vm.load(as.program, seed);
        std::string error;
        if (!measure_length(cl, error)) {
            cl.vm_dirty = true;
            cl.send_text("{\"t\":\"" + std::string(tname) + "\",\"ok\":false,\"error\":" + js(error) + ",\"line\":0}");
            return;
        }
        cl.vm_dirty = true;
        std::string o = "{\"t\":\"" + std::string(tname) + "\",\"ok\":true,\"max\":" + std::to_string(cl.max_cycle) +
                        ",\"capped\":" + (cl.length_capped ? "true" : "false") + ",\"seed\":\"" +
                        hex64(cl.vm.silicon_seed()) + "\",\"instr\":" + std::to_string(as.program.code.size());
        if (cmd == "FUSION") {
            o += ",\"src\":" + js(source) + ",\"blocks\":" + std::to_string(blocks) + ",\"rounds\":" +
                 std::to_string(rounds) + ",\"len\":" + std::to_string(text_len);
        }
        cl.send_text(o + "}");
        return;
    }
    if (cmd == "STEP" || cmd == "SEEK") {
        long long v = 0;
        hs >> v;
        std::lock_guard lk(cl.mu);
        if (!cl.vm.loaded()) return;
        int64_t delta;
        if (cmd == "STEP") {
            delta = std::clamp<long long>(v, -kMaxStep, kMaxStep);
        } else {
            const long long target = std::clamp<long long>(v, 0, static_cast<long long>(cl.max_cycle));
            delta = std::clamp<long long>(target - static_cast<long long>(cl.vm.cycle()), -kMaxStep, kMaxStep);
        }
        cl.vm.step(delta);
        if (cl.vm.cycle() > cl.max_cycle) cl.max_cycle = cl.vm.cycle();
        cl.vm_dirty = true;
        return;
    }
}

// ---------------------------------------------------------------------------
// WebSocket-Sitzung
// ---------------------------------------------------------------------------
void ws_session(const std::shared_ptr<Client>& cl) {
    cl->send_text(hello_json(*g_ctx));
    {
        std::lock_guard lk(cl->mu);
        set_tab(*cl, "chaos");
        cl->vm_dirty = true;
    }
    std::string message;
    bool in_message = false;
    while (cl->alive.load() && !g_stop.load()) {
        uint8_t h[2];
        if (!recv_all(cl->fd, h, 2)) break;
        const bool fin = h[0] & 0x80;
        const uint8_t opcode = h[0] & 0x0F;
        const bool masked = h[1] & 0x80;
        uint64_t len = h[1] & 0x7F;
        if (!masked) break;  // Client-Frames müssen maskiert sein (RFC 6455 §5.1)
        if (len == 126) {
            uint8_t e[2];
            if (!recv_all(cl->fd, e, 2)) break;
            len = (static_cast<uint64_t>(e[0]) << 8) | e[1];
        } else if (len == 127) {
            uint8_t e[8];
            if (!recv_all(cl->fd, e, 8)) break;
            len = 0;
            for (int i = 0; i < 8; ++i) len = (len << 8) | e[i];
        }
        if (len > kMaxMessage || message.size() + len > kMaxMessage) break;
        uint8_t mask[4];
        if (!recv_all(cl->fd, mask, 4)) break;
        std::string data(static_cast<size_t>(len), '\0');
        if (len && !recv_all(cl->fd, data.data(), static_cast<size_t>(len))) break;
        for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<char>(data[i] ^ mask[i & 3]);

        if (opcode == 0x8) {  // Close
            cl->send_control(0x8, "");
            break;
        }
        if (opcode == 0x9) {  // Ping -> Pong
            cl->send_control(0xA, data);
            continue;
        }
        if (opcode == 0xA) continue;
        if (opcode == 0x1 || opcode == 0x2) {
            message = std::move(data);
            in_message = !fin;
        } else if (opcode == 0x0 && in_message) {
            message += data;
            in_message = !fin;
        } else {
            break;
        }
        if (in_message) continue;

        // einfache Flutbremse: max. 300 Nachrichten pro Sekunde
        const uint64_t now = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
        {
            std::lock_guard lk(cl->mu);
            if (now - cl->msg_window_start > 1000) {
                cl->msg_window_start = now;
                cl->msg_count = 0;
            }
            if (++cl->msg_count > 300) continue;
        }
        handle_message(*cl, message);
        message.clear();
    }
}

void handle_connection(int fd) {
    timeval tv{10, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    timeval stv{2, 0};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &stv, sizeof(stv));
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    // HTTP-Kopf lesen
    std::string req;
    char buf[2048];
    while (req.find("\r\n\r\n") == std::string::npos) {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0 || req.size() > 16384) {
            ::close(fd);
            return;
        }
        req.append(buf, static_cast<size_t>(n));
    }
    std::istringstream rs(req.substr(0, req.find("\r\n\r\n")));
    std::string method, target, version, line;
    rs >> method >> target >> version;
    std::getline(rs, line);
    std::map<std::string, std::string> headers;
    while (std::getline(rs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto c = line.find(':');
        if (c == std::string::npos) continue;
        std::string v = line.substr(c + 1);
        v.erase(0, v.find_first_not_of(' '));
        headers[lower(line.substr(0, c))] = v;
    }
    const std::string path = target.substr(0, target.find('?'));
    const bool head_only = method == "HEAD";
    if (method != "GET" && method != "HEAD") {
        http_respond(fd, 405, "Method Not Allowed", "text/plain", "405\n", false);
        ::close(fd);
        return;
    }

    if (path == "/ws") {
        const std::string upgrade = lower(headers["upgrade"]);
        const std::string key = headers["sec-websocket-key"];
        if (upgrade != "websocket" || key.empty()) {
            http_respond(fd, 400, "Bad Request", "text/plain", "WebSocket erwartet\n", head_only);
            ::close(fd);
            return;
        }
        // Schutz vor Cross-Site-WebSocket-Hijacking: Origin muss zum Host passen
        const std::string origin = headers["origin"];
        if (!origin.empty()) {
            const auto p = origin.find("://");
            const std::string ohost = p == std::string::npos ? origin : origin.substr(p + 3);
            if (lower(ohost) != lower(headers["host"])) {
                http_respond(fd, 403, "Forbidden", "text/plain", "Origin nicht erlaubt\n", false);
                ::close(fd);
                return;
            }
        }
        {
            std::lock_guard lk(g_clients_mu);
            if (g_clients.size() >= kMaxClients) {
                http_respond(fd, 503, "Service Unavailable", "text/plain", "Zu viele Verbindungen\n", false);
                ::close(fd);
                return;
            }
        }
        const std::string accept_src = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        const auto digest = crypto::sha1(accept_src.data(), accept_src.size());
        const std::string resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                 "Sec-WebSocket-Accept: " +
                                 crypto::base64_encode(digest.data(), digest.size()) + "\r\n\r\n";
        if (!send_all(fd, resp.data(), resp.size())) {
            ::close(fd);
            return;
        }
        timeval none{0, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
        setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));

        auto cl = std::make_shared<Client>();
        cl->fd = fd;
        {
            std::lock_guard lk(g_clients_mu);
            g_clients.push_back(cl);
        }
        ws_session(cl);
        {
            std::lock_guard lk(g_clients_mu);
            g_clients.erase(std::remove(g_clients.begin(), g_clients.end(), cl), g_clients.end());
        }
        {
            std::lock_guard lk(cl->mu);
            if (cl->watching) g_ctx->harvester.remove_watcher();
            cl->watching = false;
        }
        cl->kill();
        {
            std::lock_guard lk(cl->write_mu);  // kein Schreiber mehr aktiv
            ::close(fd);
        }
        return;
    }

    if (path == "/healthz") {
        size_t n;
        {
            std::lock_guard lk(g_clients_mu);
            n = g_clients.size();
        }
        http_respond(fd, 200, "OK", "application/json",
                     "{\"ok\":true,\"selftest\":" + std::string(g_ctx->selftest.ok ? "true" : "false") +
                         ",\"clients\":" + std::to_string(n) + "}\n",
                     head_only);
    } else if (auto it = g_files.find(path); it != g_files.end()) {
        http_respond(fd, 200, "OK", it->second.type, it->second.body, head_only);
    } else {
        http_respond(fd, 404, "Not Found", "text/plain; charset=utf-8", "404 – nicht gefunden\n", head_only);
    }
    ::close(fd);
}

// ---------------------------------------------------------------------------
// 30-FPS-Telemetrie
// ---------------------------------------------------------------------------
void telemetry_loop() {
    auto next = std::chrono::steady_clock::now();
    int frame = 0;
    while (!g_stop.load()) {
        next += 33ms;
        std::this_thread::sleep_until(next);
        ++frame;

        std::vector<std::shared_ptr<Client>> clients;
        {
            std::lock_guard lk(g_clients_mu);
            clients = g_clients;
        }
        const auto t = g_ctx->harvester.snapshot();
        std::string chaos = "{\"t\":\"chaos\",\"jit\":[";
        for (size_t i = 0; i < t.jitter.size(); ++i) chaos += (i ? "," : "") + std::to_string(t.jitter[i]);
        chaos += "],\"wins\":[" + std::to_string(t.wins[0]) + "," + std::to_string(t.wins[1]) +
                 "],\"raw\":" + std::to_string(t.raw_bits) + ",\"vn\":" + std::to_string(t.vn_bits) +
                 ",\"out\":" + std::to_string(t.out_bytes) + ",\"h_raw\":" + num(t.shannon_raw) +
                 ",\"h_vn\":" + num(t.shannon_vn) + ",\"h_out\":" + num(t.shannon_out) + ",\"rate\":" + num(t.rate_bps) +
                 ",\"pool\":" + std::to_string(t.pool_fill) + ",\"active\":" + (t.active ? "true" : "false") + "}";
        const std::string stat = "{\"t\":\"stat\",\"rate\":" + num(t.rate_bps) + ",\"h_out\":" + num(t.shannon_out) +
                                 ",\"pool\":" + std::to_string(t.pool_fill) +
                                 ",\"clients\":" + std::to_string(clients.size()) + "}";

        for (auto& cl : clients) {
            if (!cl->alive.load()) continue;
            std::string vmmsg;
            bool on_chaos;
            {
                std::lock_guard lk(cl->mu);
                on_chaos = cl->tab == "chaos";
                if (cl->vm_dirty && cl->tab != "chaos") {
                    vmmsg = vm_json(*cl);
                    cl->vm_dirty = false;
                }
            }
            if (on_chaos) cl->send_text(chaos);
            else if (frame % 6 == 0) cl->send_text(stat);
            if (!vmmsg.empty()) cl->send_text(vmmsg);
        }
    }
}

}  // namespace

void request_stop() { g_stop.store(true); }

int run(Context& ctx, const std::string& host, int port) {
    g_ctx = &ctx;
    load_static(ctx.web_dir);

    const int lfd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (lfd < 0) {
        std::perror("socket");
        return 1;
    }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        std::fprintf(stderr, "Ungültige Adresse %s\n", host.c_str());
        return 1;
    }
    if (::bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(lfd, 128) != 0) {
        std::perror("bind/listen");
        return 1;
    }
    std::printf("[http] lauscht auf http://%s:%d  (WebSocket: /ws)\n", host.c_str(), port);
    std::fflush(stdout);

    std::thread telem(telemetry_loop);
    while (!g_stop.load()) {
        pollfd p{lfd, POLLIN, 0};
        if (::poll(&p, 1, 500) <= 0) continue;
        const int fd = ::accept4(lfd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) continue;
        std::thread(handle_connection, fd).detach();
    }
    ::close(lfd);
    {
        std::lock_guard lk(g_clients_mu);
        for (auto& c : g_clients) c->kill();
    }
    telem.join();
    return 0;
}

}  // namespace aether::server
