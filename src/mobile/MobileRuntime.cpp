// The phone uses the same setup, event resolver, player, sampler and mixer as
// Mac Perform. No independently implemented Swift transition semantics.
#include "MobileRuntime.h"
#include "MobilePackage.h"
#include "analysis/AnalysisInternal.h"
#include "audio/AudioEngine.h"
#include "transitions/TransitionEngine.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/TransitionPlayerExt.h"
#include "miniaudio.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <thread>

using namespace gvt;
namespace {
constexpr size_t ringSize=8192;
struct Position { double beat=0, seconds[2]{}, bpm[2]{}; };
struct Command { int kind=0, deck=0; double value=0; QString path; };
QJsonArray overview(const std::vector<float>& values) {
    QJsonArray a;
    const size_t stride=std::max<size_t>(1,(values.size()+1023)/1024);
    for(size_t i=0;i<values.size();i+=stride)
        a.append(*std::max_element(values.begin()+i,values.begin()+std::min(values.size(),i+stride)));
    return a;
}
StemSetPtr readStems(const QDir& dir, const QJsonArray& names, int64_t frames) {
    if(names.empty()) return {};
    auto s=std::make_shared<StemSet>();
    std::vector<int16_t>* arrays[]={&s->vocals,&s->melody,&s->bass,&s->drums};
    for(int i=0;i<4;++i) {
        ma_decoder d;
        const auto config=ma_decoder_config_init(ma_format_s16,2,kSampleRate);
        const auto path=dir.filePath(names[i].toString()).toUtf8();
        if(ma_decoder_init_file(path.constData(),&config,&d)!=MA_SUCCESS) throw std::runtime_error("Cannot decode required stems.");
        struct Guard { ma_decoder* d; ~Guard(){ma_decoder_uninit(d);} } guard{&d};
        arrays[i]->resize(size_t(frames)*2,0);
        ma_uint64 count=0;
        ma_decoder_read_pcm_frames(&d,arrays[i]->data(),frames,&count);
        if(count==0) throw std::runtime_error("Required stem contains no audio.");
    }
    return s;
}
}
struct GVMobile {
    std::array<float,ringSize*2> ring{};
    std::array<Position,ringSize> positions{};
    std::atomic<uint64_t> read{0},write{0},underruns{0};
    std::atomic<bool> output{false},quit{false},draining{false};
    std::atomic<int> readers{0};
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Command> commands;
    GVMobileSnapshot snapshot{};
    QByteArray info, status="Choose a transition or scan its QR code.";
    std::thread worker;
    GVMobile():worker([this]{run();}){}
    ~GVMobile(){quit=true;wake.notify_one();worker.join();}
    void enqueue(Command c) {
        std::lock_guard lock(mutex);
        // Coalesce rapid jog packets without dropping direction reversals.
        if(c.kind==5 && !commands.empty() && commands.back().kind==5 && commands.back().deck==c.deck)
            commands.back().value+=c.value;
        else commands.push_back(std::move(c));
        wake.notify_one();
    }
    void message(const QString& text){std::lock_guard lock(mutex);status=text.toUtf8();}
    void gate() {
        output.store(false,std::memory_order_seq_cst);
        while(readers.load(std::memory_order_seq_cst)>0) std::this_thread::yield();
    }
    void run() {
        ControlBus bus; AudioEngine engine(&bus); TransitionPlayer player(&bus,&engine);
        transitionPlayerUseExternalClock(&player,true);
        std::array<TrackDataPtr,2> tracks; std::array<StemSetPtr,2> stems;
        QJsonObject manifest; GvtFile recipe;
        double beat=0,end=0;
        bool ready=false,running=false,finished=false;
        std::array<float,256> buffer{};
        auto reset=[&] {
            gate(); player.abort(); running=false; finished=false; beat=0;
            read=0;write=0;draining=false;
            for(int i=0;i<2;++i) {
                engine.deck(i).loadTrack(tracks[i]);
                if(stems[i]) engine.deck(i).attachStems(stems[i]);
                const auto p=manifest["tracks"].toArray()[i].toObject();
                // Key lock is local playback context, not a ControlBus action
                // (same contract as copyTransitionPlaybackContext).
                engine.deck(i).preservePitch.store(p["keyLock"].toBool());
                bus.dispatch({i,ControlId::Trim,p["trim"].toDouble()},Origin::System);
            }
            prepareTransitionSetup(bus,engine,recipe,0);
            positionTransitionPerform(engine,recipe,0);
            QString error;
            if(!player.arm(recipe,0,true,&error)) throw std::runtime_error(error.toStdString());
            bus.dispatch({0,ControlId::Play,1},Origin::Replay);
            transitionPlayerAdvanceToBeat(&player,0);
            end=recipe.endBeat.value_or(std::max(recipe.events.empty()?0:recipe.events.back().beat,
                recipe.tonePlay && recipe.tonePlay->enabled?tonePlayEndBeat(*recipe.tonePlay):0)+1);
            ready=true;
        };
        while(!quit.load()) {
            std::deque<Command> pending;
            {std::lock_guard lock(mutex);pending.swap(commands);}
            try {
                for(const auto& command:pending) {
                    if(command.kind==1) {
                        gate(); running=false; ready=false; finished=false;
                        player.abort(); engine.clearTonePlay();
                        for(int i=0;i<2;++i){engine.deck(i).loadTrack({});tracks[i].reset();stems[i].reset();}
                        message("Checking transfer integrity…");
                        QString error;
                        if(!validateMobilePackage(command.path,manifest,&error)) throw std::runtime_error(error.toStdString());
                        const QDir dir(command.path);
                        if(!loadTransitionFile(dir.filePath(manifest["recipe"].toString()),recipe,&error)) throw std::runtime_error(error.toStdString());
                        QJsonArray presentation;
                        for(int i=0;i<2;++i) {
                            auto p=manifest["tracks"].toArray()[i].toObject();
                            message("Loading "+p["title"].toString()+"…");
                            auto t=std::make_shared<TrackData>();
                            if(!mobileReadProfile(p,*t,&error)) throw std::runtime_error(error.toStdString());
                            t->filePath=dir.filePath(p["audio"].toString());
                            const int64_t maximum=int64_t(std::ceil(t->durationSec*kSampleRate))+1;
                            if(!detail::decodeAudioStereo48k(t->filePath,t->pcm,&error,{},maximum)) throw std::runtime_error(error.toStdString());
                            if(std::abs(double(t->frameCount())/kSampleRate-t->durationSec)>1.0/kSampleRate)
                                throw std::runtime_error("Audio duration differs from the author's saved profile.");
                            t->pcm.shrink_to_fit();
                            detail::computeBandOverviews(t->pcm,t->overviewLow,t->overviewMid,t->overviewHigh);
                            p["low"]=overview(t->overviewLow);p["mid"]=overview(t->overviewMid);p["high"]=overview(t->overviewHigh);
                            presentation.append(p);
                            stems[i]=readStems(dir,p["stems"].toArray(),t->frameCount());
                            tracks[i]=std::move(t);
                        }
                        reset();
                        QJsonObject details{{"name",recipe.name},{"tracks",presentation},{"endBeat",end}};
                        if(recipe.tonePlay && recipe.tonePlay->enabled) details["tonePlay"]=serializeTonePlay(*recipe.tonePlay);
                        {std::lock_guard lock(mutex);info=QJsonDocument(details).toJson(QJsonDocument::Compact);}
                        message("Ready · exact imported grids · offline playback");
                    } else if(command.kind==2 && ready) {
                        if(finished) reset();
                        running=true;message("Performing transition");
                    } else if(command.kind==3) {
                        gate();running=false;message("Paused");
                    } else if(command.kind==4 && ready) {
                        reset();message("Ready · returned to transition start");
                    } else if(command.kind==5 && ready && command.deck>=0 && command.deck<2 && std::isfinite(command.value)) {
                        bus.dispatch({command.deck,ControlId::PlatterScratch,std::clamp(command.value,-.25,.25)/.01},Origin::Ui);
                    }
                }
                if(running) {
                    while(write.load()-read.load()<1536 && beat<end && !quit.load()) {
                        transitionPlayerAdvanceToBeat(&player,beat);
                        const double bpm=engine.deck(0).effectiveBpm()>0?engine.deck(0).effectiveBpm():recipe.masterBpm;
                        if(!std::isfinite(bpm) || bpm<=0 || bpm>1000) throw std::runtime_error("Invalid transition clock.");
                        double next=end;
                        for(const auto& e:recipe.events) if(transitionEventIsExecutable(e) && e.beat>beat+1e-9){next=std::min(next,e.beat);break;}
                        const int frames=std::clamp(int(std::ceil((next-beat)*60/bpm*kSampleRate-1e-8)),1,128);
                        engine.renderOffline(buffer.data(),frames);
                        const double start=beat; beat+=double(frames)/kSampleRate*bpm/60;
                        const uint64_t w=write.load();
                        Position at; for(int i=0;i<2;++i){at.seconds[i]=engine.deck(i).positionSec();at.bpm[i]=engine.deck(i).effectiveBpm();}
                        for(int n=0;n<frames;++n) {
                            const size_t slot=(w+n)%ringSize;
                            ring[slot*2]=buffer[n*2];ring[slot*2+1]=buffer[n*2+1];
                            at.beat=start+(beat-start)*double(n+1)/frames;positions[slot]=at;
                        }
                        // The final callback can contain fewer authored frames
                        // than its requested block. Its silence is not starvation.
                        if(beat>=end) draining.store(true,std::memory_order_release);
                        write.store(w+frames,std::memory_order_release);
                    }
                    if(beat>=end && read.load()==write.load()) {
                        transitionPlayerAdvanceToBeat(&player,end+1e-8);player.abort();
                        gate();running=false;finished=true;message("Transition complete");
                    } else output.store(true,std::memory_order_seq_cst);
                }
            } catch(const std::exception& e) {
                gate();running=false;ready=false;player.abort();message(QString::fromUtf8(e.what()));
            }
            GVMobileSnapshot s{};s.ready=ready;s.playing=running;s.finished=finished;s.endBeat=end;s.underruns=underruns.load();
            const uint64_t r=read.load(std::memory_order_acquire);
            const Position p=r?positions[(r-1)%ringSize]:Position{};
            s.beat=r?p.beat:0;
            for(int i=0;i<2;++i) if(tracks[i]) {
                s.seconds[i]=r?p.seconds[i]:engine.deck(i).positionSec();
                s.bpm[i]=r?p.bpm[i]:engine.deck(i).effectiveBpm();
                s.trackBeat[i]=tracks[i]->canonicalBeatAtSec(s.seconds[i]);
                s.level[i]=engine.deck(i).channelLevel.load();
            }
            {std::unique_lock lock(mutex);snapshot=s;wake.wait_for(lock,std::chrono::milliseconds(2),[&]{return !commands.empty()||quit.load();});}
        }
        gate();player.abort();
    }
};
extern "C" {
void gv_mobile_initialize(){static int argc=1;static char name[]="GravitinoPocket";static char* argv[]={name,nullptr};if(!QCoreApplication::instance())new QCoreApplication(argc,argv);}
GVMobile* gv_mobile_create(){return new GVMobile;}
void gv_mobile_destroy(GVMobile* p){delete p;}
void gv_mobile_load(GVMobile* p,const char* path){if(p&&path)p->enqueue({1,0,0,QString::fromUtf8(path)});}
void gv_mobile_play(GVMobile* p){if(p)p->enqueue({2});}
void gv_mobile_pause(GVMobile* p){if(p)p->enqueue({3});}
void gv_mobile_rewind(GVMobile* p){if(p)p->enqueue({4});}
void gv_mobile_jog(GVMobile* p,int d,double seconds){if(p)p->enqueue({5,d,seconds});}
void gv_mobile_read(GVMobile* p,float* out,int frames){
    if(!out || frames<=0)return;
    std::fill(out,out+size_t(frames)*2,0.0f);if(!p)return;
    p->readers.fetch_add(1,std::memory_order_seq_cst);
    if(p->output.load(std::memory_order_seq_cst)) {
        const uint64_t r=p->read.load(std::memory_order_relaxed),w=p->write.load(std::memory_order_acquire);
        const int count=int(std::min<uint64_t>(w-r,frames));
        for(int i=0;i<count;++i){const size_t at=(r+i)%ringSize;out[i*2]=p->ring[at*2];out[i*2+1]=p->ring[at*2+1];}
        p->read.store(r+count,std::memory_order_release);
        if(count<frames && !p->draining.load(std::memory_order_acquire))p->underruns.fetch_add(1,std::memory_order_relaxed);
    }
    p->readers.fetch_sub(1,std::memory_order_seq_cst);
}
GVMobileSnapshot gv_mobile_snapshot(GVMobile* p){if(!p)return {};std::lock_guard lock(p->mutex);return p->snapshot;}
void gv_mobile_read_planar(GVMobile* p,float* left,float* right,int frames){
    if(!left || !right || frames<=0)return;
    std::array<float,1024> block;
    for(int at=0;at<frames;) {
        const int n=std::min(512,frames-at);gv_mobile_read(p,block.data(),n);
        for(int i=0;i<n;++i){left[at+i]=block[i*2];right[at+i]=block[i*2+1];}at+=n;
    }
}
static int copyText(const QByteArray& s,char* d,int capacity){const int n=int(s.size())+1;if(d&&capacity>0){const int c=std::min(capacity-1,n-1);std::memcpy(d,s.constData(),c);d[c]=0;}return n;}
int gv_mobile_info(GVMobile* p,char* d,int c){if(!p)return 0;std::lock_guard lock(p->mutex);return copyText(p->info,d,c);}
int gv_mobile_status(GVMobile* p,char* d,int c){if(!p)return 0;std::lock_guard lock(p->mutex);return copyText(p->status,d,c);}
}
