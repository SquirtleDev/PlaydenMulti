// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace playden::profiles {
enum class Store { kSteam, kEpic, kGog };
struct Slot { std::string id; std::string display_name; bool active=false; bool has_session=false; std::uint64_t account_key=0; };
// Additive multi-account slots under <user_root>/profiles/. Active session files stay at
// upstream paths. Migration copies, never moves. No token export/share API exists.
class ProfileStore {
 public:
  explicit ProfileStore(std::string user_root): root_(std::move(user_root)) {}
  bool EnsureMigrated(Store store, const std::string& display_name, std::string* error);
  std::vector<Slot> List(Store store) const;
  std::string ActiveId(Store store) const;
  std::string AddEmpty(Store store, std::string* error);
  bool SnapshotActive(Store store, const std::string& slot_id, const std::string& display_name, std::string* error, std::uint64_t account_key=0);
  // Record a slot's library-cache key without touching its session (backfill for slots
  // created before account_key existed, so merged library can find their cached games).
  bool SetAccountKey(Store store, const std::string& slot_id, std::uint64_t account_key, std::string* error);
  bool SwitchTo(Store store, const std::string& slot_id, std::string* error);
  bool Remove(Store store, const std::string& slot_id, std::string* error);
  // Startup: active slot empty but active file is a stale copy of another slot (pre-restart
  // token rewrite) -> delete stale active file so old account cannot poison the new slot.
  // A differing session (real new login) is kept.
  void ReconcileActive(Store store);
 private:
  std::string root_;
};
const char* StoreName(Store store);
}  // namespace playden::profiles
