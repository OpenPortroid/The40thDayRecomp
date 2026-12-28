#include "mp_ui.h"
#include "../../src/mp_launch.h"
#include "mp_mouse.h"
#include "guest_call.h"
#include "ue3_reflect.h"
#include "steam_net.h"
#include "ea_server.h"
#include <cstring>
#include <bit>
#include <rex/system/kernel_state.h>
#include "action_keys.h"
#include "aspect_ratio.h"
#include "shooter_keys.h"
#include "game_language.h"
#include "keyboard_prompts.h"
#include "perf_host.h"
#include "ui_theme.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <rex/logging.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>
#include <rex/ui/window_listener.h>
#include <rex/ui/windowed_app_context.h>
#include <vector>
#include <windows.h>

#include "menu_settings.h"

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using rex::cvar::GetFlagByName;

using Mouse = rex::ui::MouseEvent;
rex::ui::Window *window;
bool russian = false;
const char *L(const char *en, const char *ru) { return russian ? ru : en; }

// Center the guest frame in the host window. Scaleform fills this frame
// with its 1280x720 stage, cropping the edges on other aspect ratios.
struct View {
  float scale, left, top;
  View(float w, float h)
      : scale(std::max(.001f, std::min(w / ao2::aspect::GuestWidth(), h / ao2::aspect::GuestHeight()))),
        left((w - 1280 * scale) / 2), top((h - 720 * scale) / 2) {}
};
void MouseLook(bool active) {
  using Fn = void (*)(uint32_t);
  static auto set = reinterpret_cast<Fn>(GetProcAddress(
      GetModuleHandleW(L"rexruntime.dll"), "rex_input_set_mouse_look"));
  if (set)
    set(active);
}
struct Row {
  float x, y, alpha;
  unsigned vertices;
};
std::vector<Row> frame, rows;
std::mutex lock;
std::atomic<bool> visible{}, settings{};
int target = -1, selected = -1;
// Only the viewport thread may inspect guest movies.
std::atomic<bool> checkDialog{}, dialogPlaying{};
bool confirm{};
uint16_t pending{};
Clock::time_point deadline{}, next{}, release{}, lastMenu{};
uint16_t held = 0;

int lastStep = -1;
constexpr uint16_t up = 1, down = 2, accept = 0x1000, back = 0x2000;
bool Main() {
  return rows.size() == 8 && rows[0].vertices == 60 && rows[5].vertices == 42;
}

void Cancel() {
  target = lastStep = -1;
  held = pending = 0;
  confirm = false;
}

bool optionsActive = false;
int cursorX = -1, cursorY = -1;
bool moved = false, clicked = false;
int wheel = 0;

