// Replies to global IPv6 addresses (a Home Assistant host on the home network) must leave through the Thread interface.
//
// lwIP picks the interface for a destination by matching the interface's own addresses, and otherwise uses the default
// interface. The default interface here is Wi-Fi, which carries IPv4 only (no IPv6 autoconfiguration, see
// config/sdkconfig.matter.defaults). So a reply to Home Assistant's global address found no route (lwIP ERR_RTE, shown
// as error 3000004 in the log) although the Thread network data has a default route through the border router, and
// commissioning stopped at the first secure-session message. This hook runs after the stack's own one (kept by the
// linker's --wrap, see CMakeLists.txt) and sends such packets to the Thread interface, which routes them by the
// network data.
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "lwip/ip6_addr.h"
#include "lwip/netif.h"

extern "C" struct netif *__real_lwip_hook_ip6_route(const ip6_addr_t *src, const ip6_addr_t *dest);

namespace {
constexpr const char *THREAD_NETIF_KEY = "OT_DEF";  // ESP-IDF's key for the OpenThread interface

// Whether any interface other than `skip` has an IPv6 address a global destination could be reached from.
bool other_has_global_address(const struct netif *skip) {
  struct netif *netif;
  NETIF_FOREACH(netif) {
    if (netif == skip || !netif_is_up(netif))
      continue;
    for (int i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
      if (ip6_addr_isvalid(netif_ip6_addr_state(netif, i)) && !ip6_addr_islinklocal(netif_ip6_addr(netif, i)) &&
          !ip6_addr_isloopback(netif_ip6_addr(netif, i)))
        return true;
    }
  }
  return false;
}
}  // namespace

extern "C" struct netif *__wrap_lwip_hook_ip6_route(const ip6_addr_t *src, const ip6_addr_t *dest) {
  if (struct netif *found = __real_lwip_hook_ip6_route(src, dest))
    return found;
  if (ip6_addr_islinklocal(dest) || ip6_addr_ismulticast(dest) || ip6_addr_isloopback(dest) || ip6_addr_isany(dest))
    return nullptr;
  esp_netif_t *thread = esp_netif_get_handle_from_ifkey(THREAD_NETIF_KEY);
  struct netif *netif = thread ? static_cast<struct netif *>(esp_netif_get_netif_impl(thread)) : nullptr;
  if (!netif || !netif_is_up(netif) || other_has_global_address(netif))
    return nullptr;
  return netif;
}
