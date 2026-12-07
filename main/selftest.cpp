#include <cinttypes>

#include "e4m/bus.hpp"
#include "e4m/settings/settings.hpp"
#include "e4m/settings/start.hpp"
#include "esp_log.h"
#include "nvs.h"

// Bring-up self-test (env atoms3-env4-selftest only): settings persistence,
// the esp_restart path and the factory reset (including the BSEC namespace),
// across three boots and without any network. The phase lives in a namespace
// the factory reset does not touch.
namespace e4m::selftest {
namespace {

const char* const kTag = "selftest";
const char* const kPhaseNs = "e4m_test2";
// Namespaces a factory reset must empty besides "e4m".
const char* const kNamespaces[] = {"e4m_bsec", "nvs.net80211"};
constexpr int16_t kMarkerAltitudeM = 123;

uint8_t read_phase() {
  nvs_handle_t h;
  uint8_t phase = 0;
  if (nvs_open(kPhaseNs, NVS_READONLY, &h) == ESP_OK) {
    nvs_get_u8(h, "phase", &phase);
    nvs_close(h);
  }
  return phase;
}

void write_phase(uint8_t phase) {
  nvs_handle_t h;
  if (nvs_open(kPhaseNs, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "phase", phase);
  nvs_commit(h);
  nvs_close(h);
}

bool marker_present(const char* ns) {
  nvs_handle_t h;
  uint8_t v = 0;
  if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return false;
  const bool found = nvs_get_u8(h, "marker", &v) == ESP_OK;
  nvs_close(h);
  return found;
}

void write_marker(const char* ns) {
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_set_u8(h, "marker", 1);
  nvs_commit(h);
  nvs_close(h);
}

int markers_present() {
  int n = 0;
  for (const char* ns : kNamespaces) n += marker_present(ns) ? 1 : 0;
  return n;
}

int16_t altitude() {
  settings::Settings* s = settings::instance();
  settings::Guard guard;
  return s->env().altitude_m;
}

}  // namespace

void run() {
  const uint8_t phase = read_phase();
  ESP_LOGI(kTag, "phase %u", static_cast<unsigned>(phase));
  settings::Settings* s = settings::instance();
  if (phase == 0) {
    settings::EnvPatch patch;
    patch.altitude_m = kMarkerAltitudeM;
    {
      settings::Guard guard;
      const settings::Result r = s->update(patch);
      ESP_LOGI(kTag, "1/3 settings write: %s",
               r.status == settings::Status::Ok ? "ok" : "FAILED");
    }
    for (const char* ns : kNamespaces) write_marker(ns);
    ESP_LOGI(kTag, "1/3 markers written (altitude %d, namespaces %d/2); reboot",
             altitude(), markers_present());
    write_phase(1);
    bus::post(SysEvent::RebootReq, RebootReq{RebootReason::User}, 100);
  } else if (phase == 1) {
    const bool kept = altitude() == kMarkerAltitudeM && markers_present() == 2;
    ESP_LOGI(kTag, "2/3 after the soft reset: altitude %d, markers %d/2: %s",
             altitude(), markers_present(), kept ? "PASS" : "FAIL");
    write_phase(2);
    bus::post(SysEvent::FactoryResetReq, 100);
  } else if (phase == 2) {
    const bool gone = altitude() == 0 && markers_present() == 0;
    ESP_LOGI(kTag, "3/3 after the factory reset: altitude %d, markers %d/2: %s",
             altitude(), markers_present(), gone ? "PASS" : "FAIL");
    write_phase(3);
  }
}

}  // namespace e4m::selftest
