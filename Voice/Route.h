#pragma once
#include <stdbool.h>

// A stream which was never pulled is not evidence of a fault (e.g. playback
// only). Silent renders still advance the counters. A later route invalidates
// this observation window, as does any guest lifecycle operation.
static bool voiceNeedsRepair(bool current, bool interrupted, bool stopped,
                             bool changed, unsigned inBefore,unsigned inAfter,
                             unsigned outBefore,unsigned outAfter) {
    if (!current || interrupted) return false;
    return stopped || changed || (inBefore && inBefore==inAfter) ||
           (outBefore && outBefore==outAfter);
}