void SteamRooms() {
  using namespace ao2::steam;
  ImGui::TextColored({1, .72f, .2f, 1}, "STEAM   /   VERSUS + EXTRACTION");
  if (!Running()) {
    ImGui::TextWrapped("%s", L("Sign in to Steam and restart.", "Войдите в Steam и перезапустите игру."));
    return;
  }
  auto roster = MpMembers();
  if (!roster.empty()) {
    ImGui::Text("%s (%d)", L("Steam lobby", "Лобби Steam"), int(roster.size()));
    for (const auto &member : roster) {
      ImGui::PushID(std::to_string(member.id).c_str());
      if (ImGui::SmallButton(L("Profile", "Профиль"))) OpenProfile(member.id);
      ImGui::SameLine();
      ImGui::Text("%s%s", member.host ? L("Host · ", "Хост · ") : "", member.name.c_str());
      ImGui::PopID();
    }
  }
  if (ao2::ea::MpServer()) {
    auto entry = MpEntryState();
    if (entry == MpEntry::Failed)
      ImGui::TextWrapped("%s", L("Auto join timed out. Use Browse or rejoin the lobby.",
                                "Время автовхода истекло. Откройте Browse или войдите в лобби заново."));
    else if (entry == MpEntry::Idle)
      ImGui::TextWrapped("%s", L("Connected through the game browser.", "Подключено через поиск игры."));
    else if (entry == MpEntry::Read)
      ImGui::TextWrapped("%s", L("Match invitation accepted.", "Приглашение в матч принято."));
    else
      ImGui::TextWrapped("%s", L("Joining the match…", "Подключение к матчу…"));
    if (ImGui::Button(L("Leave Steam lobby", "Выйти из лобби Steam"))) LeaveMpRoom();
    return;
  }
  const auto host = ao2::ea::LocalMpRoom();
  if (host.gid) {
    ImGui::Text("%s   %d/%d   %s", host.mode.c_str(), host.players, host.capacity, JoinCode().c_str());
    static bool waiting = false;
    if (ImGui::Button(L("Invite friends", "Пригласить друзей"))) waiting = !InviteFriends();
    ImGui::SameLine();
    if (ImGui::Button(L("Copy code", "Скопировать код"))) ImGui::SetClipboardText(JoinCode().c_str());
    if (waiting) ImGui::TextDisabled("%s", L("Lobby starting. Retry shortly.", "Лобби создаётся. Повторите позже."));
    return;
  }
  static bool first = true;
  if (first) {
    RefreshLobbies();
    first = false;
  }
  ImGui::TextWrapped("%s", L("Host a match in the game or choose a Steam lobby here.",
                            "Создайте матч в игре или выберите лобби Steam здесь."));
  auto q = QuickState();
  auto c = CodeJoinState();
  bool busy = q == QuickStatus::Searching || q == QuickStatus::Joining || c == CodeJoin::kKnocking;
  if (busy && ImGui::Button(L("Cancel", "Отмена"))) LeaveMpRoom();
  ImGui::BeginDisabled(busy);
  if (ImGui::Button(L("Quick match", "Быстрая игра"))) QuickMatch("");
  ImGui::SameLine();
  if (ImGui::Button("Versus")) QuickMatch("VERSUS");
  ImGui::SameLine();
  if (ImGui::Button("Extraction")) QuickMatch("EXTRACTION");
  ImGui::SameLine();
  ImGui::BeginDisabled(Refreshing());
  if (ImGui::Button(L("Refresh", "Обновить"))) RefreshLobbies();
  ImGui::EndDisabled();
  static char code[32] = {};
  static bool invalid = false;
  ImGui::SetNextItemWidth(160);
  bool enter = ImGui::InputTextWithHint("##mpcode", "ABC-DEFG", code, sizeof(code), ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::SameLine();
  if (ImGui::Button(L("Join by code", "Войти по коду")) || enter) invalid = !JoinByCode(code);
  int available = 0;
  for (const auto &room : Lobbies()) {
    if (!room.versus || room.own || room.joined || room.build != kProtocol ||
        room.in_game || room.players < 1 || room.players >= room.max) continue;
    ++available;
    ImGui::PushID(std::to_string(room.id).c_str());
    if (ImGui::Button(L("Join", "Войти"))) JoinLobby(room.id);
    ImGui::SameLine();
    auto ping = room.ping < 0 ? "?" : std::to_string(room.ping);
    ImGui::TextWrapped("%s   %s   %s   %d/%d   %s ms", room.name.c_str(), room.mode.c_str(),
                       room.map.c_str(), room.players, room.max, ping.c_str());
    ImGui::PopID();
  }
  ImGui::EndDisabled();
  const char *status = nullptr;
  if (busy || Refreshing()) status = L("Searching…", "Поиск…");
  else if (invalid || c == CodeJoin::kOwnCode) status = L("Check the host code.", "Проверьте код хозяина.");
  else if (c == CodeJoin::kFull) status = L("Lobby full.", "В лобби нет мест.");
  else if (q == QuickStatus::Failed || c == CodeJoin::kNoGame || c == CodeJoin::kNoAnswer)
    status = L("Lobby unavailable. Retry or refresh.", "Лобби недоступно. Обновите список.");
  else if (!available) status = L("No open rooms.", "Открытых лобби нет.");
  if (status) ImGui::TextWrapped("%s", status);
}

bool Settings() {
  static bool entering = false;
  const auto entry = ao2::steam::MpEntryState();
  if (entry == ao2::steam::MpEntry::Read && entering) {
    entering = false;
    settings = false;
    return false;
  }
  entering = entry == ao2::steam::MpEntry::Waiting || entry == ao2::steam::MpEntry::Notified ||
             ao2::steam::QuickState() == ao2::steam::QuickStatus::Joining;
  const auto size = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowBgAlpha(.98f);
  ImGui::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always,
                          {.5f, .5f});
  ImGui::SetNextWindowSize(
      {std::min(640.f, size.x * .94f), std::min(660.f, size.y * .94f)});
  ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(23, 19, 18, 249));
  ImGui::PushStyleColor(ImGuiCol_Button, ao2::ui::kBloodInk);
  ImGui::PushStyleColor(ImGuiCol_SliderGrab, ao2::ui::kEmber);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(69, 58, 50, 245));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(190, 138, 68, 240));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(155, 40, 29, 255));
  ImGui::PushStyleColor(ImGuiCol_CheckMark, ao2::ui::kEmber);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {22, 18});
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10, 10});
  ImGui::Begin("##versus-settings", nullptr,
               ImGuiWindowFlags_NoDecoration |
                   ImGuiWindowFlags_NoSavedSettings);
  ImGui::TextColored(
      {1, .72f, .2f, 1}, "%s",
      "STEAM");
  ImGui::SameLine(ImGui::GetWindowWidth() - 54);
  ImGui::TextDisabled("F1");
  ImGui::Separator();
  SteamRooms();
  if (ImGui::Button(L("CLOSE", "ЗАКРЫТЬ"), {130, 36}) ||
      ImGui::IsKeyPressed(ImGuiKey_Escape, false))
    settings = false;
  ImGui::End();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor(7);
  return settings;
}

