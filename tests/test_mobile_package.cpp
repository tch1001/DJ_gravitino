// Synthetic exports protect source data and compare mobile PCM against the
// desktop scheduler, including fractional launches, loops, EQ and tone play.
#include "SetRenderFixtures.h"
#include "mobile/MobilePackage.h"
#include "mobile/MobileRuntime.h"
#include "audio/AudioEngine.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/TransitionPlayerExt.h"
#include "../third_party/miniaudio.h"
#include <QDir>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTemporaryDir>
#include <chrono>
#include <thread>
#include <cstdio>

namespace {
int failures=0;
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);++failures;} } while(0)
void sleep(){std::this_thread::sleep_for(std::chrono::milliseconds(2));}
QString status(GVMobile* r){char text[2048];gv_mobile_status(r,text,sizeof(text));return QString::fromUtf8(text);}
bool ready(GVMobile* r){for(int i=0;i<1000;++i){if(gv_mobile_snapshot(r).ready)return true;sleep();}std::fprintf(stderr,"%s\n",qPrintable(status(r)));return false;}
QByteArray bytes(const QString& path){QFile f(path);CHECK(f.open(QIODevice::ReadOnly));return f.readAll();}
void json(const QString& path,const QJsonObject& o){QFile f(path);CHECK(f.open(QIODevice::WriteOnly));const auto data=QJsonDocument(o).toJson();CHECK(f.write(data)==data.size());}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);QTemporaryDir dir;
    using namespace gvt;
    const auto a=setFixtureTrack(dir.path(),"Outgoing",220),b=setFixtureTrack(dir.path(),"Incoming",330);
    a->firstBeatSec=.03125;a->canonicalBeatOffset=-.4;
    b->firstBeatSec=.079;b->canonicalBeatOffset=.25;
    GvtFile file=setFixtureTransition(a,b);file.endBeat=3.25;
    file.events[0].beat=.12345;
    file.events.push_back({.5,Role::FromDeck,ControlId::LoopAuto,1,Curve::Step});
    file.events.push_back({1.75,Role::FromDeck,ControlId::LoopExit,1,Curve::Step});
    file.events.push_back({2,Role::ToDeck,ControlId::EqLow,.1,Curve::Linear});
    std::stable_sort(file.events.begin(),file.events.end(),[](auto& x,auto& y){return x.beat<y.beat;});
    TonePlayPattern tone;tone.sourceStartBeat=1;tone.sourceEndBeat=1.5;
    tone.notes={{.25,.125,60,.6},{.5,.125,67,.6}};
    TonePlaySustain hold; hold.beat=.125; hold.duration=2;
    hold.loopStartBeat=1.1; hold.loopEndBeat=1.45; hold.pitch=60;
    hold.continueVocalFromBeat=1;
    hold.pitchGlide=TonePlayPitchGlide{64,.8}; tone.sustain=hold;
    tone.sustain->pitchGlide->delay=.4;
    tone.vocalsOnly=true;
    file.tonePlay=tone;
    QString error;file.filePath=dir.filePath("original.transition");
    CHECK(mobileNeedsStems(file,Role::FromDeck));
    CHECK(!mobileNeedsStems(file,Role::ToDeck));
    const auto stemFolder=dir.filePath("stems/")+a->fingerprint.section(':',-1);
    CHECK(QDir().mkpath(stemFolder));
    auto stems=std::make_shared<StemSet>();
    auto config=ma_decoder_config_init(ma_format_s16,2,kSampleRate);
    ma_decoder decoder;
    CHECK(ma_decoder_init_file(a->filePath.toUtf8().constData(),&config,&decoder)==MA_SUCCESS);
    stems->vocals.resize(a->pcm.size()); ma_uint64 read=0;
    ma_decoder_read_pcm_frames(&decoder,stems->vocals.data(),a->frameCount(),&read);
    ma_decoder_uninit(&decoder); CHECK(read==ma_uint64(a->frameCount()));
    stems->melody=stems->bass=stems->drums=stems->vocals;
    for(const char* name:{"vocals","other","bass","drums"})
        CHECK(QFile::copy(a->filePath,stemFolder+'/'+name+".wav"));
    CHECK(transitionSaveFile(file,file.filePath,&error));
    const QString recipePath=file.filePath;
    CHECK(loadTransitionFile(recipePath,file,&error));
    const auto original=bytes(file.filePath),audioA=bytes(a->filePath);
    const QString package=argc==3 && QString::fromUtf8(argv[1])=="--fixture" ? QString::fromUtf8(argv[2]):dir.filePath("package");
    CHECK(exportMobilePackage(file,{a,b},package,dir.filePath("stems"),{false,false},{.5,.5},&error));
    if(!error.isEmpty())std::fprintf(stderr,"%s\n",qPrintable(error));
    CHECK(bytes(file.filePath)==original);CHECK(bytes(a->filePath)==audioA);CHECK(a->hotCues[0]==.25);
    QJsonObject manifest;CHECK(validateMobilePackage(package,manifest,&error));
    if(failures)return 1;
    if(argc==3){std::printf("%s\n",qPrintable(package));return 0;}
    TrackData restored;CHECK(mobileReadProfile(manifest["tracks"].toArray()[0].toObject(),restored,&error));
    CHECK(restored.firstBeatSec==a->firstBeatSec);CHECK(restored.canonicalBeatOffset==a->canonicalBeatOffset);
    CHECK(restored.hotCues[0]==a->hotCues[0]);
    // Render the same sample-boundary schedule directly on the desktop engine.
    ControlBus bus;AudioEngine engine(&bus);TransitionPlayer player(&bus,&engine);
    engine.deck(0).loadTrack(a);engine.deck(1).loadTrack(b);
    engine.deck(0).attachStems(stems);
    transitionPlayerUseExternalClock(&player,true);
    prepareTransitionSetup(bus,engine,file,0);positionTransitionPerform(engine,file,0);
    CHECK(player.arm(file,0,true,&error));bus.dispatch({0,ControlId::Play,1},Origin::Replay);
    double beat=0;std::vector<float> expected;float buffer[256];
    while(beat<*file.endBeat){
        transitionPlayerAdvanceToBeat(&player,beat);
        const double bpm=engine.deck(0).effectiveBpm();double next=*file.endBeat;
        for(const auto& e:file.events)if(transitionEventIsExecutable(e)&&e.beat>beat+1e-9){next=std::min(next,e.beat);break;}
        const int frames=std::clamp(int(std::ceil((next-beat)*60/bpm*kSampleRate-1e-8)),1,128);
        engine.renderOffline(buffer,frames);expected.insert(expected.end(),buffer,buffer+frames*2);
        beat+=frames/double(kSampleRate)*bpm/60;
    }
    auto* runtime=gv_mobile_create();gv_mobile_load(runtime,package.toUtf8().constData());CHECK(ready(runtime));
    gv_mobile_play(runtime);
    for(int i=0;i<500&&!gv_mobile_snapshot(runtime).playing;++i)sleep();
    std::vector<float> actual;actual.reserve(expected.size());
    while(actual.size()<expected.size()){
        const int frames=int(std::min<size_t>(128,(expected.size()-actual.size())/2));
        gv_mobile_read(runtime,buffer,frames);actual.insert(actual.end(),buffer,buffer+frames*2);sleep();
    }
    double maxError=0;for(size_t i=0;i<actual.size();++i)maxError=std::max(maxError,std::abs(double(actual[i])-expected[i]));
    std::printf("Mobile/desktop maximum sample error: %.9f\n",maxError);CHECK(maxError<1e-6);
    // A final partial callback (or silence after EOF) is not a buffer underrun.
    const auto beforeEnd=gv_mobile_snapshot(runtime).underruns;
    gv_mobile_read(runtime,buffer,128);
    for(int i=0;i<100&&!gv_mobile_snapshot(runtime).finished;++i)sleep();
    CHECK(gv_mobile_snapshot(runtime).finished);
    CHECK(gv_mobile_snapshot(runtime).underruns==beforeEnd);
    gv_mobile_rewind(runtime);sleep();sleep();CHECK(ready(runtime));
    CHECK(gv_mobile_snapshot(runtime).beat==0);CHECK(!gv_mobile_snapshot(runtime).playing);
    const double before=gv_mobile_snapshot(runtime).seconds[1];
    gv_mobile_jog(runtime,1,.001);sleep();sleep();
    CHECK(std::abs(gv_mobile_snapshot(runtime).seconds[1]-before-.001)<1.0/kSampleRate);
    CHECK(!gv_mobile_snapshot(runtime).playing);
    gv_mobile_destroy(runtime);
    // Reject corruption and traversal before decoding anything.
    const auto originalManifest=manifest;
    auto assets=manifest["assets"].toArray();auto asset=assets[0].toObject();asset["name"]="../original.transition";assets[0]=asset;manifest["assets"]=assets;
    json(package+"/manifest.json",manifest);CHECK(!validateMobilePackage(package,manifest,&error));
    json(package+"/manifest.json",originalManifest);
    QFile corrupt(package+"/outgoing.wav");CHECK(corrupt.open(QIODevice::Append));corrupt.write("changed");corrupt.close();
    CHECK(!validateMobilePackage(package,manifest,&error));
    CHECK(bytes(file.filePath)==original);CHECK(bytes(a->filePath)==audioA);
    // A mobile decode is bounded even if an untrusted profile understates duration.
    std::vector<float> bounded;CHECK(!detail::decodeAudioStereo48k(a->filePath,bounded,&error,{},100));CHECK(bounded.empty());
    return failures?1:0;
}
