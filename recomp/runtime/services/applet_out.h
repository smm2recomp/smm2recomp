// The output a library applet leaves when it "ends at once" (runtime/services/am.c: the runtime shows none of the
// system's applets). Header-only: am.c and tools/test_applet_out.c.
//
// Most applets end with no output (PopOutData: no data), which their SDK wrappers take. The Mii editor (0x12) is
// different (#161): nn::mii::detail::StartImpl joins it and, on a normal exit, pops one storage and reads its first
// 0x20 bytes as nn::mii::AppletOutput; with no storage it aborts ("SDK has been aborted"), so Course World's
// "make a new Mii" crashed the game. The answer here is the editor's own "cancelled": AppletOutput's result u32 @0 is
// 1 (nn::mii::AppletManager::SetResultCancel), which AppletOutput::GetResult turns into the Mii library's
// cancelled result (0xE7E) and the game goes back to where it was; the index u32 @4 stays 0 [obs: SMM2 sdk
// v3.0.3, nn::mii::detail::StartImpl / AppletOutput::GetResult / AppletManager::SetResultCancel].
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define APPLET_MII_EDIT 0x12           // LibraryAppletMiiEdit
#define MII_EDIT_OUTPUT_SIZE 0x20      // nn::mii::AppletOutput, as StartImpl reads it
#define MII_EDIT_RESULT_CANCEL 1       // (0: success, anything else: the SDK aborts)

// Fills out (cap bytes) with what applet `id` leaves on its out channel when it ends at once; returns the size, 0 when
// it leaves nothing
static inline size_t applet_end_output(uint32_t id, uint8_t *out, size_t cap) {
    if (id == APPLET_MII_EDIT && cap >= MII_EDIT_OUTPUT_SIZE) {
        uint32_t result = MII_EDIT_RESULT_CANCEL;
        memset(out, 0, MII_EDIT_OUTPUT_SIZE);
        memcpy(out, &result, sizeof result);
        return MII_EDIT_OUTPUT_SIZE;
    }
    return 0;
}