class Listener : public rex::ui::WindowInputListener {
  bool Ready() { return visible && window->HasFocus() && !ao2::menu::IsOpen(); }
  void Point(Mouse &e, bool click) {
    if (!Ready())
      return;
    std::lock_guard guard(lock);
    View view(window->GetActualPhysicalWidth(),
              window->GetActualPhysicalHeight());
    const float x = (e.x() - view.left) / view.scale;
    const float y = (e.y() - view.top) / view.scale;
    if (optionsActive) {
      cursorX = int(x);
      cursorY = int(y);
      moved = true;
      clicked |= click;
      return;
    }
    if (!click && (confirm || pending))
      return;
    if (Main() && click && y >= 580 && y <= 630) {
      Cancel();
      if (x >= 165 && x < 310)
        pending = accept;
      else if (x >= 390 && x < 630)
        pending = 0x4000;
      else if (x >= 655 && x < 930)
        pending = 0x8000;
      else if (x >= 945 && x < 1100)
        pending = back;
      deadline = Clock::now() + 300ms;
      return;
    }
    for (int i = 0; i < int(rows.size()); ++i) {
      auto &r = rows[i];
      // Split adjoining labels halfway between their baselines. Pause
      // rows can be closer together than the front-end's 33 pixel boxes.
      const float top = i ? (rows[i - 1].y + r.y) * .5f + 18 : r.y - 4;
      const float bottom = i + 1 < int(rows.size()) ?
          (r.y + rows[i + 1].y) * .5f + 18 : r.y + 40;
      if (x >= r.x - 25 && x <= r.x + std::max(175.f, r.vertices * 3.2f) &&
          y >= std::max(top, r.y - 10) && y < std::min(bottom, r.y + 46)) {
        if (target != i) lastStep = -1;
        target = i;
        confirm = click;
        deadline = Clock::now() + 1800ms;
        return;
      }
    }
    Cancel();
  }
  void Press(uint16_t button) {
    std::lock_guard guard(lock);
    Cancel();
    pending = button;
    deadline = Clock::now() + 300ms;
  }
  void OnMouseMove(Mouse &e) override { Point(e, false); }
  void OnMouseDown(Mouse &e) override {
    if (!Ready())
      return;
    if (e.button() == Mouse::Button::kLeft)
      Point(e, true);
    else if (e.button() == Mouse::Button::kRight)
      Press(back);
    else
      return;
    e.set_handled(true);
  }
  void OnMouseWheel(Mouse &e) override {
    if (!Ready() || !e.scroll_y())
      return;
    {
      std::lock_guard guard(lock);
      if (optionsActive) {
        wheel += e.scroll_y() > 0 ? 1 : -1;
        e.set_handled(true);
        return;
      }
    }
    Press(e.scroll_y() > 0 ? up : down);
    e.set_handled(true);
  }
  void OnKeyDown(rex::ui::KeyEvent &e) override {
    if (Ready() && int(e.virtual_key()) == 27 && !e.prev_state()) {
      Press(back);
      e.set_handled(true);
    }
  }
} listener;
} // namespace

namespace {
bool FriendsWindow(bool invite = false);
bool MpGuide(bool invite);

bool InMatchLobby(uint8_t *base) {
  // Ao3Lobby remains loaded after the match starts. TU3 stores
  // AO3MPPlayerController.bIsInLobby in the high bit at +0x60c.
  const auto controller = mp_mouse::LocalController();
  return controller && ao2::ue3::IsLive(base, controller) &&
         ao2::ue3::IsReadableRange(base, controller + 0x60c, 4) &&
         (ao2::guest::LoadU32(base, controller + 0x60c) & 0x80000000u);
}

std::mutex lanJoinLock;
ao2::steam::MpInvite lanJoin;
Clock::time_point lanJoinUntil{};

bool ReadLanJoin(ao2::steam::MpInvite &out) {
  std::lock_guard guard(lanJoinLock);
  if (Clock::now() >= lanJoinUntil) return false;
  out = lanJoin;
  return true;
}

bool LanOfferWindow(uint64_t id) {
  const auto offer = ao2::ea::CurrentLanInvitation();
  if (offer.id != id) return false;
  const auto size = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
  ImGui::SetNextWindowSize({std::min(500.f, size.x * .91f), 0});
  ImGui::Begin("##lan_offer", nullptr, ImGuiWindowFlags_NoDecoration |
               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
  ImGui::TextColored({1, .72f, .2f, 1}, "%s", L("LAN  /  MATCH INVITE", "LAN  /  ПРИГЛАШЕНИЕ В МАТЧ"));
  ImGui::Separator();
  ImGui::TextWrapped(L("%s invites you to a match.", "%s приглашает вас в матч."), offer.host.c_str());
  ImGui::Spacing();
  bool close = false;
  if (offer.waiting) {
    ImGui::TextUnformatted(L("Joining…", "Подключение…"));
  } else {
    const bool ready = !ImGui::IsWindowAppearing();
    if (offer.failed) {
      ImGui::TextWrapped("%s", L("Could not join. The match may be full or closed.",
                                "Не удалось подключиться. Возможно, матч закрыт или нет мест."));
    } else {
      if (ImGui::Button(L("Accept", "Принять"), {145, 36}) ||
          (ready && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                     ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false))))
        ao2::ea::AnswerLanInvitation(id, true);
      ImGui::SameLine();
    }
    if (ImGui::Button(offer.failed ? L("Close", "Закрыть") : L("Decline", "Отклонить"), {145, 36}) ||
        (ready && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                   ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)))) {
      ao2::ea::AnswerLanInvitation(id, false);
      close = true;
    }
  }
  ImGui::End();
  return !close;
}

