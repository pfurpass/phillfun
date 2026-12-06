#include <openssl/crypto.h>
#include "chaos.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#include <x86intrin.h>
#define AETHER_X86 1
#endif

namespace aether::chaos {

using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Zeitstempelzähler
// ---------------------------------------------------------------------------
uint64_t ticks() noexcept {
#if defined(AETHER_X86)
    return __rdtsc();
#elif defined(__aarch64__)
    uint64_t v;
    asm volatile("isb; mrs %0, cntvct_el0" : "=r"(v)::"memory");
    return v;
#else
    return static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

namespace {

uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// Die umkämpfte Cache-Line: exakt 64 Byte, 64-Byte-ausgerichtet.
struct alignas(64) RaceLine {
    std::atomic<uint64_t> v{0};
};
static_assert(sizeof(RaceLine) == 64, "RaceLine muss genau eine Cache-Line belegen");
static_assert(alignof(RaceLine) == 64, "RaceLine muss 64-Byte-ausgerichtet sein");
RaceLine g_line;

constexpr size_t kOutCapacity = 64 * 1024;
constexpr size_t kPoolBlock = 256;  // 256 entzerrte Bytes -> 64 Ausgabebytes (4:1)

double shannon_bit(double p1) {
    if (p1 <= 0.0 || p1 >= 1.0) return 0.0;
    return -(p1 * std::log2(p1) + (1.0 - p1) * std::log2(1.0 - p1));
}

int read_int_file(const std::string& path) {
    std::ifstream f(path);
    int v = -1;
    if (f) f >> v;
    return v;
}

// Wählt zwei erlaubte CPUs, bevorzugt auf verschiedenen physischen Kernen.
PinInfo choose_cores() {
    PinInfo info;
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) != 0) {
        info.note = "sched_getaffinity nicht erlaubt – Threads laufen ungepinnt";
        return info;
    }
    std::vector<int> cpus;
    for (int i = 0; i < CPU_SETSIZE; ++i)
        if (CPU_ISSET(i, &set)) cpus.push_back(i);
    if (cpus.size() < 2) {
        info.note = "nur eine CPU verfügbar – Rennen laufen zeitgeteilt auf einem Kern";
        if (!cpus.empty()) info.core[0] = info.core[1] = cpus[0];
        return info;
    }
    auto key = [](int cpu) {
        const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
        return std::make_pair(read_int_file(base + "physical_package_id"), read_int_file(base + "core_id"));
    };
    info.core[0] = cpus[0];
    info.core[1] = cpus[1];
    const auto k0 = key(cpus[0]);
    for (size_t i = 1; i < cpus.size(); ++i) {
        if (key(cpus[i]) != k0 || k0.second < 0) {
            info.core[1] = cpus[i];
            break;
        }
    }
    return info;
}

bool pin_current_thread(int cpu) {
    if (cpu < 0) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// Harvester
// ---------------------------------------------------------------------------
Harvester::Harvester() {
    // Takt des Zeitstempelzählers grob kalibrieren (für die ns-Anzeige)
    const uint64_t n0 = now_ns();
    const uint64_t t0 = ticks();
    std::this_thread::sleep_for(60ms);
    const uint64_t t1 = ticks();
    const uint64_t n1 = now_ns();
    if (n1 > n0 && t1 > t0) ticks_per_ns_ = static_cast<double>(t1 - t0) / static_cast<double>(n1 - n0);
    pin_ = choose_cores();
    rate_window_start_ns_ = now_ns();
}

Harvester::~Harvester() { stop(); }

void Harvester::start() {
    if (running_.exchange(true)) return;
    for (int i = 0; i < 2; ++i) threads_[i] = std::thread([this, i] { racer(i); });
}

void Harvester::stop() {
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    for (auto& t : threads_)
        if (t.joinable()) t.join();
}

void Harvester::add_watcher() { watchers_.fetch_add(1); }
void Harvester::remove_watcher() { watchers_.fetch_sub(1); }

bool Harvester::needs_work() const {
    if (watchers_.load(std::memory_order_relaxed) > 0) return true;
    std::lock_guard lk(mu_);
    return out_.size() < kOutCapacity / 2;
}

PinInfo Harvester::pin_info() const {
    std::lock_guard lk(mu_);
    return pin_;
}

void Harvester::racer(int id) {
    int cpu;
    {
        std::lock_guard lk(mu_);
        cpu = pin_.core[id];
    }
    const bool ok = pin_current_thread(cpu);
    {
        std::lock_guard lk(mu_);
        if (id == 0) pin_.pinned = ok;
        else pin_.pinned = pin_.pinned && ok;
        if (!ok && pin_.note.empty())
            pin_.note = "pthread_setaffinity_np verweigert (Container-Rechte?) – Fallback: ungepinnt";
    }

    constexpr int kBurst = 4096;
    uint64_t ctr = 0, prev_delta = 0;
    uint64_t vn_word = 0;
    int vn_n = 0;
    int pending = -1;
    std::vector<uint64_t> vn_words;
    std::vector<uint32_t> jitter;
    vn_words.reserve(64);
    jitter.reserve(kBurst / 16);

    while (running_.load(std::memory_order_relaxed)) {
        if (!needs_work()) {
            std::this_thread::sleep_for(40ms);
            continue;
        }
        uint64_t raw_ones = 0, raw_total = 0;
        uint64_t wins[2] = {0, 0};
        for (int i = 0; i < kBurst; ++i) {
            const uint64_t t0 = ticks();
            // Lockfreies Wettrennen: beide Kerne schreiben ihre Kennung in dieselbe Line ...
            g_line.v.store((static_cast<uint64_t>(id) << 63) | (++ctr & 0x7FFFFFFFFFFFFFFFull),
                           std::memory_order_relaxed);
            // ... und lesen sie kurz darauf zurück. Wer sie gerade "besitzt", hängt vom
            // Cache-Kohärenzprotokoll und dem Timing beider Kerne ab.
            uint64_t acc = 0;
            for (int s = 0; s < 4; ++s) acc += g_line.v.load(std::memory_order_relaxed);
            const uint64_t seen = g_line.v.load(std::memory_order_relaxed);
            const uint64_t t1 = ticks();
            (void)acc;

            const unsigned owner = static_cast<unsigned>(seen >> 63);
            ++wins[owner];
            const uint64_t delta = t1 - t0;
            const uint64_t d2 = delta ^ prev_delta;
            prev_delta = delta;
            const unsigned bit =
                static_cast<unsigned>(__builtin_parityll(d2 & 0xFF)) ^ static_cast<unsigned>(owner != static_cast<unsigned>(id));
            raw_ones += bit;
            ++raw_total;

            // Von-Neumann-Entzerrung: 01 -> 0, 10 -> 1, 00/11 verwerfen
            if (pending < 0) {
                pending = static_cast<int>(bit);
            } else {
                if (static_cast<unsigned>(pending) != bit) {
                    vn_word = (vn_word << 1) | static_cast<uint64_t>(pending);
                    if (++vn_n == 64) {
                        vn_words.push_back(vn_word);
                        vn_word = 0;
                        vn_n = 0;
                    }
                }
                pending = -1;
            }
            if ((i & 15) == 0) jitter.push_back(static_cast<uint32_t>(std::min<uint64_t>(delta, 0xFFFFFFFFu)));
        }
        absorb(vn_words.data(), vn_words.size(), raw_ones, raw_total, jitter, wins);
        vn_words.clear();
        jitter.clear();
        // Tastverhältnis: ~0,5 ms Rennen, 2 ms Pause – schont den Server
        std::this_thread::sleep_for(2ms);
    }
}

void Harvester::absorb(const uint64_t* vn_words, size_t count, uint64_t raw_ones, uint64_t raw_total,
                       const std::vector<uint32_t>& jitter, const uint64_t wins[2]) {
    std::lock_guard lk(mu_);
    raw_bits_ += raw_total;
    wins_[0] += wins[0];
    wins_[1] += wins[1];
    if (raw_total) ewma_raw_p1_ = 0.9 * ewma_raw_p1_ + 0.1 * (static_cast<double>(raw_ones) / raw_total);
    if (count) {
        uint64_t ones = 0;
        for (size_t i = 0; i < count; ++i) ones += static_cast<uint64_t>(__builtin_popcountll(vn_words[i]));
        ewma_vn_p1_ = 0.9 * ewma_vn_p1_ + 0.1 * (static_cast<double>(ones) / (count * 64.0));
        vn_bits_ += count * 64;
        const auto* bytes = reinterpret_cast<const uint8_t*>(vn_words);
        vn_pool_.insert(vn_pool_.end(), bytes, bytes + count * 8);
    }
    jitter_buf_.insert(jitter_buf_.end(), jitter.begin(), jitter.end());
    if (jitter_buf_.size() > 4096) jitter_buf_.erase(jitter_buf_.begin(), jitter_buf_.end() - 4096);

    // SHA3-512-Konditionierung: 256 entzerrte Bytes -> 64 Ausgabebytes
    while (vn_pool_.size() >= kPoolBlock) {
        std::array<uint8_t, 1 + 64 + 8 + kPoolBlock> buf{};
        buf[0] = 0x01;
        std::memcpy(buf.data() + 1, chain_.data(), 64);
        std::memcpy(buf.data() + 65, &block_counter_, 8);
        std::memcpy(buf.data() + 73, vn_pool_.data(), kPoolBlock);
        const auto out = crypto::sha3_512(buf.data(), buf.size());
        buf[0] = 0x02;
        chain_ = crypto::sha3_512(buf.data(), buf.size());
        ++block_counter_;
        vn_pool_.erase(vn_pool_.begin(), vn_pool_.begin() + kPoolBlock);
        if (out_.size() + out.size() <= kOutCapacity) {
            out_.insert(out_.end(), out.begin(), out.end());
        } else {
            // Puffer voll: ältesten Teil verwerfen, frische Bytes behalten
            out_.erase(out_.begin(), out_.begin() + static_cast<long>(out.size()));
            out_.insert(out_.end(), out.begin(), out.end());
        }
        out_bytes_ += out.size();
        rate_window_bytes_ += out.size();
        for (uint8_t b : out) ++out_hist_[b];
        out_hist_total_ += out.size();
        if (out_hist_total_ > (1u << 20)) {
            for (auto& c : out_hist_) c /= 2;
            out_hist_total_ = std::accumulate(out_hist_.begin(), out_hist_.end(), uint64_t{0});
        }
    }
    const uint64_t now = now_ns();
    if (now - rate_window_start_ns_ >= 1'000'000'000ull) {
        rate_bps_ = static_cast<double>(rate_window_bytes_) * 1e9 / static_cast<double>(now - rate_window_start_ns_);
        rate_window_bytes_ = 0;
        rate_window_start_ns_ = now;
    }
    cv_.notify_all();
}

bool Harvester::read(uint8_t* out, size_t n, int timeout_ms) {
    watchers_.fetch_add(1);  // Bedarf signalisieren
    std::unique_lock lk(mu_);
    const bool ok = cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                                 [&] { return out_.size() >= n || !running_.load(); }) &&
                    out_.size() >= n;
    if (ok) {
        for (size_t i = 0; i < n; ++i) {
            out[i] = out_.front();
            out_.pop_front();  // jedes Byte wird genau einmal ausgegeben
        }
    }
    lk.unlock();
    watchers_.fetch_sub(1);
    return ok;
}

uint64_t Harvester::u64_or_throw() {
    uint64_t v = 0;
    if (!read(reinterpret_cast<uint8_t*>(&v), sizeof(v))) throw std::runtime_error("Harvester liefert keine Entropie");
    return v;
}

Telemetry Harvester::snapshot() {
    std::lock_guard lk(mu_);
    Telemetry t;
    const size_t take = std::min<size_t>(jitter_buf_.size(), 600);
    t.jitter.assign(jitter_buf_.end() - static_cast<long>(take), jitter_buf_.end());
    jitter_buf_.clear();
    t.wins[0] = wins_[0];
    t.wins[1] = wins_[1];
    t.raw_bits = raw_bits_;
    t.vn_bits = vn_bits_;
    t.out_bytes = out_bytes_;
    t.shannon_raw = shannon_bit(ewma_raw_p1_);
    t.shannon_vn = shannon_bit(ewma_vn_p1_);
    double h = 0;
    if (out_hist_total_) {
        for (uint64_t c : out_hist_) {
            if (!c) continue;
            const double p = static_cast<double>(c) / static_cast<double>(out_hist_total_);
            h -= p * std::log2(p);
        }
    }
    t.shannon_out = h / 8.0;
    t.rate_bps = rate_bps_;
    t.pool_fill = out_.size();
    t.active = watchers_.load() > 0 || out_.size() < kOutCapacity / 2;
    return t;
}

// ---------------------------------------------------------------------------
// Fingerprint
// ---------------------------------------------------------------------------
namespace {

struct Serializer {
    std::string buf;
    void add(std::string_view tag, uint64_t v) {
        buf.append(tag);
        buf.push_back('=');
        buf.append(std::to_string(v));
        buf.push_back(';');
    }
    void add(std::string_view tag, std::string_view v) {
        buf.append(tag);
        buf.push_back('=');
        buf.append(v);
        buf.push_back(';');
    }
};

std::string hexu(uint64_t v) {
    std::ostringstream o;
    o << "0x" << std::hex << v;
    return o.str();
}

std::string trim(std::string s) {
    const auto b = s.find_first_not_of(" \t\n\r");
    const auto e = s.find_last_not_of(" \t\n\r");
    return b == std::string::npos ? std::string{} : s.substr(b, e - b + 1);
}

void collect_cpu_descriptors(Fingerprint& fp, Serializer& ser) {
#if defined(AETHER_X86)
    unsigned a, b, c, d;
    __cpuid(0, a, b, c, d);
    const unsigned max_leaf = a;
    char vendor[13] = {};
    std::memcpy(vendor, &b, 4);
    std::memcpy(vendor + 4, &d, 4);
    std::memcpy(vendor + 8, &c, 4);
    fp.vendor = vendor;
    ser.add("vendor", fp.vendor);

    __cpuid(1, a, b, c, d);
    const unsigned stepping = a & 0xF;
    unsigned family = (a >> 8) & 0xF;
    unsigned model = (a >> 4) & 0xF;
    if (family == 0xF) family += (a >> 20) & 0xFF;
    if (family == 0x6 || family >= 0xF) model |= ((a >> 16) & 0xF) << 4;
    std::ostringstream sig;
    sig << "Family " << family << ", Model " << model << ", Stepping " << stepping;
    fp.signature = sig.str();
    ser.add("sig", a);
    ser.add("f1c", c & ~(1u << 27));  // OSXSAVE hängt vom Betriebssystem ab -> ausgeklammert
    ser.add("f1d", d);
    fp.details.push_back("CPUID.1: EAX=" + hexu(a) + " ECX=" + hexu(c) + " EDX=" + hexu(d));
    if (c & (1u << 31)) fp.details.push_back("Hypervisor-Bit gesetzt (virtuelle Maschine)");

    if (max_leaf >= 7) {
        __cpuid_count(7, 0, a, b, c, d);
        ser.add("f7b", b);
        ser.add("f7c", c);
        ser.add("f7d", d);
        fp.details.push_back("CPUID.7: EBX=" + hexu(b) + " ECX=" + hexu(c) + " EDX=" + hexu(d));
    }
    if (max_leaf >= 4 && fp.vendor == "GenuineIntel") {
        for (unsigned sub = 0; sub < 16; ++sub) {
            __cpuid_count(4, sub, a, b, c, d);
            if ((a & 0x1F) == 0) break;
            const unsigned level = (a >> 5) & 7;
            const uint64_t ways = ((b >> 22) & 0x3FF) + 1;
            const uint64_t parts = ((b >> 12) & 0x3FF) + 1;
            const uint64_t line = (b & 0xFFF) + 1;
            const uint64_t sets = static_cast<uint64_t>(c) + 1;
            const uint64_t size_kb = ways * parts * line * sets / 1024;
            ser.add("cache" + std::to_string(sub), (static_cast<uint64_t>(a & 0x3FF) << 32) | b);
            ser.add("sets" + std::to_string(sub), c);
            fp.details.push_back("Cache L" + std::to_string(level) + " (" + ((a & 0x1F) == 1   ? "Daten"
                                                                            : (a & 0x1F) == 2 ? "Befehle"
                                                                                              : "vereint") +
                                 "): " + std::to_string(size_kb) + " KB, " + std::to_string(ways) + "-fach, " +
                                 std::to_string(line) + " B Line");
        }
    }
    __cpuid(0x80000000, a, b, c, d);
    const unsigned max_ext = a;
    if (max_ext >= 0x80000004) {
        char brand[49] = {};
        for (unsigned i = 0; i < 3; ++i) {
            __cpuid(0x80000002 + i, a, b, c, d);
            std::memcpy(brand + i * 16, &a, 4);
            std::memcpy(brand + i * 16 + 4, &b, 4);
            std::memcpy(brand + i * 16 + 8, &c, 4);
            std::memcpy(brand + i * 16 + 12, &d, 4);
        }
        fp.brand = trim(brand);
        ser.add("brand", fp.brand);
    }
    if (max_ext >= 0x80000006) {
        __cpuid(0x80000006, a, b, c, d);
        ser.add("l2", c);
    }
#else
    // ARM & Co.: Kennungen aus /proc/cpuinfo (MIDR-Felder)
    std::ifstream f("/proc/cpuinfo");
    std::string line;
    std::set<std::string> seen;
    while (std::getline(f, line)) {
        const auto pos = line.find(':');
        if (pos == std::string::npos) continue;
        const std::string k = trim(line.substr(0, pos));
        const std::string v = trim(line.substr(pos + 1));
        static const std::set<std::string> keys = {"CPU implementer", "CPU architecture", "CPU variant",
                                                   "CPU part",        "CPU revision",     "Features",
                                                   "model name",      "Hardware"};
        if (keys.count(k) && !seen.count(k)) {
            seen.insert(k);
            ser.add(k, v);
            fp.details.push_back(k + ": " + v);
        }
    }
    fp.vendor = "ARM/other";
    fp.signature = "siehe Details";
#endif
}

double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

// Pointer-Chase über eine zufällige zyklische Permutation (Sattolo) – misst Ladelatenz.
double chase_latency(std::vector<uint32_t>& ring, size_t loads) {
    uint32_t idx = 0;
    const uint64_t t0 = ticks();
    for (size_t i = 0; i < loads; ++i) idx = ring[idx];
    const uint64_t t1 = ticks();
    asm volatile("" ::"r"(idx));
    return static_cast<double>(t1 - t0) / static_cast<double>(loads);
}

void build_ring(std::vector<uint32_t>& ring, size_t n, uint64_t seed) {
    ring.resize(n);
    std::iota(ring.begin(), ring.end(), 0u);
    std::mt19937_64 rng(seed);
    for (size_t i = n - 1; i > 0; --i) {
        std::uniform_int_distribution<size_t> dist(0, i - 1);
        std::swap(ring[i], ring[dist(rng)]);
    }
}

double ping_pong(int cpu_a, int cpu_b) {
    struct alignas(64) Flag {
        std::atomic<uint32_t> v{0};
    } flag;
    constexpr int kRounds = 20000;
    std::thread other([&] {
        pin_current_thread(cpu_b);
        for (int i = 0; i < kRounds; ++i) {
            while (flag.v.load(std::memory_order_acquire) != 1) {
            }
            flag.v.store(2, std::memory_order_release);
        }
    });
    pin_current_thread(cpu_a);
    std::vector<double> samples;
    samples.reserve(kRounds / 100);
    uint64_t batch_start = ticks();
    for (int i = 0; i < kRounds; ++i) {
        flag.v.store(1, std::memory_order_release);
        while (flag.v.load(std::memory_order_acquire) != 2) {
        }
        if ((i + 1) % 100 == 0) {
            const uint64_t t = ticks();
            samples.push_back(static_cast<double>(t - batch_start) / 100.0);
            batch_start = t;
        }
    }
    other.join();
    return median(samples);
}

}  // namespace

Fingerprint compute_fingerprint(const PinInfo& pins) {
    Fingerprint fp;
    Serializer ser;
    ser.add("domain", "AETHER-SILICON-ID-v1");
    collect_cpu_descriptors(fp, ser);
    fp.silicon_id = crypto::sha3_512(ser.buf.data(), ser.buf.size());

    // Timing-Profil in eigenem, gepinntem Thread messen
    fp.timing_names = {"rdtsc→rdtsc", "L1-Ladelatenz (16 KB)", "Speicher-Ladelatenz (128 MB)",
                       "Kern↔Kern Ping-Pong (Rundreise)"};
    constexpr int kRuns = 3;
    std::vector<std::vector<int>> quantized(kRuns);
    std::vector<std::vector<double>> values(kRuns);
    std::thread worker([&] {
        pin_current_thread(pins.core[0]);
        std::vector<uint32_t> small, big;
        build_ring(small, 16 * 1024 / 4, 0xA37E5);
        build_ring(big, 128ull * 1024 * 1024 / 4, 0xC0DE);
        for (int run = 0; run < kRuns; ++run) {
            std::vector<double> feats;
            std::vector<double> s;
            for (int i = 0; i < 20001; ++i) {
                const uint64_t a = ticks();
                const uint64_t b = ticks();
                s.push_back(static_cast<double>(b - a));
            }
            feats.push_back(median(s));
            s.clear();
            chase_latency(small, 100000);  // aufwärmen
            for (int i = 0; i < 7; ++i) s.push_back(chase_latency(small, 200000));
            feats.push_back(median(s));
            s.clear();
            for (int i = 0; i < 3; ++i) s.push_back(chase_latency(big, 300000));
            feats.push_back(median(s));
            const bool two = pins.core[0] >= 0 && pins.core[1] >= 0 && pins.core[0] != pins.core[1];
            feats.push_back(two ? ping_pong(pins.core[0], pins.core[1]) : 0.0);
            values[static_cast<size_t>(run)] = feats;
            for (double v : feats)
                quantized[static_cast<size_t>(run)].push_back(v > 0 ? static_cast<int>(std::lround(std::log2(v) * 4.0)) : 0);
        }
    });
    worker.join();

    size_t stable = 0;
    std::string qser = "AETHER-TIMING-v1;";
    for (size_t f = 0; f < fp.timing_names.size(); ++f) {
        std::vector<double> per;
        std::map<int, int> votes;
        bool same = true;
        for (int r = 0; r < kRuns; ++r) {
            per.push_back(values[static_cast<size_t>(r)][f]);
            ++votes[quantized[static_cast<size_t>(r)][f]];
            if (quantized[static_cast<size_t>(r)][f] != quantized[0][f]) same = false;
        }
        if (same) ++stable;
        const int mode = std::max_element(votes.begin(), votes.end(), [](auto& x, auto& y) { return x.second < y.second; })->first;
        qser += std::to_string(mode) + ";";
        fp.timing_features.push_back(median(per));
    }
    fp.timing_stability = static_cast<double>(stable) / static_cast<double>(fp.timing_names.size());
    fp.timing_runs = kRuns;
    fp.timing_sig = crypto::sha3_512(qser.data(), qser.size());
    return fp;
}

// ---------------------------------------------------------------------------
// Vault
// ---------------------------------------------------------------------------
namespace {
constexpr std::string_view kAad = "AETHER-CORE/vault/v1";
constexpr uint8_t kMagic[3] = {'A', 'C', 0x01};
}  // namespace

Vault::Vault(const Fingerprint& fp, Harvester& h, const std::string& seed_path) : fp_(fp), h_(h) {
    bool loaded = false;
    {
        std::ifstream in(seed_path, std::ios::binary);
        if (in) {
            in.read(reinterpret_cast<char*>(seed_.data()), seed_.size());
            loaded = in.gcount() == static_cast<std::streamsize>(seed_.size());
        }
    }
    if (loaded) return;
    if (!h_.read(seed_.data(), seed_.size(), 15000)) throw std::runtime_error("kein Entropie-Seed für den Vault");
    const int fd = ::open(seed_path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        std::fprintf(stderr, "[vault] WARNUNG: %s nicht schreibbar – Vault-Schlüssel gilt nur bis zum Neustart\n",
                     seed_path.c_str());
        return;
    }
    const ssize_t w = ::write(fd, seed_.data(), seed_.size());
    ::close(fd);
    if (w != static_cast<ssize_t>(seed_.size())) std::fprintf(stderr, "[vault] WARNUNG: Seed unvollständig geschrieben\n");
}

std::array<uint8_t, 32> Vault::derive_key() const {
    // Schlüssel = SHA3-256(Domain ‖ Silicon-ID ‖ Installations-Seed) – wird nie gespeichert,
    // sondern bei jeder Operation neu aus der CPU-Kennung abgeleitet.
    std::array<uint8_t, kAad.size() + 64 + 32> buf{};
    std::memcpy(buf.data(), kAad.data(), kAad.size());
    std::memcpy(buf.data() + kAad.size(), fp_.silicon_id.data(), 64);
    std::memcpy(buf.data() + kAad.size() + 64, seed_.data(), 32);
    auto key = crypto::sha3_256(buf.data(), buf.size());
    OPENSSL_cleanse(buf.data(), buf.size());
    return key;
}

std::string Vault::key_id() const {
    auto key = derive_key();
    std::array<uint8_t, 7 + 32> buf{};
    std::memcpy(buf.data(), "key-id:", 7);
    std::memcpy(buf.data() + 7, key.data(), 32);
    const auto h = crypto::sha3_256(buf.data(), buf.size());
    OPENSSL_cleanse(key.data(), key.size());
    return crypto::hex(h.data(), 8);
}

std::optional<std::string> Vault::encrypt(const std::string& plaintext, std::string& error) {
    if (plaintext.size() > 16384) {
        error = "Text zu lang (max. 16 KB)";
        return std::nullopt;
    }
    std::array<uint8_t, 12> iv{};
    if (!h_.read(iv.data(), iv.size())) {
        error = "Harvester liefert gerade keine Entropie für den Nonce";
        return std::nullopt;
    }
    auto key = derive_key();
    std::array<uint8_t, 16> tag{};
    const crypto::Bytes pt(plaintext.begin(), plaintext.end());
    auto r = crypto::aes256gcm_encrypt(key, iv, pt, kAad, tag);
    OPENSSL_cleanse(key.data(), key.size());
    if (!r.ok) {
        error = "Verschlüsselung fehlgeschlagen";
        return std::nullopt;
    }
    crypto::Bytes blob(kMagic, kMagic + 3);
    blob.insert(blob.end(), iv.begin(), iv.end());
    blob.insert(blob.end(), r.data.begin(), r.data.end());
    blob.insert(blob.end(), tag.begin(), tag.end());
    return crypto::base64_encode(blob.data(), blob.size());
}

std::optional<std::string> Vault::decrypt(const std::string& b64, std::string& error) {
    auto blob = crypto::base64_decode(b64);
    if (!blob || blob->size() < 3 + 12 + 16 || !std::equal(kMagic, kMagic + 3, blob->begin())) {
        error = "Kein gültiger AETHER-Vault-Block";
        return std::nullopt;
    }
    std::array<uint8_t, 12> iv{};
    std::array<uint8_t, 16> tag{};
    std::memcpy(iv.data(), blob->data() + 3, 12);
    std::memcpy(tag.data(), blob->data() + blob->size() - 16, 16);
    auto key = derive_key();
    auto r = crypto::aes256gcm_decrypt(key, iv, blob->data() + 15, blob->size() - 31, kAad, tag);
    OPENSSL_cleanse(key.data(), key.size());
    if (!r.ok) {
        error = "Authentifizierung fehlgeschlagen – anderer Prozessor/Installation oder manipulierter Block";
        return std::nullopt;
    }
    return std::string(r.data.begin(), r.data.end());
}

}  // namespace aether::chaos
