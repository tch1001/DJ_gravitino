// Protect the public program bus from preparation and prove streamed sets use
// the export scheduler; live decks support independent control and queue edits.
#include "SetRenderFixtures.h"
#include "audio/AudioDeviceTestAccess.h"
#include "audio/MasterRecorder.h"
#include "transitions/LiveSetSession.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>

namespace {
int failures=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); ++failures; } } while(0)
using namespace gvt;
struct Constant : AudioPreviewSource {
    float value;
    explicit Constant(float v):value(v){}
    void read(float* out,int frames) noexcept override { std::fill_n(out,frames*2,value); }
};
void preparation_and_editor_audio_never_reach_the_live_program() {
    ControlBus bus; AudioEngine engine(&bus); Constant program(.125f),preview(.75f);
    QString error;
    CHECK(engine.acquireLiveProgram(&program,&error));
    float mutedOutput[512]{};
    CHECK(engine.acquireExclusivePreview(&preview,&error));
    engine.renderOffline(mutedOutput,256);
    for(float value:mutedOutput) CHECK(value==.125f);
    engine.releaseExclusivePreview(&preview);
    CHECK(engine.releaseLiveProgram(&program,&error));
    detail::AudioDeviceTestAccess::setOfflineHeadphones(engine,true);
    CHECK(engine.acquireLiveProgram(&program,&error));
    CHECK(!engine.acquireLiveProgram(&preview,&error));
    auto song=std::make_shared<TrackData>(); song->durationSec=2; song->bpm=120;
    song->pcm.resize(kSampleRate*4,.2f); engine.deck(0).loadTrack(song);
    bus.dispatch({0,ControlId::Play,1},Origin::Midi);
    float channels[1024]{};
    engine.renderOfflineFourChannel(channels,256);
    CHECK(engine.deck(0).positionSec()>0);
    CHECK(channels[2]>0 && channels[2]!=.125f);
    for(int i=0;i<256;++i) CHECK(channels[4*i]==.125f && channels[4*i+1]==.125f);
    for(auto id:{ControlId::Fader,ControlId::EqLow,ControlId::FxWet,ControlId::StemMelody,ControlId::Crossfader})
        bus.dispatch({0,id,0},Origin::Midi);
    engine.renderOfflineFourChannel(channels,256);
    for(int i=0;i<256;++i) CHECK(channels[4*i]==.125f);
    CHECK(!engine.releaseLiveProgram(&program,&error)); // a playing prep deck cannot leak
    CHECK(engine.acquireExclusivePreview(&preview,&error));
    const auto position=engine.deck(0).positionSec();
    engine.renderOfflineFourChannel(channels,256);
    for(int i=0;i<256;++i) CHECK(channels[4*i]==.125f && channels[4*i+2]==.75f);
    CHECK(engine.deck(0).positionSec()==position);
    CHECK(!engine.releaseLiveProgram(&program,&error));
    detail::AudioDeviceTestAccess::setOfflineHeadphones(engine,false); // unplug
    float stereo[512]{};
    engine.renderOffline(stereo,256);
    for(float value:stereo) CHECK(value==.125f); // never fall back to MASTER
    engine.releaseExclusivePreview(&preview);
    bus.dispatch({0,ControlId::Stop,1},Origin::Midi);
    CHECK(engine.releaseLiveProgram(&program,&error)); CHECK(!engine.liveProgramActive());
    CHECK(engine.acquireLiveProgram(&program,&error));
    CHECK(engine.switchPreparationOutput("__muted__",&error));
    CHECK(engine.preparationOutputPreference()=="__muted__");
    CHECK(engine.preparationOutputName().isEmpty());
    CHECK(engine.acquireExclusivePreview(&preview,&error));
    engine.renderOfflineFourChannel(channels,256);
    for(int i=0;i<256;++i) {
        CHECK(channels[4*i]==.125f);
        CHECK(channels[4*i+2]==0 && channels[4*i+3]==0);
    }
    engine.releaseExclusivePreview(&preview);
    CHECK(engine.releaseLiveProgram(&program,&error));
}
void explicit_song_starts_and_output_fades(const SetRenderRequest& context){
    ControlBus busA,busB;AudioEngine outputA(&busA),outputB(&busB);
    detail::AudioDeviceTestAccess::setOfflineHeadphones(outputA,true);detail::AudioDeviceTestAccess::setOfflineHeadphones(outputB,true);
    LiveSetSession reference(&outputA),faded(&outputB);auto song=context;song.transitions.clear();song.assetPaths={context.assets.back()->filePath};
    QString error;CHECK(reference.start(song,&error));CHECK(faded.start(song,&error,.1));
    QElapsedTimer timeout;timeout.start();
    while((reference.diagnosticState()["phase"]!="final"||faded.diagnosticState()["phase"]!="final")&&timeout.elapsed()<7000){QCoreApplication::processEvents();QThread::msleep(1);}
    CHECK(reference.diagnosticState()["phase"]=="final");CHECK(faded.diagnosticState()["phase"]=="final");
    CHECK(faded.currentTransition()==nullptr);CHECK(faded.acceptedTransitions()==0);
    float a[1024],b[1024];constexpr int total=4800;
    for(int offset=0;offset<total+512;offset+=512){
        reference.read(a,512);faded.read(b,512);
        for(int frame=0;frame<512;++frame){const double gain=std::min(1.,double(offset+frame)/total);
            CHECK(std::abs(b[frame*2]-a[frame*2]*gain)<1e-5);CHECK(std::abs(b[frame*2+1]-a[frame*2+1]*gain)<1e-5);}
    }
    CHECK(faded.diagnosticState()["fade_in_frames"].toInteger()==0);
    faded.fadeOut(.1);
    const auto revision=faded.scheduleRevision();CHECK(!faded.updateUpcoming(context,&error,true));
    CHECK(error.contains("fade-out"));CHECK(faded.scheduleRevision()==revision);error.clear();
    for(int offset=0;offset<total+512;offset+=512){
        reference.read(a,512);faded.read(b,512);
        for(int frame=0;frame<512;++frame){const double gain=std::max(0.,1.-double(offset+frame)/total);
            CHECK(std::abs(b[frame*2]-a[frame*2]*gain)<1e-5);CHECK(std::abs(b[frame*2+1]-a[frame*2+1]*gain)<1e-5);}
        if(offset==0){const auto remaining=faded.diagnosticState()["fade_out_frames"].toInteger();faded.fadeOut(.1);CHECK(faded.diagnosticState()["fade_out_frames"].toInteger()==remaining);}
    }
    faded.read(b,512);for(float sample:b)CHECK(sample==0);
    timeout.restart();while(faded.running()&&timeout.elapsed()<1000){QCoreApplication::processEvents();QThread::msleep(1);}
    CHECK(!faded.running());CHECK(faded.protectedRouting());CHECK(!faded.liveEngine()->deck(0).playing.load());
    reference.stop();
    CHECK(faded.start(song,&error));
    timeout.restart();while(faded.diagnosticState()["phase"]!="final"&&timeout.elapsed()<7000){QCoreApplication::processEvents();QThread::msleep(1);}
    faded.pause(true);faded.fadeOut(.1);CHECK(!faded.running());
    // A fade during authored automation must not stall at the entry marker or
    // advance into another queued transition while the output reaches silence.
    CHECK(reference.start(context,&error));timeout.restart();
    while(reference.diagnosticState()["phase"]!="transition"&&timeout.elapsed()<7000){outputA.renderOffline(a,512);QCoreApplication::processEvents();QThread::msleep(1);}
    CHECK(reference.diagnosticState()["phase"]=="transition");reference.fadeOut(.1);timeout.restart();
    while(reference.running()&&timeout.elapsed()<1000){outputA.renderOffline(a,512);QCoreApplication::processEvents();QThread::msleep(1);}
    CHECK(!reference.running());CHECK(reference.protectedRouting());
}

