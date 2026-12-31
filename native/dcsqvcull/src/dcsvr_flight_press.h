// DCS Control: one in-flight key's presses without the keyboard, for a module whose key can be set, changed or taken away
// while DCS runs. Around dcsvr_flight_keys::Listener (dcsvr_flight_keys.h, the contract).
#pragma once

#include "dcsvr_flight_keys.h"

namespace dcsvr_flight_keys {

// Called at every key poll, from one thread at a time. wanted: the module would read its key now (it is set and its feature
// is on). It listens only then: for the others the reader presses the key, which nobody reads either.
class Press {
 public:
  bool Take(bool wanted, Action action) {
    if (wanted != wanted_) {
      wanted_ = wanted;
      if (wanted) (void)listener_.Start(action);  // refused: not tried again at every poll, the key alone works
      else listener_.Stop();
    }
    return wanted && listener_.Take();
  }
  void Tell(uint32_t state) { listener_.Tell(state); }
  void Switched(uint32_t state) { listener_.Switched(state); }
  bool Listening() const { return listener_.Listening(); }

 private:
  Listener listener_;
  bool wanted_ = false;
};

}  // namespace dcsvr_flight_keys
