// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/friends_service.h"

#include <algorithm>
#include <cctype>
#include <optional>

namespace playden::steam {

FriendsService::FriendsService(FriendsSource& source, SessionRepository& sessions, FriendsTiming timing)
    : source_(source), sessions_(sessions), timing_(timing), worker_([this] { Run(); }) {}

FriendsService::~FriendsService() { Shutdown(); }

void FriendsService::SetWanted(bool wanted) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (wanted_ == wanted) return;
  wanted_ = wanted;
  invalidated_ = true;
  wake_.notify_all();
}

void FriendsService::Invalidate() {
  std::lock_guard<std::mutex> lock(mutex_);
  invalidated_ = true;
  wake_.notify_all();
}


std::optional<std::uint64_t> ParseFriendTarget(const std::string& raw) {
  std::string input;
  for (char c : raw) if (!std::isspace(static_cast<unsigned char>(c))) input += c;
  if (input.empty()) return std::nullopt;
  const auto digits = [](const std::string& v) {
    return !v.empty() && std::all_of(v.begin(), v.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
  };
  const auto number = [](const std::string& v) -> std::optional<std::uint64_t> {
    if (v.empty() || v.size() > 20) return std::nullopt;
    std::uint64_t n = 0;
    for (char c : v) {
      if (c < '0' || c > '9') return std::nullopt;
      n = n * 10 + static_cast<std::uint64_t>(c - '0');
    }
    return n;
  };
  // Profile link: .../profiles/<steamid64>
  if (const auto at = input.find("/profiles/"); at != std::string::npos) {
    std::string tail = input.substr(at + 10);
    tail = tail.substr(0, tail.find_first_not_of("0123456789"));
    if (auto n = number(tail); n && (*n >> 52) == 0x011) return n;
    return 0;
  }
  if (input.rfind("[U:1:", 0) == 0 && input.back() == ']') {
    if (auto n = number(input.substr(5, input.size() - 6)); n && *n != 0 && *n < (1ull << 32))
      return kSteamId64Base + *n;
    return 0;
  }
  if (input.rfind("STEAM_", 0) == 0) {  // STEAM_0:y:z -> account = z*2+y
    const auto a = input.find(':', 6), b = a == std::string::npos ? a : input.find(':', a + 1);
    if (b != std::string::npos) {
      auto y = number(input.substr(a + 1, b - a - 1)), z = number(input.substr(b + 1));
      if (y && z && *y <= 1) { const auto acct = *z * 2 + *y; if (acct && acct < (1ull << 32)) return kSteamId64Base + acct; }
    }
    return 0;
  }
  if (digits(input)) {
    auto n = number(input);
    if (!n || *n == 0) return 0;
    if (*n < (1ull << 32)) return kSteamId64Base + *n;          // friend code
    if ((*n >> 52) == 0x011) return n;                          // SteamID64
    return 0;
  }
  return std::nullopt;  // username / vanity: resolved by the source
}

void FriendsService::AddFriend(StoredSession sender, std::string sender_name, std::string input) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    add_queue_.push_back({std::move(sender), std::move(sender_name), std::move(input)});
  }
  wake_.notify_all();
}

std::optional<FriendsService::AddResult> FriendsService::TakeAddResult() {
  std::lock_guard<std::mutex> lock(mutex_);
  auto out = std::move(add_result_);
  add_result_.reset();
  return out;
}

FriendsSnapshot FriendsService::Snapshot() {
  std::lock_guard<std::mutex> lock(mutex_);
  return snapshot_;
}

void FriendsService::SetLog(LogFn log) {
  std::lock_guard<std::mutex> lock(mutex_);
  log_ = std::move(log);
}

void FriendsService::Shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    cancel_.store(true);
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void FriendsService::Log(const std::string& line) {
  LogFn log;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    log = log_;
  }
  if (log) log("friends " + line);
}

// Bumps the revision only when something the UI shows changed.
void FriendsService::Publish(FriendsSnapshot next) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto same = [](const FriendView& a, const FriendView& b) {
    return a.steam_id == b.steam_id && a.name == b.name && a.persona_state == b.persona_state && a.app_id == b.app_id &&
           a.game_name == b.game_name && a.lobby_id == b.lobby_id && a.avatar_hash == b.avatar_hash;
  };
  if (next.needs_sign_in == snapshot_.needs_sign_in && next.connected == snapshot_.connected &&
      std::equal(next.friends.begin(), next.friends.end(), snapshot_.friends.begin(), snapshot_.friends.end(), same) &&
      std::equal(next.incoming.begin(), next.incoming.end(), snapshot_.incoming.begin(), snapshot_.incoming.end(), same) &&
      std::equal(next.outgoing.begin(), next.outgoing.end(), snapshot_.outgoing.begin(), snapshot_.outgoing.end(), same))
    return;
  next.revision = snapshot_.revision + 1;
  snapshot_ = std::move(next);
  revision_.store(snapshot_.revision, std::memory_order_release);
}

