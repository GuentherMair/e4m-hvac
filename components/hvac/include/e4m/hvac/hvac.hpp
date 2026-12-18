#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "e4m/cn105/decoder.hpp"
#include "e4m/cn105/frame.hpp"
#include "e4m/cn105/reply.hpp"
#include "e4m/product_events.hpp"
#include "e4m/hvac/ports.hpp"
#include "e4m/hvac/timing.hpp"
#include "e4m/product_events.hpp"

namespace e4m::hvac {

constexpr uint64_t kNever = UINT64_MAX;

// Lost is transient: link(false) is emitted and the machine is back in
// Connecting before any call returns.
enum class State : uint8_t { Idle, Connecting, Connected, Lost };

struct Counters {
  uint32_t frames_rx = 0;
  uint32_t packets_tx = 0;
  uint32_t connect_attempts = 0;
  uint32_t link_losses = 0;
  uint32_t reply_timeouts = 0;
  uint32_t stray_acks = 0;
  uint32_t unmapped_fields = 0;      // reply fields with an unmapped byte
  uint32_t unmapped_wide_vane = 0;   // subset: unit without a wide vane
  uint32_t short_writes = 0;
  uint32_t queue_overflows = 0;
  uint32_t mismatch_resends = 0;
  uint32_t remote_ignored = 0;       // rejected: out of range or NaN
  cn105::DecoderCounters decoder;
};

struct Snapshot {
  State state = State::Idle;
  bool link = false;
  bool stale = false;  // link down, values are the last known ones
  bool settings_valid = false;
  bool status_valid = false;
  HvacSettings settings;
  HvacStatus status;
  Limits limits;  // as configured, `extended` from the unit's latch
  bool wide_vane_adj = false;
  uint32_t baud = 0;
  uint8_t pending_cmds = 0;  // queued plus in the current transaction
};

// Pure link / polling / command state machine over the cn105 codec. Time
// only enters through the `now_us` arguments (monotonic). After any call the
// glue re-reads next_due_us() and wakes the machine then, or earlier when
// the UART has data or a command arrives.
class Hvac {
 public:
  Hvac(IUart& uart, IHvacSink& sink);

  // Idle -> Connecting. Does nothing in any other state.
  void start(uint64_t now_us);
  // Reads the UART, then runs every timer and send that is due.
  void tick(uint64_t now_us);
  // Same as tick(): the entry point for the UART's rx event.
  void poll_rx(uint64_t now_us) { tick(now_us); }
  // Earliest time tick() has work, kNever if none. 0 means "now".
  uint64_t next_due_us() const;

  // Results are reported through the sink, rejections synchronously. The
  // command itself is acted on by the next tick().
  void submit(const HvacSetCmd& cmd);
  void submit(const RemoteTempCmd& cmd);

  // Says again what consumers have been told (link, last published settings
  // and status) for those that subscribed late (SYS_BOOT_DONE). Sends nothing
  // to the unit and leaves every timer alone; quiet before start().
  void republish();

  void set_limits(const Limits& limits);
  void set_remote_timeout_s(uint32_t seconds);  // minimum 1
  void set_debug_packets(bool on) { debug_ = on; }

  State state() const { return state_; }
  bool connected() const { return state_ == State::Connected; }
  bool request_in_flight() const { return inflight_.kind != Kind::None; }
  Limits limits() const;
  Snapshot snapshot() const;
  Counters counters() const;

 private:
  enum class Phase : uint8_t { Settle, WaitReply, Backoff };
  enum class Kind : uint8_t { None, Info, Set, Remote };
  enum class Act : uint8_t { None, Set, Remote, Info };
  enum class TxnPhase : uint8_t { Idle, Ready, AwaitAck, AwaitReadback };

