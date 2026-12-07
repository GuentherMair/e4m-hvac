#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <type_traits>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"
#include "e4m/net/naming.hpp"
#include "e4m/net/net_state.hpp"
#include "e4m/net/rssi_throttle.hpp"
#include "e4m/net/start.hpp"
#include "e4m/net/wifi_reason.hpp"
#include "e4m/ports.hpp"
#include "e4m/settings/start.hpp"
#include "e4m/rtos.hpp"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "net_internal.hpp"
#include "net_services.hpp"
#include "wifi_driver.hpp"

namespace e4m::net {
namespace {

using detail::Msg;
using detail::MsgKind;

const char* const kTag = "net";

constexpr size_t kQueueDepth = 16;
constexpr uint64_t kConfigDebounceUs = 200'000;
constexpr uint64_t kRssiPollUs = 5'000'000;
constexpr uint64_t kScanWatchdogUs = 15'000'000;
constexpr uint32_t kPostWaitMs = 20;
constexpr size_t kScanKeep = 48;  // == api::IWifiScan::kRawMax

class EspClock final : public IClock {
 public:
  uint64_t now_us() const override {
    return static_cast<uint64_t>(esp_timer_get_time());
  }
};

class EspRandom final : public IRandom {
 public:
  uint32_t next() override { return esp_random(); }
};

// What the net actor needs from the settings, copied under the guard.
struct Loaded {
  Text<32> ssid;
  Text<64> psk;
  bool admin_set = false;
  bool auth_fault = false;
  Text<32> hostname;
  Text<64> ntp;
};
static_assert(std::is_trivially_copyable_v<Loaded>);

void wipe_loaded(Loaded& l) { detail::secure_zero(&l, sizeof l); }

// True when an admin record is stored but unusable. A record that is merely
// absent is not a fault: that is the first-boot state.
bool auth_record_fault() {
  // An NVS that does not open at all (safe mode after a failed init) reads
  // as "absent" through the store port: tell it apart here.
  nvs_handle_t h = 0;
  const esp_err_t opened = nvs_open(settings::kNvsNamespace, NVS_READONLY, &h);
  if (opened == ESP_OK) {
    nvs_close(h);
  } else if (opened != ESP_ERR_NVS_NOT_FOUND) {
    return true;
  }
  settings::IStore* store = settings::store();
  if (store == nullptr) return false;
  settings::GroupStore<settings::AuthCodec> probe(*store, nullptr,
                                                  settings::DeviceContext{});
  return settings::is_fault(probe.load());
}

class NetService final : public INetControl, public INetSink {
 public:
  bool start(const Deps& deps);

  // INetControl (any task)
  bool setup_active() const override;
  bool request_scan() override;
  bool scan_running() const override { return scan_running_.load(); }
  bool auth_fault() const override { return auth_fault_.load(); }
  size_t scan_results(RawScanEntry* out, size_t cap) override;
  void setup_saved() override;

  // INetSink (actor)
  void sta_up(uint32_t ip4, int8_t rssi) override;
  void sta_down(NetDownReason reason) override;
  void ap_up() override;
  void ap_down() override;
  void setup_mode(bool active, uint64_t expires_at_us) override;

  // Bus handlers (app loop): record and return.
  void enqueue(MsgKind kind, uint32_t a, uint32_t wait_ms);

 private:
  static void task_entry(void* self) {
    static_cast<NetService*>(self)->run();
  }
  void run();
  void boot();
  void handle(const Msg& m);
  bool load(Loaded& out);
  void apply_identity(const Loaded& l);
  void on_config_changed();
  void collect_scan();
  void poll_rssi(uint64_t now);
  void report_drops();
  void run_services();
  TickType_t wait_ticks(uint64_t due, uint64_t now) const;
  template <class E>
  void post_logged(E id) {
    if (!bus::post(id, kPostWaitMs)) {
      ESP_LOGW(kTag, "bus full, event %d dropped", static_cast<int>(id));
    }
  }
  template <class E, class P>
  void post_logged(E id, const P& payload) {
    if (!bus::post(id, payload, kPostWaitMs)) {
      ESP_LOGW(kTag, "bus full, event %d dropped", static_cast<int>(id));
    }
  }

  EspClock clock_;
  EspRandom rng_;
  detail::EspWifi wifi_;
  NetStateMachine sm_{clock_, wifi_, *this, rng_};
  RssiThrottle rssi_;

