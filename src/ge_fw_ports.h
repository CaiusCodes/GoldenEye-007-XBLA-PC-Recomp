// The ports of a Windows Firewall rule, as INetFwRule::get_LocalPorts writes
// them ("1000-1001,41007"; empty or "*": every port). Used by the launcher's
// "Allow LAN play" and by the game's [lan-check] log lines.
#pragma once

#include <string_view>

namespace ge {

// What LAN play listens on: System Link's game data and match search, and the
// host's part of a co-op mission (ge_coop_net_port).
inline constexpr int kLanPorts[] = {1000, 1001, 41007};
inline constexpr wchar_t kLanPortsRule[] = L"1000-1001,41007";

inline bool FwPortsInclude(std::wstring_view ports, int port) {
  bool any = false;
  size_t i = 0;
  while (i <= ports.size()) {
    size_t end = ports.find(L',', i);
    if (end == std::wstring_view::npos) end = ports.size();
    int value[2] = {-1, -1};
    int part = 0;
    bool digits = true;
    for (wchar_t c : ports.substr(i, end - i)) {
      if (c == L' ') continue;
      any = true;
      if (c == L'*') return true;
      if (c == L'-' && part == 0) {
        part = 1;
      } else if (c >= L'0' && c <= L'9' && value[part] < 100000) {
        value[part] = (value[part] < 0 ? 0 : value[part]) * 10 + (c - L'0');
      } else {
        digits = false;  // a name such as RPC
      }
    }
    if (digits && value[0] >= 0) {
      const int last = part == 1 ? value[1] : value[0];
      if (port >= value[0] && port <= last) return true;
    }
    i = end + 1;
  }
  return !any;
}

inline bool FwPortsCoverLan(std::wstring_view ports) {
  for (int port : kLanPorts) {
    if (!FwPortsInclude(ports, port)) return false;
  }
  return true;
}

}  // namespace ge