void FriendsService::Run() {
  using Clock = std::chrono::steady_clock;
  std::uint64_t account = 0;
  std::optional<std::uint64_t> seen_changes;
  auto retry_delay = timing_.retry;
  Clock::time_point retry_at{};
  Clock::time_point connected_at{};
  bool was_connected = false;
  std::optional<std::size_t> logged_count;
  bool logged_connected = false;
  for (;;) {
    bool wanted = false;
    bool invalidated = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait_for(lock, timing_.check, [this] { return stopping_ || invalidated_ || !add_queue_.empty(); });
      if (stopping_) return;
      wanted = wanted_;
      invalidated = invalidated_;
      invalidated_ = false;
    }
    // Friend requests first: they work from any saved sender account, wanted or not.
    for (;;) {
      std::optional<AddJob> job;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!add_queue_.empty()) { job = std::move(add_queue_.front()); add_queue_.erase(add_queue_.begin()); }
      }
      if (!job) break;
      AddResult result;
      auto target = ParseFriendTarget(job->input);
      if (target && *target == 0) {
        result.message = "That doesn't look like a friend code, SteamID or username.";
      } else {
        if (!target) {
          const auto resolved = source_.ResolveVanity(job->input, cancel_);
          if (resolved) target = resolved;
        }
        if (!target) result.message = "No Steam account found for \"" + job->input + "\". Check the username, or use their friend code.";
        else if (*target == job->sender.steam_id) result.message = "That's " + job->sender_name + " itself — pick a different account or friend.";
        else {
          const auto error = source_.AddFriend(job->sender, *target, cancel_);
          result.ok = error.empty();
          result.message = result.ok ? "Friend request sent from " + job->sender_name + "."
                                     : "Couldn't send from " + job->sender_name + ": " + error;
        }
      }
      Log(std::string("add_friend result=") + (result.ok ? "ok" : "failed"));
      {
        std::lock_guard<std::mutex> lock(mutex_);
        add_result_ = std::move(result);
      }
      if (cancel_.load()) return;
    }
    if (!wanted) {
      account = 0;
      seen_changes.reset();
      Publish({});
      continue;
    }
    if (invalidated) {
      // Read again for every account change; the tokens themselves are read at each reconnect.
      const auto loaded = sessions_.Load();
      account = loaded.ok() && loaded.value() ? loaded.value()->steam_id : 0;
      seen_changes.reset();
      retry_at = {};
      retry_delay = timing_.retry;
    }
    if (account == 0) {
      FriendsSnapshot none;
      none.needs_sign_in = true;
      Publish(std::move(none));
      continue;
    }
    // Steam dropped the session (or it never opened): log on again, backing off while that fails.
    if (!source_.Connected() && Clock::now() >= retry_at) {
      const auto loaded = sessions_.Load();
      const bool ok = loaded.ok() && loaded.value() && loaded.value()->steam_id == account &&
                      source_.Connect(*loaded.value(), cancel_);
      if (cancel_.load()) return;
      // The next reconnect waits either way; only a session that lasts resets the delay (below).
      retry_at = Clock::now() + retry_delay;
      Log(std::string("connect result=") + (ok ? "ok" : "failed") + " retry_s=" + std::to_string(retry_delay.count() / 1000));
      retry_delay = std::min(retry_delay * 2, timing_.retry_max);
      if (ok) connected_at = Clock::now();
    }
    const bool connected = source_.Connected();
    if (connected && Clock::now() - connected_at >= timing_.stable) retry_delay = timing_.retry;
    const auto changes = source_.Changes();
    if (seen_changes && *seen_changes == changes && connected == was_connected) continue;
    seen_changes = changes;
    was_connected = connected;
    // The friends are read again only when the session published a change (or the connection changed).
    auto current = source_.Current();
    FriendsSnapshot next;
    next.connected = connected;
    // Another account's friends (the session not yet logged on again) are never shown.
    if (current.account == account) {
      next.friends = std::move(current.friends);
      next.incoming = std::move(current.incoming);
      next.outgoing = std::move(current.outgoing);
    }
    const auto count = next.friends.size();
    Publish(std::move(next));
    // Persona updates change the snapshot often; the log notes only a new count or connection state.
    if (logged_count != count || logged_connected != connected) {
      logged_count = count;
      logged_connected = connected;
      Log("snapshot friends=" + std::to_string(count) + " connected=" + (connected ? "1" : "0"));
    }
  }
}

}  // namespace playden::steam