void silent_starts_wait_for_the_channel_fader(const SetRenderRequest& request){
    ControlBus bus;AudioEngine output(&bus);LiveSetSession session(&output);QString error;
    float audio[1024];int transitions=0;
    QObject::connect(&session,&LiveSetSession::diagnosticEvent,&session,[&](const QString& event){if(event=="transition_started")++transitions;});
    const auto waitReady=[&]{
        QElapsedTimer limit;limit.start();
        while((!session.running()||session.decodePending()||session.diagnosticState()["phase"]=="loading")&&limit.elapsed()<7000){QCoreApplication::processEvents();QThread::msleep(1);}
        CHECK(session.diagnosticState()["phase"]!="loading");CHECK(session.running());
    };
    const auto pump=[&](int blocks,bool silent){
        bool quiet=true;
        for(int i=0;i<blocks;++i){
            session.read(audio,512);for(float sample:audio)quiet&=sample==0;
            QCoreApplication::processEvents();QThread::msleep(1);
        }
        if(silent)CHECK(quiet);
    };
    CHECK(session.start(request,&error,0,true));waitReady();
    auto& deck=session.liveEngine()->deck(0);
    CHECK(deck.playing.load());CHECK(deck.fader.load()==0);CHECK(session.liveEngine()->deck(1).fader.load()==0);
    CHECK(session.diagnosticState()["silent_start"].toBool());
    CHECK(session.diagnosticState()["fade_in_frames"].toInteger()==0);
    // Cross an authored entry while muted, then seek farther ahead. Neither
    // operation may start the other song or open either channel fader.
    pump(480,true);CHECK(deck.positionSec()>4);CHECK(transitions==0);
    session.liveBus()->dispatch({0,ControlId::BeatJump,4},Origin::Ui);
    CHECK(!session.automatic());CHECK(session.diagnosticState()["silent_start"].toBool());
    session.liveBus()->dispatch({0,ControlId::HeadphoneCue,1},Origin::Ui);
    pump(20,true);CHECK(transitions==0);CHECK(deck.fader.load()==0);
    CHECK(!session.liveEngine()->deck(1).playing.load());
    session.liveBus()->dispatch({0,ControlId::Fader,.4},Origin::Midi);
    CHECK(!session.diagnosticState()["silent_start"].toBool());CHECK(deck.fader.load()==.4f);
    pump(20,false);CHECK(std::any_of(std::begin(audio),std::end(audio),[](float sample){return std::abs(sample)>1e-5f;}));
    CHECK(transitions==0);CHECK(deck.fader.load()==.4f); // no late entry on unmute
    // The existing manual-rewind behavior still permits a fresh crossing.
    session.liveBus()->dispatch({0,ControlId::BeatJump,-8},Origin::Ui);
    pump(160,false);CHECK(transitions==1);
    session.stop();CHECK(!session.diagnosticState()["silent_start"].toBool());
    // A stopped decode can finish after another start was requested. Preserve
    // the requested mode, including a silent one-song/leaf start.
    auto song=request;song.transitions.clear();song.assetPaths={request.assets.back()->filePath};
    for(bool silent:{false,true}){
        CHECK(session.start(song,&error,0,!silent));session.stop();
        CHECK(session.start(song,&error,0,silent));waitReady();
        CHECK(session.diagnosticState()["phase"]=="final");
        CHECK(session.diagnosticState()["silent_start"].toBool()==silent);
        CHECK(deck.fader.load()==(silent?0.:1.));pump(2,silent);session.stop();
    }
}

