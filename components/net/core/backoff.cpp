#include "e4m/net/backoff.hpp"

namespace e4m::net {
namespace {

constexpr uint64_t kSecUs = 1000000ull;
constexpr uint32_t kStepsS[] = {1, 2, 4, 8, 16, 30};
constexpr uint32_t kSteps = sizeof(kStepsS) / sizeof(kStepsS[0]);

}  // namespace

uint64_t Backoff::base_delay_us(uint32_t failure_no) {
  if (failure_no == 0) return 0;
  const uint32_t idx = failure_no > kSteps ? kSteps : failure_no;
  return kStepsS[idx - 1] * kSecUs;
}

uint64_t Backoff::jittered(uint64_t base_us, uint32_t random) {
  const uint64_t permille = 800 + random % 401;
  return base_us / 1000 * permille + base_us % 1000 * permille / 1000;
}

uint64_t Backoff::next_delay_us() {
  if (failures_ != UINT32_MAX) ++failures_;
  return jittered(base_delay_us(failures_), rng_.next());
}

}  // namespace e4m::net
