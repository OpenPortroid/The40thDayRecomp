// From the repo root: clang++ -std=c++23 -Iport/src tools/checkpoint_test.cpp -o work/checkpoint_test.exe
#include "campaign_checkpoints.h"
#include "checkpoint_transition.h"

#include <array>
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>

namespace cp = ao2::checkpoints;
namespace fs = std::filesystem;

int main()
{
  assert(cp::StoryDestination(5, "06_00") == "08_00");
  assert(cp::StoryDestination(8, "09_00").empty());
  assert(cp::StoryDestination(9, "") == "06_00");
  assert(cp::StoryDestination(7, "").empty());
  assert(cp::StoryDestination(5, "05_04").empty());
  assert(cp::StoryDestination(9, "09_02").empty());
  const auto game = fs::path("port/assets");
  const auto user = fs::temp_directory_path() / ("ao40_cp_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(!fs::exists(user));
  const auto disc = cp::List(game, user);
  assert(disc.size() == 72);
  for (const auto &id : disc)
    assert(cp::Installed(game, user, id));
  for (auto id : {"00_00", "00_01", "00_02", "00_03", "00_04", "00_05", "99_99", "../01_00", "01__1", "01_0000", ""})
    assert(!cp::Installed(game, user, id));

  auto packages = user / "0000000000000000/454108D8/00000002";
  for (auto name : {"installed", "staging.tmp"})
  {
    auto dir = packages / name / "AO3Game/Checkpoints";
    fs::create_directories(dir);
    std::ofstream(dir / "01_00").put('x');
    std::ofstream(dir / "00_05").put('x');
    std::ofstream(dir / "08__1").put('x');
    std::ofstream(dir / (dir == packages / "installed/AO3Game/Checkpoints" ? "08_01" : "09_01")).put('x');
    fs::create_directory(dir / "08_02");
  }
  assert(cp::List(game, user).size() == 73);
  assert(cp::Installed(game, user, "08_01"));
  assert(!cp::Installed(game, user, "09_01"));
  assert(!cp::Installed(game, user, "08_02"));
  assert(!cp::StoryInstalled(game, user));
  const auto content = packages / "installed/AO3Game";
  for (auto id : {"08_00", "08_05", "09_00", "09_022"})
    std::ofstream(content / "Checkpoints" / id).put('x');
  fs::create_directories(content / "CookedXenon");
  for (auto map : {"10_map_world.xxx", "10_map_permanent.xxx", "09_map_world.xxx"})
    std::ofstream(content / "CookedXenon" / map).put('x');
  assert(!cp::StoryInstalled(game, user)); // incomplete installation
  std::ofstream(content / "CookedXenon/09_map_permanent.xxx").put('x');
  assert(cp::StoryInstalled(game, user));
  fs::rename(packages / "installed", packages / "installing.tmp");
  assert(!cp::StoryInstalled(game, user));
  fs::remove_all(user);

  using Votes = cp::StoryVotes;
  // Replay the two records in opposite orders, as host and guest.
  for (unsigned flags = 0; flags < 16; ++flags)
  {
    auto host = (flags & 3) == 3 ? Votes::kYes : Votes::kNo;
    auto guest = (flags & 12) == 12 ? Votes::kYes : Votes::kNo;
    Votes a{}, b{};
    a.Replay(0, 16, host);
    b.Replay(1, 16, guest);
    assert(!a.Agreed(20) && !b.Agreed(20));
    a.Replay(1, 16, guest);
    b.Replay(0, 16, host);
    assert(a.Agreed(20) == (flags == 15));
    assert(b.Agreed(20) == a.Agreed(20));
  }
  Votes votes{};
  votes.Replay(0, 16, Votes::kYes);
  votes.Replay(0, 32, Votes::kYes);
  votes.Replay(1, 32, 255); // ordinary input
  votes.Replay(1, UINT32_MAX, Votes::kYes);
  assert(!votes.Agreed(36));
  votes.Replay(1, 32, Votes::kYes);
  assert(votes.Agreed(36));
  votes.Replay(1, 37, Votes::kNo);
  votes.Replay(1, 32, Votes::kYes); // stale retransmission
  assert(!votes.Agreed(40));
  votes.Replay(1, 48, Votes::kYes);
  assert(votes.Agreed(50));
  assert(!votes.Agreed(100)); // host stopped confirming
  votes = {};
  votes.Replay(1, 1, Votes::kYes);
  assert(!votes.Agreed(2));

  std::string url = "Checkpoint?text=CheckpointToLoad=ignored?checkpointTOload=01_00?x=1";
  auto option = cp::FindOption(url);
  assert(!option.duplicate && url.substr(option.value, option.length) == "01_00");
  url.replace(option.value, option.length, "02_051");
  assert(url == "Checkpoint?text=CheckpointToLoad=ignored?checkpointTOload=02_051?x=1");
  assert(cp::FindOption(url + "?CheckpointToLoad=01_00").duplicate);
  assert(cp::FindOption("Checkpoint?text=CheckpointToLoad=01_00").value == std::string::npos);
  assert(cp::FindOption("Checkpoint?CheckpointToLoad=?x").length == 0);

  std::array<uint8_t, 1024> mem{};
  auto load = [](const uint8_t *base, uint32_t at) {
    uint32_t n;
    std::memcpy(&n, base + at, 4);
    return n;
  };
  auto readable = [&](const uint8_t *, uint32_t at, uint32_t n) {
    return at && at < mem.size() && n <= mem.size() - at;
  };
  constexpr uint32_t actor = 16;
  auto valid = [&] { return !cp::TransitionError(mem.data(), actor, load, readable); };
  auto field = [&](int offset, uint32_t ptr, uint32_t size, uint32_t max) {
    uint32_t data[] = {ptr, size, max};
    std::memcpy(mem.data() + actor + offset, data, sizeof(data));
  };
  assert(valid());
  assert(cp::TransitionError(mem.data(), 600, load, readable));
  for (int offset : {528, 540})
  {
    field(offset, 0, 3, 3);
    assert(!valid());
    field(offset, 1023, 3, 3);
    assert(!valid());
    field(offset, 700, 3, 2);
    assert(!valid());
    field(offset, 700, 3, 3);
    std::memcpy(mem.data() + 700, "abc", 3);
    assert(!valid());
    mem[702] = 0;
    assert(valid());
    field(offset, 961, 100, 100);
    assert(valid()); // guest reads at most 63 bytes
  }
  field(472, 1020, 2, 2);
  assert(!valid());
  field(472, 800, 2, 1);
  assert(!valid());
  field(472, 800, 0x40000000, 0x40000000);
  assert(!valid());
  field(472, 800, 2, 2);
  assert(valid());
  std::cout << "PASS 72 campaign checkpoints, DLC, online story votes, travel options and transition metadata\n";
}
