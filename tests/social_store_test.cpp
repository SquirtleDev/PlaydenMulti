// SPDX-License-Identifier: GPL-3.0-or-later
#include "steam/backend/social_store.h"

#include <cassert>
#include <iostream>

using namespace playden::steam;

int main() {
  auto family = ParseFamilyInfo(
      R"({"response":{"family_groupid":"123","role":1,"pending_group_invites":[{"family_groupid":"9","inviter_steamid":"76561198000000001","role":1,"awaiting_2fa":true}],"family_group":{"name":"Home","free_spots":3,"members":[{"steamid":"76561198000000002","role":1}],"pending_invites":[{"steamid":"76561198000000003","role":2}]}}})");
  assert(family && family->family_groupid == 123 && family->name == "Home" && family->free_spots == 3);
  assert(family->members.size() == 1 && family->pending_invites.size() == 1);
  assert(family->invites_for_me.size() == 1 && family->invites_for_me[0].awaiting_2fa);
  assert(!ParseFamilyInfo("nope"));

  auto search = ParseStoreSearch(
      R"({"total":2,"items":[{"id":10,"name":"Game A","price":{"currency":"USD","initial":1999,"final":999}},{"id":11,"name":"Free B","price":{"final":0}}]})");
  assert(search.size() == 2 && search[0].price == "$9.99" && search[1].is_free);

  auto specials = ParseStoreSpecials(
      R"({"specials":{"items":[{"id":20,"name":"Sale","discount_percent":75,"original_price":4000,"final_price":1000}]}})");
  assert(specials.size() == 1 && specials[0].discount_percent == 75 && specials[0].price == "$10.00" &&
         specials[0].was_price == "$40.00");

  auto wishlist = ParseWishlistAppIds(R"({"response":{"items":[{"appid":30},{"appid":31}]}})");
  assert(wishlist.size() == 2 && wishlist[0] == 30);

  auto prices = ParseStorePrices(
      R"({"30":{"success":true,"data":{"name":"Wish","is_free":false,"price_overview":{"final_formatted":"$4.99","initial_formatted":"$9.99","discount_percent":50}}}})",
      {30});
  assert(prices.size() == 1 && prices[0].price == "$4.99" && prices[0].discount_percent == 50);

  auto news = ParseGameNews(
      R"({"appnews":{"newsitems":[{"title":"Patch 1","url":"https://example.com","date":1700000000,"feedlabel":"Steam"}]}})");
  assert(news.size() == 1 && news[0].title == "Patch 1");

  auto achievements = ParsePlayerAchievements(
      R"({"playerstats":{"success":true,"achievements":[{"apiname":"A","name":"First","achieved":1,"unlocktime":5},{"apiname":"B","name":"Second","achieved":0}]}})",
      10);
  assert(achievements && achievements->items.size() == 2 && achievements->achieved_count == 1 &&
         achievements->items[0].achieved);

  assert(StoreAppUrl(10) == "https://store.steampowered.com/app/10/");
  std::cout << "social store tests passed\n";
  return 0;
}