  const settings::Settings* settings_ = nullptr;
  SettingsGuard guard_;
  QueueHandle_t queue_ = nullptr;
  Mac mac_{};

  // Actor only.
  Text<32> hostname_;
  Text<64> ntp_;
  uint64_t config_due_ = kNever;
  uint64_t rssi_due_ = kNever;
  uint64_t scan_deadline_ = kNever;
  bool services_pending_ = false;

  // Cross task.
  mutable std::mutex mu_;
  bool setup_active_ = false;
  uint64_t setup_expires_us_ = 0;
  RawScanEntry scan_[kScanKeep];
  size_t scan_count_ = 0;
  std::atomic<bool> scan_running_{false};
  std::atomic<bool> auth_fault_{false};
  std::atomic<uint32_t> queue_drops_{0};  // bus handlers must not log
};

bool g_started = false;

// ---- bus handlers ----------------------------------------------------------

void on_ui_event(void* ctx, int32_t id, const void*, size_t) {
  if (id == static_cast<int32_t>(UiEvent::BtnSetup)) {
    static_cast<NetService*>(ctx)->enqueue(MsgKind::BtnSetup, 0, 0);
  }
}

void on_sys_event(void* ctx, int32_t id, const void* data, size_t) {
  if (id == static_cast<int32_t>(SysEvent::Rebooting)) {
    detail::wifi_restart_planned(true);  // app loop: an atomic store only
    return;
  }
  if (id == static_cast<int32_t>(SysEvent::FactoryResetFailed)) {
    detail::wifi_restart_planned(false);  // no restart follows
    return;
  }
  if (id != static_cast<int32_t>(SysEvent::ConfigChanged) ||
      data == nullptr) {
    return;
  }
  const ConfigGroup g = bus::payload_as<ConfigChanged>(data).group;
  if (g == ConfigGroup::Net || g == ConfigGroup::Auth) {
    static_cast<NetService*>(ctx)->enqueue(MsgKind::ConfigChanged,
                                            static_cast<uint32_t>(g), 0);
  }
}

// ---- NetService ------------------------------------------------------------

void NetService::enqueue(MsgKind kind, uint32_t a, uint32_t wait_ms) {
  if (queue_ == nullptr) return;
  const Msg m{kind, a};
  if (xQueueSend(queue_, &m, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
    queue_drops_.fetch_add(1);  // reported by the actor (report_drops)
  }
}

void NetService::report_drops() {
  const uint32_t q = queue_drops_.exchange(0);
  const uint32_t w = detail::take_wifi_drops();
  if (q != 0 || w != 0) {
    ESP_LOGW(kTag, "actor queue was full: %u bus and %u wifi messages dropped",
             static_cast<unsigned>(q), static_cast<unsigned>(w));
  }
}

bool NetService::start(const Deps& deps) {
  if (deps.settings == nullptr) {
    ESP_LOGE(kTag, "no settings");
    return false;
  }
  settings_ = deps.settings;
  guard_ = deps.guard;
  if (!bus::init()) {
    ESP_LOGE(kTag, "app event bus not available");
    return false;
  }
  queue_ = xQueueCreate(kQueueDepth, sizeof(Msg));
  if (queue_ == nullptr) return false;

  uint8_t raw[6] = {};
  if (esp_read_mac(raw, ESP_MAC_WIFI_STA) != ESP_OK) {
    ESP_LOGE(kTag, "cannot read the MAC");
    return false;
  }
  std::copy(raw, raw + 6, mac_.begin());

  if (!wifi_.init(queue_)) return false;
  if (!bus::subscribe(bus::Base::Ui, &on_ui_event, this) ||
      !bus::subscribe(bus::Base::Sys, &on_sys_event, this)) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  if (xTaskCreate(&NetService::task_entry, "net", rtos::kStackNet, this,
                  rtos::kPrioNet, nullptr) != pdPASS) {
    ESP_LOGE(kTag, "actor task not created");
    return false;
  }
  return true;
}

bool NetService::load(Loaded& out) {
  if (guard_.lock) guard_.lock(guard_.ctx);
  const settings::NetSettings& n = settings_->net();
  out.ssid.assign(n.ssid.view());
  out.psk.assign(n.psk.view());
  out.hostname = effective_hostname(n.hostname.view(), mac_);
  out.ntp.assign(n.ntp_server.view());
  out.admin_set = settings_->auth().len != 0;
  out.auth_fault = out.admin_set ? false : auth_record_fault();
  auth_fault_.store(out.auth_fault);
  if (guard_.unlock) guard_.unlock(guard_.ctx);
  return true;
}

void NetService::apply_identity(const Loaded& l) {
  hostname_ = l.hostname;
  ntp_ = l.ntp;
  // lwIP copies the hostname when DHCP starts; set it before every connect.
  char name[33] = {};
  std::memcpy(name, hostname_.view().data(), hostname_.view().size());
  wifi_.set_hostname(name);
}

void NetService::boot() {
  Loaded l;
  load(l);
  apply_identity(l);
  const NetConfig cfg{l.ssid.view(), l.psk.view(), l.admin_set,
                      l.auth_fault};
  sm_.on_boot(cfg, mac_);
  wipe_loaded(l);
  ESP_LOGI(kTag, "booted: creds=%d setup=%d auth_fault=%d", sm_.has_sta_creds(),
           sm_.setup_active(), sm_.auth_fault());
  if (sm_.auth_fault()) {
    ESP_LOGE(kTag, "admin record unusable: setup opens only by button");
  }
}

void NetService::on_config_changed() {
  Loaded l;
  load(l);
  apply_identity(l);
  const NetConfig cfg{l.ssid.view(), l.psk.view(), l.admin_set,
                      l.auth_fault};
  sm_.on_config_changed(cfg);
  wipe_loaded(l);
  if (sm_.sta_up()) services_pending_ = true;  // new hostname / NTP server
}

void NetService::handle(const Msg& m) {
  const uint64_t now = clock_.now_us();
  switch (m.kind) {
    case MsgKind::StaStarted:
      wifi_.on_sta_started();
      break;
    case MsgKind::StaConnected:
      sm_.on_sta_connected();
      break;
    case MsgKind::GotIp:
      sm_.on_got_ip(m.a, wifi_.rssi());
      break;
    case MsgKind::LostIp:
      sm_.on_sta_disconnected(NetDownReason::LinkLost);
      break;
    case MsgKind::Disconnected: {
      const uint16_t reason = static_cast<uint16_t>(m.a);
      wifi_.on_sta_disconnected();
      if (wifi_.consume_local_leave(reason, now)) break;
      sm_.on_sta_disconnected(map_disconnect_reason(reason, sm_.sta_up()));
      break;
    }
    case MsgKind::ScanDone:
      if (wifi_.scan_running()) {
        collect_scan();
      } else {
        wifi_.discard_scan();
      }
      break;
    case MsgKind::BtnSetup:
      sm_.on_button_setup();
      break;
    case MsgKind::ConfigChanged:
      config_due_ = now + kConfigDebounceUs;
      break;
    case MsgKind::SetupSaved: {
      Loaded l;
      load(l);
      apply_identity(l);
      const NetConfig cfg{l.ssid.view(), l.psk.view(), l.admin_set,
                      l.auth_fault};
      // An accepted save covers the pending config change; one that arrives
      // just after the window closed must not cancel it.
      if (sm_.on_setup_saved(cfg)) config_due_ = kNever;
      wipe_loaded(l);
      break;
    }
    case MsgKind::ScanRequest:
      if (sm_.request_scan() == NetStateMachine::ScanStart::Started &&
          wifi_.scan_running()) {
        scan_deadline_ = now + kScanWatchdogUs;
      } else {
        scan_running_.store(false);
      }
      break;
  }
}

void NetService::collect_scan() {
  size_t n = 0;
  {
    // Short: the driver only hands over its list.
    std::lock_guard<std::mutex> g(mu_);
    n = wifi_.collect_scan(scan_, kScanKeep);
    scan_count_ = n;
  }
  wifi_.clear_scan_running();
  scan_deadline_ = kNever;
  scan_running_.store(false);
  ESP_LOGI(kTag, "scan done: %u access points", static_cast<unsigned>(n));
}

void NetService::poll_rssi(uint64_t now) {
  if (!sm_.sta_up()) {
    rssi_due_ = kNever;
    return;
  }
  if (rssi_due_ == kNever) rssi_due_ = now + kRssiPollUs;
  if (now < rssi_due_) return;
  rssi_due_ = now + kRssiPollUs;
  const int8_t r = wifi_.rssi();
  if (r != 0 && rssi_.offer(r, now)) {
    post_logged(NetEvent::Rssi, NetRssi{r});
  }
}

void NetService::run_services() {
  if (!services_pending_) return;
  services_pending_ = false;
  char host[33] = {};
  std::memcpy(host, hostname_.view().data(), hostname_.view().size());
  char ntp[65] = {};
  std::memcpy(ntp, ntp_.view().data(), ntp_.view().size());
  detail::mdns_apply(host);
  detail::sntp_apply(ntp);
}

TickType_t NetService::wait_ticks(uint64_t due, uint64_t now) const {
  if (due == kNever) return portMAX_DELAY;
  if (due <= now) return 1;  // defensive: never spin on a stuck deadline
  const uint64_t ms = std::min<uint64_t>((due - now + 999) / 1000, 3600000);
  return pdMS_TO_TICKS(ms) > 0 ? pdMS_TO_TICKS(ms) : 1;
}

void NetService::run() {
  boot();
  bool stack_warned = false;
  for (;;) {
    const uint64_t now = clock_.now_us();
    const uint64_t due =
        std::min({sm_.next_due_us(), config_due_, rssi_due_, scan_deadline_});
    Msg m;
    if (xQueueReceive(queue_, &m, wait_ticks(due, now)) == pdTRUE) {
      handle(m);
      while (xQueueReceive(queue_, &m, 0) == pdTRUE) handle(m);
    }
    const uint64_t t = clock_.now_us();
    if (config_due_ <= t) {
      config_due_ = kNever;
      on_config_changed();
    }
    if (scan_deadline_ <= t) {
      ESP_LOGW(kTag, "scan did not finish, giving up");
      wifi_.clear_scan_running();
      scan_deadline_ = kNever;
      scan_running_.store(false);
    }
    sm_.tick();
    run_services();
    poll_rssi(t);
    report_drops();
    if (!stack_warned && uxTaskGetStackHighWaterMark(nullptr) < 512) {
      stack_warned = true;
      ESP_LOGW(kTag, "actor stack low: %u bytes never used",
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
  }
}

// ---- INetControl -----------------------------------------------------------

bool NetService::setup_active() const {
  std::lock_guard<std::mutex> g(mu_);
  return setup_active_ && clock_.now_us() < setup_expires_us_;
}

bool NetService::request_scan() {
  if (queue_ == nullptr) return false;
  bool expected = false;
  if (!scan_running_.compare_exchange_strong(expected, true)) return true;
  const Msg m{MsgKind::ScanRequest, 0};
  if (xQueueSend(queue_, &m, 0) != pdTRUE) {
    scan_running_.store(false);
    return false;
  }
  return true;
}

size_t NetService::scan_results(RawScanEntry* out, size_t cap) {
  std::lock_guard<std::mutex> g(mu_);
  const size_t n = std::min(cap, scan_count_);
  std::copy(scan_, scan_ + n, out);
  return n;
}

void NetService::setup_saved() {
  enqueue(MsgKind::SetupSaved, 0, 50);
}

// ---- INetSink --------------------------------------------------------------

void NetService::sta_up(uint32_t ip4, int8_t rssi) {
  rssi_.note(rssi, clock_.now_us());
  rssi_due_ = clock_.now_us() + kRssiPollUs;
  services_pending_ = true;
  post_logged(NetEvent::StaUp, StaUp{ip4, rssi});
}

void NetService::sta_down(NetDownReason reason) {
  rssi_.reset();
  rssi_due_ = kNever;
  post_logged(NetEvent::StaDown, StaDown{reason});
}

void NetService::ap_up() { post_logged(NetEvent::ApUp); }
void NetService::ap_down() { post_logged(NetEvent::ApDown); }

void NetService::setup_mode(bool active, uint64_t expires_at_us) {
  {
    std::lock_guard<std::mutex> g(mu_);
    setup_active_ = active;
    setup_expires_us_ = expires_at_us;
  }
  // Consumers cannot recover a lost SetupMode: wait for room (actor task).
  if (!bus::post(SysEvent::SetupMode, SetupMode{active, expires_at_us},
                 bus::kCriticalWaitMs)) {
    ESP_LOGW(kTag, "SetupMode event not delivered");
  }
}

}  // namespace

const SettingsGuard& default_settings_guard() {
  // The one settings mutex (not recursive): a change sink must not lock it.
  static const SettingsGuard guard = {nullptr,
                                      [](void*) { settings::lock(); },
                                      [](void*) { settings::unlock(); }};
  return guard;
}

namespace {
NetService& service() {
  static NetService instance;
  return instance;
}
}  // namespace

bool start(const Deps& deps) {
  if (g_started) return true;
  if (!service().start(deps)) return false;
  g_started = true;
  return true;
}

INetControl* control() { return &service(); }

}  // namespace e4m::net
