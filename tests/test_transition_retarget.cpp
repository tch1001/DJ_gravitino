// Protects template-like song substitution without retiming authored actions,
// changing their semantics, or modifying the source transition.
#include "transitions/TransitionRetarget.h"
#include "transitions/PlayerMath.h"
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); ++failures; } } while (0)
}

int main()
{
    using namespace gvt;
    GvtFile source;
    source.id = "retarget-fixture"; source.name = "Original";
    source.sourceFormat = TransitionSourceFormat::PortableYaml;
    source.from.title = "Old outgoing"; source.to.title = "Incoming";
    source.from.bpm = source.to.bpm = source.masterBpm = 120;
    source.from.durationSec = source.to.durationSec = 160;
    source.anchorFromBeat = 8.25; source.anchorToBeat = -0.5; source.endBeat = 16;
    source.initialComplete = true;
    source.initialFrom.captured = source.initialTo.captured = true;
    source.initialFrom.tempoRatio = 1.1; source.initialTo.tempoRatio = .95;
    source.initialFrom.positionBeat = 8.25; source.initialFrom.cueBeat = 7.5;
    source.initialFrom.loopStartBeat = 8; source.initialFrom.loopEndBeat = 12;
    source.initialFrom.loopActive = true;
    source.fromHotCueBeats[0] = -1.25;
    TransitionHotCue cue; cue.id = "out-cue"; cue.role = Role::FromDeck; cue.trackBeat = 10.125;
    source.transitionCues.push_back(cue);
    cue.id = "in-cue"; cue.role = Role::ToDeck; cue.trackBeat = -.25;
    source.transitionCues.push_back(cue);
    TransitionSavedLoop loop; loop.id = "loop"; loop.role = Role::FromDeck; loop.startTrackBeat = 8; loop.endTrackBeat = 12;
    source.transitionLoops.push_back(loop);
    source.cues.push_back({3.5, "Leave this timeline label alone"});
    source.events = {{0, Role::ToDeck, ControlId::Play, 1, Curve::Step},
        {.25, Role::FromDeck, ControlId::Tempo, 1.2, Curve::Linear},
        {1.5, Role::FromDeck, ControlId::TransitionCue1, 1, Curve::Step},
        {8, Role::FromDeck, ControlId::EqLow, .25, Curve::SCurve},
        {12, Role::ToDeck, ControlId::Fader, 1, Curve::Linear}};
    source.events[2].cueId = "out-cue";
    source.events[2].gestureControl = ControlId::PerformancePad1;
    source.events[2].gesturePadMode = 0;
    source.events[3].extraYaml.insert("custom.flag", true);
    source.extensions.insert("test.unknown", QJsonObject{{"keep", true}});
    TonePlayPattern tone; tone.sourceStartBeat = 10.125; tone.sourceEndBeat = 10.375;
    tone.notes = {{4, .125, 61, .7}, {4.25, .125, 63, .8}};
    tone.sustain = TonePlaySustain{}; tone.sustain->loopStartBeat = 10.2; tone.sustain->loopEndBeat = 10.35;
    tone.sustain->continueVocalFromBeat = 10.15;
    source.tonePlay = tone;
    const auto before = transitionSerialize(source);
    auto replacement = source.from; replacement.title = "New song"; replacement.bpm = 100;
    GvtFile result; QString error;
    const bool retargeted = retargetTransitionEndpoint(source, true, replacement, 24.75, result, &error);
    CHECK(retargeted);
    if (!retargeted) { std::fprintf(stderr, "%s\n", qPrintable(error)); return 1; }
    CHECK(error.isEmpty());
    CHECK(transitionSerialize(source) == before);
    CHECK(result.masterBpm == source.masterBpm && result.endBeat == source.endBeat);
    CHECK(result.anchorFromBeat == 24.75 && result.anchorToBeat == source.anchorToBeat);
    CHECK(result.initialFrom.positionBeat == 24.75 && result.initialFrom.cueBeat == 24);
    CHECK(result.initialFrom.loopStartBeat == 24.5 && result.initialFrom.loopEndBeat == 28.5);
    CHECK(std::abs(result.initialFrom.tempoRatio * result.from.bpm - 132) < 1e-10);
    CHECK(result.initialTo.tempoRatio == source.initialTo.tempoRatio);
    CHECK(result.fromHotCueBeats[0] == 15.25 && !hotCueBeatIsMapped(result.fromHotCueBeats[1]));
    CHECK(result.transitionCues[0].trackBeat == 26.625 && result.transitionCues[1].trackBeat == -.25);
    CHECK(result.transitionLoops[0].startTrackBeat == 24.5 && result.transitionLoops[0].endTrackBeat == 28.5);
    CHECK(result.cues[0].beat == 3.5 && result.extensions == source.extensions);
    CHECK(result.tonePlay->sourceStartBeat == 26.625 && result.tonePlay->sourceEndBeat == 26.875);
    CHECK(std::abs(*result.tonePlay->sustain->continueVocalFromBeat - 26.65) < 1e-10);
    CHECK(result.tonePlay->notes[0].beat == 4 && result.tonePlay->notes[0].pitch == 61);
    CHECK(result.tonePlay->notes[0].duration == .125);
    CHECK(result.events.size() == source.events.size());
    for (size_t i = 0; i < result.events.size(); ++i) {
        const auto& a = source.events[i]; const auto& b = result.events[i];
        CHECK(a.beat == b.beat && a.role == b.role && a.control == b.control && a.curve == b.curve);
        CHECK(a.cueId == b.cueId && a.gestureControl == b.gestureControl && a.gesturePadMode == b.gesturePadMode);
        CHECK(a.extraYaml == b.extraYaml);
        if (a.control == ControlId::Tempo) CHECK(std::abs(a.value * source.from.bpm - b.value * result.from.bpm) < 1e-10);
        else CHECK(a.value == b.value);
    }
    CHECK(retargetTransitionEndpoint(source, false, replacement, 2.25, result, &error));
    CHECK(result.anchorFromBeat == source.anchorFromBeat && result.anchorToBeat == 2.25);
    CHECK(result.transitionCues[1].trackBeat == 2.5);
    CHECK(result.fromHotCueBeats[0] == -1.25);
    CHECK(serializeTonePlay(*result.tonePlay) == serializeTonePlay(*source.tonePlay));
    const auto prior = transitionSerialize(result);
    replacement.bpm = 1;
    CHECK(!retargetTransitionEndpoint(source, true, replacement, 0, result, &error));
    CHECK(transitionSerialize(result) == prior); // Reject unsupported ratios; never clip them.
    replacement.bpm = 120;
    CHECK(!retargetTransitionEndpoint(source, true, replacement, INFINITY, result, &error));
    source.sourceFormat = TransitionSourceFormat::LegacyGvt;
    CHECK(!retargetTransitionEndpoint(source, true, replacement, 0, result, &error));
    CHECK(error.contains("portable"));
    std::printf("transition retarget: %d failures\n", failures);
    return failures ? 1 : 0;
}
