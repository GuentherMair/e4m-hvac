#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

#include "cn105_reply_builder.hpp"
#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/maps.hpp"
#include "e4m/hvac/ports.hpp"
#include "e4m/ports.hpp"
#include "e4m/product_events.hpp"

// A fake CN105 heat pump plus the serial wire between it and the host. All
// timing is derived from the fake clock; nothing here sleeps or threads.
namespace e4m::fakes {

class HvacFakeUnit {
 public:
  struct Timed {
    uint64_t at;
    uint8_t b;
  };
  struct HostFrame {
    uint64_t t;
    cn105::Frame f;
  };
  struct RemoteEv {
    uint64_t t;
    std::optional<float> value;
  };

  // ---- what the unit holds
  HvacSettings s;
  bool ext = false;             // reports the 0.5 C encoding
  bool wide_vane_adj = false;   // reports the 0x80 adjustment nibble
  bool has_wide_vane = true;    // false: the wide-vane byte reads 0x00
  float room_c = 22.0f;
  uint8_t hz = 0;
  bool operating = false;
  std::optional<float> remote_c;

  // ---- behaviour
  bool online = true;
  uint32_t baud = 2400;
  uint64_t latency_us = 5000;         // propagation, each direction
  uint64_t reply_delay_us = 50000;    // processing time
  bool trickle = false;               // deliver reply bytes one by one
  bool ack_long = true;               // 22-byte ack, else the short form
  bool apply_sets = true;             // false: ack but ignore the packet
  uint8_t ignore_mask = 0;            // bit per set field the unit ignores
  bool require_connect = true;        // info / set need a 5A first
  bool require_adj_bit = true;        // wide-vane set ignored without 0x80

  // ---- fault injection, consumed one reply at a time
  bool mute = false;
  int drop_replies = 0;
  int drop_acks = 0;
  int corrupt_replies = 0;
  int truncate_replies = 0;
  int delay_replies = 0;
  uint64_t extra_delay_us = 0;
  int garbage_bytes = 0;  // random bytes before the next reply

  // ---- observations
  std::vector<HostFrame> host_frames;
  std::vector<RemoteEv> remote_log;
  uint32_t set_packets = 0;
  uint32_t applied_sets = 0;
  uint32_t bad_remote = 0;
  uint32_t wrong_baud_bytes = 0;
  const cn105::Decoder& decoder() const { return dec_; }

  // Seeds the garbage generator.
  void seed(uint64_t v) { rng_ = v ? v : 1; }

  // ---- host side of the wire
  void host_write(uint64_t now, const uint8_t* d, size_t n) {
    pump(now);
    const uint64_t bt = byte_us(host_baud_);
    for (size_t i = 0; i < n; ++i) {
      if (!online || host_baud_ != baud) {
        if (online) ++wrong_baud_bytes;
        continue;
      }
      to_unit_.push_back({now + latency_us + (i + 1) * bt, d[i]});
    }
  }

  size_t host_read(uint64_t now, uint8_t* out, size_t cap) {
    pump(now);
    size_t n = 0;
    while (n < cap && !to_host_.empty() && to_host_.front().at <= now) {
      out[n++] = to_host_.front().b;
      to_host_.pop_front();
    }
    return n;
  }

  void host_set_baud(uint64_t now, uint32_t b) {
    pump(now);
    host_baud_ = b;
    to_host_.clear();
    to_unit_.clear();
    dec_.reset();
  }

  void host_flush(uint64_t now) {
    pump(now);
    while (!to_host_.empty() && to_host_.front().at <= now) {
      to_host_.pop_front();
    }
  }

  // Runs the unit up to `now`: every byte that has arrived is decoded and
  // the replies are scheduled on the wire.
  void pump(uint64_t now) {
    while (!to_unit_.empty() && to_unit_.front().at <= now) {
      const Timed t = to_unit_.front();
      to_unit_.pop_front();
      if (!online) continue;
      if (const auto f = dec_.feed(t.b)) handle(*f, t.at);
    }
  }

  // Next time anything happens on either side; UINT64_MAX when idle.
  uint64_t next_event_us() const {
    uint64_t t = UINT64_MAX;
    if (!to_unit_.empty()) t = std::min(t, to_unit_.front().at);
    if (!to_host_.empty()) t = std::min(t, to_host_.front().at);
    return t;
  }

  // ---- scenario controls
  void power_off() {
    online = false;
    to_unit_.clear();
    to_host_.clear();
  }
  void power_on() {
    online = true;
    connected_ = false;
    dec_.reset();
  }

