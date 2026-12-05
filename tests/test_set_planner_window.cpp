// Exercise the actual graph GUI and live branch scheduler using disposable WAVs,
// never user music, saved grids, hardware outputs or the real transition store.
#include "SetRenderFixtures.h"
#include "ui/SetPlannerWindow.h"
#include "ui/Theme.h"
#include "audio/AudioDeviceTestAccess.h"
#include <QtWidgets>
#include <QThread>
#include <cstdio>
using namespace gvt;
namespace {
int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);++failures;}}while(0)
bool waitUntil(const std::function<bool()>& f,AudioEngine* render=nullptr){QElapsedTimer timer;timer.start();float audio[2048];while(!f()&&timer.elapsed()<7000){QCoreApplication::processEvents();if(render)render->renderOffline(audio,1024);QThread::msleep(1);}return f();}
QString nodeId(const SetPlan& p,const QString& title){for(const auto& n:p.nodes)if(n.title==title)return n.id;return {};}
QString edgeId(const SetPlan& p,const QString& id){for(const auto& e:p.edges)if(e.transitionId==id)return e.id;return {};}
SetPlan branch(const SetPlan& p,const GvtFile& f){auto result=p;const auto id=edgeId(p,f.id);for(const auto& e:p.edges)if(e.id==id)for(auto& n:result.nodes)if(n.id==e.from)n.defaultEdge=id;return result;}
void select(QGraphicsView* view,const QString& id){view->scene()->clearSelection();for(auto* item:view->scene()->items())if(item->data(0).toString()==id){item->setSelected(true);return;}CHECK(false);}
void dragNode(QGraphicsView* view,const QString& id){
    QGraphicsItem* node=nullptr;
    for(auto* item:view->scene()->items())if(item->data(0).toString()==id)node=item;
    CHECK(node);if(!node)return;
    view->ensureVisible(node);
    const auto from=view->mapFromScene(node->scenePos()+QPointF(90,35));
    const auto to=from+QPoint(27,25);
    const auto send=[&](QEvent::Type type,QPoint point,Qt::MouseButton button,Qt::MouseButtons buttons){
        QMouseEvent event(type,QPointF(point),QPointF(view->viewport()->mapToGlobal(point)),button,buttons,Qt::NoModifier);
        QApplication::sendEvent(view->viewport(),&event);
    };
    send(QEvent::MouseButtonPress,from,Qt::LeftButton,Qt::LeftButton);
    send(QEvent::MouseMove,to,Qt::NoButton,Qt::LeftButton);
    send(QEvent::MouseButtonRelease,to,Qt::LeftButton,Qt::NoButton);
}
// Bound the old recursive scroll/drag loop so a regression reports a failure
// instead of overflowing the test runner's stack like the desktop app did.
class DragMoveCounter final:public QObject {
public:
    int moves=0;
    bool eventFilter(QObject*,QEvent* event)override{
        if(event->type()!=QEvent::GraphicsSceneMouseMove)return false;
        return ++moves>8;
    }
};
void dragAtScrollBoundary(const std::vector<GvtFile>& files,const SetRenderRequest& ctx,const QString& root){
    SetPlannerWindow window(nullptr,nullptr,nullptr);window.setSources(files,ctx);window.resize(1100,760);window.show();
    QString error;CHECK(window.addTransition(files[0],&error));CHECK(window.addTransition(files[1],&error));
    auto plan=window.plan();
    plan.nodes[0].position={0,0};plan.nodes[1].position={1000,200};plan.nodes[2].position={3000,1200};
    CHECK(window.applyPlan(plan,&error));QCoreApplication::processEvents();
    auto* view=window.findChild<QGraphicsView*>("setPlanCanvas");CHECK(view);if(!view)return;
    QGraphicsItem* node=nullptr;
    for(auto* item:view->scene()->items())if(item->data(0).toString()==plan.nodes[2].id)node=item;
    CHECK(node);if(!node)return;
    DragMoveCounter counter;view->scene()->installEventFilter(&counter);
    const auto send=[&](QEvent::Type type,QPoint point,Qt::MouseButton button,Qt::MouseButtons buttons){
        QMouseEvent event(type,QPointF(point),QPointF(view->viewport()->mapToGlobal(point)),button,buttons,Qt::NoModifier);
        QApplication::sendEvent(view->viewport(),&event);
    };
    // Pull the bottom-right boundary inward, then expand it again. Both axes
    // have scrollbars, and each drag begins at their far end.
    for(const auto delta:{QPoint(-90,-60),QPoint(55,40),QPoint(-45,-30)}){
        view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
        view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
        CHECK(view->horizontalScrollBar()->maximum()>view->horizontalScrollBar()->minimum());
        CHECK(view->verticalScrollBar()->maximum()>view->verticalScrollBar()->minimum());
        const auto from=view->mapFromScene(node->scenePos()+QPointF(90,35));const auto to=from+delta;
        CHECK(view->viewport()->rect().contains(from));CHECK(view->viewport()->rect().contains(to));
        const auto bounds=view->sceneRect();const auto position=node->pos();counter.moves=0;
        send(QEvent::MouseButtonPress,from,Qt::LeftButton,Qt::LeftButton);
        send(QEvent::MouseMove,to,Qt::NoButton,Qt::LeftButton);
        CHECK(counter.moves==1);CHECK(view->sceneRect()==bounds);CHECK(node->pos()!=position);
        // Deferred work must also leave scroll geometry alone while grabbed.
        QCoreApplication::processEvents();CHECK(view->sceneRect()==bounds);
        const auto dropped=node->pos();
        send(QEvent::MouseButtonRelease,to,Qt::LeftButton,Qt::NoButton);
        CHECK(window.plan().nodes[2].position==dropped);
        CHECK(waitUntil([&]{return view->sceneRect()==view->scene()->itemsBoundingRect().adjusted(-100,-100,100,100);}));
        CHECK(node->pos()==dropped);CHECK(view->sceneRect()!=bounds);
    }
    view->scene()->removeEventFilter(&counter);
    const auto path=root+"/dragged.setplan.json";CHECK(window.saveTo(path,&error));SetPlan saved;
    CHECK(loadSetPlan(path,saved,&error));CHECK(setPlanJson(saved)==setPlanJson(window.plan()));window.close();
}
void playFromAnyNode(const std::vector<GvtFile>& files,const SetRenderRequest& ctx,const QString& root){
    ControlBus bus;AudioEngine output(&bus);detail::AudioDeviceTestAccess::setOfflineHeadphones(output,true);LiveSetSession live(&output);
    SetPlannerWindow window(nullptr,nullptr,&live);window.setSources(files,ctx);QString error;
    for(int i:{0,1,2})CHECK(window.addTransition(files[size_t(i)],&error));
    window.show();QCoreApplication::processEvents();
    const auto savedStart=window.plan().startNode;
    CHECK(window.saveTo(root+"/selected-node.setplan.json",&error));
    auto* view=window.findChild<QGraphicsView*>("setPlanCanvas");
    auto* play=window.findChild<QPushButton*>("setPlanPlaySelected");auto* fadeIn=window.findChild<QPushButton*>("setPlanFadeInSelected");
    auto* silent=window.findChild<QPushButton*>("setPlanPlaySilent");
    auto* fadeOut=window.findChild<QPushButton*>("setPlanFadeOut");auto* seconds=window.findChild<QDoubleSpinBox*>("setPlanFadeSeconds");
    CHECK(view&&play&&fadeIn&&silent&&fadeOut&&seconds);if(!view||!play||!fadeIn||!silent||!fadeOut||!seconds)return;
    select(view,edgeId(window.plan(),files[0].id));CHECK(!play->isEnabled());CHECK(!silent->isEnabled());
    select(view,nodeId(window.plan(),"Fixture B"));CHECK(play->isEnabled());play->click();
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="solo";}));CHECK(window.attached());
    CHECK(live.liveEngine()->deck(live.currentDeck()).track()->filePath==ctx.assets[1]->filePath);
    CHECK(window.liveRequest().transitions.size()==1);CHECK(window.liveRequest().transitions.front().id==files[1].id);
    CHECK(window.plan().startNode==savedStart);CHECK(!window.isDirty());
    auto changedStart=window.plan();changedStart.startNode=nodeId(window.plan(),"Fixture B");CHECK(!window.applyPlan(changedStart,&error));CHECK(window.plan().startNode==savedStart);error.clear();
    // Live branch edits are relative to the selected start, not the saved A.
    CHECK(window.applyPlan(branch(window.plan(),files[2]),&error));CHECK(window.attached());
    CHECK(window.liveRequest().transitions.size()==1);CHECK(window.liveRequest().transitions.front().id==files[2].id);
    seconds->setValue(.1);fadeOut->click();CHECK(live.diagnosticState()["fade_out_frames"].toInteger()>0);
    CHECK(waitUntil([&]{return !live.running();},&output));CHECK(live.protectedRouting());
    CHECK(waitUntil([&]{return !live.decodePending();}));
    // A leaf on an alternate branch is still a playable song, with no fake
    // transition or requirement to load the songs before it.
    select(view,nodeId(window.plan(),"Fixture C"));CHECK(fadeIn->isEnabled());fadeIn->click();
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="final";}));CHECK(window.attached());
    CHECK(window.liveRequest().transitions.empty());CHECK(window.liveRequest().assetPaths==QStringList{ctx.assets[2]->filePath});
    CHECK(live.liveEngine()->deck(live.currentDeck()).track()->filePath==ctx.assets[2]->filePath);
    CHECK(live.diagnosticState()["fade_in_frames"].toInteger()>0);CHECK(window.plan().startNode==savedStart);
    const auto position=live.liveEngine()->deck(live.currentDeck()).positionSec();
    CHECK(window.addTransition(files[4],&error));CHECK(window.attached());CHECK(live.acceptedTransitions()==1);
    CHECK(live.liveEngine()->deck(live.currentDeck()).positionSec()==position);
    CHECK(window.liveRequest().transitions.front().id==files[4].id);
    live.pause(true);fadeOut->click();CHECK(!live.running());
    CHECK(waitUntil([&]{return !live.decodePending();}));
    CHECK(window.saveTo(root+"/selected-node.setplan.json",&error));
    int liveViews=0;QObject::connect(&window,&SetPlannerWindow::liveViewRequested,&window,[&]{++liveViews;});
    select(view,nodeId(window.plan(),"Fixture B"));CHECK(silent->isEnabled());silent->click();
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="solo";}));
    CHECK(liveViews==1);CHECK(window.attached());CHECK(!silent->isEnabled());
    CHECK(live.diagnosticState()["silent_start"].toBool());
    CHECK(live.liveEngine()->deck(live.currentDeck()).fader.load()==0);
    CHECK(live.liveEngine()->deck(live.currentDeck()).playing.load());
    CHECK(window.plan().startNode==savedStart);CHECK(!window.isDirty());
    live.stop();CHECK(!live.diagnosticState()["silent_start"].toBool());
    CHECK(window.saveTo(root+"/selected-node.setplan.json",&error));window.close();
}
}
int main(int argc,char** argv){
    qputenv("QT_QPA_PLATFORM","offscreen");QApplication app(argc,argv);app.setStyleSheet(appStyleSheet());QTemporaryDir dir;
    app.setOrganizationName("GravitinoGraphPlannerTests");QSettings::setDefaultFormat(QSettings::IniFormat);QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,dir.path());
    qputenv("GRAVITINO_CATALOG_PATH",dir.filePath("catalog.json").toUtf8());qputenv("GRAVITINO_CACHE_DIR",dir.filePath("cache").toUtf8());qputenv("GRAVITINO_TRANSITIONS_DIR",dir.filePath("transitions").toUtf8());
    auto ctx=setFixtureRequest(dir.path());auto d=setFixtureTrack(dir.path(),"Fixture D",997);ctx.assets.push_back(setAssetProfile(*d));
    auto ab=ctx.transitions[0],bc=ctx.transitions[1],bd=setFixtureTransition(ctx.assets[1],ctx.assets[3]),ac=setFixtureTransition(ctx.assets[0],ctx.assets[2]);
    auto cd=setFixtureTransition(ctx.assets[2],ctx.assets[3]),late=bd;late.id=QUuid::createUuid().toString(QUuid::WithoutBraces);late.name="B to D earlier entry";late.anchorFromBeat=6;
    std::vector<GvtFile> files{ab,bc,bd,ac,cd,late};QString error;
    for(auto& f:files){const auto path=dir.filePath(f.id+".transition");CHECK(saveTransitionFile(f,path,&error));CHECK(loadTransitionFile(path,f,&error));}
    ab=files[0];bc=files[1];bd=files[2];ac=files[3];cd=files[4];late=files[5];
    dragAtScrollBoundary(files,ctx,dir.path());
    playFromAnyNode(files,ctx,dir.path());
    ControlBus bus;AudioEngine output(&bus);detail::AudioDeviceTestAccess::setOfflineHeadphones(output,true);LiveSetSession live(&output);
    SetPlannerWindow window(nullptr,nullptr,&live);window.setSources(files,ctx);window.resize(1100,760);window.show();app.processEvents();
    CHECK(window.addTransition(ab,&error));CHECK(window.addTransition(bc,&error));CHECK(window.addTransition(bd,&error));CHECK(window.addTransition(ac,&error));CHECK(window.addTransition(late,&error));
    auto* view=window.findChild<QGraphicsView*>("setPlanCanvas");auto* label=window.findChild<QLineEdit*>("setPlanEdgeLabel");auto* arm=window.findChild<QPushButton*>("setPlanDefault");CHECK(view&&label&&arm);if(!view||!label||!arm)return 1;
    select(view,edgeId(window.plan(),bd.id));CHECK(label->isEnabled());label->setText("Crowd request");QMetaObject::invokeMethod(label,"editingFinished",Qt::DirectConnection);arm->click();
    CHECK(defaultSetPlanRoute(window.plan()).edges.back()==edgeId(window.plan(),bd.id));CHECK(window.plan().edges[2].label=="Crowd request");
    CHECK(window.applyPlan(branch(window.plan(),bc),&error));
    CHECK(window.saveTo(dir.filePath("show.setplan.json"),&error));SetPlan loaded;CHECK(loadSetPlan(dir.filePath("show.setplan.json"),loaded,&error));CHECK(setPlanJson(loaded)==setPlanJson(window.plan()));
    const auto before=setPlanJson(window.plan());auto cycle=setFixtureTransition(ctx.assets[2],ctx.assets[0]);cycle.filePath=dir.filePath("cycle.transition");CHECK(!window.addTransition(cycle,&error));CHECK(error.contains("Cycle"));CHECK(setPlanJson(window.plan())==before);
    error.clear();CHECK(window.startPlayback(&error));if(!error.isEmpty())std::fprintf(stderr,"start context: %s\n",qPrintable(error));CHECK(window.attached());
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="solo";}));
    // Branch edit while the first song plays must not move the outgoing deck.
    const auto position=live.liveEngine()->deck(0).positionSec();CHECK(window.applyPlan(branch(window.plan(),bd),&error));CHECK(live.liveEngine()->deck(0).positionSec()==position);CHECK(window.attached());
    CHECK(window.applyPlan(branch(window.plan(),bc),&error));
    // Presentation-only changes do not revise/reload the accepted live queue.
    const auto revision=live.scheduleRevision();auto p=window.plan();p.edges[0].label="Opening";p.nodes[0].position+=QPointF(15,12);CHECK(window.applyPlan(p,&error));CHECK(live.scheduleRevision()==revision);
    // Real mouse dragging must not clear a scene item while it handles events,
    // and must persist the drop without touching the accepted live schedule.
    const auto oldPosition=window.plan().nodes[0].position;
    const auto itemCount=view->scene()->items().size();
    dragNode(view,window.plan().nodes[0].id);
    CHECK(window.plan().nodes[0].position!=oldPosition);
    CHECK(view->scene()->items().size()==itemCount);
    CHECK(live.scheduleRevision()==revision);
    // Preparation controls cannot take over the graph's live engine.
    bus.dispatch({0,ControlId::EqLow,0},Origin::Ui);CHECK(window.attached());CHECK(live.automatic());
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="transition";},&output));CHECK(live.lockedTransitions()==1);
    const auto locked=setPlanJson(window.plan());CHECK(!window.applyPlan(branch(window.plan(),ac),&error));CHECK(setPlanJson(window.plan())==locked);CHECK(live.running());
    CHECK(waitUntil([&]{return live.currentRow()==1&&live.diagnosticState()["phase"]=="solo"&&live.liveEngine()->deck(live.currentDeck()).positionSec()>3.5;},&output));
    CHECK(!window.applyPlan(branch(window.plan(),late),&error));CHECK(error.contains("Too late"));CHECK(setPlanJson(window.plan())==locked);
    // The session repeats the no-restart check after its own planning, so an
    // entry crossed during validation cannot commit a fade/restart silently.
    SetRenderRequest tooLate;
    CHECK(setPlanRequest(branch(window.plan(),late),files,ctx,tooLate,&error));
    const auto beforeRejectedUpdate=live.scheduleRevision();
    CHECK(!live.updateUpcoming(tooLate,&error,true));
    CHECK(error.contains("Too late"));CHECK(live.scheduleRevision()==beforeRejectedUpdate);
    // A newly created transition can extend the final song without restarting.
    CHECK(waitUntil([&]{return live.diagnosticState()["phase"]=="final";},&output));const auto tail=live.liveEngine()->deck(live.currentDeck()).positionSec();
    CHECK(window.addTransition(cd,&error));if(!window.attached())std::fprintf(stderr,"append: %s\n",qPrintable(error));CHECK(window.attached());CHECK(live.acceptedTransitions()==3);CHECK(live.liveEngine()->deck(live.currentDeck()).positionSec()==tail);
    live.pause(true);CHECK(live.paused());
    const auto shot=qEnvironmentVariable("GRAVITINO_SET_PLAN_QA_IMAGE");if(!shot.isEmpty()){window.findChild<QPushButton*>("setPlanArrange")->click();window.findChild<QPushButton*>("setPlanFit")->click();app.processEvents();CHECK(window.grab().save(shot));}
    // Edits through the old queue revoke ownership rather than silently fighting.
    const auto accepted=window.liveRequest();CHECK(live.updateUpcoming(accepted,&error));CHECK(!window.attached());
    const auto detachedRevision=live.scheduleRevision();p=window.plan();p.title="Offline edits";CHECK(window.applyPlan(p,&error));CHECK(live.scheduleRevision()==detachedRevision);
    live.stop();CHECK(live.protectedRouting());CHECK(live.leave(&error));
    // A later source change cannot be silently played using an old graph snapshot.
    files[0].name="Changed on disk";CHECK(saveTransitionFile(files[0],files[0].filePath,&error));CHECK(!window.startPlayback(&error));CHECK(error.contains("source transition changed"));
    CHECK(window.saveTo(dir.filePath("show.setplan.json"),&error));window.close();
    CHECK(ctx.assets[0]->hotCues[0]==.25);
    return failures?1:0;
}
