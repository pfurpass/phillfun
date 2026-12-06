// AETHER-CORE – Silicon-Chaos Harvester × Chronos-VM
//
// Startreihenfolge:
//   1. Harvester konstruieren (TSC-Kalibrierung, Kernwahl)
//   2. Silicon-Fingerprint messen (vor dem Start der Racer, damit sie das Timing-Profil nicht stören)
//   3. Racer-Threads starten
//   4. Chronos-Selbsttest (100.000 Takte vorwärts + rückwärts, SHA-256) – bei Fehler: Abbruch
//   5. Vault initialisieren, HTTP/WebSocket-Server starten
#include <sys/stat.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#include "chaos.hpp"
#include "chronos.hpp"
#include "crypto.hpp"
#include "server.hpp"

namespace {

std::string env_or(const char* name, const char* fallback) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string(fallback);
}

void on_signal(int) { aether::server::request_stop(); }

}  // namespace

int main() {
    using namespace aether;
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const std::string host = env_or("AETHER_HOST", "127.0.0.1");
    const int port = std::atoi(env_or("AETHER_PORT", "5100").c_str());
    const std::string web_dir = env_or("AETHER_WEB", "./web");
    const std::string data_dir = env_or("AETHER_DATA", "./data");

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    std::printf("AETHER-CORE · Silicon-Chaos Harvester × Chronos-VM\n");
    try {
        chaos::Harvester harvester;
        const auto pin = harvester.pin_info();
        std::printf("[chaos] Zeitstempelzähler ≈ %.3f GHz, Racer-Kerne %d / %d%s%s\n", harvester.ticks_per_ns(),
                    pin.core[0], pin.core[1], pin.note.empty() ? "" : " – ", pin.note.c_str());

        std::printf("[chaos] messe Silicon-Fingerprint …\n");
        const auto fp = chaos::compute_fingerprint(pin);
        std::printf("[chaos] %s | %s\n", fp.brand.c_str(), fp.signature.c_str());
        std::printf("[chaos] Silicon-ID  %s…\n", crypto::hex(fp.silicon_id.data(), 16).c_str());
        std::printf("[chaos] Timing-Sig. %s… (Stabilität %.0f %% über %d Läufe)\n",
                    crypto::hex(fp.timing_sig.data(), 16).c_str(), fp.timing_stability * 100.0, fp.timing_runs);

        harvester.start();
        const uint64_t seed = harvester.u64_or_throw();
        const auto pin2 = harvester.pin_info();
        std::printf("[chaos] Racer laufen %s\n", pin2.pinned ? "hart gepinnt" : "ungepinnt (Fallback)");

        std::printf("[chronos] Selbsttest …\n");
        const auto st = chronos::run_selftest(seed);
        std::printf("[chronos] %s – %s (%.1f ms)\n", st.ok ? "OK" : "FEHLER", st.message.c_str(), st.ms);
        std::printf("[chronos]   SHA-256 Start %s\n[chronos]   SHA-256 Mitte %s\n[chronos]   SHA-256 Ende  %s\n",
                    st.hash_start.c_str(), st.hash_mid.c_str(), st.hash_end.c_str());
        if (!st.ok) {
            std::fprintf(stderr, "Selbsttest fehlgeschlagen – Start abgebrochen.\n");
            return 2;
        }

        ::mkdir(data_dir.c_str(), 0700);
        chaos::Vault vault(fp, harvester, data_dir + "/vault.seed");
        std::printf("[vault] Schlüssel-ID %s (Schlüssel selbst wird nie gespeichert)\n", vault.key_id().c_str());

        server::Context ctx{harvester, fp, vault, st, web_dir};
        const int rc = server::run(ctx, host, port);
        harvester.stop();
        std::printf("AETHER-CORE beendet.\n");
        return rc;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Fataler Fehler: %s\n", e.what());
        return 1;
    }
}
