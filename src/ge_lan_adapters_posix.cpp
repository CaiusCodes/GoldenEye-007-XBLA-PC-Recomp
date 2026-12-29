// ge - this PC's network adapters, for LAN Play's LAN Address row
// (macOS and Linux; ge_lan_adapters.cpp is the Windows version). The same
// filter and order as the SDK's LAN code (ge_lan.cpp's EnumerateAdapters).

#include "ge_lan_adapters.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <cstring>

namespace ge {

std::vector<LanAdapter> ListLanAdapters() {
  std::vector<LanAdapter> out, no_broadcast, link_local;
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET) continue;
    const unsigned flags = a->ifa_flags;
    if ((flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING) || (flags & IFF_LOOPBACK)) continue;
    const char* name = a->ifa_name ? a->ifa_name : "";
    if (std::strncmp(name, "docker", 6) == 0 || std::strncmp(name, "br-", 3) == 0 ||
        std::strncmp(name, "virbr", 5) == 0 || std::strncmp(name, "veth", 4) == 0 ||
        std::strncmp(name, "lo", 2) == 0) {
      continue;
    }
    const uint32_t addr = ntohl(reinterpret_cast<const sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
    if (addr == 0 || (addr >> 24) == 127) continue;
    ((addr >> 16) == 0xA9FE ? link_local : (flags & IFF_BROADCAST) ? out : no_broadcast)
        .push_back({addr, name});
  }
  freeifaddrs(list);
  out.insert(out.end(), no_broadcast.begin(), no_broadcast.end());
  out.insert(out.end(), link_local.begin(), link_local.end());
  return out;
}

std::string FormatIPv4(uint32_t a) {
  return std::to_string((a >> 24) & 0xFF) + "." + std::to_string((a >> 16) & 0xFF) + "." +
         std::to_string((a >> 8) & 0xFF) + "." + std::to_string(a & 0xFF);
}

}  // namespace ge
