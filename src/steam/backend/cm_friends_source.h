// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "steam/backend/cm_client.h"
#include "steam/backend/http_client.h"
#include "steam/friends_service.h"

#include <memory>

namespace playden::steam {

// The friends of Playden's shared CM session (made with CmSessionOptions::friends). The client must run its
// calls on that session (CmClient::SetSharedSession); both outlive the source.
class CmFriendsSource final : public FriendsSource {
 public:
  // `add_client` (no shared session) sends friend requests from any saved account
  // without dropping the shared session; `ca_bundle` resolves vanity usernames.
  CmFriendsSource(CmClient& client, std::shared_ptr<CmSharedSession> shared,
                  CmClient* add_client = nullptr, std::string ca_bundle = {});
  bool Connect(const StoredSession& session, const std::atomic<bool>& cancel) override;
  bool Connected() const override;
  std::uint64_t Changes() const override;
  Friends Current() const override;
  std::string AddFriend(const StoredSession& session, std::uint64_t target,
                        const std::atomic<bool>& cancel) override;
  std::uint64_t ResolveVanity(const std::string& name, const std::atomic<bool>& cancel) override;

 private:
  CmClient& client_;
  CmClient* add_client_ = nullptr;
  std::string ca_bundle_;
  std::shared_ptr<CmSharedSession> shared_;
};

}  // namespace playden::steam
