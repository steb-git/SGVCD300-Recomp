/* native_hook.c - see native_hook.h.
 * Every edition (including bring-your-own-disc) uses the same run-time decode cache in nes.c: the game's
 * code is translated on the player's PC while it runs, so no translated game code is shipped.
 * The earlier ahead-of-time C translation (analysis\nes_recomp.py, native\g###_native.c) is no longer
 * built into the programs: 121 MB of code for 150 games, and not shippable in the BYOD edition. */
#include "native_hook.h"
#include "nes.h"

static int g_disabled;

void native_hook_select(int game_no) {
    (void)game_no;
    nes_set_decode_cache(!g_disabled);
}
int native_hook_active(void) { return nes_decode_cache_on(); }
void native_hook_disable(void) { g_disabled = 1; nes_set_decode_cache(0); }
