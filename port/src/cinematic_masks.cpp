// cinematic_masks.cpp - The players' masks on the cinematics' Salem and Rios.
//
// A player's character wears the chosen mask (a preset or a custom one) as a
// mask mesh on its socket: the logo manager (sub_82C88568) hides the mask
// material of the character's mesh (sub_82C6C4C0: a material instance with
// SkipRendering on slot MaterialMaskIndex) and attaches uu_maskSalem /
// uu_maskRios there, then puts the mask's texture on it (sub_82C675B0, the
// "Logo" parameter). The in-engine cinematics are played by actors of their
// own, SkeletalMeshActors placed in the level with the same meshes, and the
// game never does that for them: they showed the mesh's built-in mask.
//
// While a matinee plays, each such actor of a mesh whose character wears a
// mask (Default__AO2Char_<mesh>: bHasMask, MaterialMaskIndex) gets the same:
// the mask mesh, with the texture the matching player character has on its
// mask now - so a co-op partner's mask comes along too - or, before the
// characters have their masks, the chosen one from the logo manager
// (sub_82C936A0, as for a character). An actor is dressed once.
#include "cinematic_masks.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "cutscene_skip.h"
#include "guest_call.h"
#include "mask_locker.h"
#include "ue3_reflect.h"

namespace ao2::masks
{
  namespace
  {
    using ao2::guest::LoadU32;

    constexpr uint32_t kLogoManager = 0x837BD838; // the logo manager (sub_82C88568's singleton)
    constexpr uint32_t kAttachMask = 0x82C6C4C0;  // (manager, skeletal component, Salem, material slot, 0)
    constexpr uint32_t kApplyLogo = 0x82C675B0;   // (manager, skeletal component, texture, 0)
    constexpr uint32_t kLogoTexture = 0x82C936A0; // (manager, Salem, 1 = in a level, skeletal component) -> texture
    constexpr uint32_t kTextureParameterSize = 28; // FTextureParameterValue: name, number, texture, GUID

    struct Offsets
    {
      int32_t owner, materials, static_mesh, skeletal_mesh, pawn_mesh, actor_mesh, mask_index, textures;
      int32_t has_mask_word;
      uint32_t has_mask_bit;
      bool Find(const uint8_t *base)
      {
        using ao2::ue3::PropertyOffset;
        owner = PropertyOffset(base, "ActorComponent", "Owner");
        materials = PropertyOffset(base, "MeshComponent", "Materials");
        static_mesh = PropertyOffset(base, "StaticMeshComponent", "StaticMesh");
        skeletal_mesh = PropertyOffset(base, "SkeletalMeshComponent", "SkeletalMesh");
        pawn_mesh = PropertyOffset(base, "Pawn", "Mesh");
        actor_mesh = PropertyOffset(base, "SkeletalMeshActor", "SkeletalMeshComponent");
        mask_index = PropertyOffset(base, "AO2Character", "MaterialMaskIndex");
        textures = PropertyOffset(base, "MaterialInstanceConstant", "TextureParameterValues");
        return owner >= 0 && materials >= 0 && static_mesh >= 0 && skeletal_mesh >= 0 && pawn_mesh >= 0 &&
               actor_mesh >= 0 && mask_index >= 0 && textures >= 0 &&
               ao2::ue3::BoolProperty(base, "AO2Character", "bHasMask", has_mask_word, has_mask_bit);
      }
    };

    // 1 = Salem, 0 = Rios (the logo manager's character), -1 = neither.
    int Character(const std::string &mesh)
    {
      if (mesh.rfind("ma_salem", 0) == 0)
      {
        return 1;
      }
      if (mesh.rfind("ml_rios", 0) == 0)
      {
        return 0;
      }
      return -1;
    }

    // The texture of a material instance's "Logo" parameter, 0 if none.
    uint32_t LogoTexture(const uint8_t *base, const Offsets &o, uint32_t material)
    {
      if (!ao2::ue3::IsLive(base, material))
      {
        return 0;
      }
      uint32_t data = LoadU32(base, material + uint32_t(o.textures));
      uint32_t count = LoadU32(base, material + uint32_t(o.textures) + 4);
      for (uint32_t i = 0; data && i < count && i < 16; ++i)
      {
        uint32_t entry = data + i * kTextureParameterSize;
        if (ao2::ue3::Name(base, LoadU32(base, entry)) == "Logo")
        {
          return LoadU32(base, entry + 8);
        }
      }
      return 0;
    }

