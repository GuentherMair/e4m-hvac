#pragma once

#include <array>
#include <cstddef>
#include <tuple>
#include <type_traits>

#include "e4m/settings/group_store.hpp"

namespace e4m::settings {

namespace detail {
// Finds the codec whose Patch type is P (void if none).
template <class P, class... Cs>
struct CodecForPatch {
  using type = void;
};
template <class P, class C, class... Rest>
struct CodecForPatch<P, C, Rest...> {
  using type = std::conditional_t<std::is_same_v<P, typename C::Patch>, C,
                                  typename CodecForPatch<P, Rest...>::type>;
};
}  // namespace detail

// Registry of settings groups: the seam where a firmware lists its codecs
// (platform and product alike). Single owner: the glue serialises all calls.
// Sink callbacks must not call back into update().
template <class... Cs>
class SettingsSet {
 public:
  struct GroupLoad {
    ConfigGroup group = ConfigGroup::Net;
    LoadStatus status = LoadStatus::Missing;
  };
  struct LoadReport {
    std::array<GroupLoad, sizeof...(Cs)> groups;
    // True if any group needs a log line (corrupt, newer schema, ...).
    bool any_fault() const {
      for (const GroupLoad& g : groups) {
        if (is_fault(g.status)) return true;
      }
      return false;
    }
  };

  SettingsSet(IStore& store, IChangeSink* sink, const DeviceContext& ctx)
      : store_(store), stores_(GroupStore<Cs>(store, sink, ctx)...) {}
  SettingsSet(const SettingsSet&) = delete;
  SettingsSet& operator=(const SettingsSet&) = delete;

  void set_sink(IChangeSink* sink) {
    (std::get<GroupStore<Cs>>(stores_).set_sink(sink), ...);
  }

  // Never writes; groups that cannot be used fall back to their defaults.
  LoadReport load_all() {
    LoadReport r;
    size_t i = 0;
    ((r.groups[i++] =
          GroupLoad{Cs::kGroup, std::get<GroupStore<Cs>>(stores_).load()}),
     ...);
    return r;
  }

  template <class C>
  const typename C::Value& get() const {
    return std::get<GroupStore<C>>(stores_).get();
  }

  // Secrets reduced to booleans, safe for REST and logs.
  template <class C>
  typename C::Public view() const {
    return C::public_view(get<C>());
  }

  template <class C>
  bool read_only() const {
    return std::get<GroupStore<C>>(stores_).read_only();
  }

  // The group follows from the patch type.
  template <class P>
  Result update(const P& patch) {
    using C = typename detail::CodecForPatch<P, Cs...>::type;
    static_assert(!std::is_void_v<C>, "no registered group takes this patch");
    return std::get<GroupStore<C>>(stores_).update(patch);
  }

  // Erases the store and returns to defaults. Notifies nobody: the caller
  // reboots. False (nothing changed in memory) if the store refused.
  bool factory_reset() {
    if (!store_.erase_all()) return false;
    (std::get<GroupStore<Cs>>(stores_).reset_to_defaults(), ...);
    return true;
  }

 private:
  IStore& store_;
  std::tuple<GroupStore<Cs>...> stores_;
};

}  // namespace e4m::settings