  // The user's remote control: changes the state on its own. Values the
  // unit cannot hold (bad enums, NaN) are ignored.
  void user_change(const SettingsPatch& p) {
    if (p.power && cn105::to_wire(*p.power)) s.power = *p.power;
    if (p.mode && cn105::to_wire(*p.mode)) s.mode = *p.mode;
    if (p.setpoint_c && *p.setpoint_c == *p.setpoint_c) set_temp(*p.setpoint_c);
    if (p.fan && cn105::to_wire(*p.fan)) s.fan = *p.fan;
    if (p.vane && cn105::to_wire(*p.vane)) s.vane = *p.vane;
    if (p.wide_vane && cn105::to_wire(*p.wide_vane)) s.wide_vane = *p.wide_vane;
  }

  // Puts raw bytes on the wire towards the host, as if the unit sent them.
  void inject_to_host(uint64_t now, const uint8_t* d, size_t n) {
    uint64_t base = std::max(now, wire_free_);
    for (size_t i = 0; i < n; ++i) {
      to_host_.push_back({base + latency_us, d[i]});
    }
    wire_free_ = base + n * byte_us(baud);
  }
  void inject_to_host(uint64_t now, const cn105::WireBytes& w) {
    inject_to_host(now, w.data.data(), w.len);
  }

 private:
  static uint64_t byte_us(uint32_t b) { return 11000000ull / (b ? b : 1); }

  void set_temp(float c) {
    const float lo = ext ? 10.0f : 16.0f;
    c = std::min(31.0f, std::max(lo, c));
    if (ext) {
      s.setpoint_c = static_cast<float>(static_cast<int>(c * 2.0f + 0.5f)) /
                     2.0f;
    } else {
      s.setpoint_c = static_cast<float>(static_cast<int>(c + 0.5f));
    }
  }

  uint8_t next_garbage() {
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 7;
    rng_ ^= rng_ << 17;
    return static_cast<uint8_t>(rng_ >> 24);
  }

  void handle(const cn105::Frame& f, uint64_t at) {
    host_frames.push_back({at, f});
    switch (f.type) {
      case cn105::type::kConnectReq:
        connected_ = true;
        reply(cn105_reply::connect_reply(), at, false);
        break;
      case cn105::type::kInfoReq:
        if (require_connect && !connected_) return;
        answer_info(f[0], at);
        break;
      case cn105::type::kSetReq:
        if (require_connect && !connected_) return;
        if (f[0] == 0x01) {
          ++set_packets;
          if (apply_sets) apply_set(f);
          reply(cn105_reply::set_ack(ack_long), at, true);
        } else if (f[0] == 0x07) {
          apply_remote(f, at);
          reply(cn105_reply::set_ack(ack_long), at, true);
        }
        break;
      default:
        break;  // unknown type: no answer
    }
  }

  void answer_info(uint8_t t, uint64_t at) {
    namespace r = cn105_reply;
    switch (t) {
      case 0x02: {
        r::SettingsSpec spec;
        spec.s = s;
        spec.wide_vane_adj = wide_vane_adj;
        spec.extended = ext;
        cn105::WireBytes w = r::settings_reply(spec);
        if (!has_wide_vane) {
          uint8_t p[16];
          for (int i = 0; i < 16; ++i) p[i] = w.data[5 + i];
          p[10] = 0x00;
          w = r::wire(cn105::type::kInfoReply, p, 16);
        }
        reply(w, at, false);
        break;
      }
      case 0x03: {
        // Like R4: the whole-degree byte is filled in extended mode too.
        uint8_t p[16] = {};
        p[3] = static_cast<uint8_t>(std::max(0.0f, room_c - 10.0f));
        if (ext) p[6] = static_cast<uint8_t>(room_c * 2.0f + 128.0f);
        reply(r::info_reply(0x03, p), at, false);
        break;
      }
      case 0x04:
      case 0x09: {
        const uint8_t p[16] = {t, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0, 0, 0, 0};
        reply(r::info_reply(t, p), at, false);
        break;
      }
      case 0x05:
        reply(r::timers_reply(cn105::TimerMode::Both, 60, 120, 30, 90), at,
              false);
        break;
      case 0x06:
        reply(r::status_reply(hz, operating), at, false);
        break;
      default:
        break;
    }
  }

  void apply_set(const cn105::Frame& f) {
    const uint8_t fl1 = f[1];
    const uint8_t fl2 = f[2];
    ++applied_sets;
    if ((fl1 & 0x01) && !(ignore_mask & 0x01)) {
      if (auto v = cn105::from_wire<Power>(f[3])) s.power = *v;
    }
    if ((fl1 & 0x02) && !(ignore_mask & 0x02)) {
      if (auto v = cn105::from_wire<Mode>(f[4])) s.mode = *v;
    }
    if ((fl1 & 0x04) && !(ignore_mask & 0x04)) {
      if (ext && f[14] != 0) {
        set_temp(static_cast<float>(f[14] - 128) / 2.0f);
      } else {
        set_temp(static_cast<float>(31 - f[5]));
      }
    }
    if ((fl1 & 0x08) && !(ignore_mask & 0x08)) {
      if (auto v = cn105::from_wire<Fan>(f[6])) s.fan = *v;
    }
    if ((fl1 & 0x10) && !(ignore_mask & 0x10)) {
      if (auto v = cn105::from_wire<Vane>(f[7])) s.vane = *v;
    }
    if ((fl2 & 0x01) && !(ignore_mask & 0x20) && has_wide_vane) {
      const bool adj_ok = !wide_vane_adj || !require_adj_bit || (f[13] & 0x80);
      if (adj_ok) {
        if (auto v = cn105::from_wire<WideVane>(f[13] & 0x0F)) {
          s.wide_vane = *v;
        }
      }
    }
  }