    std::set<uint32_t> g_dressed; // skeletal components given a mask mesh

    // One pass over every object, kChunk objects a frame: the players'
    // characters and the masks they wear, the cinematic actors, the
    // characters' defaults. In one go a pass took ~50 ms of the game thread
    // once a second for as long as any matinee played (the levels' ambient
    // ones loop): a hitch every second or two.
    constexpr uint32_t kChunk = 8192;
    struct Pass
    {
      bool active = false;
      uint32_t next = 0;
      uint32_t actor_class = 0, character_class = 0, static_class = 0;
      std::map<uint32_t, uint32_t> mask_of; // owner -> its mask mesh's component
      std::vector<uint32_t> characters, actors;
      std::map<std::string, uint32_t> defaults; // "AO2Char_<mesh>" -> its default object
    } g_pass;

    // Collects the next chunk; true when the pass is through.
    bool Collect(const uint8_t *base, const Offsets &o)
    {
      Pass &p = g_pass;
      // Without the scope every IsA asked VirtualQuery: a pass took seconds,
      // a level load seemed hung. Only the chunk: the game runs in between.
      ao2::ue3::ScanScope scan;
      uint32_t n = ao2::ue3::ObjectCount(base);
      uint32_t end = std::min(n, p.next + kChunk);
      for (uint32_t i = p.next; i < end; ++i)
      {
        uint32_t object = ao2::ue3::ObjectAt(base, i);
        if (!object)
        {
          continue;
        }
        if (ao2::ue3::IsA(base, object, p.character_class))
        {
          std::string name = ao2::ue3::ObjectName(base, object);
          if (name.rfind("Default__", 0) == 0)
          {
            p.defaults[name.substr(9)] = object;
          }
          else
          {
            p.characters.push_back(object);
          }
        }
        else if (ao2::ue3::IsA(base, object, p.actor_class))
        {
          if (ao2::ue3::ObjectName(base, object).rfind("Default__", 0) != 0)
          {
            p.actors.push_back(object);
          }
        }
        else if (ao2::ue3::IsA(base, object, p.static_class))
        {
          uint32_t mesh = LoadU32(base, object + uint32_t(o.static_mesh));
          if (mesh && ao2::ue3::ObjectName(base, mesh).rfind("uu_mask", 0) == 0)
          {
            p.mask_of[LoadU32(base, object + uint32_t(o.owner))] = object;
          }
        }
      }
      p.next = end;
      return end >= n;
    }

    // The properties' offsets, null until the classes are loaded.
    const Offsets *GetOffsets(const uint8_t *base)
    {
      static Offsets o{};
      static bool found = false;
      if (!found)
      {
        found = o.Find(base);
      }
      return found ? &o : nullptr;
    }

    // Starts a pass; false when the game is not ready for one.
    bool Begin(const uint8_t *base)
    {
      if (!GetOffsets(base))
      {
        return false;
      }
      Pass &p = g_pass;
      p.actor_class = ao2::ue3::FindClass(base, "SkeletalMeshActor");
      p.character_class = ao2::ue3::FindClass(base, "AO2Character");
      p.static_class = ao2::ue3::FindClass(base, "StaticMeshComponent");
      if (!LoadU32(base, kLogoManager) || !p.actor_class || !p.character_class || !p.static_class)
      {
        return false;
      }
      p.mask_of.clear();
      p.characters.clear();
      p.actors.clear();
      p.defaults.clear();
      p.next = 0;
      p.active = true;
      return true;
    }

