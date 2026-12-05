// Keep the actual playing prefix pinned; a late branch is refused, not silently
// turned into a fade/restart. The linear live queue retains its existing policy.
#include "SetPlanLive.h"
#include "TransitionPlayback.h"
#include <algorithm>
namespace gvt {
namespace {
bool fail(QString* error,const QString& text){if(error)*error=text;return false;}
bool playable(const SetRenderRequest& r,SetRenderPlan& plan,QString* error){
    plan=planLiveSet(r);if(!plan.errors.isEmpty()||plan.tracks.empty())return fail(error,plan.errors.join('\n'));
    for(size_t i=0;i<plan.restartBefore.size();++i)if(plan.restartBefore[i])
        return fail(error,QString("%1 cannot follow the previous edge seamlessly: its entry has passed or its handoff is incompatible. Choose another branch or adjust the transition separately. Nothing live was changed.").arg(r.transitions[i].name));
    return true;
}
bool same(const SetRenderRequest& a,const SetRenderRequest& b){
    if(a.keyLock!=b.keyLock || a.assetPaths!=b.assetPaths || a.transitions.size()!=b.transitions.size())return false;
    for(size_t i=0;i<a.transitions.size();++i)if(transitionSerialize(a.transitions[i])!=transitionSerialize(b.transitions[i]))return false;
    return true;
}
}
bool SetPlanLive::attached()const{return started_ && live_ && live_->running() && live_->automatic() && live_->scheduleRevision()==revision_;}
bool SetPlanLive::start(const SetPlan& p,const SetRenderRequest& r,QString* error,double fadeInSeconds,bool silent){
    if(!live_)return fail(error,"Live playback is unavailable.");
    if(live_->running())return fail(error,"A live set is already running. Stop it explicitly before starting another plan.");
    if(live_->decodePending())return fail(error,"The previous audio load is finishing. Try Play again in a moment.");
    SetRenderPlan resolved;if(!playable(r,resolved,error))return false;
    auto request=r;request.assetPaths.clear();for(const auto& t:resolved.tracks)request.assetPaths<<t->filePath;
    if(!live_->start(request,error,fadeInSeconds,silent))return false;
    started_=true;revision_=live_->scheduleRevision();route_=defaultSetPlanRoute(p);request_=request;resolved_=std::move(resolved);return true;
}
bool SetPlanLive::update(const SetPlan& p,const SetRenderRequest& input,QString* error){
    if(!attached())return fail(error,"This graph no longer owns live playback (the queue or live decks changed). Your graph can be edited offline; stop live playback before starting it again.");
    const auto route=defaultSetPlanRoute(p);const int locked=live_->lockedTransitions();
    if(route.nodes.isEmpty() || route.nodes.front()!=route_.nodes.front() || route.edges.size()<locked ||
        route.edges.mid(0,locked)!=route_.edges.mid(0,locked))return fail(error,"The start song and completed/playing edges are locked until this live set stops.");
    auto request=input;
    // Pin already chosen assets when the user leaves a node on its default.
    // In particular, catalog preference edits cannot swap the playing encode.
    for(int i=0;i<route.nodes.size();++i){
        const int old=route_.nodes.indexOf(route.nodes[i]);
        if(old>=0 && old<request_.assetPaths.size() && i<request.assetPaths.size() && request.assetPaths[i].isEmpty())request.assetPaths[i]=request_.assetPaths[old];
    }
    if(same(request,request_)){route_=route;return true;} // labels/layout never replan audio
    if(live_->decodePending() && live_->diagnosticState()["phase"]=="loading")
        return fail(error,"Wait for the starting song to load before changing the live route.");
    SetRenderPlan resolved;if(!playable(request,resolved,error))return false;
    const int row=live_->currentRow();
    const auto phase=live_->diagnosticState()["phase"].toString();
    if(phase!="transition" && row<int(request.transitions.size())){
        const auto track=live_->liveEngine()->deck(live_->currentDeck()).track();
        const auto& next=resolved.tracks[resolved.outgoingTracks[size_t(row)]];
        if(track && (track->filePath!=next->filePath ||
            transitionSecAtBeat(request.transitions[size_t(row)],*track,request.transitions[size_t(row)].anchorFromBeat)
                <=live_->liveEngine()->deck(live_->currentDeck()).positionSec()+.05))
            return fail(error,"Too late to arm this branch: its entry has passed (or it changes the playing audio). Choose a later transition. Live playback is unchanged.");
    }
    if(!live_->updateUpcoming(request,error,true))return false;
    revision_=live_->scheduleRevision();route_=route;request_=request;resolved_=std::move(resolved);return true;
}
}
