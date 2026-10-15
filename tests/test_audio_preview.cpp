// Exclusive editor-preview routing must neither advance nor mutate live decks.
#include "audio/AudioEngine.h"
#include "audio/AudioDeviceTestAccess.h"
#include "control/ControlBus.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    ++failures; } } while (0)

struct ConstantPreview final : gvt::AudioPreviewSource {
    float value = .25f;
    void read(float* output, int frames) noexcept override {
        for (int i = 0; i < frames * 2; ++i) output[i] = value;
    }
};

gvt::TrackDataPtr track()
{
    auto result = std::make_shared<gvt::TrackData>();
    result->durationSec = 2.0;
    result->bpm = 120.0;
    result->pcm.resize(static_cast<std::size_t>(gvt::kSampleRate) * 4U, 0.1f);
    return result;
}

void separate_preparation_receives_the_full_mix_without_a_live_queue()
{
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    engine.deck(0).loadTrack(track());
    engine.deck(1).loadTrack(track());
    engine.deck(0).fader.store(.3f);
    engine.deck(1).fader.store(.7f);
    engine.deck(0).play();
    engine.deck(1).play();
    CHECK(!engine.liveProgramActive());
    CHECK(!engine.headphoneCue[0].load() && !engine.headphoneCue[1].load());
    CHECK(!engine.masterCue.load() && engine.headphoneMix.load() == 0.f);
    float main[512]{}, prep[512]{};
    detail::AudioDeviceTestAccess::renderSplitOutput(engine, main, prep, 256);
    for (int i = 0; i < 512; ++i) {
        CHECK(main[i] > .01f);
        CHECK(std::fabs(prep[i] - main[i]) < 1e-6f);
    }
    for (int i = 0; i < 2; ++i)
        CHECK(std::fabs(engine.deck(i).positionSec() - 256.0 / kSampleRate) < 1e-9);
    CHECK(engine.headphoneSignalLevel() > .01f);

    // Explicit pre-fader monitoring still overrides the full preparation mix.
    engine.deck(0).fader.store(0.f);
    engine.deck(1).stop();
    bus.dispatch({0, ControlId::HeadphoneCue, 1}, Origin::Midi);
    detail::AudioDeviceTestAccess::renderSplitOutput(engine, main, prep, 256);
    for (int i = 0; i < 512; ++i) {
        CHECK(std::fabs(main[i]) < 1e-6f);
        CHECK(prep[i] > .01f);
    }
    bus.dispatch({0, ControlId::HeadphoneCue, 0}, Origin::Midi);
    detail::AudioDeviceTestAccess::renderSplitOutput(engine, main, prep, 256);
    for (float sample : prep) CHECK(std::fabs(sample) < 1e-6f);
}

void separate_preparation_receives_preview_before_during_and_after_live_routing()
{
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    ConstantPreview preview, program;
    program.value = .125f;
    engine.deck(0).loadTrack(track());
    engine.deck(0).seekSec(.5);
    const double position = engine.deck(0).positionSec();
    float main[512]{}, prep[512]{};
    QString error;
    for (bool live : {false, true, false}) {
        if (live) CHECK(engine.acquireLiveProgram(&program, &error));
        CHECK(engine.acquireExclusivePreview(&preview, &error));
        detail::AudioDeviceTestAccess::renderSplitOutput(engine, main, prep, 256);
        for (int i = 0; i < 512; ++i) {
            CHECK(main[i] == (live ? .125f : .25f));
            CHECK(prep[i] == .25f);
        }
        CHECK(engine.deck(0).positionSec() == position);
        engine.releaseExclusivePreview(&preview);
        if (live) CHECK(engine.releaseLiveProgram(&program, &error));
    }
    // A newly paused/ended preview must not leave stale audition in the ring.
    detail::AudioDeviceTestAccess::renderSplitOutput(engine, main, prep, 256);
    for (float sample : prep) CHECK(sample == 0.f);
}
}

int main()
{
    separate_preparation_receives_the_full_mix_without_a_live_queue();
    separate_preparation_receives_preview_before_during_and_after_live_routing();
    gvt::ControlBus bus;
    gvt::AudioEngine engine(&bus);
    engine.deck(0).loadTrack(track());
    engine.deck(0).play();
    const double before = engine.deck(0).positionSec();
    ConstantPreview preview;
    QString error;
    CHECK(engine.acquireExclusivePreview(&preview, &error));
    CHECK(engine.exclusivePreviewActive());
    float output[512] {};
    engine.renderOffline(output, 256);
    CHECK(std::fabs(output[0] - 0.25f) < 1e-6f);
    CHECK(std::fabs(engine.deck(0).positionSec() - before) < 1e-9);
    bus.dispatch({0, gvt::ControlId::Fader, 0.1}, gvt::Origin::Ui);
    CHECK(std::fabs(engine.deck(0).fader.load() - 1.0f) < 1e-6f);
    bus.dispatch({0, gvt::ControlId::Fader, 0.2}, gvt::Origin::Replay);
    CHECK(std::fabs(engine.deck(0).fader.load() - 1.0f) < 1e-6f);
    bus.dispatch({0, gvt::ControlId::Stop, 1.0}, gvt::Origin::System);
    CHECK(engine.deck(0).playing.load());
    float fourChannel[64 * 4] {};
    engine.renderOfflineFourChannel(fourChannel, 64);
    CHECK(std::fabs(fourChannel[0] - 0.25f) < 1e-6f);
    CHECK(std::fabs(fourChannel[1] - 0.25f) < 1e-6f);
    CHECK(std::fabs(fourChannel[2] - 0.25f) < 1e-6f);
    CHECK(std::fabs(fourChannel[3] - 0.25f) < 1e-6f);
    // Explicit mute still disables FLX4 phones without changing normal MASTER.
    CHECK(engine.switchPreparationOutput("__muted__", &error));
    engine.renderOfflineFourChannel(fourChannel, 64);
    CHECK(fourChannel[0] == .25f && fourChannel[1] == .25f);
    CHECK(fourChannel[2] == 0.f && fourChannel[3] == 0.f);
    engine.releaseExclusivePreview(&preview);
    CHECK(!engine.exclusivePreviewActive());
    engine.renderOffline(output, 256);
    CHECK(engine.deck(0).positionSec() > before);
    if (failures) return 1;
    std::printf("test_audio_preview: exclusive source isolation passed\n");
    return 0;
}
