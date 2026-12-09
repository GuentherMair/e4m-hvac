#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <mutex>

#include "e4m/bus.hpp"
#include "e4m/events.hpp"
#include "e4m/mqtt_bridge/bridge.hpp"
#include "e4m/mqtt_bridge/glue_config.hpp"
#include "e4m/mqtt_bridge/rx_assembler.hpp"
#include "e4m/mqtt_bridge/start.hpp"
#include "e4m/rtos.hpp"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mqtt_client.h"

namespace e4m::mqtt_bridge {
namespace {

const char* const kTag = "mqtt_br";

constexpr size_t kQueueDepth = 48;
// A dropped NET_* event is repaired by comparing with the netif this often.
constexpr uint64_t kNetResyncUs = 5ull * 1000 * 1000;
// A dropped Link event is repaired by comparing with the esp-mqtt state.
constexpr uint64_t kLinkPollUs = 1ull * 1000 * 1000;
constexpr size_t kRxSlots = 2;
constexpr size_t kLogSlots = 8;
constexpr size_t kLogLineMax = 160;
constexpr int kKeepAliveS = 30;
constexpr int kReconnectMs = 5000;
constexpr int kNetworkTimeoutMs = 10000;
constexpr int kClientBuffer = 1024;
constexpr int kClientTaskStack = 5120;
// esp-mqtt refuses a message that would push the outbox past its limit. Above
// the soft limit the transport refuses first and the Bridge retries 500 ms
// later, so the biggest document (plus its topic and header) always fits.
constexpr uint64_t kOutboxLimit = 8192;
constexpr int kOutboxSoftLimit =
    static_cast<int>(kOutboxLimit - kMaxDiscoveryPayload - 256);
static_assert(kOutboxSoftLimit > 0);
constexpr uint32_t kPostWaitMs = 20;

enum class K : uint8_t {
  Link,           // flag = connected, arg = client generation
  Rx,             // arg = slot
  HvacLink,
  HvacSettings,
  HvacStatus,
  HvacResult,
  Packet,
  SensorPresent,
  SensorReading,
  NetUp,
  NetDown,
  Rssi,
  TimeSynced,
  Config,
  DebugFlags,     // flag bit0 = mqtt_log, bit1 = packets
  LogReady,
  Rebooting,
  RebootCancelled,
};

struct TimeMsg {
  int64_t epoch_s;
  uint64_t at_us;
};

struct Item {
  K kind;
  uint8_t flag;
  uint32_t arg;
  alignas(8) unsigned char data[64];
};

static_assert(sizeof(EnvReading) <= sizeof(Item::data));
static_assert(sizeof(HvacPacket) <= sizeof(Item::data));
static_assert(sizeof(TimeMsg) <= sizeof(Item::data));
static_assert(sizeof(HvacSettings) <= sizeof(Item::data));

template <class P>
Item make_item(K kind, const P& payload) {
  Item it = {};
  it.kind = kind;
  std::memcpy(it.data, &payload, sizeof payload);
  return it;
}

template <class P>
P item_as(const Item& it) {
  P p;
  std::memcpy(static_cast<void*>(&p), it.data, sizeof p);
  return p;
}

const char* reset_token() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_SDIO: return "sdio";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unknown";
  }
}

// Zero-terminated copy for the C API; false if it does not fit.
template <size_t N>
bool to_cstr(std::string_view s, char (&out)[N]) {
  if (s.size() >= N) return false;
  std::memcpy(out, s.data(), s.size());
  out[s.size()] = '\0';
  return true;
}

void wipe(void* p, size_t n) {
  volatile unsigned char* v = static_cast<volatile unsigned char*>(p);
  for (size_t i = 0; i < n; ++i) v[i] = 0;
}

// esp-mqtt reports the socket that the restart's Wi-Fi stop kills as E lines
// under these tags. They are expected from the announcement on.
constexpr const char* kTransportTags[] = {"transport_base", "mqtt_client"};

std::atomic<bool> g_debug_log{false};
std::atomic<bool> g_debug_packets{false};

class MqttGlue final : public ITransport, public ICommandSink, public ISysInfo {
 public:
  bool start(const Deps& deps);