  struct InFlight {
    Kind kind = Kind::None;
    uint8_t info = 0;
    bool readback = false;
    uint64_t deadline = 0;
  };
  struct Plan {
    Act act = Act::None;
    uint64_t due = kNever;
  };
  struct Queued {
    uint32_t id = 0;
    SettingsPatch patch;
  };
  // The merged commands currently on the wire or awaiting verification.
  struct Txn {
    TxnPhase phase = TxnPhase::Idle;
    SettingsPatch patch;
    std::array<uint32_t, timing::kQueueDepth> ids{};
    uint8_t n_ids = 0;
    uint8_t sends = 0;
    uint8_t resends = 0;
    uint8_t rb_tries = 0;
  };
  struct RemoteInbox {
    bool pending = false;
    bool clear = false;
    float value = 0.0f;
  };

  // Link (hvac.cpp)
  uint32_t baud_for_attempt(uint32_t attempt) const;
  void begin_attempt(uint64_t now);
  void connecting_step(uint64_t now);
  void fail_attempt(uint64_t now);
  void enter_connected(uint64_t now);
  void lose_link(uint64_t now);

  // Receive (hvac.cpp)
  void drain_rx(uint64_t now);
  void on_frame(const cn105::Frame& f, uint64_t now);
  void on_ack();
  void on_info(const cn105::Frame& f, uint64_t now);
  void apply_settings(const cn105::SettingsReply& r);
  void note_status(uint64_t now, bool force);
  bool take_info(uint8_t type, bool* readback);

  // Scheduler (hvac.cpp)
  void connected_step(uint64_t now);
  void on_reply_timeout(uint64_t now);
  void service(uint64_t now);
  Plan plan() const;
  uint64_t connected_due() const;
  void send_raw(const uint8_t* data, size_t n, uint64_t now);
  void send_info(uint64_t now);
  void emit_packet(PacketDir dir, const uint8_t* data, size_t n, uint64_t now);

  // Commands (commands.cpp)
  void send_set(uint64_t now);
  void build_txn();
  void verify_readback(const cn105::SettingsReply& r);
  void complete_txn(CmdResult result, CmdReason reason);
  void fail_all(CmdResult result, CmdReason reason);
  void report(uint32_t id, CmdResult result, CmdReason reason);

  // Remote temperature (remote.cpp)
  void apply_remote_inbox(uint64_t now);
  void remote_housekeeping(uint64_t now);
  std::optional<uint64_t> remote_due() const;
  void send_remote(uint64_t now);

  IUart& uart_;
  IHvacSink& sink_;
  cn105::Decoder decoder_;
  Counters counters_;
  bool debug_ = false;
  uint64_t floor_us_ = 0;

  State state_ = State::Idle;
  Phase phase_ = Phase::Settle;
  uint64_t phase_end_ = 0;
  uint32_t attempt_ = 0;
  uint32_t baud_ = 0;
  uint32_t known_baud_ = 0;  // last baud that connected, RAM only

  InFlight inflight_;
  uint64_t last_send_ = 0;
  uint64_t last_rx_ = 0;
  uint8_t misses_ = 0;
  uint8_t rot_ = 0;
  bool need_first_settings_ = false;
  bool have_settings_ = false;  // a settings reply arrived on this link

  HvacSettings settings_;
  HvacSettings settings_pub_;
  bool settings_ever_ = false;
  bool extended_ = false;
  bool ext_pub_ = false;
  bool wide_vane_adj_ = false;
  Limits limits_;

  HvacStatus status_;
  HvacStatus status_pub_;
  bool status_ever_ = false;
  uint64_t status_pub_at_ = 0;

  std::array<Queued, timing::kQueueDepth> queue_{};
  size_t qn_ = 0;
  Txn txn_;

  RemoteInbox inbox_;
  std::optional<float> remote_value_;  // what the host wants fed to the unit
  uint64_t remote_deadline_ = 0;
  uint32_t remote_timeout_s_ = timing::kRemoteTimeoutDefaultS;
  uint64_t remote_tx_at_ = 0;
  bool remote_sent_once_ = false;
  bool remote_dirty_ = false;      // value not yet on the wire
  bool remote_disable_ = false;    // a disable packet is owed
  bool remote_unit_on_ = false;    // an enable went out, no disable since
};

}  // namespace e4m::hvac
