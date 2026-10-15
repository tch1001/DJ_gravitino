// Song substitutions preserve the performance's effective BPM and relative
// source positions, so template-like reuse never rewrites the original recipe.
#include "TransitionRetarget.h"

namespace gvt {
bool retargetTransitionEndpoint(const GvtFile& source, bool outgoing,
                                const GvtTrackRef& replacement, double entryBeat,
                                GvtFile& output, QString* error)
{
    if (error) error->clear();
    const auto fail = [&](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (source.sourceFormat == TransitionSourceFormat::LegacyGvt)
        return fail("Save a portable .transition copy before substituting a different song.");
    const auto& original = outgoing ? source.from : source.to;
    if (!std::isfinite(entryBeat) || !std::isfinite(replacement.bpm) || replacement.bpm <= 0 ||
        !std::isfinite(original.bpm) || original.bpm <= 0)
        return fail("Both songs need valid BPM grids and a finite entry beat.");
    auto result = source;
    auto& ref = outgoing ? result.from : result.to;
    auto& anchor = outgoing ? result.anchorFromBeat : result.anchorToBeat;
    auto& state = outgoing ? result.initialFrom : result.initialTo;
    auto& hotCues = outgoing ? result.fromHotCueBeats : result.toHotCueBeats;
    const auto role = outgoing ? Role::FromDeck : Role::ToDeck;
    const double shift = entryBeat - anchor;
    const double tempoScale = original.bpm / replacement.bpm;
    ref = replacement;
    anchor = entryBeat;
    state.positionBeat += shift;
    state.cueBeat += shift;
    if (state.loopEndBeat > state.loopStartBeat) {
        state.loopStartBeat += shift;
        state.loopEndBeat += shift;
    }
    state.tempoRatio *= tempoScale;
    for (auto& beat : hotCues) if (hotCueBeatIsMapped(beat)) beat += shift;
    for (auto& cue : result.transitionCues) if (cue.role == role) cue.trackBeat += shift;
    for (auto& loop : result.transitionLoops) if (loop.role == role) {
        loop.startTrackBeat += shift;
        loop.endTrackBeat += shift;
    }
    for (auto& event : result.events)
        if (event.role == role && event.control == ControlId::Tempo) event.value *= tempoScale;
    if (outgoing && result.tonePlay) {
        auto& tone = *result.tonePlay;
        tone.sourceStartBeat += shift;
        tone.sourceEndBeat += shift;
        if (tone.sustain) {
            tone.sustain->loopStartBeat += shift;
            tone.sustain->loopEndBeat += shift;
            if (tone.sustain->continueVocalFromBeat) *tone.sustain->continueVocalFromBeat += shift;
        }
    }
    // Validate instead of silently clipping an extreme BPM ratio/source shift.
    GvtFile validated;
    if (!transitionParse(transitionSerialize(result), validated, error)) return false;
    output = std::move(result);
    return true;
}
} // namespace gvt
