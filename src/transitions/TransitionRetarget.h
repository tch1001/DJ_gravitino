// Reuses an authored gesture sequence on another song without changing its
// transition clock. Only source coordinates and native-BPM ratios are adapted.
#pragma once

#include "Transition.h"

namespace gvt {

// Produces an editable variant, not an arrangement binding. The caller must
// give it a new identity and save separately. Source and output are untouched
// on failure. Timeline times, semantic IDs and non-tempo values are preserved.
bool retargetTransitionEndpoint(const GvtFile& source, bool outgoing,
                                const GvtTrackRef& replacement, double entryBeat,
                                GvtFile& output, QString* error);

} // namespace gvt
