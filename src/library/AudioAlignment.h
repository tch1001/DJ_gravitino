// Align identical arrangements with one musical landmark, without rewriting
// portable recipes. Copying the trusted BPM prevents detector-rounding drift.
#pragma once
#include "../analysis/TrackData.h"
#include "../analysis/BeatGridEditor.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace gvt {
struct AudioAlignment {
    double referenceSeconds = 0;
    double replacementSeconds = 0;
    double canonicalBeat = 0;
    double bpm = 0;
    double firstBeatSeconds = 0;
    double canonicalBeatOffset = 0;
};

inline bool calculateAudioAlignment(const TrackData& reference,
                                    const TrackData& replacement,
                                    double referenceSeconds, double replacementSeconds,
                                    AudioAlignment* result, QString* error)
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (!BeatGridEditor::isValidBpm(reference.bpm) ||
        !BeatGridEditor::isValidBpm(replacement.bpm) ||
        !std::isfinite(reference.firstBeatSec) || !std::isfinite(replacement.firstBeatSec) ||
        !std::isfinite(reference.canonicalBeatOffset))
        return fail(QStringLiteral("Both songs need a valid beat grid before alignment."));
    if (!std::isfinite(referenceSeconds) || !std::isfinite(replacementSeconds) ||
        !std::isfinite(reference.durationSec) || !std::isfinite(replacement.durationSec) ||
        referenceSeconds < 0 || referenceSeconds >= reference.durationSec ||
        replacementSeconds < 0 || replacementSeconds >= replacement.durationSec)
        return fail(QStringLiteral("Choose an alignment point inside each audio file."));
    if (std::abs(reference.bpm - replacement.bpm) > std::max(1.0, reference.bpm * .01))
        return fail(QStringLiteral("The BPMs differ substantially. Check the replacement's beat grid or song version first; alignment cannot remap a different arrangement."));
    AudioAlignment alignment;
    alignment.referenceSeconds = referenceSeconds;
    alignment.replacementSeconds = replacementSeconds;
    alignment.canonicalBeat = reference.canonicalBeatAtSec(referenceSeconds);
    alignment.bpm = reference.bpm;
    // Transfer the trusted local grid phase as well as its rate. Otherwise
    // quantized pads/loops would snap to the replacement detector's old phase
    // even though canonical transition timestamps were aligned correctly.
    alignment.firstBeatSeconds = reference.firstBeatSec + replacementSeconds - referenceSeconds;
    alignment.canonicalBeatOffset = reference.canonicalBeatOffset;
    if (!std::isfinite(alignment.canonicalBeatOffset) || !std::isfinite(alignment.firstBeatSeconds))
        return fail(QStringLiteral("The alignment offset is not finite."));
    if (result) *result = alignment;
    return true;
}

// Required source audio, in the ORIGINAL asset's seconds. Derived from the
// current portable recipes, not a whole-song duration/identity assumption.
struct AudioAlignmentUse {
    QString transitionName;
    bool outgoing = true;
    double firstSeconds = 0, lastSeconds = 0;
};
struct AudioAlignmentCoverage {
    std::vector<AudioAlignmentUse> uses;
    QString error;
};
struct GvtFile;
class TransitionStore;
AudioAlignmentCoverage transitionAudioCoverage(const GvtFile& file, bool outgoing,
                                               const TrackData& reference);
AudioAlignmentCoverage audioAlignmentCoverage(const TrackData& reference,
                                              const TransitionStore& transitions);
bool validateAudioAlignmentCoverage(const AudioAlignmentCoverage& coverage,
                                    const AudioAlignment& alignment,
                                    double replacementDuration, QString* error);
} // namespace gvt
