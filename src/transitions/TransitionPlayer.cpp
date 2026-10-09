// TransitionPlayer — beat-clock replay scheduler (Perform) and prompt/score
// engine (Tutorial). Live uses a GUI timer; private renderers use their owning
// worker's audio clock. Instances and their bus/engine never cross threads.
// Owner: claude-transitions.
#include "TransitionEngine.h"
#include "TransitionImpls.h"
#include "TransitionPlayerExt.h"
#include "TransitionTransportTrace.h"
#include "../performance/PerformancePads.h"

#include <cmath>
#include <algorithm>
#include <array>
#include <map>

namespace gvt {

namespace {

constexpr int    kTickMs        = 5;
constexpr double kGraceBeats    = 1.0;  // after the last event before finished()
constexpr double kTutorialLead  = 8.0;  // longer runway, especially for buttons
constexpr double kTutorialMiss  = 4.0;  // auto-advance past events this late

// Mode side-table: the pinned TransitionEngine.h declares PlayerMode but no
// setter, so the mode is stashed here keyed by player instance (see
// TransitionPlayerExt.h). Thread-local: each player stays on its owning thread.
std::map<const TransitionPlayer*, PlayerMode>& modeTable() {
    static thread_local std::map<const TransitionPlayer*, PlayerMode> t;
    return t;
}

std::map<const TransitionPlayer*, bool>& preserveOutgoingTempoTable() {
    static thread_local std::map<const TransitionPlayer*, bool> t;
    return t;
}

void prependInitialState(std::vector<GvtEvent>& events,
                         const GvtInitialState& state, Role role,
                         bool complete, bool includeTempo = true) {
    if (!state.captured) return;
    std::vector<GvtEvent> setup;
    const auto add = [&setup, role](ControlId id, double value) {
        setup.push_back(GvtEvent {0.0, role, id, value, Curve::Step});
    };
    if (includeTempo)
        add(ControlId::Tempo, state.tempoRatio);
    add(ControlId::Fader, state.fader);
    add(ControlId::EqLow, state.eqLow);
    add(ControlId::EqMid, state.eqMid);
    add(ControlId::EqHigh, state.eqHigh);
    add(ControlId::Filter, state.filter);
    if (complete) {
        if (state.quantizeCaptured)
            add(ControlId::Quantize, state.quantize ? 1.0 : 0.0);
        add(ControlId::FxType, state.fxType);
        add(ControlId::FxOn, state.fxOn ? 1.0 : 0.0);
        add(ControlId::FxWet, state.fxWet);
        add(ControlId::FxBeats, state.fxBeats);
        add(ControlId::StemVocals, state.stemVocals);
        add(ControlId::StemMelody, state.stemMelody);
        add(ControlId::StemBass, state.stemBass);
        add(ControlId::StemDrums, state.stemDrums);
    }
    events.insert(events.begin(), setup.begin(), setup.end());
}

} // namespace

TransitionPlayer::TransitionPlayer(ControlBus* bus, AudioEngine* engine,
                                   QObject* parent)
    : QObject(parent), impl_(new Impl) {
    Impl& im = *impl_;
    im.bus = bus;
    im.engine = engine;
    im.timer.setInterval(kTickMs);
    im.timer.setTimerType(Qt::PreciseTimer);

    connect(&im.timer, &QTimer::timeout, this, [this] {
        if (impl_->active) advanceToBeat(impl_->currentRel());
    });

    // Tutorial scoring: match the human's live events against pending ones.
    connect(bus, &ControlBus::eventDispatched, this,
            [this](const ControlEvent& e, Origin origin) {
        Impl& im2 = *impl_;
        if (!im2.active || im2.mode != PlayerMode::Tutorial) return;
        if (origin != Origin::Ui && origin != Origin::Midi) return;

        const double rel = im2.currentRel();
        int best = -1;
        double bestDist = kTutorialMiss;  // only score within the miss window
        for (size_t i = 0; i < im2.sched.size(); ++i) {
            if (im2.done[i]) continue;
            const ScheduledEvent& s = im2.sched[i];
            if (im2.physicalDeck(s.e.role) != e.deck || s.e.control != e.id)
                continue;
            const double dist = std::fabs(rel - s.e.beat);
            if (dist <= bestDist) { bestDist = dist; best = (int)i; }
        }
        if (best < 0) return;
        ScheduledEvent& s = im2.sched[best];
        const double beatError = rel - s.e.beat;
        const double expectedValue =
            s.e.control == ControlId::Crossfader
                ? im2.xfaderRoleToPhysical(s.e.value) : s.e.value;
        const double valueError = controlIsTrigger(s.e.control)
                                      ? 0.0
                                      : std::fabs(e.value - expectedValue);
        // Keep continuous controls highlighted while the student moves them.
        // A first nudge identifies the right knob but is not the completed
        // gesture; MidiEngine still feeds its live value to the tutorial's
        // animated target marker until it is genuinely close.
        if (!controlIsTrigger(s.e.control)) {
            const double tolerance = s.e.control == ControlId::Tempo
                                         ? 0.002 : 0.04;
            if (valueError > tolerance)
                return;
        }
        im2.done[best] = 1;
        emit tutorialScored(s.e, beatError, valueError);
    });
}

void TransitionPlayer::advanceToBeat(double rel) {
    Impl& im2 = *impl_;
    if (!im2.active || !std::isfinite(rel)) return;
    // PRIME may sit armed for many bars. Reassert transport-dependent
    // pre-state at the actual entry boundary so an incoming deck touched
    // after arming cannot make replay skip its recorded cue position.
    if (im2.mode == PlayerMode::Perform &&
        !im2.preStateTransportApplied && rel >= 0.0) {
        im2.restorePreStateTransportAtAnchor();
        im2.preStateTransportApplied = true;
    }

    for (size_t i = 0; i < im2.sched.size(); ++i) {
        if (im2.done[i]) continue;
        ScheduledEvent& s = im2.sched[i];
        const double due = s.e.beat;

        if (im2.mode == PlayerMode::Tutorial) {
            if (!im2.prompted[i] && rel >= due - kTutorialLead) {
                im2.prompted[i] = 1;
                emit tutorialPrompt(s.e, due - rel);
            }
            if (rel > due + kTutorialMiss) { // human missed it — advance
                im2.done[i] = 1;
                emit tutorialScored(s.e, kTutorialMiss, 0.0);
            }
            continue;
        }

        if (rel >= due) {
            im2.fireFinal(s);
            im2.done[i] = 1;
        } else if (scheduledIsGlide(s) && rel > s.startBeat) {
            im2.dispatch(s.e.role, s.e.control, glideValueAt(s, rel));
        }
    }

    // Report negative pre-anchor time too. The UI clamps its progress bar,
    // while Tutorial uses the raw value for an honest 8-beat countdown.
    emit progressChanged(rel, im2.totalBeats);

    if (rel >= im2.completionBeat) {
        im2.bus->dispatch({kNoDeck, ControlId::TonePlayEnable, 0.0}, Origin::System);
        im2.active = false;
        im2.timer.stop();
        emit finished(true);
    }
}

TransitionPlayer::~TransitionPlayer() {
    // Stop sampler voices without emitting finished into a tearing-down UI.
    if (impl_->active && impl_->file.tonePlay)
        impl_->bus->dispatch({kNoDeck, ControlId::TonePlayEnable, 0.0}, Origin::System);
    modeTable().erase(this); // a heap-reused address must not inherit our mode
    preserveOutgoingTempoTable().erase(this);
}

bool TransitionPlayer::arm(const GvtFile& f, int fromDeck, bool startNow,
                           QString* error) {
    Impl& im = *impl_;
    if (im.active) {
        if (error) *error = QStringLiteral("player already active");
        return false;
    }
    if (!f.unsupportedRequirements.isEmpty()) {
        if (error) *error = QStringLiteral("unsupported transition capabilities: %1")
                                .arg(f.unsupportedRequirements.join(", "));
        return false;
    }
    if (f.tonePlay && f.tonePlay->enabled && modeTable()[this] == PlayerMode::Tutorial) {
        if (error) *error = "Tutor View is unavailable for tone play: sampler notes are automated. Use Perform or the editor piano roll.";
        return false;
    }
    if (f.tonePlay && !validateTonePlay(*f.tonePlay, error)) return false;
    if (f.tonePlay && f.tonePlay->enabled && f.endBeat &&
        *f.endBeat < tonePlayEndBeat(*f.tonePlay)) {
        if (error) *error = "Transition end must include every tone-play note.";
        return false;
    }
    const int toDeck = (fromDeck == 0) ? 1 : 0;
    if (!im.engine->deck(toDeck).track()) {
        if (error) *error =
            QStringLiteral("no track loaded on the incoming deck (%1)").arg(toDeck);
        return false;
    }

    im.file = f;
    im.fromDeck = fromDeck;
    im.toDeck = toDeck;
    if (startNow) {
        const Deck& outgoing = im.engine->deck(fromDeck);
        const TrackDataPtr track = outgoing.track();
        im.anchorFrom = track
            ? transitionBeatAtSec(f, *track, outgoing.positionSec())
            : outgoing.beatPosition();
    } else {
        im.anchorFrom = f.anchorFromBeat;
    }

    auto it = modeTable().find(this);
    im.mode = (it != modeTable().end()) ? it->second : PlayerMode::Perform;
    const auto preserveIt = preserveOutgoingTempoTable().find(this);
    const bool preserveOutgoingSetupTempo =
        preserveIt != preserveOutgoingTempoTable().end() &&
        preserveIt->second;

    std::vector<GvtEvent> events;
    if (!resolveTransitionPlaybackEvents(f, im.engine->deck(fromDeck).track(),
                                        im.engine->deck(toDeck).track(),
                                        events, error)) return false;
    for (Role role : {Role::FromDeck, Role::ToDeck}) {
        const int physical = im.physicalDeck(role);
        const auto track = im.engine->deck(physical).track();
        std::array<double, 8> starts {-1,-1,-1,-1,-1,-1,-1,-1};
        std::array<double, 8> ends {-1,-1,-1,-1,-1,-1,-1,-1};
        const auto allocations = transitionPerformanceSlots(f, role);
        for (int i = 0; i < 8 && track; ++i) {
            const auto& slot = allocations[static_cast<std::size_t>(i)];
            if (slot.cue) starts[i] = transitionSecAtBeat(f, *track, slot.cue->trackBeat);
            else if (slot.loop) {
                starts[i] = transitionSecAtBeat(f, *track, slot.loop->startTrackBeat);
                ends[i] = transitionSecAtBeat(f, *track, slot.loop->endTrackBeat);
            }
        }
        im.engine->deck(physical).setTransitionPerformanceSlots(starts, ends);
    }
    // Setup snapshots are replay actions, not tutorial gestures.  In Perform
    // mode they fire at the anchor (including when PRIME has waited there), so
    // the outgoing deck starts at the BPM/EQ used by the recording.
    if (im.mode == PlayerMode::Perform) {
        GvtInitialState fromSetup = f.initialFrom;
        fromSetup.tempoRatio = transitionReplayTempoRatio(
            fromSetup, f.from, im.engine->deck(fromDeck).track(), f.masterBpm);
        prependInitialState(events, fromSetup, Role::FromDeck,
                            f.initialComplete,
                            !preserveOutgoingSetupTempo);
        if (f.initialComplete) {
            GvtInitialState toSetup = f.initialTo;
            toSetup.tempoRatio = transitionReplayTempoRatio(
                toSetup, f.to, im.engine->deck(toDeck).track());
            prependInitialState(events, toSetup, Role::ToDeck, true);
        }
    }
    std::stable_sort(events.begin(), events.end(),
                     [](const GvtEvent& a, const GvtEvent& b) { return a.beat < b.beat; });

    im.sched = buildSchedule(events, [&im](Role r, ControlId id) {
        return im.engineValue(r, id);
    });
    im.done.assign(im.sched.size(), 0);
    im.prompted.assign(im.sched.size(), 0);
    const double lastEventBeat = std::max(events.empty() ? 0.0 : events.back().beat,
        f.tonePlay && f.tonePlay->enabled ? tonePlayEndBeat(*f.tonePlay) : 0.0);
    im.totalBeats = f.endBeat.value_or(lastEventBeat);
    im.completionBeat = f.endBeat.value_or(lastEventBeat + kGraceBeats);
    im.haveLastBeat = false;
    im.lastBeat = 0.0;
    im.timelineStarted = false;
    im.timelineRunning = false;
    im.timelineBpm = f.masterBpm;
    im.wallBeat = 0.0;
    im.deckBeat = 0.0;
    im.lastDeckTrackBeat = 0.0;
    im.haveDeckTrackBeat = false;
    im.lastTimelineNs = 0;
    if (startNow) {
        const Deck& outgoing = im.engine->deck(fromDeck);
        im.timelineStarted = true;
        im.timelineRunning = outgoing.playing.load();
        im.haveLastBeat = im.timelineRunning;
        if (const TrackDataPtr track = outgoing.track())
            im.lastDeckTrackBeat = transitionBeatAtSec(
                f, *track, outgoing.positionSec());
        else
            im.lastDeckTrackBeat = outgoing.beatPosition();
        im.haveDeckTrackBeat = true;
        const double effective = outgoing.effectiveBpm();
        if (effective > 0.0) im.timelineBpm = effective;
        im.timelineClock.start();
    }
    im.preStateTransportApplied = false;
    im.incomingPreviewControl = ControlId::Count;
    const Deck& outgoing = im.engine->deck(fromDeck);
    im.waitingLoopWrappedSeconds = outgoing.loopWrappedSeconds();
    im.waitingLoopStartSec = outgoing.loopStartSec.load();
    im.waitingLoopEndSec = outgoing.loopEndSec.load();

    im.active = true;
    im.engine->clearTonePlay();
    if (f.tonePlay && f.tonePlay->enabled) {
        const auto track = im.engine->deck(fromDeck).track();
        if (!track && error) *error = "Tone play needs the outgoing song loaded.";
        if (!track || !im.engine->prepareTonePlay(*f.tonePlay, fromDeck,
                track->secAtCanonicalBeat(f.tonePlay->sourceStartBeat),
                track->secAtCanonicalBeat(f.tonePlay->sourceEndBeat),
                transitionSecAtBeat(f, *track, im.anchorFrom), error)) {
            im.active = false;
            return false;
        }
        im.bus->dispatch({kNoDeck, ControlId::TonePlayEnable, 1.0}, Origin::System);
    }
    if (!im.externalClock) im.timer.start();
    return true;
}

void TransitionPlayer::abort() {
    Impl& im = *impl_;
    if (!im.active) return;
    im.timer.stop();
    im.active = false;
    im.bus->dispatch({kNoDeck, ControlId::TonePlayEnable, 0.0}, Origin::System);
    emit finished(false);
}

bool TransitionPlayer::isActive() const { return impl_->active; }

void transitionPlayerSetMode(TransitionPlayer* player, PlayerMode mode) {
    modeTable()[player] = mode;
}

void transitionPlayerUseExternalClock(TransitionPlayer* player, bool external) {
    if (!player || player->impl_->active) return;
    player->impl_->externalClock = external;
}

void transitionPlayerAdvanceToBeat(TransitionPlayer* player, double beat) {
    if (!player || !player->impl_->externalClock) return;
    player->impl_->lastBeat = beat;
    player->advanceToBeat(beat);
}

void transitionPlayerPreserveOutgoingSetupTempo(TransitionPlayer* player,
                                                bool preserve) {
    preserveOutgoingTempoTable()[player] = preserve;
}

} // namespace gvt