    // The pass is through: dresses the actors it found. Objects found frames
    // ago may be gone: each is checked before use.
    void Dress(PPCContext &ctx, uint8_t *base)
    {
      const Offsets &o = *GetOffsets(base);
      Pass &p = g_pass;
      uint32_t manager = LoadU32(base, kLogoManager);
      if (!manager)
      {
        return;
      }
      auto live = [&](uint32_t object) { return ao2::ue3::IsLive(base, object); };
      std::erase_if(p.characters, [&](uint32_t c) { return !live(c) || !ao2::ue3::IsA(base, c, p.character_class); });
      std::erase_if(p.actors, [&](uint32_t a) { return !live(a) || !ao2::ue3::IsA(base, a, p.actor_class); });
      std::erase_if(p.mask_of, [&](const auto &kv) {
        return !live(kv.second) || !ao2::ue3::IsA(base, kv.second, p.static_class);
      });
      uint32_t texture[2] = {0, 0}; // by Character()
      auto &mask_of = p.mask_of;
      auto &characters = p.characters;
      auto &actors = p.actors;
      auto &defaults = p.defaults;
      for (uint32_t character : characters)
      {
        uint32_t mesh = LoadU32(base, character + uint32_t(o.pawn_mesh));
        uint32_t skeletal = mesh ? LoadU32(base, mesh + uint32_t(o.skeletal_mesh)) : 0;
        int who = skeletal ? Character(ao2::ue3::ObjectName(base, skeletal)) : -1;
        auto mask = mask_of.find(character);
        if (who < 0 || mask == mask_of.end())
        {
          continue;
        }
        uint32_t materials = LoadU32(base, mask->second + uint32_t(o.materials));
        uint32_t count = LoadU32(base, mask->second + uint32_t(o.materials) + 4);
        if (uint32_t t = materials && count ? LogoTexture(base, o, LoadU32(base, materials)) : 0)
        {
          texture[who] = t;
        }
      }

      std::erase_if(g_dressed, [&](uint32_t c) { return !ao2::ue3::IsLive(base, c); });
      for (uint32_t actor : actors)
      {
        uint32_t component = LoadU32(base, actor + uint32_t(o.actor_mesh));
        if (!component || g_dressed.count(component) || mask_of.count(actor))
        {
          continue;
        }
        uint32_t skeletal = LoadU32(base, component + uint32_t(o.skeletal_mesh));
        std::string mesh = skeletal ? ao2::ue3::ObjectName(base, skeletal) : std::string();
        int who = Character(mesh);
        auto def = defaults.find("AO2Char_" + mesh);
        if (who < 0 || def == defaults.end() ||
            !(LoadU32(base, def->second + uint32_t(o.has_mask_word)) & o.has_mask_bit))
        {
          continue;
        }
        int32_t slot = int32_t(LoadU32(base, def->second + uint32_t(o.mask_index)));
        uint32_t stack = ao2::guest::ScratchStack(ctx);
        if (!texture[who])
        {
          // The character has no mask yet (a scene before the players get
          // theirs): the chosen one, as the game takes it for a character.
          texture[who] = ao2::guest::Call(ctx, base, kLogoTexture, stack, manager, uint32_t(who), 1, component);
          if (!texture[who])
          {
            continue;
          }
        }
        ao2::guest::Call(ctx, base, kAttachMask, stack, manager, component, uint32_t(who), uint32_t(slot), 0);
        ao2::guest::Call(ctx, base, kApplyLogo, stack, manager, component, texture[who], 0);
        g_dressed.insert(component);
        char line[256];
        std::snprintf(line, sizeof(line), "cinematic: %s's mask on %s (%s, slot %d)", who ? "Salem" : "Rios",
                      ao2::ue3::ObjectName(base, actor).c_str(), mesh.c_str(), slot);
        LogLine(line);
      }
    }
  } // namespace

  void CinematicTick(PPCContext &ctx, uint8_t *base)
  {
    using clock = std::chrono::steady_clock;
    static clock::time_point next{};
    clock::time_point now = clock::now();
    if (!g_pass.active)
    {
      if (now < next || !ao2::skip::MatineePlaying() || !Begin(base))
      {
        return;
      }
    }
    if (!Collect(base, *GetOffsets(base)))
    {
      return;
    }
    g_pass.active = false;
    next = now + std::chrono::seconds(1);
    Dress(ctx, base);
  }
} // namespace ao2::masks
