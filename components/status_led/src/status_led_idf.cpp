#include "e4m/status_led/start.hpp"

#include "e4m/board.hpp"
#include "e4m/bus.hpp"
#include "e4m/status_led/derive.hpp"
#include "e4m/status_led/render.hpp"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "led_strip.h"
#include "led_strip_rmt.h"

// States derived from bus events (rules: core/derive.cpp); the bits from
// set_states() are OR-ed in:
//   OtaInProgress   SysEvent::OtaStateChanged with Receiving or Verifying
//   ResetArmed      UiEvent::BtnReset or SysEvent::FactoryResetReq (sticky)
//   SetupMode       SysEvent::SetupMode.active
//   WifiConnecting  Wi-Fi expected, no StaUp since the last StaDown (or
//                   boot) and the last StaDown was not an auth failure
//   Error           last NetEvent::StaDown was NetDownReason::AuthFail, or
//                   SysEvent::FactoryResetFailed (latched, hides AllUp)
//   HvacLinkDown    Wi-Fi up (or not expected) and no HvacEvent::Link yet
//                   or the last one was disconnected
//   AllUp           STA up, HVAC linked, and MQTT linked when expected
namespace e4m::status_led {
namespace {

const char* const kTag = "status_led";

constexpr uint32_t kRmtResolutionHz = 10 * 1000 * 1000;
constexpr int64_t kMinWaitUs = 1000;

// g_mutex covers g_in, g_enabled, the strip, g_led and the timer arming, so
// a change can never be overwritten by a render that started before it.
Inputs g_in;
bool g_enabled = true;
StaticSemaphore_t g_mutex_storage;
SemaphoreHandle_t g_mutex = nullptr;
esp_timer_handle_t g_timer = nullptr;
led_strip_handle_t g_strip = nullptr;
Led g_led;
Frame g_shown;
bool g_started = false;

void show(Frame frame) {
  esp_err_t err = ESP_OK;
  if (frame.r == 0 && frame.g == 0 && frame.b == 0) {
    err = led_strip_clear(g_strip);
  } else {
    err = led_strip_set_pixel(g_strip, 0, frame.r, frame.g, frame.b);
    if (err == ESP_OK) err = led_strip_refresh(g_strip);
  }
  if (err != ESP_OK) {
    ESP_LOGW(kTag, "pixel update failed: %s", esp_err_to_name(err));
  }
}

void render_now(void*) {
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  const int64_t now = esp_timer_get_time();
  const Rendered r = g_led.update(derive_states(g_in), g_enabled,
                                  static_cast<uint64_t>(now));
  if (!(r.frame == g_shown)) {
    show(r.frame);
    g_shown = r.frame;
  }
  if (r.next_change_us) {
    const int64_t wait = static_cast<int64_t>(*r.next_change_us) - now;
    esp_timer_start_once(
        g_timer, static_cast<uint64_t>(wait > kMinWaitUs ? wait : kMinWaitUs));
  }
  xSemaphoreGive(g_mutex);
}

// Handlers only record; the pixel is written on the esp_timer task.
void rearm_locked() {
  esp_timer_stop(g_timer);  // INVALID_STATE when idle is fine
  esp_timer_start_once(g_timer, 0);
}

template <class F>
void update_inputs(F&& change) {
  if (g_timer == nullptr) return;
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  change(g_in);
  rearm_locked();
  xSemaphoreGive(g_mutex);
}

void on_sys(void*, int32_t id, const void* data, size_t) {
  switch (static_cast<SysEvent>(id)) {
    case SysEvent::OtaStateChanged:
      if (data == nullptr) return;
      update_inputs([state = bus::payload_as<OtaStateChanged>(data).state](
                        Inputs& in) {
        in.ota = state == OtaState::Receiving || state == OtaState::Verifying;
      });
      break;
    case SysEvent::SetupMode:
      if (data == nullptr) return;
      update_inputs([active = bus::payload_as<SetupMode>(data).active](
                        Inputs& in) { in.setup = active; });
      break;
    case SysEvent::FactoryResetReq:
      update_inputs([](Inputs& in) { in.reset_armed = true; });
      break;
    case SysEvent::FactoryResetFailed:
      update_inputs([](Inputs& in) {
        in.reset_armed = false;
        in.fault = true;
      });
      break;
    default:
      break;
  }
}

void on_net(void*, int32_t id, const void* data, size_t) {
  switch (static_cast<NetEvent>(id)) {
    case NetEvent::StaUp:
      update_inputs([](Inputs& in) {
        in.sta_up = true;
        in.auth_failed = false;
      });
      break;
    case NetEvent::StaDown:
      if (data == nullptr) return;
      update_inputs([reason = bus::payload_as<StaDown>(data).reason](
                        Inputs& in) {
        in.sta_up = false;
        in.auth_failed = reason == NetDownReason::AuthFail;
      });
      break;
    default:
      break;
  }
}

void on_hvac(void*, int32_t id, const void* data, size_t) {
  if (static_cast<HvacEvent>(id) != HvacEvent::Link || data == nullptr) return;
  update_inputs([up = bus::payload_as<HvacLink>(data).connected](Inputs& in) {
    in.hvac_up = up;
  });
}

void on_mqtt(void*, int32_t id, const void* data, size_t) {
  if (static_cast<MqttEvent>(id) != MqttEvent::Link || data == nullptr) return;
  update_inputs([up = bus::payload_as<MqttLink>(data).connected](Inputs& in) {
    in.mqtt_up = up;
  });
}

void on_ui(void*, int32_t id, const void*, size_t) {
  if (static_cast<UiEvent>(id) != UiEvent::BtnReset) return;
  update_inputs([](Inputs& in) { in.reset_armed = true; });
}

bool open_strip() {
  led_strip_config_t strip = {};
  strip.strip_gpio_num = board::kLedPin;
  strip.max_leds = 1;
  strip.led_model = LED_MODEL_WS2812;
  strip.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;

  led_strip_rmt_config_t rmt = {};
  rmt.clk_src = RMT_CLK_SRC_DEFAULT;
  rmt.resolution_hz = kRmtResolutionHz;

  const esp_err_t err = led_strip_new_rmt_device(&strip, &rmt, &g_strip);
  if (err != ESP_OK) {
    ESP_LOGE(kTag, "led_strip init failed: %s", esp_err_to_name(err));
    return false;
  }
  return true;
}

}  // namespace

bool start(const Deps& deps) {
  if (g_started) return true;

  g_mutex = xSemaphoreCreateMutexStatic(&g_mutex_storage);
  g_enabled = deps.led_enabled;
  g_in.wifi_expected = deps.wifi_expected;
  g_in.mqtt_expected = deps.mqtt_expected;

  esp_timer_create_args_t args = {};
  args.callback = &render_now;
  args.name = "status_led";
  args.skip_unhandled_events = true;
  if (!open_strip() || esp_timer_create(&args, &g_timer) != ESP_OK ||
      !bus::init() || !bus::subscribe(bus::Base::Sys, &on_sys, nullptr) ||
      !bus::subscribe(bus::Base::Net, &on_net, nullptr) ||
      !bus::subscribe(bus::Base::Hvac, &on_hvac, nullptr) ||
      !bus::subscribe(bus::Base::Mqtt, &on_mqtt, nullptr) ||
      !bus::subscribe(bus::Base::Ui, &on_ui, nullptr)) {
    ESP_LOGE(kTag, "start failed");
    return false;
  }
  g_started = true;
  update_inputs([](Inputs&) {});
  return true;
}

void set_enabled(bool enabled) {
  if (g_timer == nullptr) return;
  xSemaphoreTake(g_mutex, portMAX_DELAY);
  g_enabled = enabled;
  rearm_locked();
  xSemaphoreGive(g_mutex);
}

void set_expected(bool wifi, bool mqtt) {
  update_inputs([wifi, mqtt](Inputs& in) {
    in.wifi_expected = wifi;
    in.mqtt_expected = mqtt;
  });
}

void set_fault(bool on) {
  update_inputs([on](Inputs& in) { in.fault = on; });
}

void set_states(StateSet states) {
  update_inputs([states](Inputs& in) { in.external = states; });
}

}  // namespace e4m::status_led