void shared_output_auditions_paused_live_without_doubling_or_recording_prep(const QString& root) {
    ControlBus bus; AudioEngine engine(&bus); Constant program(0),preview(.25f);
    QString error; float audio[512]{};
    CHECK(engine.switchPreparationOutput("__master__",&error));
    CHECK(engine.preparationSharesMaster());
    auto song=std::make_shared<TrackData>(); song->durationSec=4; song->bpm=120;
    song->pcm.resize(kSampleRate*8,.2f); engine.deck(0).loadTrack(song);
    CHECK(engine.acquireLiveProgram(&program,&error)); // paused/stopped live source retains its lease
    bus.dispatch({0,ControlId::Play,1},Origin::Ui);
    engine.renderOffline(audio,256);
    CHECK(audio[200]>.1f && audio[200]<.2f && engine.deck(0).positionSec()>0);
    const float prep=audio[200];
    program.value=.125f;
    engine.renderOffline(audio,256);
    CHECK(std::fabs(audio[200]-(prep+.125f))<1e-6f); // Resume mixes both only by explicit opt-in.
    CHECK(engine.switchPreparationOutput("__muted__",&error));
    engine.renderOffline(audio,256);
    for(float v:audio) CHECK(v==.125f);
    CHECK(!engine.preparationSharesMaster());
    CHECK(engine.switchPreparationOutput("__master__",&error));
    CHECK(engine.acquireExclusivePreview(&preview,&error));
    const auto position=engine.deck(0).positionSec();
    MasterRecorder recorder; const QString path=root+"/shared-recording.wav";
    CHECK(recorder.start(path,&error)); engine.masterTap.store(&recorder);
    engine.renderOffline(audio,256);
    for(float v:audio) CHECK(v==.375f);
    CHECK(engine.deck(0).positionSec()==position); // Editor doesn't advance prep decks.
    engine.masterTap.store(nullptr); recorder.stop();
    std::vector<float> recorded;
    CHECK(detail::decodeAudioStereo48k(path,recorded,&error)); CHECK(recorded.size()==512);
    for(float v:recorded) CHECK(std::fabs(v-.125f)<.0001f); // Record the logical live bus, not audition.
    program.value=0; engine.renderOffline(audio,256);
    for(float v:audio) CHECK(v==.25f); // Paused queue: only editor is audible.
    program.value=.9f; engine.renderOffline(audio,256);
    for(float v:audio) CHECK(v==1.f); // Shared sum is bounded.
    float four[1024]{}; engine.renderOfflineFourChannel(four,256);
    for(int i=0;i<256;++i) CHECK(four[i*4]==1.f && four[i*4+2]==0.f);
    engine.releaseExclusivePreview(&preview);
    bus.dispatch({0,ControlId::Stop,1},Origin::Ui);
    CHECK(engine.releaseLiveProgram(&program,&error));
    bus.dispatch({0,ControlId::Play,1},Origin::Ui);
    engine.renderOffline(audio,256); CHECK(std::fabs(audio[200]-prep)<1e-6f); // No doubling without live.
    CHECK(engine.acquireExclusivePreview(&preview,&error));
    engine.renderOffline(audio,256); for(float v:audio) CHECK(v==.25f);
    engine.releaseExclusivePreview(&preview);
}

