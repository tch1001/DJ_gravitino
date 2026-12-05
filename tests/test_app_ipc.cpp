#include "SetRenderFixtures.h"
#include "IpcTestClient.h"
#include "ui/MainWindow.h"
#include "ui/SetRenderWindow.h"
#include "ui/SetPlannerWindow.h"
#include "ui/TransitionEditor.h"
#include "transitions/LiveSetSession.h"
#include "audio/MasterRecorder.h"
#include <QApplication>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QSettings>
#include <QPushButton>
#include <QMenu>
#include <cstdio>
int main(int argc,char** argv) {
    qputenv("QT_QPA_PLATFORM","offscreen"); QApplication app(argc,argv);
    QTemporaryDir dir("/tmp/gvt-app-ipc-XXXXXX"); int failures=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); ++failures; } } while(0)
    qputenv("GRAVITINO_CACHE_DIR",dir.filePath("cache").toUtf8());
    qputenv("GRAVITINO_CATALOG_PATH",dir.filePath("catalog.json").toUtf8());
    qputenv("GRAVITINO_TRANSITIONS_DIR",dir.filePath("transitions").toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    app.setOrganizationName("IpcTest"); app.setApplicationName("IpcTest");
    auto request=setFixtureRequest(dir.path()); QString error; gvt::TransitionStore store;
    for(auto& f:request.transitions) {const auto path=store.save(f,&error); CHECK(!path.isEmpty()); CHECK(gvt::loadTransitionFile(path,f,&error));}
    gvt::ControlBus bus; gvt::AudioEngine engine(&bus); gvt::TrackLibrary library;
    gvt::TransitionRecorder recorder(&bus,&engine); gvt::TransitionPlayer player(&bus,&engine); gvt::MidiEngine midi(&bus,&engine); gvt::MasterRecorder master;
    gvt::MainWindow window(&bus,&engine,&library,&store,&recorder,&player,&midi,&master);
    const auto socket=dir.filePath("control.sock"); CHECK(window.startLocalControl(socket,&error));
    const auto call=[&](const QString& method,const QJsonObject& params=QJsonObject{}) { return ipcCall(socket,method,params); };
    auto* prepMenu=window.findChild<QMenu*>("preparationOutputMenu"); CHECK(prepMenu);
    if(prepMenu) {
        prepMenu->aboutToShow();
        QAction* shared=nullptr; QAction* automatic=nullptr;
        for(auto* action:prepMenu->actions()) {
            if(action->isCheckable() && action->data().toString()=="__master__") shared=action;
            if(action->isCheckable() && action->data().toString().isEmpty()) automatic=action;
        }
        CHECK(shared && shared->isEnabled() && automatic);
        CHECK(prepMenu->findChild<QAction*>("sharedPreparationWarning"));
        if(shared && automatic) {
            shared->trigger(); CHECK(engine.preparationSharesMaster());
            CHECK(call("state")["result"].toObject()["routing"].toObject()["preparation_shared_with_master"].toBool());
            CHECK(QSettings().value("audio/preparationOutput").toString()=="__master__");
            automatic->trigger(); CHECK(!engine.preparationSharesMaster());
        }
    }
    CHECK(call("ping")["result"].toObject()["protocol_version"]==1);
    CHECK(call("help")["result"].toObject()["methods"].toObject().contains("queue.save"));
    CHECK(call("missing")["error"].toObject()["code"]==-32601);
    CHECK(call("queue.get")["result"].toObject()["entries"].toArray().isEmpty());
    auto* planner=window.findChild<gvt::SetRenderWindow*>(); CHECK(planner); CHECK(!planner->isVisible()); planner->setRequest(request);
    auto* live=window.findChild<gvt::LiveSetSession*>(); CHECK(live);
    auto* graphButton=window.findChild<QPushButton*>("setPlannerButton");CHECK(graphButton);
    if(graphButton){
        graphButton->click();app.processEvents();
        auto* graph=window.findChild<gvt::SetPlannerWindow*>();CHECK(graph);
        if(graph){
            CHECK(graph->addTransition(request.transitions[0],&error));
            CHECK(call("app.quit")["error"].toObject()["message"].toString().contains("Set Planner"));
            CHECK(graph->saveTo(dir.filePath("show.setplan.json"),&error));
            graph->close();
        }
    }
    auto* queueButton=window.findChild<QPushButton*>("setRenderButton"); CHECK(queueButton);
    if(queueButton) {
        queueButton->click(); app.processEvents(); CHECK(planner->isVisible());
        planner->showMinimized(); app.processEvents(); CHECK(planner->isMinimized());
        queueButton->click(); app.processEvents();
        CHECK(planner->isVisible() && !planner->isMinimized());
        CHECK(call("queue.get")["result"].toObject()["entries"].toArray().size()==2);
        planner->close(); app.processEvents(); CHECK(!planner->isVisible());
        queueButton->click(); app.processEvents(); CHECK(planner->isVisible());
        planner->close();
    }
    auto queue=call("queue.get")["result"].toObject(); CHECK(queue["ready"]==true); CHECK(queue["entries"].toArray().size()==2);
    CHECK(queue["entries"].toArray()[0].toObject().contains("incoming_exit_seconds"));
    const auto saved=dir.filePath("saved.set.json"); CHECK(call("queue.save",{{"path",saved}}).contains("result"));
    CHECK(call("queue.save",{{"path",saved}}).contains("error"));
    CHECK(call("queue.save",{{"path","relative.json"}}).contains("error"));
    CHECK(call("queue.set",{{"transition_paths",QJsonArray{}}}).contains("result"));
    CHECK(call("queue.load",{{"path",saved}})["result"].toObject()["entries"].toArray().size()==2);
    CHECK(call("transitions.list",{{"query","Fixture B"},{"limit",1}})["result"].toObject()["items"].toArray().size()==1);
    CHECK(call("transition.get",{{"id",request.transitions[0].id}})["result"].toObject()["yaml"].toString()==gvt::transitionSerialize(request.transitions[0]));
    CHECK(call("deck.control",{{"workspace","live"},{"deck",2},{"control","fader"},{"value",.4}}).contains("error"));
    CHECK(call("deck.control",{{"workspace","live"},{"deck",0},{"control","hotcue1"},{"value",1}}).contains("error"));
    CHECK(call("deck.control",{{"workspace","live"},{"deck",0},{"control","fader"},{"value",2}}).contains("error"));
    CHECK(call("deck.control",{{"workspace","live"},{"deck",0},{"control","fader"},{"value",.4}}).contains("result"));
    CHECK(std::abs(live->liveEngine()->deck(0).fader.load()-.4)<.001); CHECK(engine.deck(0).fader.load()==1);
    for(int i=0;i<2;++i) live->liveEngine()->deck(i).loadTrack(request.assets[size_t(i)]);
    live->liveEngine()->deck(1).tempoRatio.store(1.06789);
    CHECK(call("deck.control",{{"workspace","live"},{"deck",0},{"control","beat_sync"},{"value",1}}).contains("result"));
    CHECK(std::abs(live->liveEngine()->deck(0).effectiveBpm()-live->liveEngine()->deck(1).effectiveBpm())<1e-10);
    CHECK(!engine.deck(0).track()); // another workspace is never the sync leader
    CHECK(call("workspace.select",{{"workspace","live"}})["result"].toObject()["workspace"]=="live");
    CHECK(call("live.start",{{"row",0},{"mode","transition"}}).contains("result"));
    CHECK(call("live.start").contains("error"));
    CHECK(call("live.pause",{{"paused",true}})["result"].toObject()["paused"]==true);
    QElapsedTimer limit; limit.start(); while(live->diagnosticState()["phase"]=="loading" && limit.elapsed()<5000) { app.processEvents(); QThread::msleep(1); }
    CHECK(call("state")["result"].toObject()["live_decks"].toObject()["decks"].toArray()[0].toObject()["track"].toObject()["title"]=="Fixture A");
    CHECK(call("live.pause",{{"paused",false}}).contains("result"));
    float audio[2048]{}; limit.restart(); while(live->diagnosticState()["phase"]!="transition" && limit.elapsed()<3000) {app.processEvents(); engine.renderOffline(audio,1024); QThread::msleep(1);}
    QJsonArray reversed{request.transitions[1].filePath,request.transitions[0].filePath};
    CHECK(call("queue.set",{{"transition_paths",reversed}}).contains("error"));
    CHECK(call("queue.save",{{"path",dir.filePath("playing.set.json")}}).contains("result"));
    CHECK(call("app.quit").contains("error"));
    const auto report=dir.filePath("diagnostics.json"); CHECK(call("diagnostics.save",{{"path",report}}).contains("result"));
    QFile reportFile(report); CHECK(reportFile.open(QIODevice::ReadOnly)); const auto reportJson=QJsonDocument::fromJson(reportFile.readAll()).object();
    CHECK(reportJson["state"].toObject()["live"].toObject()["phase"]=="transition");
    CHECK(reportJson["history"].toObject()["events"].toArray().size()>3);
    const auto history=call("events.get",{{"limit",1000}})["result"].toObject();
    bool sawStart=false; for(const auto& e:history["events"].toArray()) if(e.toObject()["event"]=="live.transition_started") sawStart=true;
    CHECK(sawStart); CHECK(call("events.get",{{"after",history["next_cursor"]}})["result"].toObject()["events"].toArray().isEmpty());
    CHECK(call("live.stop").contains("result")); CHECK(call("live.leave").contains("result"));
    // A passed entry must explain the actual fallback in the event history,
    // including which song was playing when the decision was made.
    auto late=request; late.transitions[1].anchorFromBeat=1;
    const auto latePath=store.save(late.transitions[1],&error); CHECK(!latePath.isEmpty());
    CHECK(gvt::loadTransitionFile(latePath,late.transitions[1],&error)); planner->setRequest(late);
    const auto lateStart=call("live.start",{{"row",0},{"mode","transition"}});
    if(lateStart.contains("error")) std::fprintf(stderr,"Late start: %s\n",QJsonDocument(lateStart).toJson().constData());
    CHECK(lateStart.contains("result"));
    limit.restart();
    while(live->diagnosticState()["phase"]!="fade_tail" && limit.elapsed()<5000) {app.processEvents(); engine.renderOffline(audio,1024); QThread::msleep(1);}
    const auto fading=call("state")["result"].toObject()["live"].toObject();
    CHECK(fading["phase"]=="fade_tail"); CHECK(fading["fade_reason"]=="entry_already_passed");
    CHECK(fading["outgoing_title"]=="Fixture B"); CHECK(fading["transition_id"]==late.transitions[1].id);
    CHECK(call("queue.get")["result"].toObject()["entries"].toArray()[1].toObject()["live_fade"]==true);
    bool sawFade=false;
    for(const auto& e:call("events.get",{{"limit",1000}})["result"].toObject()["events"].toArray())
        if(e.toObject()["event"]=="live.fade_selected" && e.toObject()["data"].toObject()["fade_reason"]=="entry_already_passed") sawFade=true;
    CHECK(sawFade);
    CHECK(call("live.stop").contains("result")); CHECK(call("live.leave").contains("result"));
    recorder.start(0); CHECK(call("app.quit",{{"stop_playback",true},{"stop_recording",true}}).contains("error")); recorder.cancel();
    CHECK(call("state")["result"].toObject()["preparation"].toObject()["decks"].toArray()[0].toObject()["track"].toObject().isEmpty());
    std::printf("App IPC: %d failures\n",failures); return failures ? 1 : 0;
}
