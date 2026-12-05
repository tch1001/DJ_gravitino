// The queued performance has its own live ControlBus, decks and player. Audio
// controls affect these decks immediately; preparation never shares their state.
#include "LiveSetSession.h"
#include "TransitionGraph.h"
#include "TransitionPlayback.h"
#include "TransitionPlayerExt.h"
#include "../analysis/AnalysisInternal.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFileInfo>
#include <algorithm>
#include <cmath>

namespace gvt {
SetRenderPlan planLiveSet(const SetRenderRequest& request){
    if(!request.transitions.empty())return planTransitionSet(request);
    SetRenderPlan plan;
    if(request.assetPaths.size()==1 && !request.assetPaths.front().isEmpty())
        for(const auto& t:request.assets)if(t && t->filePath==request.assetPaths.front() && QFileInfo::exists(t->filePath)){
            if(!std::isfinite(t->bpm)||t->bpm<=0||!std::isfinite(t->durationSec)||t->durationSec<=0)break;
            plan.tracks={t};plan.estimatedSeconds=t->durationSec;return plan;
        }
    plan.errors<<"Choose one compatible local song or a route of transitions.";return plan;
}
namespace {
// One rendered sample can advance several source samples at a high tempo or
// during a jog nudge. Keep the crossing latched through that tiny overshoot.
constexpr double kEntryTolerance=8.0/kSampleRate;
// Only the chosen suffix must be ready; missing stems in earlier songs do not
// prevent starting later in the planner.
SetRenderPlan livePlan(const SetRenderRequest& request,size_t row) {
    auto full=planLiveSet(request);
    if((full.errors.isEmpty()&&!full.tracks.empty()) || row==0) return full;
    if(row>=request.transitions.size()) {
        if(!full.tracks.empty() && full.tracks.back() && full.tracks.back()->bpm>0) full.errors.clear();
        return full;
    }
    auto suffix=request; suffix.transitions.erase(suffix.transitions.begin(),suffix.transitions.begin()+row);
    suffix.assetPaths.clear();
    const auto tail=planTransitionSet(suffix);
    if(!tail.valid()) { full.errors=tail.errors; return full; }
    for(size_t i=0;i<tail.outgoingTracks.size();++i) {
        full.tracks[full.outgoingTracks[row+i]]=tail.tracks[tail.outgoingTracks[i]];
        full.tracks[full.incomingTracks[row+i]]=tail.tracks[tail.incomingTracks[i]];
        full.restartBefore[row+i]=tail.restartBefore[i];
    }
    full.errors.clear(); return full;
}
}
LiveSetSession::LiveSetSession(AudioEngine* output,QObject* parent)
    : QObject(parent),output_(output),liveBus_(),liveEngine_(&liveBus_),livePlayer_(&liveBus_,&liveEngine_)
{
    decodePool_.setMaxThreadCount(1);
    transitionPlayerUseExternalClock(&livePlayer_,true);
    timer_.setInterval(10); timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_,&QTimer::timeout,this,&LiveSetSession::tick);
    connect(&decoder_,&QFutureWatcher<Decoded>::finished,this,[this] {
        auto decoded=decoder_.result(); decoderActive_=false;
        if(decoded.revision!=revision_ || !running_) {
            emit diagnosticEvent("decode_discarded");
            if(pendingStart_) {
                auto request=pendingRequest_; const int row=pendingRow_; const bool transition=pendingTransition_, incoming=pendingIncoming_;
                pendingStart_=false; QString error;
                if(!startAt(request,row,transition,&error,incoming,pendingFadeInSeconds_,pendingSilent_)) fail(error);
            }
            return;
        }
        if(!decoded.error.isEmpty()) { fail(decoded.error); return; }
        for(int i=0;i<decoded.count;++i) {
            auto& deck=liveEngine_.deck(decoded.decks[i]);
            deck.loadTrack(decoded.tracks[i]); deck.preservePitch.store(request_.keyLock);
            if(decoded.stems[i]) deck.attachStems(decoded.stems[i]);
            liveBus_.dispatch({decoded.decks[i],ControlId::Fader,0},Origin::System);
            emit tracksChanged(decoded.decks[i]);
        }
        nextReady_=true; buffering_=false;
        if(phase_.load()==Phase::Loading) {
            auto& deck=liveEngine_.deck(outgoing_);
            for(auto id:{ControlId::Trim,ControlId::EqLow,ControlId::EqMid,ControlId::EqHigh,ControlId::Filter})
                liveBus_.dispatch({outgoing_,id,.5},Origin::System);
            liveBus_.dispatch({outgoing_,ControlId::FxOn,0},Origin::System);
            liveBus_.dispatch({outgoing_,ControlId::Fader,silentStart_?0.:1.},Origin::System);
            liveBus_.dispatch({outgoing_,ControlId::Tempo,edge_<request_.transitions.size() ? request_.transitions[edge_].masterBpm/deck.track()->bpm : 1.0},Origin::System);
            liveBus_.dispatch({outgoing_,ControlId::Play,1},Origin::System);
            if(restartLoading_) {
                fadeInTotalFrames_=3*kSampleRate;
                fadeInFrames_=3*kSampleRate;
                // The separated fade has now reached the new outgoing song.
                // Consume this join before choosing the phase, otherwise it
                // stays in FadeTail and never arms this song's transition.
                plan_.restartBefore[edge_]=false;
            }else if(startingFadeInSeconds_>0){
                fadeInTotalFrames_=uint64_t(startingFadeInSeconds_*kSampleRate);
                fadeInFrames_=fadeInTotalFrames_.load();
            }
            sourceEndSeconds_=deck.track()->durationSec;
            soloStartSeconds_=deck.positionSec(); soloStartBpm_=deck.effectiveBpm();
            soloStartEq_={deck.eqLow.load(),deck.eqMid.load(),deck.eqHigh.load()};
            if(edge_<request_.transitions.size()) {
                const auto& f=request_.transitions[edge_];
                soloGateSeconds_=transitionSecAtBeat(f,*deck.track(),f.anchorFromBeat);
                soloDuration_=setTempoRampSeconds(std::max(0.0,transitionSecAtBeat(f,*deck.track(),f.anchorFromBeat)-soloStartSeconds_)*deck.track()->bpm/60,soloStartBpm_,f.masterBpm);
                if(startTransition_) deck.seekSec(transitionSecAtBeat(f,*deck.track(),f.anchorFromBeat));
            }
            phase_=edge_>=request_.transitions.size() ? Phase::Final : plan_.restartBefore[edge_] ? Phase::FadeTail : Phase::Solo;
            if(phase_.load()==Phase::FadeTail) { performedFades_[edge_]=true; fadeReason_="outgoing_song_changed"; }
            armEntry(phase_.load()==Phase::Solo);
        }
        emit transitionMarkersChanged();
        emit diagnosticEvent("decode_ready");
        if(phase_.load()==Phase::FadeTail) emit diagnosticEvent("fade_selected");
        emit changed();
    });
    connect(&liveBus_,&ControlBus::eventDispatched,this,[this](const ControlEvent& event,Origin origin) {
        if(origin!=Origin::Ui && origin!=Origin::Midi) return;
        if(silentStart_ && event.deck==outgoing_ && event.id==ControlId::Fader && event.value>0){
            silentStart_=false;
            // Seeking may already have entered manual mode. Re-arm only a
            // fresh forward crossing; a skipped entry never fires on unmute.
            if(!automatic())armEntry(currentTransition()!=nullptr);
            emit changed();
        }
        if(event.id==ControlId::Play && event.value>.5 && !running_) takeControl();
        else if(event.id==ControlId::Play && event.value>.5 && paused_) pause(false);
        else if(running_ && automatic() && event.id!=ControlId::HeadphoneCue && event.id!=ControlId::HeadphoneMix && event.id!=ControlId::MasterCue) takeControl();
    });
}
LiveSetSession::~LiveSetSession() {
    timer_.stop(); running_=false; ++revision_;
    output_->shutdownLiveProgram(this);
    decoder_.waitForFinished();
}
bool LiveSetSession::protectedRouting() const { return output_->liveProgramActive(); }
bool LiveSetSession::validateRecipes(const SetRenderRequest& request,QString* error) const {
    for(const auto& f:request.transitions) if(!f.filePath.isEmpty()) {
        GvtFile current; QString why;
        if(QFileInfo(f.filePath).size()>2*1024*1024 || !loadTransitionFile(f.filePath,current,&why) || transitionSerialize(f)!=transitionSerialize(current)) {
            if(error) *error=f.name+tr(": source transition changed; re-add it to the queue."); return false;
        }
    }
    return true;
}
bool LiveSetSession::start(const SetRenderRequest& request,QString* error,double fadeInSeconds,bool silent) {
    return startAt(request,0,false,error,false,fadeInSeconds,silent);
}
bool LiveSetSession::startAt(const SetRenderRequest& request,int row,bool transition,QString* error,bool incoming,double fadeInSeconds,bool silent) {
    if(running_) { if(error) *error=tr("Stop the current queue first."); return false; }
    if(!std::isfinite(fadeInSeconds)||fadeInSeconds<0||fadeInSeconds>30){if(error)*error=tr("Choose a fade duration from 0 to 30 seconds.");return false;}
    if(decoderActive_) {
        pendingRequest_=request; pendingRow_=row; pendingTransition_=transition; pendingIncoming_=incoming; pendingStart_=true;
        pendingFadeInSeconds_=fadeInSeconds;
        pendingSilent_=silent;
        resultMessage_=tr("Loading selection…"); emit changed(); return true;
    }
    if(row<0 || row>int(request.transitions.size()) || (incoming && row==int(request.transitions.size())) || (transition&&request.transitions.empty())) { if(error) *error=tr("Choose a song or transition."); return false; }
    const size_t firstEdge=size_t(row)+(incoming ? 1 : 0);
    auto plan=livePlan(request,firstEdge);
    if(!plan.errors.isEmpty()||plan.tracks.empty()) { if(error) *error=plan.errors.join('\n'); return false; }
    auto remaining=request;
    remaining.transitions.erase(remaining.transitions.begin(),remaining.transitions.begin()+firstEdge);
    if(!validateRecipes(remaining,error)) return false;
    if(!protectedRouting() && !output_->acquireLiveProgram(this,error)) return false;
    armEntry(false);
    livePlayer_.abort();
    liveBus_.dispatch({kNoDeck,ControlId::Crossfader,.5},Origin::System);
    for(int deck=0;deck<2;++deck) liveBus_.dispatch({deck,ControlId::Stop,1},Origin::System);
    if(silent)for(int deck=0;deck<2;++deck)liveBus_.dispatch({deck,ControlId::Fader,0},Origin::System);
    request_=request; plan_=std::move(plan); acceptedTransitions_=int(request.transitions.size()); ++scheduleRevision_;
    performedFades_.assign(request.transitions.size(),false);
    edge_=firstEdge; startTransition_=transition;
    initialTrackIndex_=request.transitions.empty()?0:incoming ? plan_.incomingTracks[size_t(row)] : edge_==request.transitions.size() ? plan_.incomingTracks.back() : plan_.outgoingTracks[edge_];
    if(edge_<plan_.restartBefore.size()) plan_.restartBefore[edge_]=initialTrackIndex_!=plan_.outgoingTracks[edge_]; outgoing_=0; audioOutgoing_=0; playedFrames_=0; transitionBeat_=0; fadeInFrames_=0;
    paused_=false; running_=true; resultMessage_.clear(); fadeReason_.clear(); phase_=Phase::Loading;
    silentStart_=silent;startingFadeInSeconds_=silent?0:fadeInSeconds;fadeOutFrames_=0;fadeOutComplete_=false;
    ++revision_; requestLoad(false); timer_.start(); emit routingChanged(true); emit changed(); emit diagnosticEvent("queue_started"); return true;
}
int LiveSetSession::lockedTransitions() const {
    return running_ && automatic() ? int(edge_)+(phase_.load()==Phase::Transition ? 1 : 0) : 0;
}
bool LiveSetSession::fadesBefore(int row) const {
    return row>=0 && size_t(row)<plan_.restartBefore.size() &&
        (plan_.restartBefore[size_t(row)] || performedFades_[size_t(row)]);
}
bool LiveSetSession::updateUpcoming(const SetRenderRequest& update,QString* error,bool requireSeamless) {
    if(!running_) { if(error) *error=tr("The live queue is stopped."); return false; }
    if(fadeOutFrames_>0||fadeOutComplete_){if(error)*error=tr("Wait for the fade-out to finish before changing the live route.");return false;}
    if(update.transitions.empty()){
        const auto track=liveEngine_.deck(outgoing_).track();
        if(!track||update.assetPaths!=QStringList{track->filePath}){if(error)*error=tr("Keep the playing song unchanged.");return false;}
    }
    const int locked=lockedTransitions();
    if(int(update.transitions.size())<locked || update.keyLock!=request_.keyLock) {
        if(error) *error=tr("Keep the playing/completed entries and live key-lock setting unchanged."); return false;
    }
    for(int i=0;i<locked;++i) if(transitionSerialize(update.transitions[i])!=transitionSerialize(request_.transitions[i])) {
        if(error) *error=tr("The playing or completed transition cannot be changed or reordered."); return false;
    }
    auto candidate=livePlan(update,std::min(edge_,update.transitions.size()));
    if(!candidate.errors.isEmpty()||candidate.tracks.empty()) { if(error) *error=candidate.errors.join('\n'); return false; }
    if(!validateRecipes(update,error)) return false;
    // Planning describes the entire set from its beginning. For an unchanged
    // current entry, retain whether its fade join has already been consumed.
    // Editing later entries must not send the current song through that join
    // again. The live position/asset checks below still detect new mismatches.
    const bool sameEntry=edge_<request_.transitions.size() && edge_<update.transitions.size() &&
        transitionSerialize(update.transitions[edge_])==transitionSerialize(request_.transitions[edge_]);
    if(sameEntry)
        candidate.restartBefore[edge_]=plan_.restartBefore[edge_];
    for(size_t i=0;automatic() && locked>0 && i<std::min(plan_.tracks.size(),candidate.tracks.size());++i) {
        if(i> (edge_>0 ? plan_.incomingTracks[edge_-1] : 0)) break;
        if(!plan_.tracks[i] || !candidate.tracks[i]) continue;
        const auto& a=*plan_.tracks[i]; const auto& b=*candidate.tracks[i];
        if(a.filePath!=b.filePath || a.bpm!=b.bpm || a.firstBeatSec!=b.firstBeatSec || a.canonicalBeatOffset!=b.canonicalBeatOffset || a.fingerprint!=b.fingerprint) {
            if(error) *error=tr("Keep already-playing assets and grids unchanged."); return false;
        }
    }
    if(edge_<update.transitions.size() && phase_.load()!=Phase::Transition && phase_.load()!=Phase::Loading) {
        const auto& track=liveEngine_.deck(outgoing_).track();
        const auto& next=*candidate.tracks[candidate.outgoingTracks[edge_]];
        if(track && (track->filePath!=next.filePath || transitionSecAtBeat(update.transitions[edge_],*track,update.transitions[edge_].anchorFromBeat)<liveEngine_.deck(outgoing_).positionSec()+(requireSeamless?.05:0)))
            candidate.restartBefore[edge_]=true;
    }
    // Graph preflight may be followed by slow file/catalog validation while
    // the audio thread keeps advancing. Recheck seamlessness at the commit
    // boundary, not only in the planner, before touching the accepted queue.
    if(requireSeamless && std::any_of(candidate.restartBefore.begin()+std::min(edge_,candidate.restartBefore.size()),candidate.restartBefore.end(),[](bool restart){return restart;})) {
        if(error) *error=tr("Too late or incompatible to arm this branch without restarting a song. Live playback is unchanged.");
        return false;
    }
    performedFades_.resize(update.transitions.size(),false);
    for(size_t i=size_t(locked);i<performedFades_.size();++i)
        if(i!=edge_ || !sameEntry) performedFades_[i]=false;
    request_=update; plan_=std::move(candidate); acceptedTransitions_=int(update.transitions.size()); ++scheduleRevision_;
    if(phase_.load()!=Phase::Transition) { armEntry(false); ++revision_; nextReady_=false; }
    if(phase_.load()!=Phase::Loading && phase_.load()!=Phase::Transition && phase_.load()!=Phase::Manual) beginSolo();
    if(phase_.load()==Phase::Manual) armEntry(currentTransition()!=nullptr);
    emit transitionMarkersChanged();
    emit changed(); emit diagnosticEvent("queue_updated"); return true;
}
bool LiveSetSession::append(const SetRenderRequest& request,QString* error) {
    const bool ok=updateUpcoming(request,error);
    emit appendFinished(ok,ok ? tr("Live play order updated.") : (error ? *error : tr("Queue unchanged."))); return ok;
}
void LiveSetSession::requestLoad(bool restart) {
    if(decoderActive_ || edge_>request_.transitions.size()) return;
    decoderActive_=true; restartLoading_=restart;
    emit diagnosticEvent(restart ? "fade_restart_loading" : "decode_requested");
    auto request=request_; const auto plan=plan_;
    for(size_t i=0;i<edge_;++i) {
        auto& f=request.transitions[i]; f.tonePlay.reset();
        f.events.erase(std::remove_if(f.events.begin(),f.events.end(),[](const GvtEvent& e) {
            return e.control==ControlId::StemDrums || e.control==ControlId::StemBass || e.control==ControlId::StemVocals || e.control==ControlId::StemMelody;
        }),f.events.end());
        f.initialFrom.stemDrums=f.initialFrom.stemBass=f.initialFrom.stemVocals=f.initialFrom.stemMelody=1;
        f.initialTo.stemDrums=f.initialTo.stemBass=f.initialTo.stemVocals=f.initialTo.stemMelody=1;
    } const auto edge=edge_; const auto revision=revision_;
    const size_t initialIndex=restart ? plan.outgoingTracks[edge] : initialTrackIndex_;
    const int outgoing=outgoing_; const bool initial=phase_.load()==Phase::Loading;
    if(initial) buffering_=true;
    decoder_.setFuture(QtConcurrent::run(&decodePool_,[request,plan,edge,revision,outgoing,initial,initialIndex] {
        Decoded result; result.revision=revision;
        const auto decode=[&](size_t index,int deck) {
            const int slot=result.count++; result.indices[slot]=index; result.decks[slot]=deck;
            result.tracks[slot]=decodeSetAsset(*plan.tracks[index],&result.error);
            if(!result.tracks[slot]) return false;
            auto& t=*result.tracks[slot];
            t.overviewPeaks=detail::computeOverviewPeaks(t.pcm);
            detail::computeBandOverviews(t.pcm,t.overviewLow,t.overviewMid,t.overviewHigh);
            if(setSongNeedsStems(request,index)) {
                result.stems[slot]=decodeSetStems(request.stemsRoot,t,&result.error);
                if(!result.stems[slot]) return false;
            }
            return true;
        };
        if(edge==request.transitions.size()) { decode(initialIndex,outgoing); return result; }
        if(initial && !decode(initialIndex,outgoing)) return result;
        decode(plan.incomingTracks[edge],1-outgoing); return result;
    }));
}
void LiveSetSession::tick() {
    if(!running_) { emit changed(); return; }
    if(fadeOutComplete_.load()){stop();return;}
    auto phase=phase_.load();
    auto& deck=liveEngine_.deck(outgoing_); const auto track=deck.track();
    if(phase==Phase::Loading) { if(!decoderActive_ && !nextReady_) requestLoad(restartLoading_); emit changed(); return; }
    if(paused_ || !track) { emit changed(); return; }
    if(fadeOutFrames_>0){
        if(phase==Phase::Transition)transitionPlayerAdvanceToBeat(&livePlayer_,transitionBeat_.load());
        emit changed();return;
    }
    if(silentStart_){
        // A silent seek must not reach an authored transition and raise the
        // incoming fader before the DJ deliberately opens the starting one.
        if(deck.positionSec()>=track->durationSec-1.0/kSampleRate)stop();
        else emit changed();
        return;
    }
    if(phase==Phase::Transition) {
        const double beat=transitionBeat_.load();
        transitionPlayerAdvanceToBeat(&livePlayer_,beat);
        if(beat>=transitionGraphEffectiveEndBeat(request_.transitions[edge_])) finishTransition();
    } else if(phase==Phase::FadeTail) {
        if(deck.positionSec()>=track->durationSec-1.0/kSampleRate) {
            for(int d=0;d<2;++d) liveBus_.dispatch({d,ControlId::Stop,1},Origin::System);
            phase_=Phase::Loading; nextReady_=false; ++revision_; requestLoad(true);
        }
    } else if(phase==Phase::Final) {
        if(deck.positionSec()>=track->durationSec-1.0/kSampleRate) { running_=false; phase_=Phase::Stopped; resultMessage_=tr("Queue finished"); emit diagnosticEvent("queue_finished"); }
    } else if(edge_<request_.transitions.size() && (phase==Phase::Solo || (phase==Phase::Manual && entryEnabled_))) {
        const auto& file=request_.transitions[edge_];
        if(phase==Phase::Solo && plan_.restartBefore[edge_]) { armEntry(false); phase_=Phase::FadeTail; fadeReason_="planned_join"; emit diagnosticEvent("fade_selected"); emit changed(); return; }
        if(!transitionTrack(outgoing_) || (nextReady_ && !transitionTrack(1-outgoing_))) {
            armEntry(false); emit transitionMarkersChanged(); emit changed(); return;
        }
        if(!nextReady_ && !decoderActive_) requestLoad(false);
        const double target=transitionSecAtBeat(file,*track,file.anchorFromBeat); soloGateSeconds_=target;
        // A seek after crossing cancels the pending crossing. In particular,
        // being beyond the entry is never enough to launch a transition.
        if(std::abs(deck.positionSec()-target)>kEntryTolerance) entryCrossed_=false;
        if((startTransition_ || entryCrossed_) && nextReady_) {
            emit diagnosticEvent(startTransition_ ? "entry_explicit_start" : "entry_crossed");
            startTransition();
        } else if(phase==Phase::Solo && deck.playing.load()) {
            const double source=std::max(0.0,deck.positionSec()-soloStartSeconds_)*track->bpm/60;
            const double progress=target>soloStartSeconds_ ? std::clamp((deck.positionSec()-soloStartSeconds_)/(target-soloStartSeconds_),0.0,1.0) : 1;
            const double bpm=std::sqrt(std::max(1.0,soloStartBpm_*soloStartBpm_+2*(file.masterBpm-soloStartBpm_)*60/std::max(.001,soloDuration_)*source));
            liveBus_.dispatch({outgoing_,ControlId::Tempo,bpm/track->bpm},Origin::System);
            if(file.initialFrom.captured) {
                const SetEqValues end{file.initialFrom.eqLow,file.initialFrom.eqMid,file.initialFrom.eqHigh};
                const auto eq=setEqRampValues(progress,1,soloStartEq_,end);
                constexpr ControlId controls[]{ControlId::EqLow,ControlId::EqMid,ControlId::EqHigh};
                for(int i=0;i<3;++i) liveBus_.dispatch({outgoing_,controls[i],eq[i]},Origin::System);
            }
        }
    } else if(phase!=Phase::Manual) phase_=Phase::Final;
    emit changed();
}
void LiveSetSession::armEntry(bool enabled) {
    entryEnabled_=false; entryCrossed_=false;
    if(enabled && !silentStart_ && currentTransition()) {
        const auto& file=request_.transitions[edge_];
        soloGateSeconds_=transitionSecAtBeat(file,*liveEngine_.deck(outgoing_).track(),file.anchorFromBeat);
        entryEnabled_=true;
    }
}
void LiveSetSession::startTransition() {
    startTransition_=false; armEntry(false);
    const auto& file=request_.transitions[edge_];
    prepareTransitionSetup(liveBus_,liveEngine_,file,outgoing_);
    positionTransitionPerform(liveEngine_,file,outgoing_);
    QString error;
    if(!livePlayer_.arm(file,outgoing_,true,&error)) { fail(error); return; }
    transitionBeat_=0; phase_=Phase::Transition;
    transitionPlayerAdvanceToBeat(&livePlayer_,0);
    liveBus_.dispatch({outgoing_,ControlId::Play,1},Origin::Replay);
    emit transitionMarkersChanged();
    emit diagnosticEvent("transition_started");
}
void LiveSetSession::finishTransition() {
    emit diagnosticEvent("transition_finished");
    livePlayer_.abort();
    liveBus_.dispatch({outgoing_,ControlId::Stop,1},Origin::System);
    liveBus_.dispatch({outgoing_,ControlId::Fader,0},Origin::System);
    outgoing_=1-outgoing_; audioOutgoing_=outgoing_; ++edge_; nextReady_=false;
    beginSolo();
    if(phase_.load()==Phase::Solo) requestLoad(false);
}
void LiveSetSession::beginSolo() {
    const auto& deck=liveEngine_.deck(outgoing_);
    const auto track=deck.track();
    if(!track) { fail(tr("The incoming song is not ready.")); return; }
    sourceEndSeconds_=track->durationSec;
    soloStartSeconds_=deck.positionSec(); soloStartBpm_=deck.effectiveBpm();
    soloStartEq_={deck.eqLow.load(),deck.eqMid.load(),deck.eqHigh.load()};
    if(edge_>=request_.transitions.size()) phase_=Phase::Final;
    else {
        const auto& file=request_.transitions[edge_];
        const auto& expected=plan_.tracks[plan_.outgoingTracks[edge_]];
        const double target=transitionSecAtBeat(file,*track,file.anchorFromBeat);
        fadeReason_=plan_.restartBefore[edge_] ? "planned_join" : QString();
        if(!expected || expected->filePath!=track->filePath) fadeReason_="outgoing_song_changed";
        else if(target<deck.positionSec()-.02*60/track->bpm) fadeReason_="entry_already_passed";
        if(!expected || expected->filePath!=track->filePath || target<deck.positionSec()-.02*60/track->bpm)
            plan_.restartBefore[edge_]=true;
        soloDuration_=setTempoRampSeconds(std::max(0.0,target-soloStartSeconds_)*track->bpm/60,soloStartBpm_,file.masterBpm);
        soloGateSeconds_=target;
        phase_=plan_.restartBefore[edge_] ? Phase::FadeTail : Phase::Solo;
        if(phase_.load()==Phase::FadeTail) performedFades_[edge_]=true;
    }
    armEntry(phase_.load()==Phase::Solo);
    emit transitionMarkersChanged();
    emit diagnosticEvent(phase_.load()==Phase::FadeTail ? "fade_selected" : "solo_started");
}
void LiveSetSession::takeControl(bool keepQueuedTransition) {
    if(!protectedRouting()) { QString error; if(!output_->acquireLiveProgram(this,&error)) { resultMessage_=error; emit changed(); return; } emit routingChanged(true); }
    const bool keepPaused=running_ && paused_.load();
    const bool keepEntry=keepQueuedTransition && running_ && phase_.load()!=Phase::Loading && currentTransition() &&
        (!nextReady_ || transitionTrack(1-outgoing_));
    if(!keepEntry) { ++revision_; nextReady_=false; }
    pendingStart_=false; startTransition_=false; buffering_=false; livePlayer_.abort();
    phase_=Phase::Manual; running_=true; paused_=keepPaused;
    armEntry(keepEntry);
    fadeInFrames_=0;fadeOutFrames_=0;fadeOutComplete_=false; timer_.start(); emit transitionMarkersChanged(); emit changed(); emit diagnosticEvent("manual_takeover");
}
void LiveSetSession::fail(const QString& error) { stop(); resultMessage_=error; emit changed(); emit diagnosticEvent("error"); }
void LiveSetSession::pause(bool paused) { paused_=paused; emit changed(); emit diagnosticEvent(paused ? "paused" : "resumed"); }
void LiveSetSession::fadeOut(double seconds){
    if(!running_)return;
    if(!std::isfinite(seconds))return;
    if(seconds<=0||paused_||silentStart_||phase_.load()==Phase::Loading){stop();return;}
    if(fadeOutFrames_>0)return;
    armEntry(false);fadeOutComplete_=false;
    fadeOutTotalFrames_=std::max(uint64_t(1),uint64_t(std::min(seconds,30.0)*kSampleRate));fadeOutFrames_=fadeOutTotalFrames_.load();
    emit changed();emit diagnosticEvent("fade_out_started");
}
void LiveSetSession::stop() {
    paused_=true; running_=false; pendingStart_=false; armEntry(false); ++revision_; livePlayer_.abort(); phase_=Phase::Stopped;
    for(int deck=0;deck<2;++deck) liveBus_.dispatch({deck,ControlId::Stop,1},Origin::System);
    fadeInFrames_=0;fadeOutFrames_=0;fadeOutComplete_=false;
    silentStart_=false;
    resultMessage_=tr("Queue stopped"); emit transitionMarkersChanged(); emit changed();
    emit diagnosticEvent("stopped");
}
bool LiveSetSession::leave(QString* error) {
    if(running_) { if(error) *error=tr("Stop the queue first."); return false; }
    if(!output_->releaseLiveProgram(this,error)) return false;
    timer_.stop(); emit routingChanged(false); emit changed(); return true;
}
double LiveSetSession::elapsedSeconds() const { return playedFrames_.load()/double(kSampleRate); }
double LiveSetSession::bufferedSeconds() const { return 0; }
QJsonObject LiveSetSession::diagnosticState() const {
    static const char* names[]{"loading","solo","transition","fade_tail","final","manual","stopped"};
    auto& engine=const_cast<AudioEngine&>(liveEngine_);
    const auto* file=edge_<request_.transitions.size() ? &request_.transitions[edge_] : nullptr;
    const auto from=engine.deck(outgoing_).track(), to=engine.deck(1-outgoing_).track();
    return {{"phase",names[int(phase_.load())]},{"running",running_},{"paused",paused_.load()},
        {"row",int(edge_)},{"outgoing_deck",outgoing_},{"elapsed_seconds",elapsedSeconds()},
        {"position_seconds",engine.deck(outgoing_).positionSec()},
        {"incoming_position_seconds",engine.deck(1-outgoing_).positionSec()},
        {"outgoing_track_path",from ? from->filePath : QString()},{"outgoing_title",from ? from->title : QString()},
        {"incoming_track_path",to ? to->filePath : QString()},{"incoming_title",to ? to->title : QString()},
        {"entry_seconds",soloGateSeconds_.load()},{"entry_enabled",entryEnabled_.load()},
        {"entry_crossed",entryCrossed_.load()},{"incoming_ready",nextReady_},
        {"decoder_active",decoderActive_},{"revision",qint64(revision_)},
        {"buffering",buffering_.load()},{"transition_beat",transitionBeat_.load()},{"silent_start",silentStart_},
        {"transition_id",file ? file->id : QString()},{"transition_path",file ? file->filePath : QString()},
        {"fade_reason",fadeReason_},{"fade_in_frames",qint64(fadeInFrames_.load())},{"fade_out_frames",qint64(fadeOutFrames_.load())},
        {"planned_fade",edge_<plan_.restartBefore.size() && plan_.restartBefore[edge_]},
        {"performed_fade",edge_<performedFades_.size() && performedFades_[edge_]},
        {"locked_transitions",lockedTransitions()},{"status",status()},{"entry_status",transitionStatus()}};
}
TrackDataPtr LiveSetSession::transitionTrack(int deck) const {
    if(!running_ || edge_>=request_.transitions.size() || deck<0 || deck>1) return {};
    const auto track=const_cast<AudioEngine&>(liveEngine_).deck(deck).track();
    const auto index=deck==outgoing_ ? plan_.outgoingTracks[edge_] : plan_.incomingTracks[edge_];
    return track && plan_.tracks[index] && track->filePath==plan_.tracks[index]->filePath ? track : TrackDataPtr{};
}
const GvtFile* LiveSetSession::currentTransition() const {
    return transitionTrack(outgoing_) ? &request_.transitions[edge_] : nullptr;
}
QString LiveSetSession::transitionStatus() const {
    const auto* file=currentTransition();
    if(!file) return {};
    if(phase_.load()==Phase::Transition)
        return tr("Transition playing · %1 beats remaining").arg(std::max(0.0,transitionGraphEffectiveEndBeat(*file)-transitionBeat_.load()),0,'f',1);
    if(!entryEnabled_) return {};
    const auto& deck=const_cast<AudioEngine&>(liveEngine_).deck(outgoing_);
    const double beats=(soloGateSeconds_.load()-deck.positionSec())*deck.track()->bpm/60;
    if(beats<-.001) return tr("Transition at beat %1 · passed — rewind before the marker to re-arm").arg(file->anchorFromBeat,0,'f',1);
    return tr("Transition at beat %1 · in %2 beats%3").arg(file->anchorFromBeat,0,'f',1)
        .arg(std::max(0.0,beats),0,'f',1).arg(nextReady_ ? QString() : tr(" · loading incoming song"));
}
QString LiveSetSession::status() const {
    if(!running_) return resultMessage_.isEmpty() ? tr("Queue is off") : resultMessage_;
    if(buffering_) return tr("Loading live decks…");
    QStringList playing;
    for(int i=0;i<2;++i) {
        auto& deck=const_cast<AudioEngine&>(liveEngine_).deck(i);
        if(deck.playing.load() && deck.track()) playing << deck.track()->title;
    }
    const auto track=const_cast<AudioEngine&>(liveEngine_).deck(outgoing_).track();
    if(playing.isEmpty() && track) playing << track->title;
    return (silentStart_?tr("SILENT · raise the channel fader when ready · "):QString())+(fadeOutFrames_>0?tr("FADING OUT · "):QString())+(phase_.load()==Phase::Manual ? tr("MANUAL · ") : QString())+(paused_ ? tr("PAUSED · ") : QString())+
        (playing.isEmpty() ? tr("Live queue") : playing.join(" + "));
}
void LiveSetSession::read(float* out,int frames) noexcept {
    std::fill_n(out,frames*2,0.0f);
    const auto phase=phase_.load();
    if(paused_ || phase==Phase::Loading || phase==Phase::Stopped || fadeOutComplete_) return;
    const int outgoing=audioOutgoing_.load();
    auto& deck=liveEngine_.deck(outgoing);
    const double bpm=deck.effectiveBpm();
    const double remaining=(sourceEndSeconds_.load()-deck.positionSec())/std::max(.01,double(deck.tempoRatio.load()));
    const double before=deck.positionSec();
    const double entry=soloGateSeconds_.load();
    const bool watchEntry=entryEnabled_ && (phase==Phase::Solo || phase==Phase::Manual);
    const bool forward=deck.playing.load();
    if(watchEntry && forward) {
        if(entryCrossed_ && std::abs(before-entry)<=kEntryTolerance) return;
        if(deck.playing.load() && before<=entry) {
            const double until=(entry-before)/std::max(.01,double(deck.tempoRatio.load()));
            frames=std::min(frames,std::max(1,int(std::ceil(until*kSampleRate))));
        }
    }
    if(frames==0) return;
    liveEngine_.renderOffline(out,frames);
    if(watchEntry && forward && before<=entry && deck.positionSec()>before && deck.positionSec()>=entry-1.0/kSampleRate)
        entryCrossed_=true;
    if(phase==Phase::Transition)
        transitionBeat_.fetch_add(frames/double(kSampleRate)*bpm/60);
    const auto fadeIn=fadeInFrames_.load();
    const auto fadeOut=fadeOutFrames_.load();
    const auto fadeInTotal=std::max(uint64_t(1),fadeInTotalFrames_.load()),fadeOutTotal=std::max(uint64_t(1),fadeOutTotalFrames_.load());
    for(int frame=0;frame<frames;++frame) {
        double gain=1;
        if(phase==Phase::FadeTail) gain*=std::clamp((remaining-frame/double(kSampleRate))/3.0,0.0,1.0);
        if(fadeIn>uint64_t(frame)) gain*=1.0-double(fadeIn-frame)/fadeInTotal;
        if(fadeOut>0)gain*=frame<int64_t(fadeOut)?double(fadeOut-frame)/fadeOutTotal:0;
        out[frame*2]*=gain; out[frame*2+1]*=gain;
    }
    if(fadeIn>0) fadeInFrames_=fadeIn>uint64_t(frames) ? fadeIn-frames : 0;
    if(fadeOut>0){fadeOutFrames_=fadeOut>uint64_t(frames)?fadeOut-frames:0;if(fadeOutFrames_==0)fadeOutComplete_=true;}
    playedFrames_.fetch_add(frames);
}
}
