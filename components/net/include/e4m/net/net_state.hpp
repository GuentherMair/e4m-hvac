#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "e4m/net/backoff.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/net/ports.hpp"
#include "e4m/net/scan.hpp"
#include "e4m/ports.hpp"

namespace e4m::net {

constexpr uint64_t kNever = UINT64_MAX;
constexpr uint64_t kSetupWindowUs = 10ull * 60 * 1000000;
constexpr uint64_t kApEscalationUs = 5ull * 60 * 1000000;
constexpr uint64_t kConnectTimeoutUs = 20ull * 1000000;
// After a setup save reaches STA_UP the AP stays this long so the setup UI
// can still show the result.
constexpr uint64_t kSetupDoneGraceUs = 15ull * 1000000;

struct NetConfig {
  std::string_view ssid;
  std::string_view psk;
  bool admin_password_set = false;
  // A stored admin record exists but cannot be used (corrupt, newer schema):
  // counts as "set", so setup opens only through the button, never at boot.
  bool auth_fault = false;
};

// Pure Wi-Fi supervisor: STA connect/backoff, setup AP, setup window.
// Acts only through IWifi and INetSink; never asks for a reboot.
class NetStateMachine {
 public:
  enum class State : uint8_t { Boot, SetupAp, StaConnecting, StaUp, ApSta };
  enum class ScanStart : uint8_t { Started, RateLimited, NotInSetupMode };

  NetStateMachine(const IClock& clock, IWifi& wifi, INetSink& sink,
                  IRandom& rng);

  // Glue: tick() after every input and at next_due_us(); drop the driver's
  // own reconnects and the disconnect that stop_sta() itself causes.
  //
  // Valid STA credentials (is_valid_sta_ssid/psk) count as "has creds".
  void on_boot(const NetConfig& cfg, const Mac& mac);
  // Any later change of the net/auth settings. Restarts STA only when the
  // credentials differ.
  void on_config_changed(const NetConfig& cfg);
  // Same, but from the setup UI: ignored (false) unless setup mode is active.
  // The window then ends shortly after the next STA_UP; the AP waits for it,
  // even past the window, until the first connect attempt gives up.
  bool on_setup_saved(const NetConfig& cfg);

  void on_sta_connected();  // associated, no IP yet
  void on_got_ip(uint32_t ip4, int8_t rssi);
  void on_sta_disconnected(NetDownReason reason);
  void on_button_setup();

  // Setup mode only, at most one per 5 s.
  ScanStart request_scan();

  void tick();
  // Earliest pending deadline, kNever if none.
  uint64_t next_due_us() const;

  State state() const;
  bool sta_up() const { return up_; }
  bool connect_outstanding() const { return outstanding_; }
  // Valid STA credentials are configured.
  bool has_sta_creds() const { return sta_enabled_; }
  bool ap_on() const { return ap_on_; }
  // True while unauthenticated setup routes may be served: only inside the
  // window opened by power-on without an admin record, or by the button.
  bool setup_active() const;
  // End of the window; 0 when setup mode is inactive.
  uint64_t setup_expires_at_us() const;
  bool ap_escalated() const { return escalated_; }
  bool auth_fault() const { return auth_fault_; }
  std::optional<NetDownReason> last_down_reason() const { return last_down_; }

 private:
  bool setup_active_at(uint64_t now) const;
  void apply_config(const NetConfig& cfg, uint64_t now);
  void begin_connect(uint64_t now);
  void fail_attempt(NetDownReason reason, uint64_t now, bool cancel);
  void report_down(NetDownReason reason);
  void service();
  void reconcile(uint64_t now);

  const IClock& clock_;
  IWifi& wifi_;
  INetSink& sink_;
  Backoff backoff_;

  bool booted_ = false;
  Mac mac_{};
  Text<32> ssid_;
  Text<64> psk_;
  bool sta_enabled_ = false;
  bool admin_set_ = false;
  bool auth_fault_ = false;

  bool up_ = false;
  bool outstanding_ = false;
  bool associated_ = false;
  uint32_t ip4_ = 0;
  uint64_t retry_at_ = kNever;
  uint64_t connect_deadline_ = kNever;
  uint64_t escalate_at_ = kNever;
  bool escalated_ = false;
  std::optional<NetDownReason> last_down_;

  bool ap_on_ = false;
  uint64_t window_end_ = 0;  // 0 = no setup window
  bool boot_window_ = false;  // opened by power-on, not by the button
  bool setup_pending_ = false;
  bool ap_wait_ = false;      // a save's first connect attempt is pending
  uint64_t ap_hold_end_ = 0;  // AP grace after it connected; 0 = none

  bool setup_reported_ = false;
  bool setup_report_active_ = false;
  uint64_t setup_report_expiry_ = 0;

  ScanLimiter scan_limiter_;
};

}  // namespace e4m::net
