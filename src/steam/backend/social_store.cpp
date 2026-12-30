// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/backend/social_store.h"

#include "steam/backend/json.h"
#include "steam/backend/workshop_client.h"  // SanitiseWorkshopText

#include <algorithm>
#include <limits>
#include <set>

namespace playden::steam {
namespace {
constexpr std::size_t kBodyLimit = 4 * 1024 * 1024;
constexpr std::uint32_t kTimeoutMs = 10000;

std::optional<json::Value> ParseJson(std::string_view body) {
  json::Limits limits;
  limits.max_bytes = kBodyLimit;
  limits.max_depth = 20;
  limits.max_values = 200000;
  limits.max_string_bytes = 262144;
  return json::Parse(body, limits);
}
std::optional<std::uint64_t> Id(const json::Value* v) {
  if (!v) return std::nullopt;
  if (v->is_number()) return v->AsUint64();
  if (!v->is_string() || v->text().empty() || v->text().size() > 20) return std::nullopt;
  std::uint64_t out = 0;
  for (unsigned char c : v->text()) {
    if (c < '0' || c > '9') return std::nullopt;
    out = out * 10 + (c - '0');
  }
  return out;
}
std::string Text(const json::Value* v, std::size_t cap = 256) {
  return v && v->is_string() ? SanitiseWorkshopText(v->text(), cap) : std::string{};
}
std::string PriceText(const json::Value* price) {
  if (!price || !price->is_object()) return {};
  if (auto final_text = Text(price->Find("final_formatted"), 32); !final_text.empty()) return final_text;
  // storesearch price: {currency, initial, final} in cents.
  const auto final_cents = Id(price->Find("final"));
  if (!final_cents) return {};
  if (*final_cents == 0) return "Free";
  return "$" + std::to_string(*final_cents / 100) + "." +
         (*final_cents % 100 < 10 ? "0" : "") + std::to_string(*final_cents % 100);
}
void FillPrice(StoreGame* game, const json::Value* price) {
  if (!price || !price->is_object()) return;
  game->price = PriceText(price);
  game->is_free = game->price == "Free";
  game->discount_percent = static_cast<int>(Id(price->Find("discount_percent")).value_or(0));
  if (game->discount_percent > 0) {
    game->was_price = Text(price->Find("initial_formatted"), 32);
    if (game->was_price.empty()) {
      if (const auto initial = Id(price->Find("initial")); initial && *initial)
        game->was_price = "$" + std::to_string(*initial / 100) + "." +
                          (*initial % 100 < 10 ? "0" : "") + std::to_string(*initial % 100);
    }
  }
}
bool Unreserved(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '.' || c == '_' || c == '~';
}
std::string Encode(std::string_view value) {
  constexpr char hex[] = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : value) {
    if (Unreserved(c)) out.push_back(static_cast<char>(c));
    else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
  }
  return out;
}
}  // namespace

std::optional<FamilyInfo> ParseFamilyInfo(std::string_view body) {
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return std::nullopt;
  const auto* payload = root->Find("response");
  if (!payload || !payload->is_object()) return std::nullopt;
  FamilyInfo info;
  info.loaded = true;
  info.family_groupid = Id(payload->Find("family_groupid")).value_or(0);
  if (const auto* f = payload->Find("is_not_member_of_any_group"); f && f->is_bool())
    info.not_member = f->boolean();
  info.role = Id(payload->Find("role")).value_or(0);
  if (const auto* invites = payload->Find("pending_group_invites"); invites && invites->is_array())
    for (const auto& item : invites->array()) {
      if (!item.is_object() || info.invites_for_me.size() >= 16) continue;
      FamilyPendingInvite invite;
      invite.family_groupid = Id(item.Find("family_groupid")).value_or(0);
      invite.inviter_steamid = Id(item.Find("inviter_steamid")).value_or(0);
      invite.role = Id(item.Find("role")).value_or(0);
      if (const auto* f = item.Find("awaiting_2fa"); f && f->is_bool()) invite.awaiting_2fa = f->boolean();
      if (invite.family_groupid) info.invites_for_me.push_back(invite);
    }
  const auto* family = payload->Find("family_group");
  if (family && family->is_object()) {
    info.name = Text(family->Find("name"), 128);
    info.free_spots = static_cast<std::uint32_t>(Id(family->Find("free_spots")).value_or(0));
    const auto members = [&](const char* key, std::vector<FamilyMember>* out) {
      const auto* list = family->Find(key);
      if (!list || !list->is_array()) return;
      for (const auto& item : list->array()) {
        if (!item.is_object() || out->size() >= 32) continue;
        FamilyMember member;
        member.steamid = Id(item.Find("steamid")).value_or(0);
        member.role = Id(item.Find("role"));
        if (member.steamid) out->push_back(member);
      }
    };
    members("members", &info.members);
    members("pending_invites", &info.pending_invites);
  }
  return info;
}

