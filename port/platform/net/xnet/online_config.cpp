// See online_config.h.

#include "online_config.h"

#include <cstdio>
#include <cstdlib>

namespace bf::net::xnet {

bool OnlineConfig::parse_dotted(const std::string &text, uint32_t *host)
{
    unsigned x[4];
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u", &x[0], &x[1], &x[2], &x[3]) != 4)
        return false;
    if (x[0] >= 256 || x[1] >= 256 || x[2] >= 256 || x[3] >= 256)
        return false;
    *host = uint32_t(x[0] << 24 | x[1] << 16 | x[2] << 8 | x[3]);
    return true;
}

uint32_t OnlineConfig::resolve_host()
{
    std::string v = setting_ ? setting_() : std::string();
    if (getenv_) {
        if (const char *e = getenv_("BF_ONLINE_HOST"); e && *e)
            v = e;
    }
    uint32_t host = 0;
    if (parse_dotted(v, &host))
        return host;
    if (!v.empty() && resolve_ && resolve_(v, &host)) {
        if (log_) {
            char text[160];
            std::snprintf(text, sizeof(text), "BF online: the main backend %s is %u.%u.%u.%u", v.c_str(), host >> 24,
                          (host >> 16) & 255, (host >> 8) & 255, host & 255);
            log_(true, text);
        }
        return host;
    }
    if (log_)
        log_(false, "BF online: the main backend '" + v + "' was not found, using 127.0.0.1");
    return 0x7F000001u;
}

uint32_t OnlineConfig::host()
{
    std::call_once(once_, [this] { host_ = resolve_host(); });
    return host_;
}

uint16_t OnlineConfig::port(uint32_t service) const
{
    if (!getenv_)
        return 0;
    char name[40];
    std::snprintf(name, sizeof(name), "BF_ONLINE_PORT_%08X", service);
    for (const char *key : {static_cast<const char *>(name), "BF_ONLINE_PORT"}) {
        if (const char *v = getenv_(key); v && *v)
            return static_cast<uint16_t>(std::strtoul(v, nullptr, 0));
    }
    return 0;
}

}  // namespace bf::net::xnet
