// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/backend/cm_friends_source.h"

#include <utility>

namespace playden::steam {

CmFriendsSource::CmFriendsSource(CmClient& client, std::shared_ptr<CmSharedSession> shared,
                                 CmClient* add_client, std::string ca_bundle)
    : client_(client), add_client_(add_client), ca_bundle_(std::move(ca_bundle)), shared_(std::move(shared)) {}

// A call that does nothing once it has the session: an open one is only taken and given back, a dropped one
// logs on again (and Steam pushes the friends list after the logon).
bool CmFriendsSource::Connect(const StoredSession& session, const std::atomic<bool>& cancel) {
  return client_.WithServiceSession(session, 25'000, cancel,
                                    [](const CmClient::ServiceCall&, std::uint64_t) { return CmError::kNone; }) ==
         CmError::kNone;
}

bool CmFriendsSource::Connected() const { return CmSharedSessionLoggedOn(*shared_); }

std::uint64_t CmFriendsSource::Changes() const { return CmFriendChanges(*shared_); }

FriendsSource::Friends CmFriendsSource::Current() const {
  auto known = CmFriendsOf(*shared_);
  Friends out;
  out.account = known.account;
  const auto convert = [](std::vector<CmFriend>& people) {
    std::vector<FriendView> views;
    views.reserve(people.size());
    for (auto& person : people) {
      FriendView view;
      view.steam_id = person.steam_id;
      view.name = std::move(person.name);
      view.persona_state = person.persona_state;
      view.app_id = person.app_id;
      view.game_name = std::move(person.game_name);
      view.lobby_id = person.lobby_id;
      view.avatar_hash = std::move(person.avatar_hash);
      views.push_back(std::move(view));
    }
    return views;
  };
  out.friends = convert(known.friends);
  out.incoming = convert(known.incoming);
  out.outgoing = convert(known.outgoing);
  return out;
}

// Player.AddFriend#1 (unified messaging): CPlayer_AddFriend_Request { steamid = 1, fixed64 }.
// The same call accepts an incoming request. EResult in the reply header decides.
std::string CmFriendsSource::AddFriend(const StoredSession& session, std::uint64_t target,
                                       const std::atomic<bool>& cancel) {
  CmClient& client = add_client_ ? *add_client_ : client_;
  std::vector<std::uint8_t> body;
  body.push_back(0x09);  // field 1, fixed64
  for (int i = 0; i < 8; ++i) body.push_back(static_cast<std::uint8_t>(target >> (8 * i)));
  int eresult = 0;
  const auto error = client.WithServiceSession(
      session, 25'000, cancel,
      [&](const CmClient::ServiceCall& call, std::uint64_t) {
        std::vector<std::uint8_t> reply;
        return call("Player.AddFriend#1", body, &reply, &eresult);
      });
  if (error == CmError::kNone && (eresult == 0 || eresult == 1)) return {};
  if (eresult == 84) return "Steam rate-limited friend requests for now. Try again later.";
  if (eresult == 15) return "Steam refused it (their profile may be private, or requests are blocked).";
  if (eresult == 25) return "That account's friends list is full.";
  if (error == CmError::kRejected) return "Steam refused it (code " + std::to_string(eresult) + ").";
  return "couldn't reach Steam. Check the connection and try again.";
}

// steamcommunity.com/id/<vanity>?xml=1 carries <steamID64> for a public vanity name.
std::uint64_t CmFriendsSource::ResolveVanity(const std::string& name, const std::atomic<bool>& cancel) {
  std::string clean;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-' || c == '.';
    if (!ok) return 0;
    clean += c;
  }
  if (clean.empty() || clean.size() > 64 || ca_bundle_.empty()) return 0;
  HttpClient http(ca_bundle_);
  HttpRequest request;
  request.url = "https://steamcommunity.com/id/" + clean + "?xml=1";
  request.timeout_ms = 10'000;
  request.max_response_bytes = 256 * 1024;
  const auto response = http.Perform(request, cancel);
  if (response.error != HttpError::kNone || response.status_code != 200) return 0;
  const std::string body(response.body.begin(), response.body.end());
  const auto open = body.find("<steamID64>");
  if (open == std::string::npos) return 0;
  const auto begin = open + 11;
  const auto end = body.find("</steamID64>", begin);
  if (end == std::string::npos) return 0;
  const std::string digits = body.substr(begin, end - begin);
  if (digits.empty() || digits.size() > 20) return 0;
  std::uint64_t id = 0;
  for (char c : digits) {
    if (c < '0' || c > '9') return 0;
    id = id * 10 + static_cast<std::uint64_t>(c - '0');
  }
  return (id >> 52) == 0x011 ? id : 0;
}

}  // namespace playden::steam
