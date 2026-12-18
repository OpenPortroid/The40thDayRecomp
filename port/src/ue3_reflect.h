// ue3_reflect.h - Reading UE3 objects by class and property name (game memory).
//
// UObject: +40 Outer, +44 Name (FName: index into GNames, +48 number), +52
// Class; UStruct +60 SuperField; UProperty +0x64 Offset. GObjObjects (TArray of
// every UObject) at 0x83780308, GNames (FName::Names: TArray of entry pointers,
// chars at entry +16) at 0x8376CA34 (tools/ue3probe.py). The same layout as the
// first game's.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace ao2::ue3
{
  // The GNames entry pointer array. Read from FName::Names each time: its data
  // is allocated at startup.
  constexpr uint32_t kGNamesArray = 0x8376CA34;
  uint32_t GNames(const uint8_t *base);

  // The UClass named `name`, 0 if none (looked up once, then cached).
  uint32_t FindClass(const uint8_t *base, const char *name);

  // Offset of property `prop` declared by class `cls` (e.g. "Actor",
  // "Location"), -1 if not found. Cached.
  // For classes observed during loading, retry a missing property after 5 s.
  int32_t PropertyOffset(const uint8_t *base, const char *cls, const char *prop, bool retry_missing = false);

  // A bool property's word offset and bit (UBoolProperty +0x80); false if not
  // found.
  bool BoolProperty(const uint8_t *base, const char *cls, const char *prop, int32_t &offset, uint32_t &mask);

  // Whether `object` is an object the engine still has: readable, and in its
  // GObjObjects slot (+4). A pointer kept by someone across a level change
  // may be neither.
  bool IsLive(const uint8_t *base, uint32_t object);

  // A guest byte range, including ranges spanning adjacent readable regions.
  bool IsReadableRange(const uint8_t *base, uint32_t address, uint32_t size);

  // A pass over many objects on this thread (every object of GObjObjects):
  // within its lifetime the committed regions IsLive / IsA / ObjectName find
  // readable are remembered, not asked of VirtualQuery for each object again
  // (a pass of three IsA an object took seconds - a level load seemingly
  // hung). Cleared when the outermost one ends: keep it to one pass.
  struct ScanScope
  {
    ScanScope();
    ~ScanScope();
    ScanScope(const ScanScope &) = delete;
    ScanScope &operator=(const ScanScope &) = delete;
  };

  // Whether `object`'s class is `cls` or derives from it.
  bool IsA(const uint8_t *base, uint32_t object, uint32_t cls);

  // A reflected property of a class.
  struct Property
  {
    std::string name;  // e.g. AudioComponents
    std::string type;  // its UProperty class, e.g. ArrayProperty
    std::string owner; // the class that declares it
    int32_t offset = -1;
  };
  // Every property of `cls` and of its superclasses (one scan of every
  // object; for crash reports, not per frame).
  std::vector<Property> Properties(const uint8_t *base, uint32_t cls);

  // The text of an FName (its GNames index), "" when unreadable.
  std::string Name(const uint8_t *base, uint32_t index);

  // "Name" or "Name_N" of an object.
  std::string ObjectName(const uint8_t *base, uint32_t object);

  // GObjObjects: the number of slots and one slot (0 = free).
  uint32_t ObjectCount(const uint8_t *base);
  uint32_t ObjectAt(const uint8_t *base, uint32_t index);
} // namespace ao2::ue3