void CheckLanInvites() {
  auto *kernel = rex::system::kernel_state();
  if (!kernel) return;
  ao2::ea::HostedGame game;
  if (ao2::ea::TakeLanJoin(game)) {
    {
      std::lock_guard guard(lanJoinLock);
      lanJoin.host = game.host_xuid;
      lanJoin.session = game.session_id;
      std::copy_n(game.xnaddr.begin(), lanJoin.address.size(), lanJoin.address.begin());
      // The title reads this twice during a single join.
      lanJoinUntil = Clock::now() + 30s;
    }
    REXLOG_INFO("LAN: accepted match invitation, notifying title");
    kernel->BroadcastNotification(0x02000002, 0);
    return;
  }
  if (ao2::menu::IsOpen()) return;
  const auto id = ao2::ea::CurrentLanInvitation().id;
  if (id) ao2::menu::OpenWindow("mp_lan_offer", [id] { return LanOfferWindow(id); }, true);
}
} // namespace
namespace mp_ui {
void Toggle() {
  if (GetFlagByName("ao2_net_mode") != "steam") {
    if (ao2::menu::IsOpen()) ao2::menu::CloseWindow("mp_friends");
    else ao2::menu::OpenWindow("mp_friends", [] { return FriendsWindow(); }, true);
    return;
  }
  if (settings.exchange(!settings))
    ao2::menu::CloseWindow("versus");
  else
    ao2::menu::OpenWindow("versus", Settings, true);
}
} // namespace mp_ui
namespace mp_ui {
void Attach(rex::ui::Window *w) {
  window = w;
  russian = std::string_view(ao2::lang::Code()) == "ru";
  window->AddInputListener(&listener, 40);
}
bool MenuVisible() { return visible; }
void Label(float x, float y, float alpha, unsigned vertices) {
  if (frame.size() < 96 && x > -1 && x < .8f && y > -.85f && y < .9f &&
      alpha > .45f && vertices >= 6)
    frame.push_back({640 + .5f * ao2::aspect::GuestWidth() * x,
                     360 - .5f * ao2::aspect::GuestHeight() * y, alpha, vertices});
}
void EndFrame() {
  static auto nextLanCheck = Clock::now();
  if (Clock::now() >= nextLanCheck) {
    nextLanCheck = Clock::now() + 150ms;
    if (GetFlagByName("ao2_net_mode") == "lan") CheckLanInvites();
  }
  static auto nextCheck = Clock::now();
  static std::string lastHost;
  if (Clock::now() >= nextCheck) {
    nextCheck = Clock::now() + 1s;
    if (GetFlagByName("ao2_net_mode") == "openportroid" && !ao2::menu::IsOpen()) {
      auto host = ao2::ea::Friends("").inviter;
      if (!host.empty() && host != lastHost) {
        ao2::menu::SetNotice([host, until = Clock::now() + 10s] {
          ImGui::SetNextWindowPos({ImGui::GetIO().DisplaySize.x * .5f, 35}, ImGuiCond_Always, {.5f, 0});
          ImGui::Begin("##mp_invited", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
          ImGui::Text(L("%s invited you. Refresh Browse to join.", "%s приглашает в матч. Обновите список в Browse."), host.c_str());
          ImGui::End();
          return Clock::now() < until;
        });
      }
      lastHost = host;
    }
  }
  std::lock_guard guard(lock);
  rows.clear();
  std::sort(frame.begin(), frame.end(),
            [](auto &a, auto &b) { return a.x < b.x; });
  for (auto begin = frame.begin(); begin != frame.end();) {
    auto end = std::find_if(begin, frame.end(),
                            [&](auto &r) { return r.x - begin->x >= 4; });
    // HUD columns (scores, timers) remain visible behind the pause menu.
    // Prefer a column with a single highlighted label over uniform HUD text.
    auto highlighted = [](auto first, auto last) {
      return last - first >= 2 && std::count_if(first, last,
          [](const Row &r) { return r.alpha > .86f; }) == 1;
    };
    const bool candidate = highlighted(begin, end), current = highlighted(rows.begin(), rows.end());
    if (candidate != current ? candidate : size_t(end - begin) > rows.size())
      rows.assign(begin, end);
    begin = end;
  }
  frame.clear();
  std::sort(rows.begin(), rows.end(),
            [](auto &a, auto &b) { return a.y < b.y; });
  selected = -1;
  for (int i = 0; i < int(rows.size()); ++i)
    if (rows[i].alpha > .86f) {
      if (selected >= 0) {
        selected = -1;
        break;
      }
      selected = i;
    }
  const auto now = Clock::now();
  // Fast hover can keep multiple labels bright indefinitely. Track the
  // last confirmed layout independently of the animated selection.
  static std::vector<Row> layout;
  // A score and a notification can look like a two-item menu. Do not
  // release capture in gameplay until a real pause/dialog movie is playing.
  const bool ambiguous = rows.size() == 2 && mp_mouse::Looking();
  checkDialog = ambiguous;
  if (ambiguous && !dialogPlaying) {
    layout.clear();
    Cancel();
  } else if (rows.size() >= 2 && rows.size() <= 20 && selected >= 0) {
    layout = rows;
    lastMenu = now;
  } else if (!layout.empty() && rows.size() == layout.size() &&
             std::equal(rows.begin(), rows.end(), layout.begin(),
                        [](const Row &a, const Row &b) {
                          return std::abs(a.x - b.x) < 4 &&
                                 std::abs(a.y - b.y) < 4;
                        })) {
    lastMenu = now;
  } else if (now - lastMenu >= 250ms) {
    layout.clear();
  }
  bool menu = optionsActive || now - lastMenu < 250ms;
  if (menu) ao2::mp::MenuReady();
  if (visible.exchange(menu) != menu && menu)
    REXLOG_INFO("MP menu: {} rows, selected {}, main {}", rows.size(), selected,
                Main());
  MouseLook(!menu && !settings);
  if (!menu || target >= int(rows.size()) || Clock::now() > deadline)
    Cancel();
}
} // namespace mp_ui

extern "C" REX_FUNC(__imp__mp_sub_825AAC98);
extern "C" REX_FUNC(mp_sub_825AAC98) {
  const auto user = ctx.r3.u32, state = ctx.r4.u32;
  __imp__mp_sub_825AAC98(ctx, base);
  if (ao2::steam::OverlayBlocksInput()) {
    if (state && !ctx.r3.u32) std::memset(base + state + 4, 0, 12);
    return;
  }
  if (!user && state && !ctx.r3.u32 && uint32_t(ctx.lr) == 0x82F910B4)
    dialogPlaying = checkDialog && ao2::menusettings::VersusPauseVisible(base);
  if (!user && state && !ctx.r3.u32 && visible) {
    static std::once_flag seen;
    std::call_once(seen, [&] {
      REXLOG_INFO("MP menu: player one input poll at {:08X}", uint32_t(ctx.lr));
    });
  }
  if (!user && !ctx.r3.u32 && state && window && !ao2::menu::IsOpen() &&
      rex::cvar::Query<bool>("mnk_mode")) {
    auto *p = base + state;
    ao2::shooterkeys::Apply(p);
    auto extra = ao2::actionkeys::CombinedActionButtons();
    if (!visible && window->HasFocus()) {
      p[4] |= uint8_t(extra >> 8);
      p[5] |= uint8_t(extra);
    }
  }
  // The match lobby handles Y itself and opens Ao3PlayerInvite without
  // calling XamShowGameInviteUI. Route that press to the LAN host picker.
  if (!user && state && !ctx.r3.u32 && uint32_t(ctx.lr) == 0x82F910B4 &&
      window && window->HasFocus() && !ao2::menu::IsOpen()) {
    static bool heldInvite = false;
    auto &buttons = base[state + 4];
    if (!(buttons & 0x80)) heldInvite = false;
    else if (heldInvite || (GetFlagByName("ao2_net_mode") == "lan" &&
                            InMatchLobby(base) && ao2::ea::LocalMpRoom().gid)) {
      buttons &= ~0x80;
      if (!heldInvite) MpGuide(true);
      heldInvite = true;
    }
  }
  if (user || ctx.r3.u32 || !state || !visible || !window ||
      !window->HasFocus() || ao2::menu::IsOpen())
    return;
  std::unique_lock guard(lock);
  const auto now = Clock::now();
  auto *pad = base + state;
  if ((pad[5] & 16) && ao2::prompts::KeyboardInputActive()) {
    pad[5] &= ~16;
    pad[4] |= 0x20;
  }
  // Only the viewport poll may call into ActionScript.
  if (uint32_t(ctx.lr) == 0x82F910B4) {
    if (optionsActive && pending == back) {
      pad[4] |= 0x20;
      Cancel();
    }
    const bool mainVisible = Main();
    // Record the actual selection before the mouse synthesizes pad A.
    // Label positions vary with animation and the current viewport.
    const bool threeRows = rows.size() == 3;
    const bool chooseOptions = !optionsActive && threeRows && selected == 1 &&
        ((pad[4] & (accept >> 8)) || (target == selected && confirm && now <= deadline));
    bool active = optionsActive;
    const int x = (moved || wheel) ? cursorX : -1, y = moved ? cursorY : -1, scroll = wheel;
    const bool click = clicked;
    moved = clicked = false;
    wheel = 0;
    // GFx and resolution changes can wait for the renderer, which also takes lock.
    guard.unlock();
    const bool consumed = ao2::menusettings::VersusPoll(ctx, base, pad, x, y, click, scroll, mainVisible, threeRows, chooseOptions, active);
    guard.lock();
    if (optionsActive != active) {
      Cancel();
      moved = clicked = false;
      wheel = 0;
      cursorX = cursorY = -1;
      next = release = deadline = {};
      optionsActive = active;
      REXLOG_INFO("MP Options input: {}, main {}", active, mainVisible);
    }
    if (consumed) {
      Cancel();
      return;
    }
  }
  if (now < release && held) {
    pad[4] |= uint8_t(held >> 8);
    pad[5] |= uint8_t(held);
    return;
  }
  if (now < next || now > deadline || (selected < 0 && !pending))
    return;
  if (pad[4] || pad[5]) {
    Cancel();
    return;
  }
  uint16_t button = pending;
  if (target >= 0 && target != selected) {
    if (uint32_t(ctx.lr) != 0x82F910B4)
      return;
    static Clock::time_point retry;
    if (lastStep != selected && Main()) {
      lastStep = selected;
      retry = now + 150ms;
      const int steps = target - selected;
      // Let the renderer catch up before dispatching another batch from
      // a stale selection. Point() keeps the most recent target meanwhile.
      next = now + 50ms;
      // TU3 viewport poll keeps its viewport in r28 across XInputGetState.
      // Dispatch all transitions now. Confirm only after the highlight matches.
      guard.unlock();
      ao2::actionkeys::MoveVersusMenu(ctx, base, ctx.r28.u32, steps);
      return;
    }
    // Some screens only process pad state. Fall back if focus never moved.
    if (now < retry) return;
    retry = now + 150ms;
    button = target > selected ? down : up;
  } else {
    if (target >= 0 && confirm)
      button = accept;
    Cancel();
  }
  if (!button)
    return;
  pad[4] = uint8_t(button >> 8);
  pad[5] = uint8_t(button);
  pad[6] = pad[7] = 0;
  ++pad[3];
  held = button;
  release = now + 42ms;
  next = now + 110ms;
}

// TU3 MP XInviteGetAcceptedInfo (XMsg 0xFC/0x58023). Both the notification
// handler and DirtySock read the same XINVITE_INFO during a single join.
extern "C" REX_FUNC(__imp__mp_sub_826E35C8);
extern "C" REX_FUNC(mp_sub_825ACDA0);
extern "C" REX_FUNC(mp_sub_826E35C8) {
  const uint32_t info = ctx.r4.u32;
  ao2::steam::MpInvite invite;
  if (ctx.r3.u32 || !info || (!ReadLanJoin(invite) && !ao2::steam::ReadMpInvite(invite))) {
    __imp__mp_sub_826E35C8(ctx, base);
    return;
  }
  ctx.r4.u64 = 5;
  ctx.r5.u64 = info;
  mp_sub_825ACDA0(ctx, base);
  if (ctx.r3.u32) return;
  auto *out = base + info;
  // XUSER_SIGNIN_INFO starts with the local XUID, already in guest order.
  std::memset(out + 8, 0, 76);
  auto put = [out](int offset, auto value) {
    auto be = std::byteswap(value);
    std::memcpy(out + offset, &be, sizeof(be));
  };
  put(8, invite.host);
  put(16, uint32_t(rex::system::kernel_state()->title_id()));
  put(20, invite.session);
  std::memcpy(out + 28, invite.address.data(), 36);
  put(80, 1u);
  ctx.r3.u64 = 0;
}

namespace {
bool FriendsWindow(bool invite) {
  using ao2::ea::Friends;
  static char input[65]{};
  static std::string query;
  auto size = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
  ImGui::SetNextWindowSize({std::min(670.f, size.x * .94f), std::min(540.f, size.y * .94f)});
  ImGui::Begin("##mp_friends", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
  ImGui::TextColored({1, .72f, .2f, 1}, "%s", invite ? L("INVITE TO MATCH", "ПРИГЛАСИТЬ В МАТЧ") : L("FRIENDS", "ДРУЗЬЯ"));
  auto list = Friends(query);
  if (!list.name.empty()) {
    ImGui::SameLine();
    ImGui::TextDisabled(" / %s", list.name.c_str());
  }
  ImGui::Separator();
  if (list.status == "offline") {
    ImGui::TextWrapped("%s", L("Connect to a game server with friends support.",
                              "Подключитесь к игровому серверу с поддержкой друзей."));
  } else {
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .66f);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    bool enter = ImGui::InputTextWithHint("##nickname", L("Exact gamertag", "Полный игровой ник"),
                                         input, sizeof(input), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button(L("Find", "Найти")) || enter) {
      query = input;
      query.erase(0, query.find_first_not_of(" "));
      query.erase(query.find_last_not_of(" ") + 1);
      list = Friends(query, "List");
    }
    if (list.busy && list.entries.empty()) ImGui::TextDisabled("%s", L("Loading…", "Загрузка…"));
    if (!list.inviter.empty())
      ImGui::TextWrapped(L("%s invited you. Refresh Browse to join.", "%s приглашает в матч. Обновите список в Browse."), list.inviter.c_str());
    if (list.status == "invited") ImGui::TextUnformatted(L("Invitation sent.", "Приглашение отправлено."));
    else if (list.status == "noMatch") ImGui::TextWrapped("%s", L("Host a match first.", "Сначала создайте матч."));
    else if (list.status == "matchFull") ImGui::TextUnformatted(L("Match full.", "В матче нет мест."));
    else if (list.status == "notOnline") ImGui::TextUnformatted(L("Player is offline.", "Игрок не в сети."));
    else if (list.status == "alreadyJoined") ImGui::TextUnformatted(L("Already in match.", "Игрок уже в матче."));
    else if (list.status == "full") ImGui::TextUnformatted(L("Contact limit reached.", "Достигнут лимит контактов."));
    else if (list.status == "saving") ImGui::TextUnformatted(L("Save pending.", "Ожидается сохранение."));
    else if (!list.status.empty() && list.status != "ok")
      ImGui::TextWrapped("%s", L("Request failed or list changed. Refreshing…",
                                "Ошибка запроса или список изменился. Обновляем…"));
    ImGui::BeginChild("##contacts", {0, -ImGui::GetFrameHeightWithSpacing()});
    auto section = [&](const char *kind, const char *label) {
      int count = 0;
      for (auto &row : list.entries) if (row.kind == kind) ++count;
      if (!count) return;
      ImGui::TextColored({1, .72f, .2f, 1}, "%s (%d)", label, count);
      for (auto &row : list.entries) {
        if (row.kind != kind) continue;
        ImGui::PushID(std::to_string(row.id).c_str());
        ImGui::TextUnformatted(row.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("#%llu", (unsigned long long)row.id);
        auto button = [&](const char *text, const char *action) {
          if (ImGui::GetItemRectMax().x + ImGui::CalcTextSize(text).x + 30 <
                  ImGui::GetWindowPos().x + ImGui::GetWindowWidth()) ImGui::SameLine();
          ImGui::BeginDisabled(list.busy);
          if (ImGui::SmallButton(text)) Friends(query, action, row.id);
          ImGui::EndDisabled();
        };
        if (invite) {
          button(L("Invite", "Пригласить"), "Invite");
          ImGui::PopID();
          continue;
        }
        if (row.kind == "match") button(L("Add friend", "В друзья"), "Request");
        if (row.kind == "incoming") {
          button(L("Accept", "Принять"), "Accept");
          button(L("Decline", "Отклонить"), "Decline");
        }
        if (row.kind == "sent") button(L("Cancel", "Отменить"), "Cancel");
        ImGui::PopID();
      }
      ImGui::Separator();
    };
    if ((!invite || list.entries.empty()) && !query.empty() && !list.busy && list.status == "ok" &&
        std::none_of(list.entries.begin(), list.entries.end(), [](auto &e) { return e.kind == "match"; }))
      ImGui::TextWrapped("%s", L("No new players with that name.", "Новых игроков с таким ником нет."));
    if (list.entries.empty() && query.empty() && !list.busy && list.status == "ok")
      ImGui::TextWrapped("%s", L("No friends or requests yet.", "Пока нет друзей и заявок."));
    section("match", L("SEARCH", "ПОИСК"));
    section("incoming", L("INCOMING", "ВХОДЯЩИЕ"));
    section("sent", L("SENT", "ОТПРАВЛЕННЫЕ"));
    section("friend", L("FRIENDS", "ДРУЗЬЯ"));
    ImGui::EndChild();
  }
  bool close = ImGui::Button(L("Close", "Закрыть")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  ImGui::End();
  return !close;
}

bool LanInviteWindow() {
  const auto room = ao2::ea::LocalMpRoom();
  const auto size = ImGui::GetIO().DisplaySize;
  ImGui::SetNextWindowPos({size.x * .5f, size.y * .5f}, ImGuiCond_Always, {.5f, .5f});
  ImGui::SetNextWindowSize({std::min(550.f, size.x * .91f), 0});
  ImGui::Begin("##lan_invite", nullptr, ImGuiWindowFlags_NoDecoration |
               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize);
  ImGui::TextColored({1, .72f, .2f, 1}, "%s", L("LAN  /  INVITE", "LAN  /  ПРИГЛАШЕНИЕ"));
  ImGui::Separator();
  if (!room.gid) {
    ImGui::TextWrapped("%s", L("Only the match host can invite players.",
                              "Пригласить игроков может только создатель матча."));
  } else if (room.players >= room.capacity) {
    ImGui::TextUnformatted(L("Match full.", "В матче нет мест."));
  } else {
    auto guests = ao2::ea::LanGuests(room.gid);
    if (guests.empty())
      ImGui::TextWrapped("%s", L("No other players in the LAN menu.", "В меню LAN нет других игроков."));
    else
      ImGui::TextWrapped("%s", L("Choose a player to invite. Accepting joins this match directly.",
                                "Выберите игрока. Приняв приглашение, он сразу подключится к матчу."));
    for (const auto &guest : guests) {
      ImGui::PushID(std::to_string(guest.uid).c_str());
      ImGui::BeginDisabled(guest.invited);
      if (ImGui::Button(guest.invited ? L("Sent", "Отправлено") : L("Invite", "Пригласить")))
        ao2::ea::InviteLanGuest(room.gid, guest.uid);
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::TextUnformatted(guest.name.c_str());
      ImGui::PopID();
    }
  }
  bool close = ImGui::Button(L("Close", "Закрыть")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
  ImGui::End();
  return !close;
}

bool MpGuide(bool invite) {
  REXLOG_INFO("MP guide: {} ({})", invite ? "invite" : "friends", GetFlagByName("ao2_net_mode"));
  if (!invite && GetFlagByName("ao2_net_mode") != "steam")
    ao2::menu::OpenWindow("mp_friends", [] { return FriendsWindow(); }, true);
  else if (GetFlagByName("ao2_net_mode") == "openportroid")
    ao2::menu::OpenWindow("mp_friends", [] { return FriendsWindow(true); }, true);
  else if (ao2::steam::MpRunning()) ao2::steam::OpenMpGuide(invite);
  else if (GetFlagByName("ao2_net_mode") == "lan")
    ao2::menu::OpenWindow("mp_lan_invite", LanInviteWindow, true);
  else {
    settings = true;
    ao2::menu::OpenWindow("versus", Settings, true);
  }
  return true;
}
}

// UOnlineSubsystemLive.ShowInviteUI converts a guest string before calling
// XamShowGameInviteUI. Neither replacement needs the Xbox message text.
extern "C" REX_FUNC(__imp__mp_sub_82F5EFB8);
extern "C" REX_FUNC(mp_sub_82F5EFB8) {
  if ((ctx.r4.u32 & 255) < 4 && MpGuide(true)) {
    ctx.r3.u64 = 1; // UE bool, unlike the Xam result below
    return;
  }
  __imp__mp_sub_82F5EFB8(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_825ACD58);
extern "C" REX_FUNC(mp_sub_825ACD58) {
  if (MpGuide(true)) ctx.r3.u64 = 0;
  else __imp__mp_sub_825ACD58(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_825ACCE0);
extern "C" REX_FUNC(mp_sub_825ACCE0) {
  if (MpGuide(false)) ctx.r3.u64 = 0;
  else __imp__mp_sub_825ACCE0(ctx, base);
}

// TU3 callers 82DFB65C and 82E23904 ignore the HRESULT and iterate the
// stack buffer even when the optional provider returns E_NOTIMPL without
// writing it. Both buffers hold an 8-byte header and 32 120-byte records.
extern "C" REX_FUNC(__imp__mp_sub_82A03218);
extern "C" REX_FUNC(mp_sub_82A03218) {
  const auto list = ctx.r3.u32;
  ao2::guest::StoreU32(base, list, 0);
  __imp__mp_sub_82A03218(ctx, base);
  const auto count = ao2::guest::LoadU32(base, list);
  if (ctx.r3.s32 < 0 || count > 32) {
    ao2::guest::StoreU32(base, list, 0);
    static std::once_flag reported;
    std::call_once(reported, [&] {
      REXLOG_INFO("MP list unavailable: status {:08X}, count {}", ctx.r3.u32, count);
    });
  }
}

// TU3 AO3MPPlasmaController.execBrowseGames / execQuickMatch. Let the
// title parse its script arguments and run its usual progress/cancel UI.
extern "C" REX_FUNC(__imp__mp_sub_824B2D38);
extern "C" REX_FUNC(mp_sub_824B2D38) {
  ao2::steam::StartMpSearch(false);
  __imp__mp_sub_824B2D38(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_824B2E18);
extern "C" REX_FUNC(mp_sub_824B2E18) {
  ao2::steam::StartMpSearch(true);
  __imp__mp_sub_824B2E18(ctx, base);
}

extern "C" REX_FUNC(__imp__mp_sub_823914D0);
extern "C" REX_FUNC(mp_sub_823914D0) {
  ao2::steam::CancelMpSearch();
  __imp__mp_sub_823914D0(ctx, base);
}
