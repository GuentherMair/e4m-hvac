#include "e4m/sensors/bmp280.hpp"

#include <algorithm>
#include <climits>

namespace e4m::sensors {

namespace {

constexpr uint8_t kRegId = 0xD0;
constexpr uint8_t kRegCalib = 0x88;
constexpr uint8_t kRegCtrlMeas = 0xF4;
constexpr uint8_t kRegConfig = 0xF5;
constexpr uint8_t kRegData = 0xF7;

// ctrl_meas: osrs_t x2 (010), osrs_p x16 (101), mode sleep (00) / normal (11).
constexpr uint8_t kCtrlMeasSleep = 0x54;
constexpr uint8_t kCtrlMeasNormal = 0x57;
// config: t_sb 500 ms (100), filter x16 (100), no SPI 3-wire.
constexpr uint8_t kConfig = 0x90;

constexpr int32_t kAdcMax = 0xFFFFF;
constexpr int32_t kAdcSkipped = 0x80000;

int16_t s16(const uint8_t* b) {
  return static_cast<int16_t>(static_cast<uint16_t>(b[0] | b[1] << 8));
}
uint16_t u16(const uint8_t* b) {
  return static_cast<uint16_t>(b[0] | b[1] << 8);
}

}  // namespace

bool bmp280_parse_calib(const uint8_t* raw, Bmp280Calib& out) {
  const bool all_same =
      std::all_of(raw, raw + kBmp280CalibBytes,
                  [&](uint8_t b) { return b == raw[0]; });
  if (all_same && (raw[0] == 0x00 || raw[0] == 0xFF)) return false;
  Bmp280Calib c;
  c.t1 = u16(raw + 0);
  c.t2 = s16(raw + 2);
  c.t3 = s16(raw + 4);
  c.p1 = u16(raw + 6);
  c.p2 = s16(raw + 8);
  c.p3 = s16(raw + 10);
  c.p4 = s16(raw + 12);
  c.p5 = s16(raw + 14);
  c.p6 = s16(raw + 16);
  c.p7 = s16(raw + 18);
  c.p8 = s16(raw + 20);
  c.p9 = s16(raw + 22);
  if (c.t1 == 0 || c.p1 == 0) return false;
  out = c;
  return true;
}

// All arithmetic below uses int64 and multiplications instead of left shifts
// of negative values, so the 32-bit reference algorithm cannot overflow.
int32_t bmp280_comp_temp(const Bmp280Calib& c, int32_t adc_t,
                         int32_t& t_fine) {
  const int64_t adc = std::clamp<int64_t>(adc_t, 0, kAdcMax);
  const int64_t v1 = (((adc >> 3) - int64_t{c.t1} * 2) * c.t2) >> 11;
  const int64_t d = (adc >> 4) - c.t1;
  const int64_t v2 = (((d * d) >> 12) * c.t3) >> 14;
  const int64_t tf = v1 + v2;
  t_fine = static_cast<int32_t>(std::clamp<int64_t>(tf, INT32_MIN, INT32_MAX));
  return static_cast<int32_t>((int64_t{t_fine} * 5 + 128) >> 8);
}

bool bmp280_comp_press32(const Bmp280Calib& c, int32_t adc_p, int32_t t_fine,
                         uint32_t& pa) {
  if (adc_p < 0 || adc_p > kAdcMax) return false;
  int64_t v1 = (int64_t{t_fine} >> 1) - 64000;
  const int64_t sq = (v1 >> 2) * (v1 >> 2);
  int64_t v2 = (sq >> 11) * c.p6;
  v2 += v1 * c.p5 * 2;
  v2 = (v2 >> 2) + int64_t{c.p4} * 65536;
  v1 = (((c.p3 * (sq >> 13)) >> 3) + ((c.p2 * v1) >> 1)) >> 18;
  v1 = ((32768 + v1) * c.p1) >> 15;
  if (v1 <= 0) return false;
  int64_t p = ((1048576 - adc_p) - (v2 >> 12)) * 3125;
  if (p < 0) return false;
  p = p < 0x80000000LL ? (p * 2) / v1 : (p / v1) * 2;
  if (p > UINT32_MAX) return false;
  v1 = (c.p9 * (((p >> 3) * (p >> 3)) >> 13)) >> 12;
  v2 = ((p >> 2) * c.p8) >> 13;
  p += (v1 + v2 + c.p7) >> 4;
  if (p < 0 || p > UINT32_MAX) return false;
  pa = static_cast<uint32_t>(p);
  return true;
}

bool bmp280_comp_press64(const Bmp280Calib& c, int32_t adc_p, int32_t t_fine,
                         uint32_t& pa_q24_8) {
  if (adc_p < 0 || adc_p > kAdcMax) return false;
  // Extreme calibration data can push products past int64: flag, not UB.
  bool ok = true;
  const auto mul = [&ok](int64_t a, int64_t b) {
    int64_t r = 0;
    if (__builtin_mul_overflow(a, b, &r)) ok = false;
    return r;
  };
  const auto add = [&ok](int64_t a, int64_t b) {
    int64_t r = 0;
    if (__builtin_add_overflow(a, b, &r)) ok = false;
    return r;
  };

  const int64_t t = int64_t{t_fine} - 128000;
  const int64_t t2 = mul(t, t);
  int64_t v2 = mul(t2, c.p6);
  v2 = add(v2, mul(mul(t, c.p5), int64_t{1} << 17));
  v2 = add(v2, int64_t{c.p4} * (int64_t{1} << 35));
  int64_t v1 = add(mul(t2, c.p3) >> 8, mul(mul(t, c.p2), int64_t{1} << 12));
  v1 = mul(add(int64_t{1} << 47, v1), c.p1) >> 33;
  if (!ok || v1 <= 0) return false;

  const int64_t raw = 1048576 - adc_p;
  const int64_t num = mul(add(raw * (int64_t{1} << 31), -v2), 3125);
  if (!ok) return false;
  int64_t p = num / v1;
  const int64_t ph = p >> 13;
  v1 = mul(mul(c.p9, ph), ph) >> 25;
  v2 = mul(c.p8, p) >> 19;
  p = add(add(add(p, v1), v2) >> 8, int64_t{c.p7} * 16);
  if (!ok || p < 0 || p > UINT32_MAX) return false;
  pa_q24_8 = static_cast<uint32_t>(p);
  return true;
}

DrvStatus Bmp280::begin(uint64_t now_us) {
  configured_ = false;
  uint8_t reg = kRegId;
  uint8_t id = 0;
  DrvStatus st = to_drv(bus_.write_read(addr_, &reg, 1, &id, 1));
  if (st != DrvStatus::Ok) return st;
  // 0x56/0x57 are early samples; BME280 (0x60) and BME68x (0x61) differ.
  if (id < 0x56 || id > 0x58) return DrvStatus::BadId;

  reg = kRegCalib;
  uint8_t raw[kBmp280CalibBytes] = {};
  st = to_drv(bus_.write_read(addr_, &reg, 1, raw, sizeof raw));
  if (st != DrvStatus::Ok) return st;
  if (!bmp280_parse_calib(raw, calib_)) return DrvStatus::BadCalib;

  // config is only writable while sleeping: sleep, config, normal mode.
  const uint8_t seq[3][2] = {{kRegCtrlMeas, kCtrlMeasSleep},
                             {kRegConfig, kConfig},
                             {kRegCtrlMeas, kCtrlMeasNormal}};
  for (const auto& w : seq) {
    st = to_drv(bus_.write(addr_, w, 2));
    if (st != DrvStatus::Ok) return st;
  }
  configured_ = true;
  ready_at_us_ = now_us + kFirstSampleUs;
  return DrvStatus::Ok;
}

DrvStatus Bmp280::read(uint64_t now_us, Bmp280Sample& out) {
  if (!configured_) return DrvStatus::NotStarted;
  if (now_us < ready_at_us_) return DrvStatus::Pending;
  const uint8_t reg = kRegData;
  uint8_t b[6] = {};
  const DrvStatus st = to_drv(bus_.write_read(addr_, &reg, 1, b, sizeof b));
  if (st != DrvStatus::Ok) return st;
  const int32_t adc_p = b[0] << 12 | b[1] << 4 | b[2] >> 4;
  const int32_t adc_t = b[3] << 12 | b[4] << 4 | b[5] >> 4;
  if (adc_p == kAdcSkipped || adc_t == kAdcSkipped) return DrvStatus::NoData;
  int32_t t_fine = 0;
  const int32_t centi = bmp280_comp_temp(calib_, adc_t, t_fine);
  uint32_t pa_q = 0;
  if (!bmp280_comp_press64(calib_, adc_p, t_fine, pa_q)) {
    return DrvStatus::Range;
  }
  out.t_c = static_cast<float>(centi) / 100.0f;
  out.p_pa = static_cast<float>(pa_q) / 256.0f;
  return DrvStatus::Ok;
}

}  // namespace e4m::sensors
