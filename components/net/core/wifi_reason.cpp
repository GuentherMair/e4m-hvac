#include "e4m/net/wifi_reason.hpp"

namespace e4m::net {
namespace {

bool credentials_rejected(uint16_t r) {
  switch (r) {
    case 2:    // AUTH_EXPIRE
    case 14:   // MIC_FAILURE
    case 15:   // 4WAY_HANDSHAKE_TIMEOUT
    case 16:   // GROUP_KEY_UPDATE_TIMEOUT
    case 17:   // IE_IN_4WAY_DIFFERS
    case 23:   // 802_1X_AUTH_FAILED
    case 202:  // AUTH_FAIL
    case 204:  // HANDSHAKE_TIMEOUT
      return true;
    default:
      return false;
  }
}

bool ap_missing(uint16_t r) {
  switch (r) {
    case 201:  // NO_AP_FOUND
    case 210:  // NO_AP_FOUND_W_COMPATIBLE_SECURITY
    case 211:  // NO_AP_FOUND_IN_AUTHMODE_THRESHOLD
    case 212:  // NO_AP_FOUND_IN_RSSI_THRESHOLD
      return true;
    default:
      return false;
  }
}

}  // namespace

NetDownReason map_disconnect_reason(uint16_t reason, bool was_up) {
  // A link that worked and dropped is lost, whatever the AP says (rekeys
  // and roaming also end in handshake or auth reasons).
  if (was_up || reason == 200 /* BEACON_TIMEOUT */) {
    return NetDownReason::LinkLost;
  }
  if (credentials_rejected(reason)) return NetDownReason::AuthFail;
  if (ap_missing(reason)) return NetDownReason::NoAp;
  return NetDownReason::Other;
}

}  // namespace e4m::net
