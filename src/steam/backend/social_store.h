// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "steam/backend/family_groups.h"
#include "steam/backend/http_client.h"
#include "steam/session_store.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace playden::steam {

// PlaydenMulti Steam Families management + Steam Store browse, over Steam's WebAPI /
// store endpoints with the signed-in account's access token. Purchases never happen
// here: checkout is external (QR to the store page on the player's phone).

struct FamilyPendingInvite {
  std::uint64_t family_groupid = 0;
  std::uint64_t inviter_steamid = 0;
  std::uint64_t role = 0;  // 1 adult, 2 child
  bool awaiting_2fa = false;
};
struct FamilyInfo {
  bool loaded = false;
  std::string error;
  std::uint64_t family_groupid = 0;
  std::string name;
  bool not_member = false;
  std::uint64_t role = 0;
  std::uint32_t free_spots = 0;
  std::vector<FamilyMember> members;
  std::vector<FamilyMember> pending_invites;  // sent by this family
  std::vector<FamilyPendingInvite> invites_for_me;
  std::vector<SharedLibraryApp> shared_apps;  // included only, capped
  std::size_t shared_total = 0;
};

enum class FamilyAction { kCreate, kInvite, kJoin, kRemove, kCancelInvite, kRename, kDelete };
struct FamilyActionRequest {
  FamilyAction action = FamilyAction::kCreate;
  std::uint64_t family_groupid = 0;
  std::uint64_t steamid = 0;  // invitee / member to remove / invite to cancel
  std::uint64_t role = 1;     // invite role: 1 adult, 2 child
  std::string name;           // create / rename
};

struct StoreGame {
  std::uint32_t appid = 0;
  std::string name;
  std::string price;        // formatted final price, empty when free/unknown
  std::string was_price;    // formatted original when discounted
  int discount_percent = 0;
  bool is_free = false;
  bool owned = false;       // filled by the UI from the library
  bool wishlisted = false;  // filled by the UI
};
struct StoreList {
  bool loaded = false;
  std::string error;
  std::string kind;    // "specials", "search", "wishlist"
  std::string search;
  std::vector<StoreGame> games;
};

// Parsers (pure, tested). Empty optional = damaged answer.
std::optional<FamilyInfo> ParseFamilyInfo(std::string_view body);
std::vector<StoreGame> ParseStoreSearch(std::string_view body);
std::vector<StoreGame> ParseStoreSpecials(std::string_view body);
std::vector<std::uint32_t> ParseWishlistAppIds(std::string_view body);
std::optional<StoreGame> ParseStorePrice(std::string_view body, std::uint32_t appid);
// Names+prices for a batch of appids from one appdetails answer (filters=basic,price_overview).
std::vector<StoreGame> ParseStorePrices(std::string_view body, const std::vector<std::uint32_t>& appids);

struct NewsItem { std::string title; std::string url; std::uint64_t date = 0; std::string feed; };
struct NewsList { bool loaded=false; std::string error; std::uint32_t appid=0; std::vector<NewsItem> items; };
struct Achievement { std::string name; std::string display; bool achieved=false; std::uint64_t unlock_time=0; };
struct AchievementList { bool loaded=false; std::string error; std::uint32_t appid=0;
  std::vector<Achievement> items; std::size_t achieved_count=0; };
std::vector<NewsItem> ParseGameNews(std::string_view body);
std::optional<AchievementList> ParsePlayerAchievements(std::string_view body, std::uint32_t appid);
std::string CommunityHubUrl(std::uint32_t appid);
std::string SteamChatUrl();

std::string StoreAppUrl(std::uint32_t appid);
std::string StoreCartUrl();
std::string StoreWishlistUrl(std::uint64_t steamid);

// One worker for family + store jobs. Session = active Steam sign-in (loader may
// return none -> honest error). Perform = HTTP seam (tests replace).
class SocialStoreService {
 public:
  struct Config {
    std::function<std::optional<StoredSession>()> session;
    FamilyPerform perform;
    FamilyLog log;
  };
  explicit SocialStoreService(Config config);
  ~SocialStoreService();
  SocialStoreService(const SocialStoreService&) = delete;
  SocialStoreService& operator=(const SocialStoreService&) = delete;

  void RequestFamily();
  void RequestFamilyAction(FamilyActionRequest request);
  void RequestStoreSpecials();
  void RequestStoreSearch(std::string search);
  void RequestWishlist();
  void RequestNews(std::uint32_t appid);
  void RequestAchievements(std::uint32_t appid);

  std::vector<FamilyInfo> PumpFamily();
  std::vector<std::string> PumpFamilyActionErrors();  // "" = done ok; else player sentence
  std::vector<StoreList> PumpStore();
  std::vector<NewsList> PumpNews();
  std::vector<AchievementList> PumpAchievements();
  void Shutdown();

 private:
  struct Job {
    enum class Kind { kFamily, kFamilyAction, kSpecials, kSearch, kWishlist, kNews, kAchievements } kind;
    std::uint32_t appid = 0;
    FamilyActionRequest family;
    std::string search;
  };
  void Run();
  FamilyInfo LoadFamily(const std::atomic<bool>& cancel);
  std::string DoFamilyAction(const FamilyActionRequest& request, const std::atomic<bool>& cancel);
  StoreList LoadStore(Job::Kind kind, const std::string& search, const std::atomic<bool>& cancel);
  std::optional<std::string> Get(const std::string& url, const std::atomic<bool>& cancel);
  std::optional<std::string> PostForm(const std::string& url, const std::string& form,
                                      const std::atomic<bool>& cancel, int* status, std::string* eresult);

  Config config_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Job> jobs_;
  std::vector<FamilyInfo> family_done_;
  std::vector<std::string> family_action_done_;
  std::vector<StoreList> store_done_;
  std::vector<NewsList> news_done_;
  std::vector<AchievementList> achievements_done_;
  std::thread worker_;
  std::atomic<bool> cancel_{false};
  bool stopping_ = false;
};

}  // namespace playden::steam
