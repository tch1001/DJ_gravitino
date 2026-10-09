// Private preview must survive a completely stalled GUI and preserve exact
// player/DSP output. Synthetic tracks only; no devices, settings or user files.
#include "transitions/TransitionPreview.h"
#include "transitions/TransitionEngine.h"
#include "transitions/TransitionPlayerExt.h"
#include <QCoreApplication>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <thread>

using namespace gvt;
namespace {
int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#c); ++failures; } } while(0)
TrackDataPtr track(double hz) {
    auto t = std::make_shared<TrackData>();
    t->bpm = 120; t->durationSec = 4;
    t->pcm.resize(4*kSampleRate*2);
    for (int i=0;i<4*kSampleRate;++i)
        t->pcm[i*2]=t->pcm[i*2+1]=.15f*std::sin(i*hz*6.283185307179586/kSampleRate);
    return t;
}
GvtFile recipe() {
    GvtFile f;
    f.from.bpm=f.to.bpm=f.masterBpm=120;
    f.initialComplete=true;
    f.initialFrom.captured=f.initialTo.captured=true;
    f.initialFrom.loopActive=true;
    f.initialFrom.loopStartBeat=0; f.initialFrom.loopEndBeat=.5;
    f.anchorToBeat=1;
    f.endBeat=2.000125;
    f.events={{.125,Role::ToDeck,ControlId::Play,1,Curve::Step},
        {.333,Role::FromDeck,ControlId::EqLow,.25,Curve::Linear},
        {.7,Role::FromDeck,ControlId::LoopExit,1,Curve::Step},
        {1,Role::FromDeck,ControlId::Tempo,1.1,Curve::Step},
        {1.2,Role::ToDeck,ControlId::FxWet,.2,Curve::SCurve}};
    return f;
}
void gui_stalls_do_not_change_preview_audio_or_starve_the_callback(bool keyLock) {
    ControlBus bus;
    AudioEngine reference(&bus);
    auto out=track(220), in=track(330);
    reference.deck(0).loadTrack(out); reference.deck(1).loadTrack(in);
    reference.deck(0).preservePitch=keyLock;
    reference.deck(1).preservePitch=keyLock;
    const auto context=captureTransitionPlaybackContext(reference,0);
    auto file=recipe();
    TransitionPreview preview;
    QString error;
    CHECK(preview.prepare(file,out,in,{},{},context,0,&error));
    CHECK(error.isEmpty());
    // A second instance on the GUI thread exercises thread-local player state.
    TransitionPlayer player(&bus,&reference);
    transitionPlayerUseExternalClock(&player,true);
    prepareTransitionSetup(bus,reference,file,0);
    positionTransitionPerform(reference,file,0);
    CHECK(player.arm(file,0,true,&error));
    bus.dispatch({0,ControlId::Play,1},Origin::Replay);
    std::vector<float> expected;
    double beat=0;
    std::array<float,512> block{};
    while (beat<*file.endBeat) {
        transitionPlayerAdvanceToBeat(&player,beat);
        const double bpm=reference.deck(0).effectiveBpm();
        const int n=transitionRenderFrames(file,beat,bpm,*file.endBeat,256);
        reference.renderOffline(block.data(),n);
        expected.insert(expected.end(),block.begin(),block.begin()+n*2);
        beat+=double(n)/kSampleRate*bpm/60;
    }
    std::vector<float> actual;
    std::thread callback([&] {
        std::array<float,1024> buffer{};
        auto deadline=std::chrono::steady_clock::now();
        for (int blocks=0; preview.active && blocks<150; ++blocks) {
            preview.read(buffer.data(),512);
            actual.insert(actual.end(),buffer.begin(),buffer.end());
            deadline+=std::chrono::nanoseconds(10666667);
            std::this_thread::sleep_until(deadline);
        }
    });
    // No Qt event processing at all: much longer than the ring's capacity.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    callback.join();
    CHECK(!preview.active);
    CHECK(preview.underruns()==0);
    CHECK(actual.size()>=expected.size());
    double maximum=0;
    for (std::size_t i=0;i<std::min(expected.size(),actual.size());++i)
        maximum=std::max(maximum,double(std::abs(expected[i]-actual[i])));
    CHECK(maximum<1e-6);
    CHECK(std::abs(preview.audibleBeat.load()-beat)<1e-9);
    CHECK(out->hotCues[0]==-1 && in->hotCues[0]==-1);
    preview.stop();
    // Fresh preparation, cursor seek and queued UI commands are isolated.
    CHECK(preview.prepare(file,out,in,{},{},context,.75,&error));
    preview.dispatch(Role::FromDeck,ControlId::Fader,.6);
    preview.read(block.data(),256);
    CHECK(preview.audibleBeat>.75);
    preview.stop();
    file.unsupportedRequirements<<"unknown.future";
    CHECK(!preview.prepare(file,out,in,{},{},context,0,&error));
    CHECK(!preview.active && error.contains("capabilities"));
}
}
int main(int argc,char**argv) {
    QCoreApplication app(argc,argv);
    gui_stalls_do_not_change_preview_audio_or_starve_the_callback(false);
    gui_stalls_do_not_change_preview_audio_or_starve_the_callback(true);
    return failures ? 1 : 0;
}