std::vector<StoreGame> ParseStoreSearch(std::string_view body) {
  std::vector<StoreGame> games;
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return games;
  const auto* items = root->Find("items");
  if (!items || !items->is_array()) return games;
  std::set<std::uint32_t> seen;
  for (const auto& item : items->array()) {
    if (!item.is_object() || games.size() >= 50) continue;
    const auto id = Id(item.Find("id"));
    if (!id || !*id || *id > std::numeric_limits<std::uint32_t>::max() || !seen.insert(static_cast<std::uint32_t>(*id)).second)
      continue;
    StoreGame game;
    game.appid = static_cast<std::uint32_t>(*id);
    game.name = Text(item.Find("name"));
    if (game.name.empty()) continue;
    FillPrice(&game, item.Find("price"));
    games.push_back(std::move(game));
  }
  return games;
}

std::vector<StoreGame> ParseStoreSpecials(std::string_view body) {
  std::vector<StoreGame> games;
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return games;
  const auto* specials = root->Find("specials");
  const auto* items = specials && specials->is_object() ? specials->Find("items") : nullptr;
  if (!items || !items->is_array()) return games;
  std::set<std::uint32_t> seen;
  for (const auto& item : items->array()) {
    if (!item.is_object() || games.size() >= 50) continue;
    const auto id = Id(item.Find("id"));
    if (!id || !*id || *id > std::numeric_limits<std::uint32_t>::max() || !seen.insert(static_cast<std::uint32_t>(*id)).second)
      continue;
    StoreGame game;
    game.appid = static_cast<std::uint32_t>(*id);
    game.name = Text(item.Find("name"));
    if (game.name.empty()) continue;
    game.discount_percent = static_cast<int>(Id(item.Find("discount_percent")).value_or(0));
    const auto final_price = Id(item.Find("final_price"));
    const auto original = Id(item.Find("original_price"));
    if (final_price) {
      game.price = *final_price == 0 ? "Free"
          : "$" + std::to_string(*final_price / 100) + "." + (*final_price % 100 < 10 ? "0" : "") +
                std::to_string(*final_price % 100);
      game.is_free = *final_price == 0;
    }
    if (original && game.discount_percent > 0)
      game.was_price = "$" + std::to_string(*original / 100) + "." + (*original % 100 < 10 ? "0" : "") +
                       std::to_string(*original % 100);
    games.push_back(std::move(game));
  }
  return games;
}

std::vector<std::uint32_t> ParseWishlistAppIds(std::string_view body) {
  std::vector<std::uint32_t> ids;
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return ids;
  const auto* payload = root->Find("response");
  const auto* items = payload && payload->is_object() ? payload->Find("items") : nullptr;
  if (!items || !items->is_array()) return ids;
  for (const auto& item : items->array()) {
    if (!item.is_object() || ids.size() >= 200) continue;
    const auto id = Id(item.Find("appid"));
    if (id && *id && *id <= std::numeric_limits<std::uint32_t>::max())
      ids.push_back(static_cast<std::uint32_t>(*id));
  }
  return ids;
}