  // ITransport (bridge task)
  bool publish(std::string_view topic, std::string_view payload, uint8_t qos,
               bool retain) override;
  bool subscribe(std::string_view topic, uint8_t qos) override;

  // ICommandSink (bridge task)
  void submit_hvac(const HvacSetCmd& cmd) override;
  void submit_remote_temp(const RemoteTempCmd& cmd) override;
  void submit_outdoor_temp(const OutdoorTempCmd& cmd) override;
  void request_reboot() override;
  void set_debug(std::optional<bool> mqtt_log,
                 std::optional<bool> packets) override;

  // ISysInfo
  SysInfo read() const override;

  // Other tasks
  void enqueue(const Item& it, uint32_t wait_ms);
  void push_log(std::string_view line);
  // esp-mqtt task
  void on_mqtt_event(uint32_t gen, int32_t id, esp_mqtt_event_handle_t ev);

 private:
  static void task_entry(void* self) { static_cast<MqttGlue*>(self)->run(); }
  void run();
  void handle(const Item& it);
  void reload_config();
  void manage_client();
  bool create_client();
  void destroy_client();
  void set_link(bool up);
  void on_data(uint32_t gen, const esp_mqtt_event_t* ev);
  void drain_log();
  void resync_net_state();
  void poll_link();
  void report_drops();
  void mute_transport_logs(bool mute);
  TickType_t wait_ticks(uint64_t due, uint64_t now) const;

  Bridge bridge_{*this, *this, *this};
  QueueHandle_t queue_ = nullptr;
  const settings::Settings* settings_ = nullptr;
  net::SettingsGuard guard_;
  DebugHook debug_hook_;
  net::Mac mac_{};
  char fw_[33] = {};
  BuildFlags flags_;
  ConfigBuilder builder_;

  // Bridge task only.
  Connection conn_;
  bool conn_known_ = false;
  esp_mqtt_client_handle_t client_ = nullptr;
  bool sta_up_ = false;
  bool link_ = false;

  std::atomic<uint32_t> gen_{0};
  // Written by the esp-mqtt task on every CONNECTED/DISCONNECTED: generation
  // << 1 | up. The Link item only wakes the bridge task; this is the truth.
  std::atomic<uint64_t> link_word_{0};
  // Callbacks that must not log count here; the bridge task reports.
  std::atomic<uint32_t> queue_drops_{0};

  // esp-mqtt task builds a message, the bridge task consumes it.
  RxAssembler rx_[kRxSlots];
  std::atomic<bool> rx_busy_[kRxSlots] = {};
  int rx_cur_ = -1;
  std::atomic<uint32_t> rx_dropped_{0};

  // Bridge task only.
  bool transport_muted_ = false;
  esp_log_level_t transport_levels_[std::size(kTransportTags)] = {};

  // Any task writes lines, the bridge task reads them.
  std::mutex log_mu_;
  char log_lines_[kLogSlots][kLogLineMax];
  uint8_t log_len_[kLogSlots] = {};
  size_t log_head_ = 0;
  size_t log_count_ = 0;
  std::atomic<bool> log_signalled_{false};
};

MqttGlue* g_glue = nullptr;

// ---- esp-mqtt callback -----------------------------------------------------

void mqtt_event_cb(void* arg, esp_event_base_t, int32_t id, void* data) {
  if (g_glue == nullptr) return;
  g_glue->on_mqtt_event(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(arg)),
                        id, static_cast<esp_mqtt_event_handle_t>(data));
}

// ---- bus handlers (app loop): record and return ----------------------------

void on_hvac_bus(void* ctx, int32_t id, const void* data, size_t) {
  auto* g = static_cast<MqttGlue*>(ctx);
  if (data == nullptr) return;
  switch (static_cast<HvacEvent>(id)) {
    case HvacEvent::Link: {
      Item it = make_item(K::HvacLink, bus::payload_as<HvacLink>(data));
      g->enqueue(it, 0);
      break;
    }
    case HvacEvent::Settings:
      g->enqueue(make_item(K::HvacSettings,
                           bus::payload_as<HvacSettingsEvt>(data).settings),
                 0);
      break;
    case HvacEvent::Status:
      g->enqueue(make_item(K::HvacStatus,
                           bus::payload_as<HvacStatusEvt>(data).status),
                 0);
      break;
    case HvacEvent::CmdResult:
      g->enqueue(make_item(K::HvacResult, bus::payload_as<HvacCmdResult>(data)),
                 0);
      break;
    case HvacEvent::Packet:
      // Only while the stream is on: the unit can emit hundreds per second.
      if (g_debug_packets.load()) {
        g->enqueue(make_item(K::Packet, bus::payload_as<HvacPacket>(data)), 0);
      }
      break;
  }
}

