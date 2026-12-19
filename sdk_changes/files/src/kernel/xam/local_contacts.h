#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rex::kernel::xam::live {

struct Contact {
  uint64_t xuid;
  std::string name;
};

inline bool HasContact(const std::vector<Contact>& contacts, uint64_t xuid) {
  return std::any_of(contacts.begin(), contacts.end(),
                     [xuid](const Contact& entry) { return entry.xuid == xuid; });
}

// Comma-separated slot:hex-xuid[:gamertag]. Do not infer friendships
// from LAN discovery or from co-op invite destinations.
inline std::vector<Contact> ParseContacts(std::string_view text, uint32_t slot) {
  std::vector<Contact> contacts;
  while (!text.empty() && contacts.size() < 100) {
    auto entry = text.substr(0, text.find(','));
    text.remove_prefix(entry.size() + (entry.size() < text.size()));
    if (slot >= 4 || entry.size() < 3 || entry[0] != static_cast<char>('0' + slot) || entry[1] != ':') continue;
    entry.remove_prefix(2);
    auto id = entry.substr(0, entry.find(':'));
    uint64_t xuid = 0;
    auto end = id.data() + id.size();
    auto parsed = std::from_chars(id.data(), end, xuid, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !xuid || HasContact(contacts, xuid)) continue;
    auto name = entry.size() == id.size() ? std::string_view{} : entry.substr(id.size() + 1);
    if (name.size() > 15 || name.find('\0') != std::string_view::npos) continue;
    contacts.push_back({xuid, std::string(name)});
  }
  return contacts;
}

std::vector<Contact> LocalFriends(uint32_t slot);
bool AddSessionFriend(uint32_t slot, uint64_t xuid);
std::vector<uint64_t> RecentPeers();
void SetSessionMute(uint32_t slot, uint64_t xuid, bool muted);
bool IsMuted(uint32_t slot, uint64_t xuid);

}  // namespace rex::kernel::xam::live
