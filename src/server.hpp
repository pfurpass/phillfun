// AETHER-CORE – integrierter HTTP- + WebSocket-Server (RFC 6455) mit 30-FPS-Telemetrie
#pragma once

#include <string>

#include "chaos.hpp"
#include "chronos.hpp"

namespace aether::server {

struct Context {
    chaos::Harvester& harvester;
    const chaos::Fingerprint& fingerprint;
    chaos::Vault& vault;
    chronos::SelfTestResult selftest;
    std::string web_dir;
};

// Blockiert, bis stop_requested() true wird.
int run(Context& ctx, const std::string& host, int port);
void request_stop();

}  // namespace aether::server