  void apply_remote(const cn105::Frame& f, uint64_t at) {
    if (f[1] == 0x01) {
      const float t = static_cast<float>(f[3] - 128) / 2.0f;
      if (f[2] != static_cast<uint8_t>(3 + (t - 10.0f) * 2.0f)) ++bad_remote;
      remote_c = t;
    } else {
      if (f[2] != 0x00 || f[3] != 0x80) ++bad_remote;
      remote_c.reset();
    }
    remote_log.push_back({at, remote_c});
  }

  void reply(const cn105::WireBytes& w, uint64_t at, bool is_ack) {
    if (mute) return;
    if (drop_replies > 0) {
      --drop_replies;
      return;
    }
    if (is_ack && drop_acks > 0) {
      --drop_acks;
      return;
    }
    std::vector<uint8_t> bytes(w.data.begin(), w.data.begin() + w.len);
    if (corrupt_replies > 0) {
      --corrupt_replies;
      bytes.back() = static_cast<uint8_t>(bytes.back() ^ 0x5A);
    }
    if (truncate_replies > 0) {
      --truncate_replies;
      bytes.resize(std::max<size_t>(1, bytes.size() / 2));
    }
    uint64_t base = at + reply_delay_us;
    if (delay_replies > 0) {
      --delay_replies;
      base += extra_delay_us;
    }
    base = std::max(base, wire_free_);
    if (garbage_bytes > 0) {
      std::vector<uint8_t> junk;
      for (int i = 0; i < garbage_bytes; ++i) junk.push_back(next_garbage());
      garbage_bytes = 0;
      junk.insert(junk.end(), bytes.begin(), bytes.end());
      bytes.swap(junk);
    }
    const uint64_t bt = byte_us(baud);
    const size_t n = bytes.size();
    for (size_t i = 0; i < n; ++i) {
      const uint64_t k = trickle ? (i + 1) : n;
      to_host_.push_back({base + latency_us + k * bt, bytes[i]});
    }
    wire_free_ = base + n * bt;
  }

  cn105::Decoder dec_;
  std::deque<Timed> to_unit_;
  std::deque<Timed> to_host_;
  uint64_t wire_free_ = 0;
  uint32_t host_baud_ = 0;
  bool connected_ = false;
  uint64_t rng_ = 0x9E3779B97F4A7C15ull;
};

// The host's view of the wire. `on_write` sees every packet as it is sent.
class HvacFakeUart final : public hvac::IUart {
 public:
  struct Tx {
    uint64_t t;
    std::vector<uint8_t> bytes;
  };
  struct BaudEv {
    uint64_t t;
    uint32_t baud;
  };

  HvacFakeUart(HvacFakeUnit& unit, const IClock& clock)
      : unit_(unit), clock_(clock) {}

  size_t write(const uint8_t* d, size_t n) override {
    const uint64_t now = clock_.now_us();
    tx_log.push_back({now, std::vector<uint8_t>(d, d + n)});
    if (on_write) on_write(now, d, n);
    unit_.host_write(now, d, n);
    return n;
  }
  size_t read(uint8_t* out, size_t cap) override {
    return unit_.host_read(clock_.now_us(), out, cap);
  }
  void set_baud(uint32_t b) override {
    baud_log.push_back({clock_.now_us(), b});
    unit_.host_set_baud(clock_.now_us(), b);
  }
  void flush_rx() override { unit_.host_flush(clock_.now_us()); }

  uint64_t next_event_us() {
    unit_.pump(clock_.now_us());
    return unit_.next_event_us();
  }

  size_t count_sent(uint8_t type, int cmd = -1) const {
    size_t n = 0;
    for (const auto& t : tx_log) {
      if (t.bytes.size() < 6 || t.bytes[1] != type) continue;
      if (cmd >= 0 && t.bytes[5] != cmd) continue;
      ++n;
    }
    return n;
  }

  std::vector<Tx> tx_log;
  std::vector<BaudEv> baud_log;
  std::function<void(uint64_t, const uint8_t*, size_t)> on_write;

 private:
  HvacFakeUnit& unit_;
  const IClock& clock_;
};

}  // namespace e4m::fakes