std::vector<StoreGame> ParseStorePrices(std::string_view body, const std::vector<std::uint32_t>& appids) {
  std::vector<StoreGame> games;
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return games;
  for (std::uint32_t appid : appids) {
    const auto* entry = root->Find(std::to_string(appid));
    if (!entry || !entry->is_object()) continue;
    if (const auto* ok = entry->Find("success"); ok && ok->is_bool() && !ok->boolean()) continue;
    const auto* data = entry->Find("data");
    if (!data || !data->is_object()) continue;
    StoreGame game;
    game.appid = appid;
    game.name = Text(data->Find("name"));
    if (game.name.empty()) game.name = "App " + std::to_string(appid);
    if (const auto* free_flag = data->Find("is_free"); free_flag && free_flag->is_bool() && free_flag->boolean()) {
      game.is_free = true;
      game.price = "Free";
    }
    FillPrice(&game, data->Find("price_overview"));
    games.push_back(std::move(game));
  }
  return games;
}

std::optional<StoreGame> ParseStorePrice(std::string_view body, std::uint32_t appid) {
  auto games = ParseStorePrices(body, {appid});
  if (games.empty()) return std::nullopt;
  return games.front();
}

std::vector<NewsItem> ParseGameNews(std::string_view body) {
  std::vector<NewsItem> items;
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return items;
  const auto* news = root->Find("appnews");
  const auto* list = news && news->is_object() ? news->Find("newsitems") : nullptr;
  if (!list || !list->is_array()) return items;
  for (const auto& item : list->array()) {
    if (!item.is_object() || items.size() >= 30) continue;
    NewsItem entry;
    entry.title = Text(item.Find("title"), 200);
    entry.url = item.Find("url") && item.Find("url")->is_string() ? item.Find("url")->text() : "";
    entry.date = Id(item.Find("date")).value_or(0);
    entry.feed = Text(item.Find("feedlabel"), 64);
    if (!entry.title.empty()) items.push_back(std::move(entry));
  }
  return items;
}

std::optional<AchievementList> ParsePlayerAchievements(std::string_view body, std::uint32_t appid) {
  auto root = ParseJson(body);
  if (!root || !root->is_object()) return std::nullopt;
  const auto* stats = root->Find("playerstats");
  if (!stats || !stats->is_object()) return std::nullopt;
  AchievementList list;
  list.loaded = true;
  list.appid = appid;
  if (const auto* ok = stats->Find("success"); ok && ok->is_bool() && !ok->boolean()) {
    list.error = Text(stats->Find("error"), 200);
    if (list.error.empty()) list.error = "Steam has no achievements for this game.";
    return list;
  }
  const auto* achievements = stats->Find("achievements");
  if (achievements && achievements->is_array())
    for (const auto& item : achievements->array()) {
      if (!item.is_object() || list.items.size() >= 1000) continue;
      Achievement entry;
      entry.name = Text(item.Find("apiname"), 128);
      entry.display = Text(item.Find("name"), 200);
      if (entry.display.empty()) entry.display = entry.name;
      entry.achieved = Id(item.Find("achieved")).value_or(0) != 0;
      entry.unlock_time = Id(item.Find("unlocktime")).value_or(0);
      if (entry.display.empty()) continue;
      list.achieved_count += entry.achieved;
      list.items.push_back(std::move(entry));
    }
  std::stable_sort(list.items.begin(), list.items.end(),
                   [](const Achievement& a, const Achievement& b) { return a.achieved > b.achieved; });
  return list;
}

std::string StoreAppUrl(std::uint32_t appid) {
  return "https://store.steampowered.com/app/" + std::to_string(appid) + "/";
}
std::string StoreCartUrl() { return "https://store.steampowered.com/cart/"; }
std::string StoreWishlistUrl(std::uint64_t steamid) {
  return "https://store.steampowered.com/wishlist/profiles/" + std::to_string(steamid) + "/";
}
std::string CommunityHubUrl(std::uint32_t appid) {
  return "https://steamcommunity.com/app/" + std::to_string(appid);
}
std::string SteamChatUrl() { return "https://steamcommunity.com/chat/"; }

// ---- service ----