void stream_audio_matches_export_and_append_preserves_the_accepted_prefix(const SetRenderRequest& request,const QString& root) {
    std::vector<float> streamed;
    SetStreamHooks hooks;
    hooks.write=[&](const float* p,int frames){streamed.insert(streamed.end(),p,p+frames*2);return true;};
    CHECK(streamTransitionSet(request,hooks).completed);
    const auto disk=renderTransitionSet(request,root+"/parity.wav"); CHECK(disk.completed);
    std::vector<float> decoded; QString error;
    CHECK(detail::decodeAudioStereo48k(disk.outputPath,decoded,&error));
    CHECK(std::abs(qint64(decoded.size())-qint64(streamed.size()))<=2);
    double difference=0;
    for(size_t i=0;i<std::min(decoded.size(),streamed.size());++i)
        difference=std::max(difference,std::fabs(double(decoded[i]-streamed[i])));
    CHECK(difference<.00007);
    auto shortSet=request; shortSet.transitions.resize(1);
    for(int scenario=0;scenario<4;++scenario) {
        bool tail=false,sent=false,accepted=false; QString message;
        int transitions=0; qint64 frames=0,tailFrame=0;
        hooks.write=[&](const float*,int n){frames+=n;return true;};
        hooks.section=[&](qint64 frame,const QString& name,int) {
            if(name.startsWith("Transition ")) ++transitions;
            if(name.startsWith("Final song:") && !tail) { tail=true; tailFrame=frame; }
        };
        hooks.takeAppend=[&]() -> std::optional<SetRenderRequest> {
            if(!tail || sent || (scenario==2 && frames<tailFrame+3*kSampleRate)) return {};
            sent=true; auto update=request;
            if(scenario==1) update.transitions[0].name="Edited accepted recipe";
            if(scenario==3) update.transitions[1]=setFixtureTransition(update.assets[0],update.assets[2]);
            return update;
        };
        hooks.appendResult=[&](bool ok,const QString& why){accepted=ok;message=why;};
        const auto result=streamTransitionSet(shortSet,hooks);
        CHECK(result.completed); CHECK(sent); CHECK(accepted==(scenario==0 || scenario==3));
        CHECK(transitions==(scenario==0 || scenario==3 ? 2 : 1));
        if(scenario==1) CHECK(message.contains("changed or reordered"));
        if(scenario==2) CHECK(message.contains("Too late"));
    }
}
void realtime_decks_pause_and_finish_without_returning_prep_to_speakers(const SetRenderRequest& request) {
    ControlBus bus; AudioEngine engine(&bus);
    detail::AudioDeviceTestAccess::setOfflineHeadphones(engine,true);
    LiveSetSession session(&engine); QString error;
    CHECK(session.start(request,&error)); CHECK(session.protectedRouting());
    session.pause(true); float out[2048]{};
    engine.renderOffline(out,1024); CHECK(session.elapsedSeconds()==0);
    for(float v:out) CHECK(v==0);
    CHECK(engine.switchPreparationOutput("__master__",&error));
    auto prep=std::make_shared<TrackData>(); prep->durationSec=2; prep->bpm=120;
    prep->pcm.resize(kSampleRate*4,.2f); engine.deck(0).loadTrack(prep);
    bus.dispatch({0,ControlId::Play,1},Origin::Ui);
    engine.renderOffline(out,1024);
    CHECK(out[200]>.1f && engine.deck(0).positionSec()>0);
    CHECK(session.paused() && session.elapsedSeconds()==0); // Prep PLAY never resumes the live queue.
    bus.dispatch({0,ControlId::Stop,1},Origin::Ui); engine.deck(0).loadTrack({});
    CHECK(engine.switchPreparationOutput({},&error));
    session.pause(false);
    QElapsedTimer limit; limit.start(); double squares=0;
    while(session.running() && limit.elapsed()<15000) {
        QCoreApplication::processEvents();
        engine.renderOffline(out,1024);
        for(float v:out) squares+=v*v;
        QThread::msleep(1);
    }
    CHECK(!session.running()); CHECK(squares>1); CHECK(session.elapsedSeconds()>10);
    CHECK(session.protectedRouting()); // EOF retains the isolation lease
    engine.renderOffline(out,1024); for(float v:out) CHECK(v==0);
    CHECK(session.leave(&error)); CHECK(!session.protectedRouting());
    // Live deck transport, mixer and manual takeover remain independent.
    CHECK(session.startAt(request,1,true,&error));
    limit.restart();
    while((!session.liveEngine()->deck(0).track() || session.liveEngine()->deck(0).track()->title!="Fixture B") && limit.elapsed()<5000) { QCoreApplication::processEvents(); QThread::msleep(1); }
    CHECK(session.liveEngine()->deck(0).track());
    if(session.liveEngine()->deck(0).track()) CHECK(session.liveEngine()->deck(0).track()->title=="Fixture B");
    CHECK(!engine.deck(0).track());
    session.liveBus()->dispatch({0,ControlId::Fader,.37},Origin::Ui);
    CHECK(!session.automatic()); CHECK(session.running());
    CHECK(std::abs(session.liveEngine()->deck(0).fader.load()-.37)<.001);
    bus.dispatch({0,ControlId::Fader,.81},Origin::Ui);
    CHECK(std::abs(session.liveEngine()->deck(0).fader.load()-.37)<.001);
    QCoreApplication::processEvents(); QThread::msleep(15); QCoreApplication::processEvents();
    CHECK(std::abs(session.liveEngine()->deck(0).fader.load()-.37)<.001);
    auto rearranged=request; std::reverse(rearranged.transitions.begin(),rearranged.transitions.end());
    CHECK(session.updateUpcoming(rearranged,&error));
    session.stop(); CHECK(session.leave(&error));
    CHECK(session.startAt(request,2,false,&error));
    limit.restart();
    while(!session.liveEngine()->deck(0).track() || session.liveEngine()->deck(0).track()->title!="Fixture C") {
        if(limit.elapsed()>5000) break;
        QCoreApplication::processEvents(); QThread::msleep(1);
    }
    CHECK(session.liveEngine()->deck(0).track()->title=="Fixture C");
    session.stop(); CHECK(session.leave(&error));
    // Restarting manual transport after stop must render these decks again.
    session.liveEngine()->deck(0).seekSec(0);
    session.liveBus()->dispatch({0,ControlId::Play,1},Origin::Ui);
    CHECK(session.running() && !session.automatic() && session.protectedRouting());
    engine.renderOffline(out,1024);
    CHECK(session.liveEngine()->deck(0).positionSec()>0);
    session.stop(); CHECK(session.leave(&error));
}
void live_edits_and_later_starts(const SetRenderRequest& request) {
    ControlBus bus; AudioEngine engine(&bus); LiveSetSession session(&engine); QString error;
    float out[1024]{};
    const auto wait=[&](auto done,bool render) {
        QElapsedTimer limit; limit.start();
        while(!done() && limit.elapsed()<10000) {
            QCoreApplication::processEvents();
            if(render) engine.renderOffline(out,512);
            QThread::msleep(1);
        }
        CHECK(done());
    };
    auto shortSet=request; shortSet.transitions.resize(1);
    CHECK(session.start(shortSet,&error));
    wait([&]{return !session.status().contains("Loading");},false);
    const double position=session.liveEngine()->deck(0).positionSec();
    auto replacement=shortSet;
    replacement.transitions[0]=setFixtureTransition(request.assets[0],request.assets[2]);
    CHECK(session.updateUpcoming(replacement,&error));
    CHECK(session.liveEngine()->deck(0).positionSec()==position);
    wait([&]{return !session.running();},true);
    CHECK(session.liveEngine()->deck(session.currentDeck()).track()->title=="Fixture C");
    CHECK(session.leave(&error));

    auto missingEarlier=request;
    missingEarlier.transitions[0].events.push_back({1,Role::FromDeck,ControlId::StemBass,0,Curve::Step});
    CHECK(!planTransitionSet(missingEarlier).valid());
    CHECK(session.startAt(missingEarlier,0,false,&error,true)); // begin at B, skipping A
    wait([&]{return !session.status().contains("Loading");},false);
    CHECK(session.running());
    CHECK(session.liveEngine()->deck(0).track()->title=="Fixture B");
    session.pause(true);
    session.liveBus()->dispatch({0,ControlId::EqLow,.2},Origin::Ui);
    CHECK(!session.automatic() && session.paused()); // touching a paused mixer cannot unpause it
    session.stop(); CHECK(session.leave(&error));

}
void live_entries_fire_on_forward_crossings_after_manual_rewinds(const SetRenderRequest& request) {
    ControlBus bus; AudioEngine engine(&bus); LiveSetSession session(&engine); QString error;
    auto set=request; set.transitions.resize(1);
    int starts=0;
    QObject::connect(session.liveBus(),&ControlBus::eventDispatched,&session,[&](const ControlEvent& e,Origin origin) {
        if(origin==Origin::Replay && e.deck==0 && e.id==ControlId::Play && e.value>.5) ++starts;
    });
    int markers=0;
    QObject::connect(&session,&LiveSetSession::transitionMarkersChanged,&session,[&] { ++markers; });
    float out[512]{};
    const auto pump=[&](int iterations,bool render) {
        for(int i=0;i<iterations;++i) {
            if(render) engine.renderOffline(out,256);
            QThread::msleep(1); QCoreApplication::processEvents();
        }
    };
    CHECK(session.start(set,&error));
    QElapsedTimer limit; limit.start();
    while(session.status().contains("Loading") && limit.elapsed()<5000) pump(1,false);
    CHECK(session.currentTransition()); CHECK(session.transitionTrack(0) && session.transitionTrack(1));
    CHECK(markers>0); CHECK(session.transitionStatus().contains("in 8.0 beats"));
    auto& deck=session.liveEngine()->deck(0);
    // Jumping beyond the entry cannot fire it, repeatedly polling beyond it
    // cannot fire it, and the song must continue instead of sticking there.
    session.liveBus()->dispatch({0,ControlId::Fader,0},Origin::Ui);
    session.liveBus()->dispatch({0,ControlId::Tempo,3.7},Origin::Ui);
    deck.seekSec(4.25); pump(25,true);
    CHECK(starts==0); CHECK(deck.positionSec()>4.25);
    CHECK(session.transitionStatus().contains("passed"));
    CHECK(deck.fader.load()==0); CHECK(!session.automatic());
    deck.seekSec(3.94); pump(15,false);
    CHECK(starts==0); CHECK(session.transitionStatus().contains("in "));
    pump(30,true);
    CHECK(starts==1); CHECK(session.automatic());
    CHECK(session.transitionStatus().contains("Transition playing"));
    // Taking over a transition after it started must allow that same entry
    // to fire again, but only after rewinding and crossing it afresh.
    session.liveBus()->dispatch({0,ControlId::Fader,0},Origin::Midi);
    pump(15,true); CHECK(starts==1);
    deck.seekSec(3.94); pump(30,true); CHECK(starts==2);
    pump(20,true); CHECK(starts==2);
    // A replaced incoming song belongs to the DJ; the old transition cannot
    // overwrite it or retain misleading waveform markers.
    session.liveEngine()->deck(1).loadTrack(std::make_shared<TrackData>(*request.assets[2]));
    session.takeControl(false);
    CHECK(!session.transitionTrack(1)); CHECK(session.transitionStatus().isEmpty());
    deck.seekSec(3.94); pump(35,true); CHECK(starts==2);
    session.stop(); CHECK(!session.currentTransition()); CHECK(session.leave(&error));
}
void automatic_transitions_resume_after_separated_fades(const SetRenderRequest& request) {
    for(int scenario=0;scenario<4;++scenario) {
        auto set=request;
        if(scenario==0 || scenario==3)
            set.transitions[1]=setFixtureTransition(set.assets[0],set.assets[2]);
        else
            set.transitions[1].anchorFromBeat=scenario==1 ? 1 : 4;
        set.transitions.push_back(setFixtureTransition(set.assets[2],set.assets[1]));
        const auto plan=planTransitionSet(set);
        CHECK(plan.valid()); CHECK(plan.restartBefore[1]); CHECK(!plan.restartBefore[2]);
        ControlBus bus; AudioEngine engine(&bus); LiveSetSession session(&engine); QString error;
        std::vector<int> fired;
        QObject::connect(&session,&LiveSetSession::transitionMarkersChanged,&session,[&] {
            if(session.transitionStatus().contains("Transition playing")) fired.push_back(session.currentRow());
        });
        bool restarted=false, edited=false;
        int reloads=0;
        QObject::connect(&session,&LiveSetSession::tracksChanged,&session,[&](int deck) {
            if(session.currentRow()==1 && deck==session.currentDeck() &&
               session.liveEngine()->deck(deck).track()->filePath==plan.tracks[plan.outgoingTracks[1]]->filePath) {
                restarted=true; ++reloads;
            }
        });
        // Starting from the first incoming song also needs the same fade join.
        CHECK(session.startAt(set,0,false,&error,scenario==3));
        float out[2048]{};
        QElapsedTimer limit; limit.start();
        while(session.running() && session.elapsedSeconds()<65 && limit.elapsed()<10000) {
            QCoreApplication::processEvents();
            if(restarted && !edited && !session.status().contains("Loading")) {
                CHECK(session.currentTransition());
                CHECK(session.transitionStatus().contains("in "));
                // Replanning the remaining set must not resurrect the fade
                // instruction for the song we have already restarted.
                if(scenario==0) {
                    auto update=set; update.transitions[2].name="Updated upcoming entry";
                    CHECK(session.updateUpcoming(update,&error));
                    CHECK(session.transitionStatus().contains("in "));
                }
                edited=true;
            }
            engine.renderOffline(out,1024);
            QThread::msleep(1);
        }
        CHECK(restarted); CHECK(edited); CHECK(reloads==1);
        CHECK(!session.running()); CHECK(session.automatic());
        CHECK((fired==(scenario==3 ? std::vector<int>{1,2} : std::vector<int>{0,1,2})));
        CHECK(session.currentRow()==3);
        CHECK(session.liveEngine()->deck(session.currentDeck()).track()->title=="Fixture B");
        session.stop(); CHECK(session.leave(&error));
    }
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv); QTemporaryDir dir;
    qputenv("GRAVITINO_CACHE_DIR",dir.filePath("cache").toUtf8());
    qputenv("GRAVITINO_CATALOG_PATH",dir.filePath("catalog.json").toUtf8());
    const auto request=setFixtureRequest(dir.path()); CHECK(request.assets.size()==3);
    explicit_song_starts_and_output_fades(request);
    silent_starts_wait_for_the_channel_fader(request);
    preparation_and_editor_audio_never_reach_the_live_program();
    shared_output_auditions_paused_live_without_doubling_or_recording_prep(dir.path());
    stream_audio_matches_export_and_append_preserves_the_accepted_prefix(request,dir.path());
    realtime_decks_pause_and_finish_without_returning_prep_to_speakers(request);
    live_edits_and_later_starts(request);
    live_entries_fire_on_forward_crossings_after_manual_rewinds(request);
    automatic_transitions_resume_after_separated_fades(request);
    std::printf("Live queue: %d failures\n",failures); return failures ? 1 : 0;
}