void on_sensor_bus(void* ctx, int32_t id, const void* data, size_t) {
  auto* g = static_cast<MqttGlue*>(ctx);
  if (data == nullptr) return;
  if (id == static_cast<int32_t>(SensorEvent::Present)) {
    g->enqueue(make_item(K::SensorPresent, bus::payload_as<SensorPresent>(data)),
               0);
  } else if (id == static_cast<int32_t>(SensorEvent::Reading)) {
    g->enqueue(make_item(K::SensorReading,
                         bus::payload_as<SensorReading>(data).reading),
               0);
  }
}

void on_net_bus(void* ctx, int32_t id, const void* data, size_t) {
  auto* g = static_cast<MqttGlue*>(ctx);
  switch (static_cast<NetEvent>(id)) {
    case NetEvent::StaUp:
      if (data != nullptr) {
        g->enqueue(make_item(K::NetUp, bus::payload_as<StaUp>(data)), 0);
      }
      break;
    case NetEvent::StaDown: {
      Item it = {};
      it.kind = K::NetDown;
      g->enqueue(it, 0);
      break;
    }
    case NetEvent::Rssi:
      if (data != nullptr) {
        g->enqueue(make_item(K::Rssi, bus::payload_as<NetRssi>(data)), 0);
      }
      break;
    case NetEvent::ApUp:
    case NetEvent::ApDown:
      break;
  }
}

void on_sys_bus(void* ctx, int32_t id, const void* data, size_t) {
  auto* g = static_cast<MqttGlue*>(ctx);
  if (id == static_cast<int32_t>(SysEvent::FactoryResetFailed)) {
    Item it = {};  // no payload: the announced restart will not come
    it.kind = K::RebootCancelled;
    g->enqueue(it, 0);
    return;
  }
  if (data == nullptr) return;
  if (id == static_cast<int32_t>(SysEvent::TimeSynced)) {
    const TimeMsg t{bus::payload_as<TimeSynced>(data).epoch_s,
                    static_cast<uint64_t>(esp_timer_get_time())};
    g->enqueue(make_item(K::TimeSynced, t), 0);
  } else if (id == static_cast<int32_t>(SysEvent::ConfigChanged)) {
    const ConfigGroup grp = bus::payload_as<ConfigChanged>(data).group;
    if (grp != ConfigGroup::Auth) {  // net (hostname), mqtt, unit, env
      Item it = {};
      it.kind = K::Config;
      g->enqueue(it, 0);
    }
  } else if (id == static_cast<int32_t>(SysEvent::Rebooting)) {
    Item it = {};
    it.kind = K::Rebooting;
    g->enqueue(it, 0);
  }
}

// ---- MqttGlue --------------------------------------------------------------

