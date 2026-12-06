// AETHER-CORE – Subsystem A: Silicon-Chaos Harvester
//
// Zwei an verschiedene Kerne gepinnte Threads liefern sich lockfreie Wettrennen
// (memory_order_relaxed) um eine 64-Byte-ausgerichtete Cache-Line. Gemessen wird der
// Takt-Jitter jeder Iteration über den Zeitstempelzähler (rdtsc / cntvct_el0) sowie
// welcher Kern die Line zuletzt besessen hat. Daraus entsteht ein Rohbitstrom, der per
// Von-Neumann entzerrt und per SHA3-512 konditioniert wird.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "crypto.hpp"

namespace aether::chaos {

uint64_t ticks() noexcept;

struct Telemetry {
    std::vector<uint32_t> jitter;   // neue Jitter-Samples seit dem letzten Abruf (Ticks)
    uint64_t wins[2] = {0, 0};       // Wer hielt die Cache-Line beim Beobachten (Kern A / Kern B)
    uint64_t raw_bits = 0;           // gesamte Rohbits
    uint64_t vn_bits = 0;            // Bits nach Von-Neumann
    uint64_t out_bytes = 0;          // konditionierte Ausgabe-Bytes insgesamt
    double shannon_raw = 0;          // Shannon-Entropie pro Bit des Rohstroms (gleitendes Fenster)
    double shannon_vn = 0;           // ... nach Von-Neumann
    double shannon_out = 0;          // Byte-Entropie der Ausgabe / 8 (Bits pro Bit)
    double rate_bps = 0;             // Ausgabe-Bytes pro Sekunde
    size_t pool_fill = 0;            // verfügbare Bytes im Ausgabepuffer
    bool active = false;
};

struct PinInfo {
    bool pinned = false;
    int core[2] = {-1, -1};
    std::string note;
};

class Harvester {
public:
    Harvester();
    ~Harvester();
    Harvester(const Harvester&) = delete;
    Harvester& operator=(const Harvester&) = delete;

    void start();
    void stop();

    // Anzahl Zuschauer des Live-Oszilloskops: >0 hält die Racer dauerhaft aktiv.
    void add_watcher();
    void remove_watcher();

    // Liefert n echte, konditionierte Zufallsbytes (blockiert bis timeout_ms).
    bool read(uint8_t* out, size_t n, int timeout_ms = 5000);
    uint64_t u64_or_throw();

    Telemetry snapshot();
    PinInfo pin_info() const;
    double ticks_per_ns() const { return ticks_per_ns_; }

private:
    void racer(int id);
    void absorb(const uint64_t* vn_words, size_t count, uint64_t raw_ones, uint64_t raw_total,
                const std::vector<uint32_t>& jitter, const uint64_t wins[2]);
    bool needs_work() const;

    std::atomic<bool> running_{false};
    std::atomic<int> watchers_{0};
    std::thread threads_[2];
    double ticks_per_ns_ = 1.0;

    mutable std::mutex mu_;
    std::condition_variable cv_;
    PinInfo pin_;

    // Konditionierer
    std::vector<uint8_t> vn_pool_;   // entzerrte Bytes, warten auf SHA3-Kompression
    std::deque<uint8_t> out_;        // fertige Zufallsbytes
    std::array<uint8_t, 64> chain_{};
    uint64_t block_counter_ = 0;

    // Statistik
    std::vector<uint32_t> jitter_buf_;
    uint64_t wins_[2] = {0, 0};
    uint64_t raw_bits_ = 0, vn_bits_ = 0, out_bytes_ = 0;
    // gleitende Fenster für Shannon
    double ewma_raw_p1_ = 0.5, ewma_vn_p1_ = 0.5;
    std::array<uint64_t, 256> out_hist_{};
    uint64_t out_hist_total_ = 0;
    uint64_t rate_window_bytes_ = 0;
    uint64_t rate_window_start_ns_ = 0;
    double rate_bps_ = 0;
};

// ---------------------------------------------------------------------------
// Silicon-ID / Fingerprint
// ---------------------------------------------------------------------------
struct Fingerprint {
    std::string vendor;
    std::string brand;
    std::string signature;            // Family/Model/Stepping
    std::vector<std::string> details; // lesbare Bestandteile
    std::array<uint8_t, 64> silicon_id{};   // SHA3-512 der stabilen CPUID-Deskriptoren
    std::array<uint8_t, 64> timing_sig{};   // SHA3-512 des quantisierten Timing-Profils
    std::vector<double> timing_features;    // Median-Ticks je Messgröße
    std::vector<std::string> timing_names;
    double timing_stability = 0;            // Anteil Merkmale, die in allen Messläufen gleich quantisiert wurden
    int timing_runs = 0;
};

Fingerprint compute_fingerprint(const PinInfo& pins);

// ---------------------------------------------------------------------------
// Silicon-Vault (AES-256-GCM)
// ---------------------------------------------------------------------------
class Vault {
public:
    // seed_path: 32-Byte-Installations-Seed (wird beim ersten Start aus dem Harvester erzeugt)
    Vault(const Fingerprint& fp, Harvester& h, const std::string& seed_path);
    std::optional<std::string> encrypt(const std::string& plaintext, std::string& error);
    std::optional<std::string> decrypt(const std::string& b64, std::string& error);
    std::string key_id() const;  // erste 8 Byte des Schlüssel-Hashes (nicht der Schlüssel!)

private:
    std::array<uint8_t, 32> derive_key() const;
    const Fingerprint& fp_;
    Harvester& h_;
    std::array<uint8_t, 32> seed_{};
};

}  // namespace aether::chaos