SocialStoreService::SocialStoreService(Config config) : config_(std::move(config)) {
  worker_ = std::thread([this] { Run(); });
}
SocialStoreService::~SocialStoreService() { Shutdown(); }
void SocialStoreService::Shutdown() {
  {
    std::lock_guard lock(mutex_);
    if (stopping_) return;
    stopping_ = true;
  }
  cancel_.store(true);
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}
void SocialStoreService::RequestFamily() {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kFamily, 0, {}, {}}); }
  wake_.notify_all();
}
void SocialStoreService::RequestFamilyAction(FamilyActionRequest request) {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kFamilyAction, 0, std::move(request), {}}); }
  wake_.notify_all();
}
void SocialStoreService::RequestStoreSpecials() {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kSpecials, 0, {}, {}}); }
  wake_.notify_all();
}
void SocialStoreService::RequestStoreSearch(std::string search) {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kSearch, 0, {}, std::move(search)}); }
  wake_.notify_all();
}
void SocialStoreService::RequestWishlist() {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kWishlist, 0, {}, {}}); }
  wake_.notify_all();
}
void SocialStoreService::RequestNews(std::uint32_t appid) {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kNews, appid, {}, {}}); }
  wake_.notify_all();
}
void SocialStoreService::RequestAchievements(std::uint32_t appid) {
  { std::lock_guard lock(mutex_); jobs_.push_back(Job{Job::Kind::kAchievements, appid, {}, {}}); }
  wake_.notify_all();
}
std::vector<FamilyInfo> SocialStoreService::PumpFamily() {
  std::lock_guard lock(mutex_);
  auto out = std::move(family_done_);
  family_done_.clear();
  return out;
}
std::vector<std::string> SocialStoreService::PumpFamilyActionErrors() {
  std::lock_guard lock(mutex_);
  auto out = std::move(family_action_done_);
  family_action_done_.clear();
  return out;
}
std::vector<StoreList> SocialStoreService::PumpStore() {
  std::lock_guard lock(mutex_);
  auto out = std::move(store_done_);
  store_done_.clear();
  return out;
}
std::vector<NewsList> SocialStoreService::PumpNews() {
  std::lock_guard lock(mutex_);
  auto out = std::move(news_done_);
  news_done_.clear();
  return out;
}
std::vector<AchievementList> SocialStoreService::PumpAchievements() {
  std::lock_guard lock(mutex_);
  auto out = std::move(achievements_done_);
  achievements_done_.clear();
  return out;
}

std::optional<std::string> SocialStoreService::Get(const std::string& url, const std::atomic<bool>& cancel) {
  HttpRequest request;
  request.method = HttpMethod::kGet;
  request.url = url;
  request.headers = {{"User-Agent", "Playden/1.0"}};
  request.timeout_ms = kTimeoutMs;
  request.max_response_bytes = kBodyLimit;
  auto response = config_.perform(request, cancel);
  if (cancel.load() || !response.ok() || response.status_code != 200) return std::nullopt;
  return std::string(response.body.begin(), response.body.end());
}
std::optional<std::string> SocialStoreService::PostForm(const std::string& url, const std::string& form,
                                                        const std::atomic<bool>& cancel, int* status,
                                                        std::string* eresult) {
  HttpRequest request;
  request.method = HttpMethod::kPost;
  request.url = url;
  request.headers = {{"User-Agent", "Playden/1.0"},
                     {"Content-Type", "application/x-www-form-urlencoded"}};
  request.body.assign(form.begin(), form.end());
  request.timeout_ms = kTimeoutMs;
  request.max_response_bytes = kBodyLimit;
  auto response = config_.perform(request, cancel);
  *status = static_cast<int>(response.status_code);
  eresult->clear();
  for (const auto& [name, value] : response.headers) {
    std::string lower = name;
    for (auto& c : lower) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (lower == "x-eresult") *eresult = value;
  }
  if (cancel.load() || !response.ok()) return std::nullopt;
  return std::string(response.body.begin(), response.body.end());
}

