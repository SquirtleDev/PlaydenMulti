// SPDX-License-Identifier: GPL-3.0-or-later
#include "stores/profile_store.h"
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sys/stat.h>
namespace fs=std::filesystem; using namespace playden::profiles;
static std::string Read(fs::path p){std::ifstream f(p);return std::string(std::istreambuf_iterator<char>(f),{});}
static void Write(fs::path p,std::string v){fs::create_directories(p.parent_path());std::ofstream f(p);f<<v;}
int main(){auto root=fs::canonical(fs::temp_directory_path())/"playden-profile-test";fs::remove_all(root);fs::create_directories(root);
 Write(root/"session.v1","steam-A");Write(root/"epic/session","epic-A");Write(root/"gog/session","gog-A");
 ProfileStore ps(root.string());std::string err;
 assert(ps.EnsureMigrated(Store::kSteam,"Main",&err));assert(ps.EnsureMigrated(Store::kEpic,"EpicMain",&err));assert(ps.EnsureMigrated(Store::kGog,"GogMain",&err));
 assert(Read(root/"session.v1")=="steam-A");assert(Read(root/"profiles/steam/profile-1/session.v1")=="steam-A");
 struct stat st{};assert(stat((root/"profiles/steam/profile-1/session.v1").c_str(),&st)==0&&(st.st_mode&0777)==0600);
 // AddEmpty reuses an empty slot (no Account N+1 every press); filled slots unlimited
 auto first_empty=ps.AddEmpty(Store::kSteam,&err);assert(ps.AddEmpty(Store::kSteam,&err)==first_empty);
 std::string last=first_empty;
 for(int i=0;i<20;i++){assert(ps.SwitchTo(Store::kSteam,last,&err));Write(root/"session.v1","steam-fill-"+std::to_string(i));assert(ps.SnapshotActive(Store::kSteam,last,"Fill",&err));last=ps.AddEmpty(Store::kSteam,&err);}
 assert(ps.List(Store::kSteam).size()>=21);
 // switch to empty, login B, snapshot, switch back (rotation saved)
 assert(ps.SwitchTo(Store::kSteam,last,&err));assert(!fs::exists(root/"session.v1"));
 Write(root/"session.v1","steam-B");assert(ps.SnapshotActive(Store::kSteam,last,"Second",&err));
 assert(ps.SwitchTo(Store::kSteam,"profile-1",&err));assert(Read(root/"session.v1")=="steam-A");
 assert(ps.SwitchTo(Store::kSteam,last,&err));assert(Read(root/"session.v1")=="steam-B");
 // per-store independence
 assert(Read(root/"epic/session")=="epic-A");assert(ps.ActiveId(Store::kEpic)=="profile-1");
 // corrupt/empty target treated as empty login slot, previous preserved in its slot
 auto empty=ps.AddEmpty(Store::kEpic,&err);Write(root/"profiles/epic"/empty/"session","");
 assert(ps.SwitchTo(Store::kEpic,empty,&err));assert(Read(root/"profiles/epic/profile-1/session")=="epic-A");
 assert(ps.SwitchTo(Store::kEpic,"profile-1",&err));assert(Read(root/"epic/session")=="epic-A");
 // remove non-active only
 assert(!ps.Remove(Store::kSteam,last,&err));assert(ps.SwitchTo(Store::kSteam,"profile-1",&err));assert(ps.Remove(Store::kSteam,last,&err));
 // Reconcile: active empty slot + stale copy of another slot -> stale deleted; new login kept
 auto rec=ps.AddEmpty(Store::kGog,&err);assert(ps.SwitchTo(Store::kGog,rec,&err));assert(!fs::exists(root/"gog/session"));
 Write(root/"gog/session","gog-A");ps.ReconcileActive(Store::kGog);assert(!fs::exists(root/"gog/session"));
 Write(root/"gog/session","gog-NEW");ps.ReconcileActive(Store::kGog);assert(Read(root/"gog/session")=="gog-NEW");
 // account_key round-trips through index (merged library), old lines parse as 0
 assert(ps.SwitchTo(Store::kSteam,"profile-1",&err));Write(root/"session.v1","steam-A");
 assert(ps.SnapshotActive(Store::kSteam,"profile-1","Main",&err,76561198000000000ULL));
 bool key_ok=false;for(auto&slot:ps.List(Store::kSteam))if(slot.id=="profile-1")key_ok=slot.account_key==76561198000000000ULL;
 assert(key_ok);
 // SetAccountKey backfills a pre-account_key slot and persists; rejects 0/unknown
 assert(!ps.SetAccountKey(Store::kSteam,"profile-1",0,&err));
 assert(!ps.SetAccountKey(Store::kSteam,"profile-999",123,&err));
 assert(ps.SetAccountKey(Store::kEpic,"profile-1",424242,&err));
 bool backfilled=false;for(auto&slot:ps.List(Store::kEpic))if(slot.id=="profile-1")backfilled=slot.account_key==424242;
 assert(backfilled);
 // 3+ Steam accounts: add/sign-in/switch preserves every login, unlimited
 {
   auto root3=fs::canonical(fs::temp_directory_path())/"playden-profile-test3";fs::remove_all(root3);fs::create_directories(root3);
   Write(root3/"session.v1","steam-one");
   ProfileStore ps3(root3.string());
   assert(ps3.EnsureMigrated(Store::kSteam,"One",&err));
   auto second=ps3.AddEmpty(Store::kSteam,&err);assert(ps3.SwitchTo(Store::kSteam,second,&err));
   assert(!fs::exists(root3/"session.v1"));  // empty slot = sign-in prompt state
   Write(root3/"session.v1","steam-two");assert(ps3.SnapshotActive(Store::kSteam,second,"Two",&err));
   auto third=ps3.AddEmpty(Store::kSteam,&err);assert(third!=second);
   assert(ps3.SwitchTo(Store::kSteam,third,&err));Write(root3/"session.v1","steam-three");
   assert(ps3.SnapshotActive(Store::kSteam,third,"Three",&err));
   assert(ps3.List(Store::kSteam).size()==3);
   assert(ps3.SwitchTo(Store::kSteam,"profile-1",&err));assert(Read(root3/"session.v1")=="steam-one");
   assert(ps3.SwitchTo(Store::kSteam,second,&err));assert(Read(root3/"session.v1")=="steam-two");
   assert(ps3.SwitchTo(Store::kSteam,third,&err));assert(Read(root3/"session.v1")=="steam-three");
 }
 std::printf("profile_store ok\n");return 0;}
