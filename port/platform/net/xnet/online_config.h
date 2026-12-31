// Where the EA services are, as Reborn 0.4.8 finds them (`bf/src/online_services.cpp`, OnlineHost and
// OnlinePort).
//
// The host: Reborn's setting `bf_online_host` (`game_menu.cpp`, default 127.0.0.1), or the variable
// BF_ONLINE_HOST when it is set and not empty. An IPv4 address in dots is taken as it is; anything else is a name
// looked up once (IPv4 only). Unset, empty or not found: 127.0.0.1. Resolved on first use and kept for the run.
// The port of a service: the variable BF_ONLINE_PORT_<id as 8 upper case hex digits>, else BF_ONLINE_PORT, read
// again at every call, as a number in C notation (strtoul base 0) cut to 16 bits; 0 when neither is set.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

#include "../common/online_answers.h"

namespace bf::net::xnet {

class OnlineConfig {
public:
    // The setting bf_online_host as the runtime holds it.
    using Setting = std::string (*)();
    // A variable of the environment, or null.
    using Getenv = const char *(*)(const char *name);
    // A name lookup: true and the first IPv4 address in host order, or false.
    using Resolve = bool (*)(const std::string &name, uint32_t *host);
    // A line for the log: info (true) or warning (false).
    using Log = void (*)(bool info, const std::string &text);

    OnlineConfig(Setting setting, Getenv getenv, Resolve resolve, Log log)
        : setting_(setting), getenv_(getenv), resolve_(resolve), log_(log)
    {
    }

    // The main backend, host order. Resolved once.
    uint32_t host();
    // The port of a service, from the environment at each call.
    uint16_t port(uint32_t service) const;
    // Both, for XOnlineGetServiceInfo.
    ServiceAddress service(uint32_t service_id)
    {
        ServiceAddress out;
        out.host = host();
        out.port = port(service_id);
        return out;
    }

    // Reborn's test of an address in dots: four numbers read by sscanf("%u.%u.%u.%u"), each below 256. Text after
    // the fourth number is ignored, as sscanf ignores it.
    static bool parse_dotted(const std::string &text, uint32_t *host);

private:
    uint32_t resolve_host();

    Setting setting_;
    Getenv getenv_;
    Resolve resolve_;
    Log log_;
    std::once_flag once_;
    uint32_t host_ = 0x7F000001u;
};

}  // namespace bf::net::xnet
