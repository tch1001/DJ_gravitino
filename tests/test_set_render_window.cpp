// Exercise queue editing and threaded export in the actual compact GUI.
#include "SetRenderFixtures.h"
#include "ui/SetRenderWindow.h"
#include "ui/Theme.h"
#include "library/TrackLibrary.h"
#include "transitions/LiveSetSession.h"
#include "audio/AudioDeviceTestAccess.h"
#include <QElapsedTimer>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QJsonDocument>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QMenu>
#include <QThread>
#include <QApplication>
#include <QEventLoop>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

int main(int argc,char** argv)
{
    qputenv("QT_QPA_PLATFORM","offscreen"); QApplication app(argc,argv); app.setStyleSheet(gvt::appStyleSheet());
    QTemporaryDir dir; int failures=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); ++failures; } } while(0)
    auto request=setFixtureRequest(dir.path()); CHECK(request.assets.size()==3);
    const auto previousTransitions=qgetenv("GRAVITINO_TRANSITIONS_DIR");
    qputenv("GRAVITINO_TRANSITIONS_DIR",dir.filePath("transitions").toUtf8());
    gvt::TransitionStore store; QString error;
    for(auto f:request.transitions) {
        // Older A→B recipes only carry gvfp1; a newer B→C also has a
        // preferred structural fingerprint. Both still identify the same B.
        if(f.from.fingerprint==request.transitions[0].to.fingerprint)
            f.from.fingerprints.insert(f.from.fingerprints.begin(),
                {"gravitino-structure-2","gvsf2:newer-fixture-b",{}});
        CHECK(!store.save(f,&error).isEmpty());
    }
    gvt::SetRenderWindow window(nullptr,&store); window.setRequest(request); window.resize(1100,700); window.show(); app.processEvents();
    auto* queue=window.findChild<QTableWidget*>("setQueue"); auto* exportButton=window.findChild<QPushButton*>("setExport");
    auto* remove=window.findChild<QPushButton*>("setRemove");
    CHECK(queue && exportButton && remove); if(!queue || !exportButton || !remove) return 1;
    CHECK(!window.findChild<QPushButton*>("setMoveUp")); CHECK(!window.findChild<QPushButton*>("setAddChecked"));
    const auto drop=[&](bool available,int row,int insertion) {
        QMimeData mime;
        mime.setData("application/x-gravitino-play-order",QJsonDocument(QJsonObject{
            {"owner",queue->property("queueDragOwner").toString()},{"available",available},{"row",row}}).toJson());
        const QPoint position(20,insertion>=queue->rowCount() ? queue->viewport()->height()-5 : queue->visualItemRect(queue->item(insertion,0)).top()+2);
        QDragEnterEvent enter(position,available ? Qt::CopyAction : Qt::MoveAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(queue->viewport(),&enter); CHECK(enter.isAccepted());
        QDropEvent event(position,available ? Qt::CopyAction : Qt::MoveAction,&mime,Qt::LeftButton,Qt::NoModifier);
        QApplication::sendEvent(queue->viewport(),&event); CHECK(event.isAccepted());
        app.processEvents();
    };
    CHECK(queue->rowCount()==2); CHECK(exportButton->isEnabled()); CHECK(window.size()==QSize(1100,700));
    const auto first=queue->item(0,0)->text();
    drop(false,1,0); CHECK(queue->currentRow()==0); CHECK(queue->item(1,0)->text()==first);
    CHECK(exportButton->isEnabled()); // broken chains now use sequential fades
    drop(false,0,2); CHECK(queue->item(0,0)->text()==first); CHECK(exportButton->isEnabled());
    // Exercise actual internal mouse dragging, not only MIME drops.
    const QPoint from=queue->visualItemRect(queue->item(1,0)).center();
    const QPoint to(20,queue->visualItemRect(queue->item(0,0)).top()+2);
    QMouseEvent press(QEvent::MouseButtonPress,from,queue->viewport()->mapToGlobal(from),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove,to,queue->viewport()->mapToGlobal(to),Qt::NoButton,Qt::LeftButton,Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,to,queue->viewport()->mapToGlobal(to),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(queue->viewport(),&press); QApplication::sendEvent(queue->viewport(),&move); QApplication::sendEvent(queue->viewport(),&release);
    CHECK(queue->item(1,0)->text()==first);
    drop(false,0,2);
    queue->selectRow(1); remove->click(); CHECK(queue->rowCount()==1); CHECK(exportButton->isEnabled());
    window.setRequest(request);
    QEventLoop loop; bool completed=false;
    QObject::connect(&window,&gvt::SetRenderWindow::exportFinished,&loop,[&](const QString&,bool ok){completed=ok;loop.quit();});
    QTimer timeout; timeout.setSingleShot(true); QObject::connect(&timeout,&QTimer::timeout,&loop,&QEventLoop::quit); timeout.start(15000);
    window.exportTo(dir.filePath("gui-set.wav")); CHECK(!exportButton->isEnabled()); loop.exec(); CHECK(completed);
    CHECK(exportButton->isEnabled()); CHECK(!gvt::readRecordingManifest(dir.filePath("gui-set.wav")).isEmpty());
    auto empty=request; empty.transitions.clear(); window.setRequest(empty);
    auto* available=window.findChild<QTableWidget*>("setAvailableTransitions");
    CHECK(available);
    if(available) {
        CHECK(available->rowCount()==2);
        auto* search=window.findChild<QLineEdit*>("setTransitionSearch"); CHECK(search);
        search->setText("Fixture A"); CHECK(available->isRowHidden(1));
        available->cellDoubleClicked(0,0); CHECK(queue->rowCount()==1);
        CHECK(search->text().isEmpty()); CHECK(!available->isRowHidden(0));
        queue->selectRow(0); app.processEvents();
        CHECK(window.findChild<QLabel*>("setSuggestions")->text().contains(request.transitions[0].to.title));
        CHECK(available->item(0,0)->data(Qt::UserRole).toBool());
        drop(true,1,1); CHECK(queue->rowCount()==2); CHECK(exportButton->isEnabled());
    }
    // Forward Y→* comes first, reverse *→Y follows, then unrelated entries,
    // regardless of names that would otherwise sort before the forward group.
    auto reverse=request.transitions[1];
    std::swap(reverse.from,reverse.to); reverse.id="reverse-suggestion"; reverse.name="000 reverse";
    CHECK(!store.save(reverse,&error).isEmpty());
    auto unrelated=request.transitions[0]; unrelated.to=request.transitions[1].to;
    unrelated.id="unrelated-suggestion"; unrelated.name="000 unrelated";
    CHECK(!store.save(unrelated,&error).isEmpty());
    window.setRequest(request); queue->selectRow(0); app.processEvents();
    CHECK(available->rowCount()==4);
    CHECK(available->item(0,0)->data(Qt::UserRole+1).toInt()==0);
    CHECK(available->item(1,0)->data(Qt::UserRole+1).toInt()==1);
    CHECK(available->item(2,0)->data(Qt::UserRole+1).toInt()==1);
    CHECK(available->item(3,0)->data(Qt::UserRole+1).toInt()==2);
    CHECK(available->item(1,0)->text().contains("000 reverse"));
    // Selecting another queue row changes the song used for suggestions.
    queue->selectRow(1); app.processEvents();
    CHECK(available->item(0,0)->text().contains("000 reverse"));
    CHECK(available->item(0,0)->data(Qt::UserRole+1).toInt()==0);
    auto* prepare=window.findChild<QPushButton*>("setPrepareMissingStems"); CHECK(prepare && prepare->isHidden());
    auto needsStems=request;
    needsStems.transitions[0].events.push_back({2.25,gvt::Role::ToDeck,gvt::ControlId::StemBass,0,gvt::Curve::Step});
    window.setRequest(needsStems); CHECK(!prepare->isHidden()); CHECK(!exportButton->isEnabled());
    CHECK(queue->item(0,0)->toolTip().contains("Fixture B"));
    CHECK(queue->item(0,0)->background().style()!=Qt::NoBrush);
    window.setRequest(request); CHECK(prepare->isHidden());
    qputenv("GRAVITINO_TRANSITIONS_DIR",previousTransitions);
    if(app.arguments().contains("--demo")) {
        const auto path=app.arguments().value(app.arguments().indexOf("--demo")+1);
        gvt::SetRenderRequest demo;
        store.reload();
        CHECK(gvt::readSetRequest(path,demo,&error)); window.setRequest(demo); app.processEvents();
    }
    gvt::ControlBus bus; gvt::AudioEngine engine(&bus);
    gvt::LiveSetSession live(&engine);
    window.enableLiveQueue(&live); app.processEvents();
    CHECK(window.findChild<QPushButton*>("liveQueueStart")->isEnabled());
    CHECK(!window.findChild<QPushButton*>("liveQueueAppend")->isEnabled());
    CHECK(!window.findChild<QPushButton*>("liveQueueLeave")->isEnabled());
    CHECK(window.findChild<QLabel*>("liveQueueStatus")->text().contains("Select"));
    CHECK(window.findChild<QComboBox*>("liveQueuePreparationOutput"));
    // A native context-menu event on a row exposes both song starts and replacement.
    bool contextSeen=false;
    QTimer::singleShot(0,&window,[&] {
        auto* menu=qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if(menu) {
            QStringList labels; for(auto* action:menu->actions()) labels << action->text();
            contextSeen=labels.contains("Play this transition now") && labels.join(" ").contains("Replace with selected");
            menu->close();
        }
    });
    const QPoint contextPoint=queue->visualItemRect(queue->item(0,0)).center();
    QContextMenuEvent context(QContextMenuEvent::Mouse,contextPoint,queue->viewport()->mapToGlobal(contextPoint));
    QApplication::sendEvent(queue->viewport(),&context); app.processEvents(); CHECK(contextSeen);
    // No headphones required; preparation remains isolated while muted.
    CHECK(live.start(request,&error)); app.processEvents();
    CHECK(window.findChild<QPushButton*>("liveQueueStart")->isEnabled());
    CHECK(window.findChild<QPushButton*>("liveQueueAppend")->isEnabled());
    CHECK(window.findChild<QPushButton*>("liveQueuePause")->isEnabled());
    CHECK(!window.findChild<QPushButton*>("liveQueueLeave")->isEnabled());
    CHECK(!exportButton->isEnabled());
    CHECK(!window.findChild<QLabel*>("liveQueueStatus")->text().isEmpty());
    drop(false,1,0); CHECK(queue->item(1,0)->text()==first);
    CHECK(live.acceptedTransitions()==2);
    const auto screenshot=qEnvironmentVariable("GRAVITINO_SET_QA_IMAGE");
    if(!screenshot.isEmpty()) CHECK(window.grab().save(screenshot));
    live.stop();
    QElapsedTimer deadline; deadline.start();
    while(!live.leave(&error) && deadline.elapsed()<5000) { app.processEvents(); QThread::msleep(1); }
    CHECK(!live.protectedRouting()); CHECK(exportButton->isEnabled());
    // A newly appended entry may be too late for the actual live playhead,
    // even though the same two recipes chain in the static set plan.
    window.setRequest(request); queue->clearSelection();
    auto shortSet=request; shortSet.transitions.resize(1);
    CHECK(live.start(shortSet,&error));
    float audio[2048]{};
    const auto pumpUntil=[&](auto ready) {
        QElapsedTimer limit; limit.start();
        while(!ready() && limit.elapsed()<10000) {
            app.processEvents(); engine.renderOffline(audio,1024); QThread::msleep(1);
        }
        CHECK(ready());
    };
    pumpUntil([&] { return live.currentRow()==1 && live.liveEngine()->deck(live.currentDeck()).positionSec()>4.2; });
    CHECK(!gvt::planTransitionSet(request).restartBefore[1]);
    CHECK(!live.fadesBefore(1));
    const auto beforeFade=queue->viewport()->grab().toImage();
    CHECK(live.updateUpcoming(request,&error)); app.processEvents();
    CHECK(live.fadesBefore(1));
    CHECK(queue->item(1,0)->toolTip().contains("Live playback uses a fade"));
    const auto afterFade=queue->viewport()->grab().toImage();
    const int boundaryY=queue->visualItemRect(queue->item(1,0)).top();
    const QPoint sample(qRound(50*afterFade.devicePixelRatio()),qRound(boundaryY*afterFade.devicePixelRatio()));
    CHECK(afterFade.pixelColor(sample)!=beforeFade.pixelColor(sample));
    CHECK(afterFade.pixelColor(sample).red()>beforeFade.pixelColor(sample).red());
    pumpUntil([&] { return live.currentRow()==2; });
    // Keep the marker after the fade completes, including later replanning.
    CHECK(live.fadesBefore(1));
    CHECK(live.updateUpcoming(request,&error)); window.setRequest(request);
    CHECK(queue->item(1,0)->toolTip().contains("Live playback uses a fade"));
    live.stop(); CHECK(live.leave(&error));
    CHECK(!queue->item(1,0)->toolTip().contains("Live playback uses a fade"));
    std::printf("Set render window: %d failures\n",failures); return failures ? 1 : 0;
}
