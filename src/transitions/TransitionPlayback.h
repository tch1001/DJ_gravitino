// Shared setup for live Perform/PRIME and isolated editor audition. Keeping
// preparation here prevents the editor from inventing a second interpretation
// of the same saved snapshot. No document or permanent track cue is modified.
#pragma once

#include "Transition.h"
#include "../audio/AudioEngine.h"

namespace gvt {

struct TransitionSetupOptions {
    bool prepareOutgoingTransport = true;
    bool prepareIncomingTransport = true;
    bool applyOutgoingTempo = true;
    bool applyHardwareFacingState = true;
};

void prepareTransitionSetup(ControlBus& bus, AudioEngine& engine,
                            const GvtFile& file, int outgoingDeck,
                            TransitionSetupOptions options = {});

// Perform starts the outgoing song at its anchor, regardless of a historical
// initial-position/playing snapshot. PRIME retains the live outgoing position.
void positionTransitionPerform(AudioEngine& engine, const GvtFile& file,
                               int outgoingDeck);

double transitionEngineValue(AudioEngine& engine, int outgoingDeck,
                             Role role, ControlId control);

// Copy live musical context into an isolated graph, in role space. In
// particular trim, key lock and crossfader are NOT transition-owned, but must
// not silently change the sound when auditioning. Never writes the source.
void copyTransitionPlaybackContext(AudioEngine& source, int sourceOutgoing,
                                   ControlBus& targetBus, AudioEngine& target);

// Immutable role-space handoff to private render workers. Capture on the
// source's owning thread; apply only on the destination's owning thread.
struct TransitionPlaybackContext {
    std::vector<ControlEvent> controls;
    struct DeckContext {
        bool keyLock = false, loopActive = false;
        double cue = -1, loopStart = -1, loopEnd = -1;
    };
    std::array<DeckContext, 2> decks;
};
TransitionPlaybackContext captureTransitionPlaybackContext(AudioEngine& source,
                                                           int sourceOutgoing);
void applyTransitionPlaybackContext(const TransitionPlaybackContext& context,
                                    ControlBus& bus, AudioEngine& target);

// Split offline/private-render blocks at the next authored executable action
// or end/cursor, so a delayed GUI tick cannot determine a launch's timing.
int transitionRenderFrames(const GvtFile& file, double beat, double bpm,
                           double limit, int maximumFrames);

} // namespace gvt
