#include <rex/ppc.h>


  // The action key (E) is held in the game's window: a key event of its own,
  // no pad button (a route recording notes it as A).
  bool UseKeyHeld();

  // Online co-op, a player's lockstep frame record replayed (sub_82C6FF88,
  // game thread): BeforeReplay takes the weapon keys' events out of it (the
  // game's input does not see them), AfterReplay puts the record back and asks
  // for the weapon on the record player's controller (controller_id).
  struct ReplayKeys
  {
    bool changed = false;
    int weapon = -1;
    uint8_t saved[184]; // the record's key events and their count (+72..+256)
  };
  void BeforeReplay(uint8_t *base, uint32_t record, ReplayKeys &keys);
  void AfterReplay(PPCContext &ctx, uint8_t *base, uint32_t record, uint32_t controller_id, const ReplayKeys &keys);