void MqttGlue::enqueue(const Item& it, uint32_t wait_ms) {
  if (xQueueSend(queue_, &it, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
    queue_drops_.fetch_add(1);
  }
}

bool MqttGlue::start(const Deps& deps) {
  if (deps.settings == nullptr) {
    ESP_LOGE(kTag, "no settings");
    return false;
  }
  settings_ = deps.settings;
  guard_ = deps.guard;
  debug_hook_ = deps.debug;
  if (!bus::init()) return false;

  uint8_t raw[6] = {};
  if (esp_read_mac(raw, ESP_MAC_WIFI_STA) != ESP_OK) {
    ESP_LOGE(kTag, "cannot read the MAC");
    return false;
  }
  std::copy(raw, raw + 6, mac_.begin());

  const esp_app_desc_t* app = esp_app_get_description();
  std::strncpy(fw_, app->version, sizeof fw_ - 1);
  flags_.fw_version = fw_;
#if defined(E4M_SENSOR_BME688)
  flags_.sensor_kind = SensorKind::Bme688;
#elif defined(E4M_SENSOR_ENV4)
  flags_.sensor_kind = SensorKind::Env4;
#endif
#ifdef E4M_BSEC2
  flags_.bsec2 = true;
#endif

  queue_ = xQueueCreate(kQueueDepth, sizeof(Item));
  if (queue_ == nullptr) return false;

  if (!bus::subscribe(bus::Base::Hvac, &on_hvac_bus, this) ||
      !bus::subscribe(bus::Base::Sensor, &on_sensor_bus, this) ||
      !bus::subscribe(bus::Base::Net, &on_net_bus, this) ||
      !bus::subscribe(bus::Base::Sys, &on_sys_bus, this)) {
    ESP_LOGE(kTag, "bus subscribe failed");
    return false;
  }
  if (xTaskCreate(&MqttGlue::task_entry, "mqtt_br", rtos::kStackMqttBridge,
                  this, rtos::kPrioMqttBridge, nullptr) != pdPASS) {
    ESP_LOGE(kTag, "bridge task not created");
    return false;
  }
  return true;
}

// ---- transport -------------------------------------------------------------

bool MqttGlue::publish(std::string_view topic, std::string_view payload,
                       uint8_t qos, bool retain) {
  if (client_ == nullptr || !link_) return false;
  if (esp_mqtt_client_get_outbox_size(client_) > kOutboxSoftLimit) return false;
  char t[kMaxTopic + 1];
  if (!to_cstr(topic, t)) return false;
  // len 0 would mean "strlen(data)": an empty payload passes "" instead.
  const char* data = payload.empty() ? "" : payload.data();
  const int id = esp_mqtt_client_enqueue(client_, t, data,
                                         static_cast<int>(payload.size()),
                                         qos, retain, true);
  return id >= 0;
}

bool MqttGlue::subscribe(std::string_view topic, uint8_t qos) {
  if (client_ == nullptr || !link_) return false;
  char t[kMaxTopic + 1];
  if (!to_cstr(topic, t)) return false;
  return esp_mqtt_client_subscribe_single(client_, t, qos) >= 0;
}

// ---- command sink ----------------------------------------------------------

void MqttGlue::submit_hvac(const HvacSetCmd& cmd) {
  if (!bus::post(CmdEvent::HvacSet, cmd, kPostWaitMs)) {
    ESP_LOGW(kTag, "hvac set not delivered (bus full)");
  }
}

void MqttGlue::submit_remote_temp(const RemoteTempCmd& cmd) {
  if (!bus::post(CmdEvent::RemoteTemp, cmd, kPostWaitMs)) {
    ESP_LOGW(kTag, "remote temp not delivered (bus full)");
  }
}

void MqttGlue::submit_outdoor_temp(const OutdoorTempCmd& cmd) {
  if (!bus::post(CmdEvent::OutdoorTemp, cmd, kPostWaitMs)) {
    ESP_LOGW(kTag, "outdoor temperature not delivered (bus full)");
  }
}

void MqttGlue::request_reboot() {
  if (!bus::post(SysEvent::RebootReq, RebootReq{RebootReason::Mqtt},
                 kPostWaitMs)) {
    ESP_LOGW(kTag, "reboot request not delivered (bus full)");
  }
}

void MqttGlue::set_debug(std::optional<bool> mqtt_log,
                         std::optional<bool> packets) {
  if (mqtt_log) g_debug_log.store(*mqtt_log);
  if (packets) g_debug_packets.store(*packets);
  if (debug_hook_.apply != nullptr) {
    debug_hook_.apply(debug_hook_.ctx, mqtt_log, packets);
  }
}

SysInfo MqttGlue::read() const {
  SysInfo si;
  si.heap_free = esp_get_free_heap_size();
  si.reset = reset_token();
  return si;
}

// ---- esp-mqtt events (esp-mqtt task) ---------------------------------------

void MqttGlue::on_mqtt_event(uint32_t gen, int32_t id,
                             esp_mqtt_event_handle_t ev) {
  if (gen != gen_.load()) return;  // a client we already replaced
  switch (id) {
    case MQTT_EVENT_CONNECTED:
    case MQTT_EVENT_DISCONNECTED: {
      const bool up = id == MQTT_EVENT_CONNECTED;
      link_word_.store((static_cast<uint64_t>(gen) << 1) | (up ? 1u : 0u));
      Item it = {};  // a wake-up: losing it is repaired by poll_link()
      it.kind = K::Link;
      it.flag = up ? 1 : 0;
      it.arg = gen;
      enqueue(it, 0);
      break;
    }
    case MQTT_EVENT_DATA:
      on_data(gen, ev);
      break;
    case MQTT_EVENT_ERROR:
      if (ev->error_handle != nullptr) {
        ESP_LOGW(kTag, "mqtt error type %d, refused %d, errno %d",
                 static_cast<int>(ev->error_handle->error_type),
                 static_cast<int>(ev->error_handle->connect_return_code),
                 ev->error_handle->esp_transport_sock_errno);
      }
      break;
    default:
      break;
  }
}

void MqttGlue::on_data(uint32_t gen, const esp_mqtt_event_t* ev) {
  if (ev->data_len < 0 || ev->total_data_len < 0 ||
      ev->current_data_offset < 0) {
    rx_cur_ = -1;
    return;
  }
  const size_t off = static_cast<size_t>(ev->current_data_offset);
  if (off == 0) {
    rx_cur_ = -1;
    for (size_t i = 0; i < kRxSlots; ++i) {
      if (!rx_busy_[i].load()) {
        rx_cur_ = static_cast<int>(i);
        break;
      }
    }
    if (rx_cur_ < 0) {
      rx_dropped_.fetch_add(1);  // reported by report_drops()
      return;
    }
  }
  if (rx_cur_ < 0) return;  // the rest of a message we dropped

  const std::string_view topic(
      ev->topic != nullptr ? ev->topic : "",
      ev->topic != nullptr && ev->topic_len > 0 ? ev->topic_len : 0);
  const std::string_view data(ev->data != nullptr ? ev->data : "",
                              ev->data != nullptr ? ev->data_len : 0);
  RxAssembler& a = rx_[rx_cur_];
  const auto r =
      a.feed(off == 0 ? topic : std::string_view(), data, off,
             static_cast<size_t>(ev->total_data_len), ev->retain);
  if (r == RxAssembler::Result::Pending) return;
  const int slot = rx_cur_;
  rx_cur_ = -1;
  if (r == RxAssembler::Result::Dropped) return;

  rx_busy_[slot].store(true);
  Item it = {};
  it.kind = K::Rx;
  it.arg = static_cast<uint32_t>(slot);
  if (xQueueSend(queue_, &it, pdMS_TO_TICKS(kPostWaitMs)) != pdTRUE) {
    a.clear();
    rx_busy_[slot].store(false);
    rx_dropped_.fetch_add(1);
  }
  (void)gen;
}

// ---- debug log lines -------------------------------------------------------

void MqttGlue::push_log(std::string_view line) {
  {
    std::lock_guard<std::mutex> g(log_mu_);
    if (log_count_ == kLogSlots) {  // drop the oldest
      log_head_ = (log_head_ + 1) % kLogSlots;
      --log_count_;
    }
    const size_t slot = (log_head_ + log_count_) % kLogSlots;
    const size_t n = std::min(line.size(), kLogLineMax);
    std::memcpy(log_lines_[slot], line.data(), n);
    log_len_[slot] = static_cast<uint8_t>(n);
    ++log_count_;
  }
  if (!log_signalled_.exchange(true)) {
    Item it = {};
    it.kind = K::LogReady;
    if (xQueueSend(queue_, &it, 0) != pdTRUE) log_signalled_.store(false);
  }
}

void MqttGlue::drain_log() {
  log_signalled_.store(false);
  for (;;) {
    char line[kLogLineMax];
    size_t n = 0;
    {
      std::lock_guard<std::mutex> g(log_mu_);
      if (log_count_ == 0) return;
      n = log_len_[log_head_];
      std::memcpy(line, log_lines_[log_head_], n);
      log_head_ = (log_head_ + 1) % kLogSlots;
      --log_count_;
    }
    bridge_.on_debug_log(std::string_view(line, n));
  }
}

// ---- bridge task -----------------------------------------------------------

void MqttGlue::handle(const Item& it) {
  switch (it.kind) {
    case K::Link:
      if (it.arg == gen_.load()) set_link(it.flag != 0);
      break;
    case K::Rx: {
      RxAssembler& a = rx_[it.arg % kRxSlots];
      bridge_.on_message(a.topic(), a.payload(), a.retained());
      a.clear();
      rx_busy_[it.arg % kRxSlots].store(false);
      break;
    }
    case K::HvacLink:
      bridge_.on_hvac_link(item_as<HvacLink>(it).connected);
      break;
    case K::HvacSettings:
      bridge_.on_hvac_settings(item_as<HvacSettings>(it));
      break;
    case K::HvacStatus:
      bridge_.on_hvac_status(item_as<HvacStatus>(it));
      break;
    case K::HvacResult:
      bridge_.on_hvac_result(item_as<HvacCmdResult>(it));
      break;
    case K::Packet:
      bridge_.on_hvac_packet(item_as<HvacPacket>(it));
      break;
    case K::SensorPresent:
      bridge_.on_sensor_present(item_as<SensorPresent>(it));
      break;
    case K::SensorReading:
      bridge_.on_sensor_reading(item_as<EnvReading>(it));
      break;
    case K::NetUp: {
      const StaUp up = item_as<StaUp>(it);
      sta_up_ = true;
      bridge_.on_net_up(up.ip4, up.rssi);
      break;
    }
    case K::NetDown:
      sta_up_ = false;
      bridge_.on_net_down();
      break;
    case K::Rssi:
      bridge_.on_rssi(item_as<NetRssi>(it).rssi);
      break;
    case K::TimeSynced: {
      const TimeMsg t = item_as<TimeMsg>(it);
      bridge_.on_time_synced(t.epoch_s, t.at_us);
      break;
    }
    case K::Config:
      reload_config();
      break;
    case K::DebugFlags:
      bridge_.set_debug_flags((it.flag & 1) != 0, (it.flag & 2) != 0);
      break;
    case K::LogReady:
      drain_log();
      break;
    case K::Rebooting:
      // The restart fires at least 500 ms from now: the client flushes the
      // retained `offline` in that time. Publishing happens in tick().
      bridge_.on_rebooting();
      ESP_LOGI(kTag,
               "reboot announced: publishing offline, transport errors muted");
      mute_transport_logs(true);
      break;
    case K::RebootCancelled:
      bridge_.on_reboot_cancelled();
      mute_transport_logs(false);
      ESP_LOGW(kTag, "the restart did not happen: back online");
      break;
  }
}

void MqttGlue::reload_config() {
  Connection fresh;
  if (guard_.lock) guard_.lock(guard_.ctx);
  const MqttConfig& cfg = builder_.build(*settings_, mac_, flags_);
  fresh = ConfigBuilder::connection(*settings_, mac_);
  // configure() copies what it needs, so the guard can go first; the
  // views stay valid because builder_ is only touched by this task.
  if (guard_.unlock) guard_.unlock(guard_.ctx);
  const ConfigStatus st = bridge_.configure(cfg);
  if (st != ConfigStatus::Ok) {
    ESP_LOGW(kTag, "bridge config: status %d", static_cast<int>(st));
  }
  if (conn_known_ && fresh != conn_ && client_ != nullptr) {
    ESP_LOGI(kTag, "broker settings changed, restarting the client");
    destroy_client();
  }
  conn_.wipe();
  conn_ = fresh;
  conn_known_ = true;
  fresh.wipe();
}

void MqttGlue::set_link(bool up) {
  if (up == link_) return;
  link_ = up;
  bridge_.on_link(up);
  ESP_LOGI(kTag, "broker %s", up ? "connected" : "disconnected");
  if (!bus::post(MqttEvent::Link, MqttLink{up}, bus::kCriticalWaitMs)) {
    ESP_LOGW(kTag, "mqtt link event dropped");
  }
}

bool MqttGlue::create_client() {
  const Lwt lwt = bridge_.lwt();
  if (!bridge_.valid() || lwt.topic.empty()) return false;

  char host[settings::kHostMax + 1], user[settings::kCredentialMax + 1],
      pass[settings::kCredentialMax + 1], id[settings::kHostnameMax + 1],
      topic[kMaxTopic + 1];
  if (!to_cstr(conn_.host.view(), host) || !to_cstr(conn_.user.view(), user) ||
      !to_cstr(conn_.password.view(), pass) ||
      !to_cstr(conn_.client_id.view(), id) || !to_cstr(lwt.topic, topic)) {
    ESP_LOGE(kTag, "connection parameters do not fit");
    return false;
  }

  esp_mqtt_client_config_t cfg = {};
  cfg.broker.address.hostname = host;
  cfg.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
  cfg.broker.address.port = conn_.port;
  cfg.credentials.client_id = id;
  if (user[0] != '\0') cfg.credentials.username = user;
  if (pass[0] != '\0') cfg.credentials.authentication.password = pass;
  cfg.session.last_will.topic = topic;
  cfg.session.last_will.msg = lwt.payload.data();
  cfg.session.last_will.msg_len = static_cast<int>(lwt.payload.size());
  cfg.session.last_will.qos = lwt.qos;
  cfg.session.last_will.retain = lwt.retain ? 1 : 0;
  cfg.session.keepalive = kKeepAliveS;
  cfg.session.protocol_ver = MQTT_PROTOCOL_V_3_1_1;
  cfg.network.reconnect_timeout_ms = kReconnectMs;
  cfg.network.timeout_ms = kNetworkTimeoutMs;
  cfg.task.stack_size = kClientTaskStack;
  cfg.buffer.size = kClientBuffer;
  cfg.outbox.limit = kOutboxLimit;

  // New generation first: events of an older client become stale.
  const uint32_t gen = gen_.fetch_add(1) + 1;
  client_ = esp_mqtt_client_init(&cfg);
  wipe(pass, sizeof pass);  // esp-mqtt keeps its own copy
  wipe(user, sizeof user);
  if (client_ == nullptr) {
    ESP_LOGE(kTag, "esp_mqtt_client_init failed");
    return false;
  }
  const esp_err_t reg = esp_mqtt_client_register_event(
      client_, static_cast<esp_mqtt_event_id_t>(ESP_EVENT_ANY_ID),
      &mqtt_event_cb, reinterpret_cast<void*>(static_cast<uintptr_t>(gen)));
  if (reg != ESP_OK || esp_mqtt_client_start(client_) != ESP_OK) {
    ESP_LOGE(kTag, "esp-mqtt client not started");
    esp_mqtt_client_destroy(client_);
    client_ = nullptr;
    return false;
  }
  ESP_LOGI(kTag, "client started (generation %u)",
           static_cast<unsigned>(gen));
  return true;
}

void MqttGlue::destroy_client() {
  if (client_ == nullptr) return;
  gen_.fetch_add(1);  // late events of this client are ignored
  esp_mqtt_client_stop(client_);
  esp_mqtt_client_destroy(client_);
  client_ = nullptr;
  set_link(false);
  rx_cur_ = -1;
}

void MqttGlue::manage_client() {
  const bool want = sta_up_ && conn_known_ && conn_.wanted() && bridge_.valid();
  if (client_ != nullptr && (!want || bridge_.reconnect_required())) {
    destroy_client();
  }
  if (client_ == nullptr && want) create_client();
}

TickType_t MqttGlue::wait_ticks(uint64_t due, uint64_t now) const {
  if (due == UINT64_MAX) return portMAX_DELAY;
  if (due <= now) return 1;  // yield between publishes, one per turn
  const uint64_t ms = std::min<uint64_t>((due - now + 999) / 1000, 3600000);
  return pdMS_TO_TICKS(ms) > 0 ? pdMS_TO_TICKS(ms) : 1;
}

// Late start, or a lost NET_* event: the netif is the truth about STA.
void MqttGlue::resync_net_state() {
  esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip = {};
  const bool up = sta != nullptr &&
                  esp_netif_get_ip_info(sta, &ip) == ESP_OK && ip.ip.addr != 0;
  if (up && !sta_up_) {
    wifi_ap_record_t ap = {};
    const int8_t rssi =
        esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : int8_t{0};
    sta_up_ = true;
    bridge_.on_net_up(ip.ip.addr, rssi);
  } else if (!up && sta_up_) {
    sta_up_ = false;
    bridge_.on_net_down();
  }
}

// The esp-mqtt task keeps the truth; a dropped Link item must not leave the
// bridge believing the old state.
void MqttGlue::poll_link() {
  const uint64_t w = link_word_.load();
  if (static_cast<uint32_t>(w >> 1) == gen_.load()) set_link((w & 1u) != 0);
}

void MqttGlue::report_drops() {
  const uint32_t q = queue_drops_.exchange(0);
  const uint32_t rx = rx_dropped_.exchange(0);
  if (q != 0 || rx != 0) {
    ESP_LOGW(kTag, "dropped: %u queued items, %u inbound messages",
             static_cast<unsigned>(q), static_cast<unsigned>(rx));
  }
  // Rate limited by the bridge; the payload itself is never logged.
  const uint32_t big = bridge_.take_oversize_notice(
      static_cast<uint64_t>(esp_timer_get_time()));
  if (big != 0) {
    ESP_LOGW(kTag, "dropped %u command payloads over %u bytes",
             static_cast<unsigned>(big),
             static_cast<unsigned>(kMaxCommandBytes));
  }
}

void MqttGlue::mute_transport_logs(bool mute) {
  if (mute == transport_muted_) return;
  transport_muted_ = mute;
  for (size_t i = 0; i < std::size(kTransportTags); ++i) {
    if (mute) {
      transport_levels_[i] = esp_log_level_get(kTransportTags[i]);
      esp_log_level_set(kTransportTags[i], ESP_LOG_NONE);
    } else {
      esp_log_level_set(kTransportTags[i], transport_levels_[i]);
    }
  }
}

void MqttGlue::run() {
  reload_config();
  resync_net_state();
  uint64_t resync_due = 0;
  uint64_t link_due = 0;
  bool stack_warned = false;
  for (;;) {
    const uint64_t now = static_cast<uint64_t>(esp_timer_get_time());
    resync_due = resync_due == 0 ? now + kNetResyncUs : resync_due;
    link_due = link_due == 0 ? now + kLinkPollUs : link_due;
    const uint64_t due =
        std::min({bridge_.next_due_us(), resync_due, link_due});
    Item it;
    if (xQueueReceive(queue_, &it, wait_ticks(due, now)) == pdTRUE) {
      handle(it);
      while (xQueueReceive(queue_, &it, 0) == pdTRUE) handle(it);
    }
    if (static_cast<uint64_t>(esp_timer_get_time()) >= resync_due) {
      resync_due = static_cast<uint64_t>(esp_timer_get_time()) + kNetResyncUs;
      resync_net_state();
    }
    if (static_cast<uint64_t>(esp_timer_get_time()) >= link_due) {
      link_due = static_cast<uint64_t>(esp_timer_get_time()) + kLinkPollUs;
      poll_link();
    }
    report_drops();
    manage_client();
    bridge_.tick(static_cast<uint64_t>(esp_timer_get_time()));
    if (!stack_warned && uxTaskGetStackHighWaterMark(nullptr) < 768) {
      stack_warned = true;
      ESP_LOGW(kTag, "bridge stack low: %u bytes never used",
               static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
    }
  }
}

}  // namespace

bool start(const Deps& deps) {
  if (g_glue != nullptr) return true;
  static MqttGlue glue;
  g_glue = &glue;
  if (!glue.start(deps)) {
    g_glue = nullptr;
    return false;
  }
  return true;
}

void set_debug_flags(bool mqtt_log, bool packets) {
  g_debug_log.store(mqtt_log);
  g_debug_packets.store(packets);
  if (g_glue == nullptr) return;
  Item it = {};
  it.kind = K::DebugFlags;
  it.flag = static_cast<uint8_t>((mqtt_log ? 1 : 0) | (packets ? 2 : 0));
  g_glue->enqueue(it, 5);
}

bool debug_log_enabled() { return g_debug_log.load(); }

void debug_log_line(std::string_view line) {
  if (g_glue == nullptr || !g_debug_log.load()) return;
  g_glue->push_log(line);
}

}  // namespace e4m::mqtt_bridge