FamilyInfo SocialStoreService::LoadFamily(const std::atomic<bool>& cancel) {
  FamilyInfo info;
  const auto session = config_.session ? config_.session() : std::nullopt;
  if (!session || !session->steam_id || session->access_token.empty()) {
    info.loaded = true;
    info.error = "Sign in to Steam first.";
    return info;
  }
  const std::string token = Encode(session->access_token);
  auto body = Get("https://api.steampowered.com/IFamilyGroupsService/GetFamilyGroupForUser/v1/?access_token=" +
                      token + "&steamid=" + std::to_string(session->steam_id) +
                      "&include_family_group_response=1",
                  cancel);
  if (!body) { info.loaded = true; info.error = "Steam couldn't be reached. Try again."; return info; }
  auto parsed = ParseFamilyInfo(*body);
  if (!parsed) { info.loaded = true; info.error = "Steam sent a family answer Playden can't read."; return info; }
  info = std::move(*parsed);
  if (info.family_groupid) {
    if (auto shared_body = Get("https://api.steampowered.com/IFamilyGroupsService/GetSharedLibraryApps/v1/"
                               "?access_token=" + token +
                                   "&family_groupid=" + std::to_string(info.family_groupid) +
                                   "&include_own=0&include_excluded=0&max_apps=5000",
                               cancel)) {
      if (auto shared = ParseSharedLibraryApps(*shared_body)) {
        for (auto& app : shared->apps) {
          if (app.exclude_reason != 0) continue;
          ++info.shared_total;
          if (info.shared_apps.size() < 200) info.shared_apps.push_back(std::move(app));
        }
      }
    }
  }
  return info;
}

std::string SocialStoreService::DoFamilyAction(const FamilyActionRequest& request,
                                               const std::atomic<bool>& cancel) {
  const auto session = config_.session ? config_.session() : std::nullopt;
  if (!session || !session->steam_id || session->access_token.empty()) return "Sign in to Steam first.";
  std::string method;
  std::string form = "access_token=" + Encode(session->access_token);
  const auto add = [&](const char* key, const std::string& value) { form += "&" + std::string(key) + "=" + Encode(value); };
  switch (request.action) {
    case FamilyAction::kCreate:
      method = "CreateFamilyGroup";
      add("name", request.name.empty() ? "Family" : request.name);
      break;
    case FamilyAction::kInvite:
      method = "InviteToFamilyGroup";
      add("family_groupid", std::to_string(request.family_groupid));
      add("receiver_steamid", std::to_string(request.steamid));
      add("receiver_role", std::to_string(request.role ? request.role : 1));
      break;
    case FamilyAction::kJoin:
      method = "JoinFamilyGroup";
      add("family_groupid", std::to_string(request.family_groupid));
      break;
    case FamilyAction::kRemove:
      method = "RemoveFromFamilyGroup";
      add("family_groupid", std::to_string(request.family_groupid));
      add("steamid_to_remove", std::to_string(request.steamid));
      break;
    case FamilyAction::kCancelInvite:
      method = "CancelFamilyGroupInvite";
      add("family_groupid", std::to_string(request.family_groupid));
      add("steamid_to_cancel", std::to_string(request.steamid));
      break;
    case FamilyAction::kRename:
      method = "ModifyFamilyGroupDetails";
      add("family_groupid", std::to_string(request.family_groupid));
      add("name", request.name);
      break;
    case FamilyAction::kDelete:
      method = "DeleteFamilyGroup";
      add("family_groupid", std::to_string(request.family_groupid));
      break;
  }
  int status = 0;
  std::string eresult;
  auto body = PostForm("https://api.steampowered.com/IFamilyGroupsService/" + method + "/v1/", form, cancel,
                       &status, &eresult);
  if (config_.log)
    config_.log("family action=" + method + " http=" + std::to_string(status) +
                (eresult.empty() ? "" : " eresult=" + eresult));
  if (!body) return "Steam couldn't be reached. Nothing was changed.";
  if (status == 200 && (eresult.empty() || eresult == "1")) return {};
  // Steam often wants a Steam Guard / email confirmation for family changes.
  return "Steam refused that (result " + (eresult.empty() ? std::to_string(status) : eresult) +
         "). It may need confirmation in the Steam app or email, or a cooldown may apply.";
}

