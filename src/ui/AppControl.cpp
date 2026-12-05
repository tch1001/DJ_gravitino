#include "AppControl.h"
#include "MainWindow.h"
#include "SetRenderWindow.h"
#include "SetPlannerWindow.h"
#include "TransitionEditor.h"
#include "../transitions/LiveSetSession.h"
#include "../transitions/TransitionGraph.h"
#include "../transitions/TransitionTransportTrace.h"
#include "../audio/MasterRecorder.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStackedWidget>
#include <QTimer>
#include <cmath>

namespace gvt {
namespace {
using Error=LocalServer::Error;
QString string(const QJsonObject& p,const char* key) {
    if(!p[key].isString() || p[key].toString().isEmpty()) throw Error{-32602,QString("%1 must be a non-empty string").arg(key)};
    return p[key].toString();
}
double number(const QJsonObject& p,const char* key,double low,double high,double fallback) {
    if(!p.contains(key)) return fallback;
    const double v=p[key].toDouble(NAN);
    if(!std::isfinite(v) || v<low || v>high) throw Error{-32602,QString("%1 must be between %2 and %3").arg(key).arg(low).arg(high)};
    return v;
}
int integer(const QJsonObject& p,const char* key,int low,int high,int fallback) {
    double v=number(p,key,low,high,fallback);
    if(std::floor(v)!=v) throw Error{-32602,QString("%1 must be an integer").arg(key)};
    return int(v);
}
bool boolean(const QJsonObject& p,const char* key,bool fallback=false) {
    if(!p.contains(key)) return fallback;
    if(!p[key].isBool()) throw Error{-32602,QString("%1 must be boolean").arg(key)};
    return p[key].toBool();
}
QString jsonPath(const QJsonObject& p) {
    const auto path=string(p,"path");
    if(!QFileInfo(path).isAbsolute() || !path.endsWith(".json")) throw Error{-32602,"Use an absolute .json path"};
    return path;
}
QJsonObject trackJson(const TrackDataPtr& t) {
    if(!t) return {};
    QJsonArray cues,loops; for(double cue:t->hotCues) cues.append(cue);
    for(const auto& loop:t->savedLoops) loops.append(QJsonObject{{"start_seconds",loop.startSec},{"end_seconds",loop.endSec},{"label",loop.label}});
    return {{"path",t->filePath},{"title",t->title},{"artist",t->artist},{"duration_seconds",t->durationSec},
        {"bpm",t->bpm},{"first_beat_seconds",t->firstBeatSec},{"canonical_beat_offset",t->canonicalBeatOffset},
        {"grid_source",t->beatGridSource},{"fingerprint",t->fingerprint},{"asset_sha256",t->assetSha256},
        {"hot_cues_seconds",cues},{"saved_loops",loops}};
}
QJsonObject deckJson(Deck& d,int index) {
    return {{"deck",index},{"track",trackJson(d.track())},{"position_seconds",d.positionSec()},
        {"playing",d.playing.load()},{"effective_bpm",d.effectiveBpm()},{"tempo_ratio",d.tempoRatio.load()},
        {"fader",d.fader.load()},{"trim",d.trim.load()},{"eq_low",d.eqLow.load()},
        {"eq_mid",d.eqMid.load()},{"eq_high",d.eqHigh.load()},{"filter",d.filter.load()},
        {"stems_loaded",bool(d.preparedStems())},{"stem_vocals",d.stemVocals.load()},
        {"stem_melody",d.stemMelody.load()},{"stem_bass",d.stemBass.load()},{"stem_drums",d.stemDrums.load()},
        {"loop_active",d.loopActive.load()},{"loop_start_seconds",d.loopStartSec.load()},
        {"loop_end_seconds",d.loopEndSec.load()},{"fx_on",d.fxOn.load()},{"fx_wet",d.fxWet.load()}};
}
QJsonObject engineJson(AudioEngine& engine) {
    return {{"decks",QJsonArray{deckJson(engine.deck(0),0),deckJson(engine.deck(1),1)}},
        {"crossfader",engine.crossfader.load()},{"crossfader_enabled",engine.crossfaderEnabled.load()}};
}
QJsonObject transitionJson(const GvtFile& f) {
    return {{"id",f.id},{"path",f.filePath},{"name",f.name},{"from",f.from.title},{"to",f.to.title},
        {"master_bpm",f.masterBpm},{"anchor_from_beat",f.anchorFromBeat},{"anchor_to_beat",f.anchorToBeat},
        {"end_beat",transitionGraphEffectiveEndBeat(f)}};
}
struct Control { const char* name; ControlId id; double min,max; };
const Control controls[]{
    {"play",ControlId::Play,0,1},{"stop",ControlId::Stop,0,1},
    {"beat_sync",ControlId::BeatSync,0,1},
    {"fader",ControlId::Fader,0,1},{"trim",ControlId::Trim,0,1},
    {"tempo",ControlId::Tempo,.5,1.5},{"eq_low",ControlId::EqLow,0,1},
    {"eq_mid",ControlId::EqMid,0,1},{"eq_high",ControlId::EqHigh,0,1},
    {"filter",ControlId::Filter,0,1},{"stem_vocals",ControlId::StemVocals,0,1},
    {"stem_melody",ControlId::StemMelody,0,1},{"stem_bass",ControlId::StemBass,0,1},
    {"stem_drums",ControlId::StemDrums,0,1},{"loop_exit",ControlId::LoopExit,0,1},
    {"beat_jump",ControlId::BeatJump,-64,64},{"fx_on",ControlId::FxOn,0,1},
    {"fx_wet",ControlId::FxWet,0,1}};
QJsonObject methods() {
    return {{"ping","App identity and protocol version"},{"state","Both workspaces, live trigger state, routing, MIDI and recording"},
        {"queue.get","Current planner document, entries, resolved timing, fade boundaries and readiness"},
        {"queue.save","{path: absolute .json, overwrite?: false}"},
        {"queue.load","{path: absolute .json}; applies the existing live-prefix protections"},
        {"queue.set","{transition_paths: [absolute paths], title?, key_lock?}; replace/reorder upcoming entries"},
        {"live.start","{row: zero-based, mode?: song|incoming|transition}; queue must be stopped"},
        {"live.pause","{paused: boolean}"},{"live.stop","Stop live playback; retain preparation isolation"},
        {"live.take_control","Hand the live decks to the DJ; retain a compatible transition trigger"},
        {"live.leave","Release live routing after stopping; preparation decks must be stopped"},
        {"workspace.select","{workspace: live|preparation}"},
        {"deck.control","{workspace: live|preparation, deck: 0|1, control, value}; same behavior as a UI control"},
        {"transitions.list","{query?, offset?: 0, limit?: 100}; maximum 200 per page"},
        {"transition.get","{id: transition UUID}; saved recipe, read-only"},
        {"library.list","{query?, offset?: 0, limit?: 100}; tracks, grids and analysis status"},
        {"events.get","{after?: 0, limit?: 100}; sequence cursor, bounded history and truncation flag"},
        {"diagnostics.save","{path: absolute .json}; new file containing state, queue and recent events"},
        {"app.quit","{stop_playback?: false, stop_recording?: false}; explicitly permit stopping active work"},
        {"help","Method descriptions and supported deck controls"}};
}
}
AppControl::AppControl(MainWindow* window):QObject(window),window_(window),server_([this](const QString& m,const QJsonObject& p){return call(m,p);}) {
    connect(window_->liveSet_,&LiveSetSession::diagnosticEvent,this,[this](const QString& event) {
        record("live."+event,window_->liveSet_->diagnosticState());
    });
    const auto listenBus=[this](ControlBus* bus,const QString& workspace) {
        connect(bus,&ControlBus::eventDispatched,this,[this,workspace](const ControlEvent& event,Origin origin) {
            if(origin!=Origin::Ui && origin!=Origin::Midi) return;
            record("control",{{"workspace",workspace},{"deck",event.deck},{"control",controlName(event.id)},
                {"value",event.value},{"origin",origin==Origin::Midi ? "midi" : "ui_or_ipc"}});
        });
    };
    listenBus(window_->bus_,"preparation"); listenBus(window_->liveSet_->liveBus(),"live");
    connect(window_->engine_,&AudioEngine::outputDeviceChanged,this,[this](const QString& name,bool headphones) {
        record("audio.output_changed",{{"name",name},{"headphones",headphones}});
    });
    record("ipc.ready");
}
void AppControl::record(const QString& event,QJsonObject data) {
    events_.push_back({{"sequence",++sequence_},{"time_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"event",event},{"data",data}});
    if(events_.size()>1000) events_.pop_front();
}
QJsonObject AppControl::events(const QJsonObject& p) const {
    const auto after=qint64(number(p,"after",0,9007199254740991.0,0));
    const int limit=integer(p,"limit",1,1000,100);
    QJsonArray result; qint64 next=after;
    for(const auto& e:events_) if(e["sequence"].toInteger()>after && result.size()<limit) { result.append(e); next=e["sequence"].toInteger(); }
    return {{"events",result},{"next_cursor",next},{"latest_sequence",sequence_},
        {"truncated",!events_.empty() && after<events_.front()["sequence"].toInteger()-1}};
}
QJsonObject AppControl::state() const {
    const auto* w=window_;
    return {{"pid",QCoreApplication::applicationPid()},{"workspace",w->deckWorkspaces_->currentIndex()==1 ? "live" : "preparation"},
        {"preparation",engineJson(*w->engine_)},{"live_decks",engineJson(*w->liveSet_->liveEngine())},
        {"live",w->liveSet_->diagnosticState()},
        {"routing",QJsonObject{{"master_output",w->engine_->outputDeviceName()},{"preparation_output",w->engine_->preparationOutputName()},
            {"preparation_preference",w->engine_->preparationOutputPreference()},{"preparation_shared_with_master",w->engine_->preparationSharesMaster()},{"headphones",w->engine_->headphoneOutputAvailable()},
            {"live_program",w->engine_->liveProgramActive()},{"editor_preview",w->engine_->exclusivePreviewActive()}}},
        {"midi",QJsonObject{{"connected",w->midi_->controllerConnected()},{"name",w->midi_->controllerName()},
            {"input_frozen",w->midi_->hardwareInputFrozen()},{"pending_pickups",int(w->midi_->pendingTakeovers().size())}}},
        {"recording",QJsonObject{{"active",w->rec_ && w->rec_->isRecording()},
            {"path",w->rec_ ? w->rec_->currentPath() : QString()},{"seconds",w->rec_ ? w->rec_->recordedSec() : 0}}},
        {"editor_open",w->transitionEditor_ && w->transitionEditor_->isVisible()},
        {"transition_recording",w->transitionRecorder_->isRecording()},
        {"preparation_transition_active",w->transitionPlayer_->isActive()}};
}
QJsonObject AppControl::queue() const {
    auto request=window_->ensureSetPlanner()->snapshot(); const auto plan=planTransitionSet(request);
    QJsonArray entries,errors,warnings;
    for(const auto& e:plan.errors) errors.append(e); for(const auto& e:plan.warnings) warnings.append(e);
    for(size_t i=0;i<request.transitions.size();++i) {
        const auto& f=request.transitions[i]; auto row=transitionJson(f); row["row"]=int(i);
        row["planned_fade"]=i<plan.restartBefore.size() && plan.restartBefore[i];
        row["live_fade"]=window_->liveSet_->protectedRouting() && window_->liveSet_->fadesBefore(int(i));
        if(i<plan.outgoingTracks.size() && i<plan.incomingTracks.size()) {
            const auto from=plan.tracks[plan.outgoingTracks[i]], to=plan.tracks[plan.incomingTracks[i]];
            row["outgoing_asset"]=trackJson(from); row["incoming_asset"]=trackJson(to);
            if(from) row["entry_seconds"]=transitionSecAtBeat(f,*from,f.anchorFromBeat);
            if(from && to && plan.valid()) {
                const auto trace=buildTransitionTransportTrace(f,from,to,transitionGraphEffectiveEndBeat(f));
                if(const auto exit=trace.positionAt(Role::ToDeck,transitionGraphEffectiveEndBeat(f)))
                    row["incoming_exit_seconds"]=to->secAtCanonicalBeat(exit->sourceBeat);
            }
        }
        entries.append(row);
    }
    return {{"document",setRequestJson(request)},{"entries",entries},{"ready",plan.valid()},
        {"estimated_seconds",plan.estimatedSeconds},{"errors",errors},{"warnings",warnings},
        {"export_running",window_->ensureSetPlanner()->exportRunning()}};
}
QJsonValue AppControl::call(const QString& method,const QJsonObject& p) {
    auto* w=window_; auto* live=w->liveSet_; QString error;
    if(!methods().contains(method)) throw Error{-32601,"Unknown method; call help"};
    if(method=="ping") return QJsonObject{{"app","Gravitino"},{"protocol_version",1},{"pid",QCoreApplication::applicationPid()}};
    if(method=="help") { QJsonArray list; for(const auto& c:controls) list.append(QJsonObject{{"name",c.name},{"minimum",c.min},{"maximum",c.max}}); return QJsonObject{{"methods",methods()},{"deck_controls",list},{"socket",server_.path()}}; }
    if(method=="state") return state();
    if(method=="queue.get") return queue();
    if(method=="events.get") return events(p);
    if(method=="queue.save") {
        const auto path=jsonPath(p);
        if(!w->ensureSetPlanner()->saveSetTo(path,&error,boolean(p,"overwrite"))) throw Error{-32000,error};
        record(method,{{"path",path}}); return QJsonObject{{"path",path},{"saved",true}};
    }
    if(method=="queue.load" || method=="queue.set") {
        auto request=w->ensureSetPlanner()->snapshot();
        if(method=="queue.load") {
            if(!readSetRequest(jsonPath(p),request,&error)) throw Error{-32000,error};
        } else {
            if(!p["transition_paths"].isArray() || p["transition_paths"].toArray().size()>200) throw Error{-32602,"transition_paths must contain at most 200 paths"};
            request.transitions.clear(); request.assetPaths.clear();
            for(const auto& value:p["transition_paths"].toArray()) {
                const auto path=value.toString(); GvtFile file;
                if(!QFileInfo(path).isAbsolute() || QFileInfo(path).size()>2*1024*1024 || !loadTransitionFile(path,file,&error))
                    throw Error{-32602,"Invalid transition path: "+path+" "+error};
                request.transitions.push_back(file);
            }
            if(p.contains("title")) request.title=string(p,"title");
            request.keyLock=boolean(p,"key_lock",request.keyLock);
        }
        if(!w->ensureSetPlanner()->applyRequest(request,&error)) throw Error{-32000,error};
        record(method,{{"entries",int(request.transitions.size())},{"transition_paths",setRequestJson(request)["transition_paths"]}}); return queue();
    }
    if(method=="transitions.list" || method=="library.list") {
        const QString query=p.value("query").toString(); const int offset=integer(p,"offset",0,1000000,0),limit=integer(p,"limit",1,200,100);
        QJsonArray rows; int total=0;
        if(method=="transitions.list") {
            for(const auto& f:w->store_->all()) if((f.name+' '+f.from.title+' '+f.to.title).contains(query,Qt::CaseInsensitive)) {
                if(total>=offset && rows.size()<limit) rows.append(transitionJson(f)); ++total;
            }
        } else for(int i=0;i<w->library_->trackCount();++i) {
            const auto t=w->library_->profileAt(i);
            if(!(w->library_->pathAt(i)+' '+(t ? t->title+' '+t->artist : QString())).contains(query,Qt::CaseInsensitive)) continue;
            if(total>=offset && rows.size()<limit) { auto row=trackJson(t); row["row"]=i; row["path"]=w->library_->pathAt(i); row["ready"]=bool(w->library_->trackAt(i)); row["analysis_error"]=w->library_->data(w->library_->index(i,0),TrackLibrary::AnalysisErrorRole).toString(); rows.append(row); } ++total;
        }
        return QJsonObject{{"items",rows},{"total",total},{"offset",offset}};
    }
    if(method=="transition.get") {
        const auto id=string(p,"id");
        for(const auto& f:w->store_->all()) if(f.id==id) { auto result=transitionJson(f); result["yaml"]=transitionSerialize(f); return result; }
        throw Error{-32000,"Transition ID not found"};
    }
    if(method=="diagnostics.save") {
        const auto path=jsonPath(p); const QJsonObject report{{"format","gravitino.diagnostics"},{"version",1},
            {"time_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"state",state()},{"queue",queue()},{"history",events({{"limit",1000}})}};
        QFile file(path); const auto bytes=QJsonDocument(report).toJson();
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) throw Error{-32000,file.errorString()};
        if(file.write(bytes)!=bytes.size() || !file.flush()) { error=file.errorString(); file.remove(); throw Error{-32000,error}; }
        return QJsonObject{{"path",path},{"saved",true}};
    }
    if(method=="app.quit") {
        if(w->ensureSetPlanner()->exportRunning()) throw Error{-32000,"Wait for the active export to finish"};
        if(w->transitionRecorder_->isRecording()) throw Error{-32000,"Finish or cancel transition recording before IPC quit"};
        if(w->transitionEditor_ && w->transitionEditor_->isVisible()) throw Error{-32000,"Close the transition editor before IPC quit to preserve unsaved edits"};
        if(w->graphPlanner_ && w->graphPlanner_->isDirty()) throw Error{-32000,"Save the Set Planner graph before IPC quit to preserve unsaved edits"};
        if(w->rec_ && w->rec_->isRecording() && !boolean(p,"stop_recording")) throw Error{-32000,"Recording is active; specify stop_recording"};
        if((live->running() || w->engine_->deck(0).playing || w->engine_->deck(1).playing) && !boolean(p,"stop_playback")) throw Error{-32000,"Playback is active; specify stop_playback"};
        record(method);
        QTimer::singleShot(100,this,[w] { w->liveSet_->stop(); if(w->rec_) w->rec_->stop(); QCoreApplication::quit(); });
        return QJsonObject{{"quitting",true}};
    }
    if(method=="workspace.select") {
        const auto workspace=string(p,"workspace");
        if(workspace!="live" && workspace!="preparation") throw Error{-32602,"workspace must be live or preparation"};
        w->selectWorkspace(workspace=="live"); record(method,p); return state();
    }
    if(method=="deck.control") {
        const auto workspace=string(p,"workspace"),name=string(p,"control");
        if(workspace!="live" && workspace!="preparation") throw Error{-32602,"workspace must be live or preparation"};
        if(!p.contains("deck") || !p.contains("value")) throw Error{-32602,"deck and value are required"};
        const int deck=integer(p,"deck",0,1,0);
        if(workspace=="preparation" && w->engine_->exclusivePreviewActive()) throw Error{-32000,"Stop editor preview before controlling preparation decks"};
        for(const auto& c:controls) if(name==c.name) {
            const double value=number(p,"value",c.min,c.max,0);
            record("ipc.deck.control",p);
            (workspace=="live" ? live->liveBus() : w->bus_)->dispatch({deck,c.id,value},Origin::Ui);
            return state();
        }
        throw Error{-32602,"Unsupported control; call help for allowed controls"};
    }
    if(method=="live.start") {
        const auto mode=p.value("mode").toString("song");
        if(mode!="song" && mode!="incoming" && mode!="transition") throw Error{-32602,"mode must be song, incoming or transition"};
        if(w->ensureSetPlanner()->exportRunning()) throw Error{-32000,"Wait for the active export to finish"};
        if(!live->startAt(w->ensureSetPlanner()->snapshot(),integer(p,"row",0,200,0),mode=="transition",&error,mode=="incoming")) throw Error{-32000,error};
    } else if(method=="live.pause") {
        if(!p.contains("paused")) throw Error{-32602,"paused is required"}; live->pause(boolean(p,"paused"));
    } else if(method=="live.stop") live->stop();
    else if(method=="live.take_control") live->takeControl();
    else if(method=="live.leave") { if(!live->leave(&error)) throw Error{-32000,error}; }
    record(method,p); return live->diagnosticState();
}
}
