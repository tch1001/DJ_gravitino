// TransitionRecorder — logs Human-origin ControlBus events beat-stamped
// against the outgoing deck's beatgrid. Owner: claude-transitions.
#include "TransitionEngine.h"
#include "TransitionImpls.h"
#include "../performance/PerformancePads.h"

#include <QDateTime>
#include <QUuid>
#include <cmath>
#include <vector>

namespace gvt {

namespace {

constexpr double kCoalesceBeats = 0.05;  // merge same-key events closer than this
constexpr double kLinearEps     = 0.01;  // value tolerance for thinning

Role roleForDeck(DeckId deck, int fromDeck) {
    if (deck == kNoDeck) return Role::Mixer;
    return (deck == fromDeck) ? Role::FromDeck : Role::ToDeck;
}

GvtInitialState captureDeckState(const Deck& deck) {
    GvtInitialState state;
    const TrackDataPtr track = deck.track();
    if (!track) return state;

    state.captured = true;
    state.playing = deck.playing.load();
    state.positionBeat = track->canonicalBeatAtSec(deck.positionSec());
    const double cueSec = deck.cuePointSec.load();
    state.cueBeat = std::isfinite(cueSec) && cueSec >= 0.0
                        ? track->canonicalBeatAtSec(cueSec)
                        : state.positionBeat;
    state.tempoRatio = deck.tempoRatio.load();
    state.fader = deck.fader.load();
    state.trimCaptured = false;
    state.eqLow = deck.eqLow.load();
    state.eqMid = deck.eqMid.load();
    state.eqHigh = deck.eqHigh.load();
    state.filter = deck.filter.load();
    state.quantizeCaptured = true;
    state.quantize = deck.quantizeHotCues.load();
    state.loopActive = deck.loopActive.load();
    const double loopStart = deck.loopStartSec.load();
    const double loopEnd = deck.loopEndSec.load();
    state.loopStartBeat = std::isfinite(loopStart) && loopStart >= 0.0
                              ? track->canonicalBeatAtSec(loopStart)
                              : state.positionBeat;
    state.loopEndBeat = std::isfinite(loopEnd) && loopEnd >= 0.0
                            ? track->canonicalBeatAtSec(loopEnd)
                            : state.positionBeat;
    state.fxType = deck.fxType.load();
    state.fxOn = deck.fxOn.load();
    state.fxWet = deck.fxWet.load();
    state.fxBeats = deck.fxBeats.load();
    state.stemVocals = deck.stemVocals.load();
    state.stemMelody = deck.stemMelody.load();
    state.stemBass = deck.stemBass.load();
    state.stemDrums = deck.stemDrums.load();
    return state;
}

} // namespace

TransitionRecorder::TransitionRecorder(ControlBus* bus, AudioEngine* engine,
                                       QObject* parent)
    : QObject(parent), impl_(new Impl) {
    impl_->bus = bus;
    impl_->engine = engine;

    connect(bus, &ControlBus::eventDispatched, this,
            [this](const ControlEvent& e, Origin origin) {
        Impl& im = *impl_;
        if (!im.recording) return;

        const double beat = im.currentBeat(&e);

        // Capture the TO-deck anchor the moment it first starts playing.
        if (!im.toAnchorSet) {
            const bool playEvent = (e.deck == im.toDeck &&
                                    e.id == ControlId::Play && e.value >= 0.5);
            if (playEvent || im.engine->deck(im.toDeck).playing.load()) {
                const TrackDataPtr track =
                    im.engine->deck(im.toDeck).track();
                im.toAnchorBeat = track
                    ? track->canonicalBeatAtSec(
                          im.engine->deck(im.toDeck).positionSec())
                    : im.engine->deck(im.toDeck).beatPosition();
                im.toAnchorSet = true;
            }
        }

        // Only human origins are recorded — never Replay or System.
        if (origin != Origin::Ui && origin != Origin::Midi) return;

        if (e.id == ControlId::BeatSync) {
            if (e.deck < 0 || e.deck >= kNumDecks || !std::isfinite(e.value) ||
                e.value <= 0 || im.engine->exclusivePreviewActive()) return;
            const Deck& target = im.engine->deck(e.deck);
            const Deck& other = im.engine->deck(1 - e.deck);
            if (!target.track() || !other.track()) return;
            const double bpm = other.effectiveBpm();
            if (bpm <= 0 || !std::isfinite(bpm) ||
                std::abs(target.effectiveBpm() - bpm) > 1e-9) return;
            // A sync tap is a discrete tempo assignment. The transient gesture
            // hint prevents coalescing/thinning it into a fader glide; it is
            // cleared below before producing the portable recording.
            GvtEvent tempo{std::max(0.0, beat), roleForDeck(e.deck, im.fromDeck),
                           ControlId::Tempo, target.tempoRatio.load(), Curve::Step};
            tempo.gestureControl = ControlId::BeatSync;
            im.events.push_back(tempo);
            im.events.push_back({tempo.beat, tempo.role, ControlId::TempoSync, 1.0, Curve::Step});
            emit eventCaptured(int(im.events.size()));
            return;
        }

        // Performance-pad controls are host gesture hints rather than audio
        // events. Preserve the selected layer and attach it to the immediately
        // following audible state change so Tutorial can teach the button that
        // caused PLAY/LOOP/FX instead of only describing the resulting state.
        if (e.id >= ControlId::PerformancePad1 &&
            e.id <= ControlId::PerformancePad8) {
            im.gesturePending = true;
            im.gestureDeck = e.deck;
            im.gestureControl = e.id;
            im.gesturePadMode = static_cast<int>(std::lround(e.value));
            return;
        }

        // Jog nudges are transient rate bends; headphone monitoring is local
        // to the DJ and never part of the audible transition. Skip both.
        if (e.id == ControlId::Jog ||
            e.id == ControlId::PlatterScratch ||
            e.id == ControlId::PlatterTouch ||
            e.id == ControlId::BrowseNavigate ||
            e.id == ControlId::BrowseSelect ||
            e.id == ControlId::PerformancePadMode ||
            e.id == ControlId::TempoRange ||
            (e.id >= ControlId::PerformancePad1 &&
             e.id <= ControlId::PerformancePad8) ||
            e.id == ControlId::HeadphoneCue ||
            e.id == ControlId::MasterCue ||
            e.id == ControlId::HeadphoneMix ||
            e.id == ControlId::Trim ||
            e.id == ControlId::Crossfader ||
            e.id == ControlId::CrossfaderEnabled ||
            e.id == ControlId::BeatSync ||
            e.id == ControlId::TonePlayEnable)
            return;

        if (e.deck >= 0 && e.deck < kNumDecks &&
            e.id >= ControlId::HotCue1 && e.id <= ControlId::HotCue8) {
            const int pad = static_cast<int>(e.id) -
                            static_cast<int>(ControlId::HotCue1);
            const TrackDataPtr track = im.engine->deck(e.deck).track();
            if (track && std::isfinite(track->hotCues[pad]) &&
                track->hotCues[pad] >= 0.0) {
                auto& mappings = e.deck == im.fromDeck
                                     ? im.fromHotCueBeats : im.toHotCueBeats;
                // Preserve the assignment at the first recorded use. A pad
                // edited later in the same take must not rewrite what the
                // earlier gesture actually meant.
                if (!hotCueBeatIsMapped(
                        mappings[static_cast<std::size_t>(pad)]))
                    mappings[static_cast<std::size_t>(pad)] =
                        track->canonicalBeatAtSec(track->hotCues[pad]);
            }
        }
        if (e.deck >= 0 && e.deck < kNumDecks &&
            e.id >= ControlId::SavedLoop1 &&
            e.id <= ControlId::SavedLoop8) {
            const int pad = static_cast<int>(e.id) -
                            static_cast<int>(ControlId::SavedLoop1);
            const TrackDataPtr track = im.engine->deck(e.deck).track();
            auto& mappings = e.deck == im.fromDeck
                                 ? im.fromSavedLoops : im.toSavedLoops;
            TransitionSavedLoop& loop =
                mappings[static_cast<std::size_t>(pad)];
            if (track && loop.id.isEmpty()) {
                const SavedLoopSlot& slot = track->savedLoops[pad];
                if (slot.isSet()) {
                    const bool outgoing = e.deck == im.fromDeck;
                    loop.id = QStringLiteral("%1-loop-%2")
                                  .arg(outgoing
                                           ? QStringLiteral("outgoing")
                                           : QStringLiteral("incoming"))
                                  .arg(pad + 1);
                    loop.role = outgoing ? Role::FromDeck : Role::ToDeck;
                    loop.startTrackBeat =
                        track->canonicalBeatAtSec(slot.startSec);
                    loop.endTrackBeat =
                        track->canonicalBeatAtSec(slot.endSec);
                    loop.label = slot.label.isEmpty()
                                     ? QStringLiteral("LOOP %1").arg(pad + 1)
                                     : slot.label;
                    loop.purpose = QStringLiteral("saved-loop");
                    loop.color = QStringLiteral("#e8a13a");
                    loop.pairingGroup = QStringLiteral("pad-%1").arg(pad + 1);
                    loop.preferredPad = pad;
                }
            }
        }

        GvtEvent g;
        g.beat = std::max(0.0, beat);
        g.role = roleForDeck(e.deck, im.fromDeck);
        g.control = e.id;
        g.value = e.value;
        g.curve = Curve::Step;
        if (im.gesturePending && im.gestureDeck == e.deck) {
            g.gestureControl = im.gestureControl;
            g.gesturePadMode = im.gesturePadMode;
            im.gesturePending = false;
            im.gestureDeck = kNoDeck;
            im.gestureControl = ControlId::Count;
            im.gesturePadMode = -1;
        }

        // Coalesce dense runs of the same continuous (role, control) into
        // fixed 0.05-beat buckets: update the bucket's value but NEVER move
        // its beat forward — a rolling window would swallow a whole slow
        // gesture into one snap. Negative deltas (clock jumps) start a new
        // event instead of corrupting an old bucket.
        if (!controlIsTrigger(g.control) && g.gestureControl == ControlId::Count) {
            for (auto it = im.events.rbegin(); it != im.events.rend(); ++it) {
                if (it->role != g.role || it->control != g.control) continue;
                if (it->gestureControl != ControlId::Count) break;
                const double delta = g.beat - it->beat;
                if (delta >= 0.0 && delta < kCoalesceBeats) {
                    it->value = g.value;
                    emit eventCaptured((int)im.events.size());
                    return;
                }
                break;
            }
        }
        im.events.push_back(g);
        emit eventCaptured((int)im.events.size());
    });
}

TransitionRecorder::~TransitionRecorder() = default;

void TransitionRecorder::start(int fromDeck) {
    Impl& im = *impl_;
    im.fromDeck = fromDeck;
    im.toDeck = (fromDeck == 0) ? 1 : 0;
    const TrackDataPtr fromTrack = im.engine->deck(fromDeck).track();
    im.anchorBeat = fromTrack
        ? fromTrack->canonicalBeatAtSec(
              im.engine->deck(fromDeck).positionSec())
        : im.engine->deck(fromDeck).beatPosition();
    im.masterBpm = im.engine->deck(fromDeck).effectiveBpm();
    im.initialFrom = captureDeckState(im.engine->deck(fromDeck));
    im.initialTo = captureDeckState(im.engine->deck(im.toDeck));
    im.toAnchorSet = false;
    im.toAnchorBeat = 0.0;
    // If the incoming deck is already rolling, its anchor is NOW — waiting for
    // the first bus event would record it beats late.
    if (im.engine->deck(im.toDeck).playing.load()) {
        const TrackDataPtr toTrack = im.engine->deck(im.toDeck).track();
        im.toAnchorBeat = toTrack
            ? toTrack->canonicalBeatAtSec(
                  im.engine->deck(im.toDeck).positionSec())
            : im.engine->deck(im.toDeck).beatPosition();
        im.toAnchorSet = true;
    }
    im.haveLastBeat = im.engine->deck(fromDeck).playing.load();
    im.lastBeat = 0.0;
    im.timelineRunning = im.haveLastBeat;
    im.timelineBpm = im.masterBpm;
    im.wallBeat = 0.0;
    im.deckBeat = 0.0;
    im.lastDeckTrackBeat = im.engine->deck(fromDeck).beatPosition();
    im.haveDeckTrackBeat = true;
    im.timelineClock.start();
    im.lastTimelineNs = 0;
    im.fromHotCueBeats.fill(kUnmappedHotCueBeat);
    im.toHotCueBeats.fill(kUnmappedHotCueBeat);
    im.fromSavedLoops.fill(TransitionSavedLoop {});
    im.toSavedLoops.fill(TransitionSavedLoop {});
    im.events.clear();
    im.gesturePending = false;
    im.gestureDeck = kNoDeck;
    im.gestureControl = ControlId::Count;
    im.gesturePadMode = -1;
    im.recording = true;
}

bool TransitionRecorder::isRecording() const { return impl_->recording; }

void TransitionRecorder::cancel() {
    impl_->recording = false;
    impl_->events.clear();
    impl_->gesturePending = false;
}

GvtFile TransitionRecorder::finish() {
    Impl& im = *impl_;
    const double authoredEndBeat = std::max(0.0, im.currentBeat());
    im.recording = false;

    GvtFile f;
    f.version = 1;
    f.sourceFormat = TransitionSourceFormat::PortableYaml;
    f.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    f.created = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    f.requirements = {QStringLiteral("timeline.v1"),
                      QStringLiteral("temporary-cues.v1"),
                      QStringLiteral("temporary-loops.v1"),
                      QStringLiteral("timeline-end.v1")};
    f.endBeat = authoredEndBeat;

    auto fillRef = [&](GvtTrackRef& ref, int deckIdx) {
        if (TrackDataPtr t = im.engine->deck(deckIdx).track()) {
            ref.title = t->title;
            ref.artist = t->artist;
            if (!t->artist.isEmpty()) ref.artists.append(t->artist);
            ref.bpm = t->bpm;
            ref.durationSec = t->durationSec;
            ref.durationBeats = t->bpm > 0.0
                                    ? t->durationSec * t->bpm / 60.0 : 0.0;
            ref.referenceDownbeatSec = t->firstBeatSec;
            ref.isrc = t->isrc;
            ref.musicBrainzRecording = t->musicBrainzRecording;
            ref.fingerprint = t->fingerprint;
            if (!t->structureFingerprint.isEmpty())
                ref.fingerprints.push_back(
                    {QStringLiteral("gravitino-structure-2"),
                     t->structureFingerprint, {}});
            if (!t->fingerprint.isEmpty())
                ref.fingerprints.push_back(
                    {QStringLiteral("gvfp1"), t->fingerprint, {}});
        }
    };
    fillRef(f.from, im.fromDeck);
    fillRef(f.to, im.toDeck);

    f.anchorFromBeat = im.anchorBeat;
    if (!im.toAnchorSet) { // fall back: TO-deck position at finish
        const TrackDataPtr toTrack = im.engine->deck(im.toDeck).track();
        im.toAnchorBeat = toTrack
            ? toTrack->canonicalBeatAtSec(
                  im.engine->deck(im.toDeck).positionSec())
            : im.engine->deck(im.toDeck).beatPosition();
    }
    f.anchorToBeat = im.toAnchorBeat;
    f.masterBpm = im.masterBpm;
    f.initialComplete = true;
    f.initialFrom = im.initialFrom;
    f.initialTo = im.initialTo;
    f.initialMixerCaptured = false;
    f.initialCrossfader = 0.0;
    f.fromHotCueBeats = im.fromHotCueBeats;
    f.toHotCueBeats = im.toHotCueBeats;

    // Sort, then thin per-key runs: drop intermediate continuous points that
    // sit on the line between their kept neighbors; survivors past the first
    // of a run become Linear. Triggers are always kept (Step).
    std::stable_sort(im.events.begin(), im.events.end(),
                     [](const GvtEvent& a, const GvtEvent& b) { return a.beat < b.beat; });

    std::vector<bool> keep(im.events.size(), true);
    // Group indices per (role, control) for continuous controls.
    for (size_t i = 0; i < im.events.size(); ++i) {
        const GvtEvent& first = im.events[i];
        if (controlIsTrigger(first.control)) continue;
        // Collect the whole run for this key starting from its first event.
        bool isFirstOfKey = true;
        for (size_t j = 0; j < i; ++j)
            if (im.events[j].role == first.role &&
                im.events[j].control == first.control) { isFirstOfKey = false; break; }
        if (!isFirstOfKey) continue;

        std::vector<size_t> run;
        for (size_t j = i; j < im.events.size(); ++j)
            if (im.events[j].role == first.role &&
                im.events[j].control == first.control)
                run.push_back(j);
        const auto thinRun = [&](const std::vector<size_t> &segment) {
            const auto &run = segment;
            if (run.size() < 2)
                return;
            // Greedy thinning: anchor at last kept point, drop middles that are
            // linear (within eps) between the anchor and the next point.
            size_t a = 0;
            for (size_t m = 1; m + 1 < run.size(); ++m) {
                const GvtEvent &pa = im.events[run[a]];
                const GvtEvent &pm = im.events[run[m]];
                const GvtEvent &pb = im.events[run[m + 1]];
                const double span = pb.beat - pa.beat;
                double expect = pb.value;
                if (span > 1e-9)
                    expect = pa.value + (pb.value - pa.value) * (pm.beat - pa.beat) / span;
                if (std::fabs(pm.value - expect) <= kLinearEps)
                    keep[run[m]] = false;
                else
                    a = m;
            }
            // Survivors after the first of the run glide linearly into place —
            // unless the value jumped (a toggle like a stem mute or a fader slam
            // must snap on replay, not fade across the gap since the last event).
            bool firstKept = true;
            double prevKeptValue = 0.0;
            for (size_t idx : run) {
                if (!keep[idx])
                    continue;
                const bool bigJump =
                    !firstKept && std::fabs(im.events[idx].value - prevKeptValue) > 0.45;
                im.events[idx].curve = (firstKept || bigJump) ? Curve::Step : Curve::Linear;
                prevKeptValue = im.events[idx].value;
                firstKept = false;
            }
        };
        // A pad macro is an instantaneous state assignment, even for knobs.
        // Never smear its press/release across the preceding hold or coalesce
        // away a quick tap. Manual knob streams after it can still be thinned.
        std::vector<size_t> segment;
        for (const auto idx : run) {
            if (im.events[idx].gestureControl != ControlId::Count && !segment.empty()) {
                thinRun(segment);
                segment.clear();
            }
            segment.push_back(idx);
        }
        thinRun(segment);
    }

    for (size_t i = 0; i < im.events.size(); ++i) {
        if (!keep[i]) continue;
        auto event = im.events[i];
        if (event.gestureControl == ControlId::BeatSync)
            event.gestureControl = ControlId::Count;
        f.events.push_back(event);
    }

    // Hot-cue events only name a pad. Capture the pad's actual track beat so
    // Tutorial can verify that a later library/controller setup points to the
    // same musical moment. This is captured at finish so a cue first assigned
    // during the recording is included too.
    for (const GvtEvent& event : f.events) {
        if (event.control < ControlId::HotCue1 ||
            event.control > ControlId::HotCue8 || event.role == Role::Mixer)
            continue;
        const int pad = static_cast<int>(event.control) -
                        static_cast<int>(ControlId::HotCue1);
        const int physicalDeck = event.role == Role::FromDeck
                                     ? im.fromDeck : im.toDeck;
        const TrackDataPtr track = im.engine->deck(physicalDeck).track();
        if (!track) continue;
        const double sec = track->hotCues[pad];
        if (!std::isfinite(sec) || sec < 0.0) continue;
        auto& mappings = event.role == Role::FromDeck
                             ? f.fromHotCueBeats : f.toHotCueBeats;
        if (!hotCueBeatIsMapped(mappings[static_cast<std::size_t>(pad)]))
            mappings[static_cast<std::size_t>(pad)] =
                track->canonicalBeatAtSec(sec);
    }

    // Keep timing and tempo at the precision produced by the audio engine.
    // Coarser rounding made a 129.91-BPM incoming track drift audibly when a
    // 14-bit tempo ratio was reduced to only three decimals. Channel/fader
    // controls remain at 0.001 because that is their actual UI resolution.
    auto q = [](double v, double step) { return std::round(v / step) * step; };
    constexpr double kPrecise = 0.000001;
    // BPM and tempo ratios retain their full precision: rounding a matched
    // ratio introduces drift when replayed against its native BPM.
    f.from.durationSec = q(f.from.durationSec, 0.01);
    f.to.durationSec = q(f.to.durationSec, 0.01);
    f.anchorFromBeat = q(f.anchorFromBeat, kPrecise);
    f.anchorToBeat = q(f.anchorToBeat, kPrecise);
    const auto quantizeState = [&q](GvtInitialState& state) {
        constexpr double precise = 0.000001;
        state.positionBeat = q(state.positionBeat, precise);
        state.cueBeat = q(state.cueBeat, precise);
        state.fader = q(state.fader, 0.001);
        state.trim = q(state.trim, 0.001);
        state.eqLow = q(state.eqLow, 0.001);
        state.eqMid = q(state.eqMid, 0.001);
        state.eqHigh = q(state.eqHigh, 0.001);
        state.filter = q(state.filter, 0.001);
        state.loopStartBeat = q(state.loopStartBeat, precise);
        state.loopEndBeat = q(state.loopEndBeat, precise);
        state.fxWet = q(state.fxWet, 0.001);
        state.fxBeats = q(state.fxBeats, 0.001);
        state.stemVocals = q(state.stemVocals, 0.001);
        state.stemMelody = q(state.stemMelody, 0.001);
        state.stemBass = q(state.stemBass, 0.001);
        state.stemDrums = q(state.stemDrums, 0.001);
    };
    quantizeState(f.initialFrom);
    quantizeState(f.initialTo);
    for (auto* mappings : {&f.fromHotCueBeats, &f.toHotCueBeats})
        for (double& beat : *mappings)
            if (hotCueBeatIsMapped(beat)) beat = q(beat, kPrecise);
    for (auto* mappings : {&im.fromSavedLoops, &im.toSavedLoops}) {
        for (TransitionSavedLoop& loop : *mappings) {
            if (loop.id.isEmpty()) continue;
            loop.startTrackBeat = q(loop.startTrackBeat, kPrecise);
            loop.endTrackBeat = q(loop.endTrackBeat, kPrecise);
        }
    }
    for (GvtEvent& e : f.events) {
        e.beat = q(e.beat, kPrecise);
        if (e.control != ControlId::Tempo) e.value = q(e.value, 0.001);
    }
    double finalEndBeat = authoredEndBeat;
    for (const GvtEvent& event : f.events)
        finalEndBeat = std::max(finalEndBeat, event.beat);
    f.endBeat = q(finalEndBeat, kPrecise);

    static const QStringList cueColors {
        QStringLiteral("#e85d75"), QStringLiteral("#f09a4a"),
        QStringLiteral("#e4cb58"), QStringLiteral("#66c783"),
        QStringLiteral("#55b9df"), QStringLiteral("#7089ed"),
        QStringLiteral("#9a72e8"), QStringLiteral("#df70bc")};
    const auto addCues = [&f](Role role, const std::array<double, 8>& beats,
                              const QString& side) {
        for (int pad = 0; pad < 8; ++pad) {
            const double beat = beats[static_cast<std::size_t>(pad)];
            if (!hotCueBeatIsMapped(beat)) continue;
            TransitionHotCue cue;
            cue.id = QStringLiteral("%1-cue-%2").arg(side).arg(pad + 1);
            cue.role = role;
            cue.trackBeat = beat;
            cue.label = QStringLiteral("CUE %1").arg(pad + 1);
            cue.purpose = QStringLiteral("hot-cue");
            cue.color = cueColors.at(pad);
            cue.pairingGroup = QStringLiteral("pad-%1").arg(pad + 1);
            cue.preferredPad = pad;
            f.transitionCues.push_back(cue);
        }
    };
    addCues(Role::FromDeck, f.fromHotCueBeats, QStringLiteral("outgoing"));
    addCues(Role::ToDeck, f.toHotCueBeats, QStringLiteral("incoming"));
    for (const auto* mappings : {&im.fromSavedLoops, &im.toSavedLoops})
        for (const TransitionSavedLoop& loop : *mappings)
            if (!loop.id.isEmpty()) f.transitionLoops.push_back(loop);
    for (GvtEvent& event : f.events) {
        if (event.role == Role::Mixer) continue;
        if (event.control >= ControlId::HotCue1 &&
            event.control <= ControlId::HotCue8) {
            const int pad = static_cast<int>(event.control) -
                            static_cast<int>(ControlId::HotCue1);
            event.cueId = QStringLiteral("%1-cue-%2")
                              .arg(event.role == Role::FromDeck
                                       ? QStringLiteral("outgoing")
                                       : QStringLiteral("incoming"))
                              .arg(pad + 1);
            event.gestureControl = static_cast<ControlId>(
                static_cast<int>(ControlId::PerformancePad1) + pad);
            event.gesturePadMode =
                static_cast<int>(PerformancePadMode::Sampler);
        } else if (event.control >= ControlId::SavedLoop1 &&
                   event.control <= ControlId::SavedLoop8) {
            const int pad = static_cast<int>(event.control) -
                            static_cast<int>(ControlId::SavedLoop1);
            const auto& mappings = event.role == Role::FromDeck
                                       ? im.fromSavedLoops : im.toSavedLoops;
            const TransitionSavedLoop& loop =
                mappings[static_cast<std::size_t>(pad)];
            if (loop.id.isEmpty()) continue;
            event.loopId = loop.id;
            event.gestureControl = static_cast<ControlId>(
                static_cast<int>(ControlId::PerformancePad1) + pad);
            event.gesturePadMode =
                static_cast<int>(PerformancePadMode::Sampler);
        }
    }

    im.events.clear();
    return f;
}

} // namespace gvt

// TransitionEngine.h has no same-named .cpp, so AUTOMOC won't moc it on its
// own; this include makes AUTOMOC generate the meta-objects for both
// TransitionRecorder and TransitionPlayer into this TU.
#include "moc_TransitionEngine.cpp"