StoreList SocialStoreService::LoadStore(Job::Kind kind, const std::string& search,
                                        const std::atomic<bool>& cancel) {
  StoreList list;
  list.loaded = true;
  if (kind == Job::Kind::kSpecials) {
    list.kind = "specials";
    auto body = Get("https://store.steampowered.com/api/featuredcategories/?cc=us&l=english", cancel);
    if (!body) { list.error = "Steam Store couldn't be reached."; return list; }
    list.games = ParseStoreSpecials(*body);
    if (list.games.empty()) list.error = "No specials came back from Steam.";
    return list;
  }
  if (kind == Job::Kind::kSearch) {
    list.kind = "search";
    list.search = search;
    auto body = Get("https://store.steampowered.com/api/storesearch/?term=" + Encode(search) +
                        "&l=english&cc=us",
                    cancel);
    if (!body) { list.error = "Steam Store couldn't be reached."; return list; }
    list.games = ParseStoreSearch(*body);
    if (list.games.empty()) list.error = "No store games match \"" + search + "\".";
    return list;
  }
  list.kind = "wishlist";
  const auto session = config_.session ? config_.session() : std::nullopt;
  if (!session || !session->steam_id) { list.error = "Sign in to Steam first."; return list; }
  auto body = Get("https://api.steampowered.com/IWishlistService/GetWishlist/v1/?steamid=" +
                      std::to_string(session->steam_id) + "&access_token=" + Encode(session->access_token),
                  cancel);
  if (!body) { list.error = "Steam couldn't be reached for your wishlist."; return list; }
  auto ids = ParseWishlistAppIds(*body);
  if (ids.empty()) { list.error = "Your wishlist is empty (or private on Steam)."; return list; }
  if (ids.size() > 50) ids.resize(50);
  std::string joined;
  for (std::uint32_t id : ids) { if (!joined.empty()) joined += ","; joined += std::to_string(id); }
  auto prices = Get("https://store.steampowered.com/api/appdetails?appids=" + joined +
                        "&cc=us&l=english&filters=basic,price_overview",
                    cancel);
  if (prices) list.games = ParseStorePrices(*prices, ids);
  if (list.games.empty()) {
    for (std::uint32_t id : ids) list.games.push_back({id, "App " + std::to_string(id), {}, {}, 0, false, false, true});
  }
  for (auto& game : list.games) game.wishlisted = true;
  return list;
}

void SocialStoreService::Run() {
  for (;;) {
    Job job;
    {
      std::unique_lock lock(mutex_);
      wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
      if (stopping_) return;
      job = std::move(jobs_.front());
      jobs_.pop_front();
    }
    switch (job.kind) {
      case Job::Kind::kFamily: {
        auto info = LoadFamily(cancel_);
        std::lock_guard lock(mutex_);
        family_done_.push_back(std::move(info));
        break;
      }
      case Job::Kind::kFamilyAction: {
        auto error = DoFamilyAction(job.family, cancel_);
        std::lock_guard lock(mutex_);
        family_action_done_.push_back(std::move(error));
        break;
      }
      case Job::Kind::kSpecials:
      case Job::Kind::kSearch:
      case Job::Kind::kWishlist: {
        auto list = LoadStore(job.kind, job.search, cancel_);
        std::lock_guard lock(mutex_);
        store_done_.push_back(std::move(list));
        break;
      }
      case Job::Kind::kNews: {
        NewsList list;
        list.loaded = true;
        list.appid = job.appid;
        auto body = Get("https://api.steampowered.com/ISteamNews/GetNewsForApp/v2/?appid=" +
                            std::to_string(job.appid) + "&count=20&maxlength=0",
                        cancel_);
        if (!body) list.error = "Steam news couldn't be reached.";
        else {
          list.items = ParseGameNews(*body);
          if (list.items.empty()) list.error = "No news for this game on Steam.";
        }
        std::lock_guard lock(mutex_);
        news_done_.push_back(std::move(list));
        break;
      }
      case Job::Kind::kAchievements: {
        AchievementList list;
        list.loaded = true;
        list.appid = job.appid;
        const auto session = config_.session ? config_.session() : std::nullopt;
        if (!session || !session->steam_id) {
          list.error = "Sign in to Steam first.";
        } else {
          auto body = Get("https://api.steampowered.com/ISteamUserStats/GetPlayerAchievements/v1/?appid=" +
                              std::to_string(job.appid) + "&steamid=" + std::to_string(session->steam_id) +
                              "&l=english&access_token=" + Encode(session->access_token),
                          cancel_);
          if (!body) list.error = "Steam achievements couldn't be reached.";
          else if (auto parsed = ParsePlayerAchievements(*body, job.appid)) list = std::move(*parsed);
          else list.error = "Steam sent achievements Playden can't read.";
        }
        std::lock_guard lock(mutex_);
        achievements_done_.push_back(std::move(list));
        break;
      }
    }
  }
}

}  // namespace playden::steam
