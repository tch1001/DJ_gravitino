#include "audio/AudioEngine.h"
#include "audio/MasterRecorder.h"
#include "control/ControlBus.h"
#include "library/TrackLibrary.h"
#include "library/LibraryAnalysisInternal.h"
#include "midi/MidiEngine.h"
#include "transitions/TransitionEngine.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/TransitionPlayerExt.h"
#include "ui/LibraryWidget.h"
#include "ui/DeckWidget.h"
#include "ui/DetailWaveformView.h"
#include "SetRenderFixtures.h"
#include "ui/Flx4TutorialWidget.h"
#include "ui/MainWindow.h"
#include "ui/SetPlannerWindow.h"
#include "transitions/LiveSetSession.h"
#include "ui/MixerWidget.h"
#include "ui/TransitionEditor.h"
#include "ui/TransitionFieldsEditor.h"
#include "ui/TransitionPanel.h"
#include "ui/TonePlayEditor.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QInputDialog>
#include <QMessageBox>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMimeData>
#include <QLabel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSortFilterProxyModel>
#include <QStatusBar>
#include <QTableWidget>
#include <QTableView>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QDialog>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>

namespace {
int failures = 0;
#define CHECK(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, \
                     #condition); \
        ++failures; \
    } \
} while (0)

QString headerText(QTableWidget* table, int column)
{
    QTableWidgetItem* item = table ? table->horizontalHeaderItem(column)
                                   : nullptr;
    return item ? item->text() : QString();
}

gvt::TrackDataPtr makeTrack(const QString& title,
                            const QString& fingerprint)
{
    auto track = std::make_shared<gvt::TrackData>();
    track->title = title;
    track->fingerprint = fingerprint;
    track->durationSec = 16.0;
    track->bpm = 120.0;
    track->firstBeatSec = 0.0;
    track->pcm.resize(
        static_cast<std::size_t>(gvt::kSampleRate) * 16U * 2U);
    return track;
}

void sendMouse(QWidget* receiver, QEvent::Type type,
               const QPoint& localPosition, const QPoint& globalPosition,
               Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, QPointF(localPosition), QPointF(globalPosition),
                      button, buttons, Qt::NoModifier);
    QApplication::sendEvent(receiver, &event);
}

void checkVirtualKnobOrientation()
{
    gvt::Flx4TutorialWidget surface;
    surface.resize(1000, 620); // Exact design coordinates for pixel checks.
    const auto render = [&] {
        QImage image(surface.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        surface.render(&image);
        return image;
    };
    const auto hasWhitePointer = [](const QImage& image, QPoint point) {
        const QColor pixel = image.pixelColor(point);
        return pixel.red() > 180 && pixel.green() > 180 && pixel.blue() > 180;
    };
    for (double value : {0.0, 0.5, 1.0}) {
        gvt::Flx4TutorialLiveState live;
        live.trim.fill(value);
        live.eqHigh.fill(value);
        live.eqMid.fill(value);
        live.eqLow.fill(value);
        live.filter.fill(value);
        live.headphoneMix = live.fxWet = value;
        surface.setLiveState(live);
        const QImage image = render();
        const QPoint pointerOffset = value == 0.0 ? QPoint(-5, 5)
            : value == 1.0 ? QPoint(5, 5) : QPoint(0, -7);
        for (int x : {414, 536})
            for (int y : {164, 214, 264, 314, 365}) {
                CHECK(hasWhitePointer(image, QPoint(x, y) + pointerOffset));
                if (value == 0.5)
                    CHECK(!hasWhitePointer(image, QPoint(x + 7, y)));
            }
        CHECK(hasWhitePointer(image, QPoint(492, 178) + pointerOffset));
        CHECK(hasWhitePointer(image, QPoint(601, 355) + pointerOffset));
    }
    // Both teaching targets and hardware pickup markers use the same sweep.
    for (int deck : {0, 1}) {
        const int x = deck == 0 ? 414 : 536;
        surface.setExpected({deck, gvt::ControlId::EqHigh, 0.5}, {}, {},
                            0.0, true, {},
                            gvt::flx4TutorialMapping(gvt::ControlId::EqHigh, 0.5));
        CHECK(hasWhitePointer(render(), QPoint(x, 201)));
        CHECK(!hasWhitePointer(render(), QPoint(x + 13, 214)));
        surface.clearExpected();
        surface.setTakeovers({{deck, gvt::ControlId::EqHigh, 0.5,
                              0.0, true, true}});
        CHECK(hasWhitePointer(render(), QPoint(x, 201)));
        CHECK(!hasWhitePointer(render(), QPoint(x + 13, 214)));
        surface.setTakeovers({});
    }
}

void checkPrimeRetries(QApplication& app)
{
    const QByteArray originalDirectory = qgetenv("GRAVITINO_TRANSITIONS_DIR");
    QTemporaryDir directory;
    CHECK(directory.isValid());
    qputenv("GRAVITINO_TRANSITIONS_DIR", directory.path().toUtf8());
    gvt::ControlBus bus;
    gvt::AudioEngine engine(&bus);
    gvt::TransitionStore store;
    gvt::TransitionRecorder recorder(&bus, &engine);
    gvt::TransitionPlayer player(&bus, &engine);
    gvt::GvtFile file;
    file.name = QStringLiteral("PRIME retry fixture");
    file.from.title = QStringLiteral("Retry outgoing");
    file.from.fingerprint = QStringLiteral("gvfp1:prime-retry-outgoing");
    file.to.title = QStringLiteral("Retry incoming");
    file.to.fingerprint = QStringLiteral("gvfp1:prime-retry-incoming");
    file.from.bpm = file.to.bpm = file.masterBpm = 120.0;
    file.from.durationSec = file.to.durationSec = 16.0;
    // The entry is just before LOOP OUT: one audio callback can cross it and
    // wrap before the scheduler polls. A retry near this boundary must fire.
    file.anchorFromBeat = 7.995;
    file.anchorToBeat = 2.0;
    file.initialComplete = true;
    file.initialFrom.captured = file.initialTo.captured = true;
    file.initialFrom.playing = true;
    file.initialFrom.positionBeat = file.anchorFromBeat;
    file.initialFrom.loopActive = true;
    file.initialFrom.loopStartBeat = 4.0;
    file.initialFrom.loopEndBeat = 8.0;
    file.initialTo.positionBeat = 2.0;
    file.initialTo.fxWet = 0.75;
    file.events = {{0.0, gvt::Role::ToDeck, gvt::ControlId::Play, 1.0,
                    gvt::Curve::Step}};
    file.endBeat = 4.0;
    QString error;
    const QString path = store.save(file, &error);
    CHECK(!path.isEmpty());
    store.reload();
    for (int fromDeck : {0, 1}) {
        const int toDeck = 1 - fromDeck;
        engine.deck(fromDeck).loadTrack(makeTrack(file.from.title, file.from.fingerprint));
        engine.deck(toDeck).loadTrack(makeTrack(file.to.title, file.to.fingerprint));
        gvt::TransitionPanel panel(&bus, &engine, &store, &recorder, &player);
        panel.selectTransitionFile(path);
        auto* prime = panel.findChild<QPushButton*>(QStringLiteral("transitionPrime"));
        auto* status = panel.findChild<QLabel*>(QStringLiteral("transitionSetupStatus"));
        CHECK(prime && status);
        if (!prime || !status) continue;
        const auto refresh = [&] {
            for (auto* timer : panel.findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(timer, "timeout", Qt::DirectConnection);
        };
        for (int attempt = 0; attempt < 2; ++attempt) {
            engine.deck(fromDeck).seekSec(3.9);
            engine.deck(fromDeck).tempoRatio.store(0.9);
            engine.deck(fromDeck).play();
            refresh();
            CHECK(prime->isEnabled());
            prime->click();
            CHECK(!player.isActive());
            CHECK(status->text().contains(QStringLiteral("PRIME not armed")));
        }
        engine.deck(fromDeck).tempoRatio.store(1.0);
        refresh();
        CHECK(!player.isActive()); // Correcting the setup does not auto-arm.
        prime->click();
        CHECK(player.isActive());
        CHECK(!engine.deck(toDeck).playing.load());
        // A disk update must not replace the armed recipe or invalidate the
        // Event Sequence's owned data. The next take receives the new file.
        auto external = store.all().front();
        const auto* list = panel.findChild<QListWidget*>();
        CHECK(list && list->count() == 1);
        const auto armedLabel = list ? list->item(0)->text() : QString{};
        external.name = QStringLiteral("Edited while primed %1").arg(fromDeck);
        CHECK(gvt::transitionSaveFile(external, path, &error));
        store.reload(); app.processEvents();
        CHECK(player.isActive());
        CHECK(list && list->item(0)->text() == armedLabel);
        std::vector<float> audio(7200 * 2);
        engine.renderOffline(audio.data(), 7200); // Cross entry and LOOP OUT.
        QEventLoop wait;
        QTimer::singleShot(15, &wait, &QEventLoop::quit);
        wait.exec();
        CHECK(engine.deck(toDeck).playing.load());
        CHECK(status->text().contains(QStringLiteral("in progress")));
        player.abort();
        app.processEvents();
        CHECK(list && list->item(0)->text().contains(external.name));
    }
    qputenv("GRAVITINO_TRANSITIONS_DIR", originalDirectory);
}

void checkBeatSyncButtons(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus);
    for(int i=0;i<2;++i) {
        auto track=makeTrack(QStringLiteral("Sync fixture"),{});
        track->bpm=i ? 113.765432109:127.987654321;
        engine.deck(i).loadTrack(track);
    }
    for(int i=0;i<2;++i) {
        DeckWidget widget(i,&bus,&engine);
        widget.resize(600,350); widget.show(); app.processEvents();
        auto* button=widget.findChild<QPushButton*>(QStringLiteral("deck%1BeatSyncButton").arg(i));
        CHECK(button && button->isVisible());
        engine.deck(i).tempoRatio.store(.9);
        engine.deck(1-i).tempoRatio.store(1.03456789);
        if(button) button->click();
        CHECK(std::abs(engine.deck(i).effectiveBpm()-engine.deck(1-i).effectiveBpm())<1e-10);
    }
}

void typed_bpm_controls_playback_without_rewriting_grids(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus);
    for (int deckIndex : {0, 1}) {
        auto track = makeTrack("Typed BPM", {});
        track->bpm = 127.987654321;
        track->firstBeatSec = .123456789;
        track->hotCues[0] = 2.75;
        track->savedLoops[0] = {3.0, 5.0, "Keep loop"};
        engine.deck(deckIndex).loadTrack(track);
        DeckWidget widget(deckIndex, &bus, &engine);
        widget.resize(600, 350); widget.show(); app.processEvents();
        auto* field = widget.findChild<QLineEdit*>(QStringLiteral("deck%1BpmEdit").arg(deckIndex));
        CHECK(field && field->isEnabled()); if (!field) continue;
        auto* original = widget.findChild<QLabel*>(QStringLiteral("deck%1OriginalBpm").arg(deckIndex));
        CHECK(original && original->text().contains("127.98765 →"));
        const double otherRatio = engine.deck(1-deckIndex).tempoRatio.load();
        int tempoEvents = 0, gridEdits = 0;
        QObject::connect(&bus, &ControlBus::eventDispatched, &widget,
            [&](const ControlEvent& e, Origin origin) {
                if (e.deck == deckIndex && e.id == ControlId::Tempo && origin == Origin::Ui) ++tempoEvents;
            });
        QObject::connect(&widget, &DeckWidget::beatGridEditRequested, &widget,
            [&](int, BeatGridCommand, double) { ++gridEdits; });
        const auto type = [&](const QString& text) {
            field->setFocus(); field->selectAll(); field->insert(text);
        };
        const auto key = [&](int code) {
            QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier);
            QApplication::sendEvent(field, &event);
        };
        // Focusing an unedited rounded display must never round the engine.
        engine.deck(deckIndex).tempoRatio.store(1.0123456789012345);
        QMetaObject::invokeMethod(&widget, "refresh");
        field->setFocus(); key(Qt::Key_Return);
        CHECK(engine.deck(deckIndex).tempoRatio.load() == 1.0123456789012345);
        CHECK(tempoEvents == 0);
        type("150.123456789");
        QMetaObject::invokeMethod(&widget, "refresh");
        CHECK(field->text() == "150.123456789");
        CHECK(tempoEvents == 0);
        key(Qt::Key_Return);
        CHECK(std::abs(engine.deck(deckIndex).effectiveBpm()-150.123456789) < 1e-10);
        CHECK(original && original->text().contains("127.98765 →"));
        CHECK(tempoEvents == 1);
        CHECK(engine.deck(1-deckIndex).tempoRatio.load() == otherRatio);
        CHECK(track->bpm == 127.987654321 && track->firstBeatSec == .123456789);
        CHECK(track->hotCues[0] == 2.75 && track->savedLoops[0].startSec == 3.0);
        CHECK(track->savedLoops[0].endSec == 5.0 && gridEdits == 0);
        type("135.25"); field->clearFocus(); app.processEvents();
        CHECK(std::abs(engine.deck(deckIndex).effectiveBpm()-135.25) < 1e-10);
        CHECK(tempoEvents == 2);
        type("140"); key(Qt::Key_Escape); key(Qt::Key_Return);
        CHECK(std::abs(engine.deck(deckIndex).effectiveBpm()-135.25) < 1e-10);
        CHECK(tempoEvents == 2 && !field->isModified());
        for (const QString& invalid : {QString(), QString("no"), QString("0"), QString("-1"), QString("9999"), QString("nan")}) {
            type(invalid); key(Qt::Key_Return);
            CHECK(tempoEvents == 2 && !field->isModified());
        }
        // Controller/replay tempo mirrors without feeding a UI event back.
        bus.dispatch({deckIndex, ControlId::Tempo, 1.03456789}, Origin::Replay);
        QMetaObject::invokeMethod(&widget, "refresh");
        CHECK(std::abs(field->text().toDouble()-track->bpm*1.03456789) < 1e-8);
        CHECK(tempoEvents == 2);
        type("145");
        auto replacement = makeTrack("Replacement", {});
        engine.deck(deckIndex).loadTrack(replacement);
        key(Qt::Key_Return); // even before the next refresh / trackChanged
        CHECK(tempoEvents == 2 && !field->isModified());
        type("150"); replacement->bpm = 90;
        QMetaObject::invokeMethod(&widget, "refresh"); key(Qt::Key_Return);
        CHECK(tempoEvents == 2);
        engine.deck(deckIndex).loadTrack({}); widget.trackChanged();
        CHECK(!field->isEnabled() && field->text().isEmpty());
    }
}

void jog_scroll_preserves_transport_and_supports_trackpads()
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus);
    auto track=makeTrack("Scroll jog",{}); engine.deck(0).loadTrack(track);
    JogWheelWidget wheel(0,&bus); wheel.setPositionSec(1,true);
    QList<ControlEvent> events;
    QObject::connect(&bus,&ControlBus::eventDispatched,&wheel,[&](const ControlEvent& event,Origin origin) {
        CHECK(origin==Origin::Ui); events.push_back(event);
    });
    const auto scroll=[&](QPoint pixels,QPoint angle) {
        QWheelEvent event(QPointF(36,36),QPointF(36,36),pixels,angle,
            Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(&wheel,&event);
        return event.isAccepted();
    };
    auto& deck=engine.deck(0); deck.seekSec(1);
    CHECK(scroll({},QPoint(0,-120)));
    CHECK(std::abs(deck.positionSec()-1.01)<2.0/kSampleRate);
    CHECK(!deck.playing.load());
    CHECK(scroll(QPoint(0,-10),QPoint(0,-120))); // Pixel input takes precedence.
    CHECK(std::abs(deck.positionSec()-1.012)<2.0/kSampleRate);
    CHECK(scroll(QPoint(5,0),{}));
    CHECK(std::abs(deck.positionSec()-1.013)<2.0/kSampleRate);
    CHECK(scroll({},QPoint(0,15))); // Fractional notch moves backwards.
    CHECK(std::abs(deck.positionSec()-1.01175)<2.0/kSampleRate);
    deck.seekSec(1); deck.play();
    CHECK(scroll({},QPoint(0,-120)));
    CHECK(deck.positionSec()==1 && deck.playing.load()); // Smooth queued adjustment.
    float audio[1024]{}; engine.renderOffline(audio,512);
    CHECK(deck.positionSec()>1+512.0/kSampleRate && deck.playing.load());
    for(const auto& event:events) CHECK(event.id==ControlId::PlatterScratch);
    const auto count=events.size();
    CHECK(!scroll({},{}));
    wheel.setPositionSec(0,false); CHECK(!scroll({},QPoint(0,-120)));
    CHECK(events.size()==count);
}

void custom_loop_click_jumps_back_after_out_and_replays(QApplication& app)
{
    using namespace gvt;
    ControlBus bus,replayBus; AudioEngine engine(&bus),replay(&replayBus);
    auto track=makeTrack("Loop click","gvfp1:loop-click-out");
    track->savedLoops[0]={1.375,2.625,"L1"}; track->hotCues[0]=.25;
    engine.deck(0).loadTrack(track); replay.deck(0).loadTrack(track);
    engine.deck(1).loadTrack(makeTrack("Loop incoming","gvfp1:loop-click-in"));
    DeckWidget widget(0,&bus,&engine); widget.show();
    widget.setPerformancePadMode(PerformancePadMode::Sampler); app.processEvents();
    auto* pad=widget.findChild<QPushButton*>("deck0PerformancePad1"); CHECK(pad);
    if(!pad) return;
    int metadataChanges=0;
    QObject::connect(&widget,&DeckWidget::trackPerformanceMetadataChanged,&widget,[&](int){++metadataChanges;});
    QList<ControlEvent> events;
    QObject::connect(&bus,&ControlBus::eventDispatched,&widget,[&](const ControlEvent& event,Origin){
        if(event.id==ControlId::Stop || event.id==ControlId::Play ||
            event.id==ControlId::SavedLoop1 || event.id==ControlId::TransitionCue1) events.push_back(event);
    });
    std::array<double,8> starts,ends; starts.fill(-1); ends.fill(-1);
    starts[0]=1.375; ends[0]=2.625;
    for(bool temporary:{false,true}) {
        if(temporary) {
            widget.setTemporaryTransitionCues(starts,ends,{"L1"},{});
            replay.deck(0).setTransitionPerformanceSlots(starts,ends);
        }
        for(double position:{1.0,1.8,2.625,7.0}) {
            for(auto* deck:{&engine.deck(0),&replay.deck(0)}) {
                deck->stop(); deck->loopExit(); deck->seekSec(position); deck->play();
            }
            events.clear(); pad->click();
            const auto loopControl=temporary ? ControlId::TransitionCue1 : ControlId::SavedLoop1;
            if(position>=ends[0]) {
                CHECK(events.size()>=3);
                CHECK(events[0].id==ControlId::Stop && events[1].id==loopControl && events[2].id==ControlId::Play);
            } else CHECK(events[0].id==loopControl);
            for(const auto& event:events) replayBus.dispatch(event,Origin::Replay);
            const double expected=position>=ends[0] ? starts[0] : position;
            for(auto* deck:{&engine.deck(0),&replay.deck(0)}) {
                CHECK(std::abs(deck->positionSec()-expected)<1.0/kSampleRate);
                CHECK(deck->playing.load() && deck->loopActive.load() && !deck->previewActive());
                CHECK(deck->loopStartSec.load()==starts[0] && deck->loopEndSec.load()==ends[0]);
            }
        }
        // Stopped clicks remain momentary previews and release at Loop IN.
        engine.deck(0).stop(); engine.deck(0).seekSec(7); pad->click();
        CHECK(!engine.deck(0).playing.load() && engine.deck(0).positionSec()==starts[0]);
    }
    CHECK(metadataChanges==0 && track->savedLoops[0].startSec==starts[0] && track->savedLoops[0].endSec==ends[0]);
    CHECK(track->hotCues[0]==.25);
    // Capture the real mouse gesture as a portable transition, then replay it
    // through semantic loop mapping instead of relying on the permanent pad.
    widget.clearTemporaryTransitionCues();
    auto& deck=engine.deck(0); deck.stop(); deck.loopExit(); deck.seekSec(7); deck.play();
    TransitionRecorder recorder(&bus,&engine); recorder.start(0); pad->click();
    auto recorded=recorder.finish();
    CHECK(recorded.events.size()==3 && recorded.transitionLoops.size()==1);
    GvtFile parsed; QString error;
    CHECK(transitionParse(transitionSerialize(recorded),parsed,&error));
    if(parsed.events.size()==3) {
        CHECK(parsed.events[0].control==ControlId::Stop && !parsed.events[1].loopId.isEmpty() && parsed.events[2].control==ControlId::Play);
        TransitionPlayer player(&bus,&engine); transitionPlayerUseExternalClock(&player,true);
        CHECK(player.arm(parsed,0,true,&error));
        transitionPlayerAdvanceToBeat(&player,parsed.events.back().beat+.0001);
        CHECK(deck.playing.load() && deck.loopActive.load() && !deck.previewActive());
        CHECK(std::abs(deck.positionSec()-starts[0])<1.0/kSampleRate);
        player.abort();
    }
}

void checkCustomBankSwitching(QApplication& app)
{
    // Only synthetic in-memory tracks: inspecting/switching either bank must
    // never emit a request to persist song metadata.
    gvt::ControlBus bus;
    gvt::AudioEngine engine(&bus);
    for (int deckIndex : {0, 1}) {
        const auto track = makeTrack(QStringLiteral("Bank fixture"), {});
        track->hotCues[0] = 0.5;
        track->savedLoops[0] = {1.0, 2.0, QStringLiteral("Normal")};
        engine.deck(deckIndex).loadTrack(track);
        gvt::DeckWidget widget(deckIndex, &bus, &engine);
        widget.resize(600, 350);
        widget.show();
        widget.setPerformancePadMode(gvt::PerformancePadMode::Sampler);
        app.processEvents();
        auto* bank = widget.findChild<QComboBox*>(
            QStringLiteral("deck%1CustomBank").arg(deckIndex));
        auto* pad = widget.findChild<QPushButton*>(
            QStringLiteral("deck%1PerformancePad1").arg(deckIndex));
        CHECK(bank && pad);
        if (!bank || !pad) continue;
        CHECK(bank->isVisible() && !bank->isEnabled());
        CHECK(bank->currentText() == QStringLiteral("CUSTOM: NORMAL"));
        CHECK(pad->text() == QStringLiteral("Normal"));
        const QSize normalSize = widget.sizeHint();
        const QRect normalPadGeometry = pad->geometry();
        int metadataChanges = 0;
        QObject::connect(&widget, &gvt::DeckWidget::trackPerformanceMetadataChanged,
                         &widget, [&](int) { ++metadataChanges; });
        QList<gvt::ControlEvent> padEvents;
        QObject::connect(&bus, &gvt::ControlBus::eventDispatched, &widget,
                         [&](const gvt::ControlEvent& event, gvt::Origin) {
            if (event.deck == deckIndex &&
                (event.id == gvt::ControlId::SavedLoop1 ||
                 event.id == gvt::ControlId::TransitionCue1))
                padEvents.append(event);
        });
        const auto trigger = [&](bool pressed) {
            widget.triggerPerformancePad(gvt::PerformancePadMode::Sampler,
                                         0, pressed);
        };
        const auto lastEventIs = [&](gvt::ControlId control, double value) {
            return !padEvents.isEmpty() && padEvents.back().id == control &&
                   padEvents.back().value == value;
        };
        std::array<double, 8> starts, ends;
        starts.fill(-1.0);
        ends.fill(-1.0);
        starts[0] = 4.0;
        ends[0] = 6.0;
        starts[1] = 8.0; // A transition cue, not a loop.
        const auto installBank = [&] {
            widget.setTemporaryTransitionCues(
                starts, ends, {QStringLiteral("Temp"), QStringLiteral("Cue")}, {});
        };

        trigger(true);
        CHECK(lastEventIs(gvt::ControlId::SavedLoop1, 1.0));
        CHECK(engine.deck(deckIndex).previewActive());
        installBank();
        CHECK(lastEventIs(gvt::ControlId::SavedLoop1, 0.0));
        CHECK(!engine.deck(deckIndex).previewActive());
        CHECK(bank->isEnabled() && bank->currentIndex() == 1);
        CHECK(bank->currentText() == QStringLiteral("CUSTOM: TRANSITION"));
        CHECK(pad->text() == QStringLiteral("Temp"));
        CHECK(widget.performancePadLedMask(gvt::PerformancePadMode::Sampler) == 3U);
        CHECK(QMetaObject::invokeMethod(pad, "customContextMenuRequested",
                                       Qt::DirectConnection, Q_ARG(QPoint, QPoint())));
        auto* feedback = widget.findChild<QLabel*>(
            QStringLiteral("deck%1PadFeedback").arg(deckIndex));
        CHECK(feedback && feedback->toolTip().contains(QStringLiteral("protected")));

        trigger(true);
        CHECK(lastEventIs(gvt::ControlId::TransitionCue1, 1.0));
        CHECK(engine.deck(deckIndex).positionSec() == 4.0);
        bank->setCurrentIndex(0);
        CHECK(lastEventIs(gvt::ControlId::TransitionCue1, 0.0));
        CHECK(!engine.deck(deckIndex).previewActive());
        CHECK(widget.performancePadPressedMask() == 0U);
        CHECK(pad->text() == QStringLiteral("Normal"));
        CHECK(widget.performancePadLedMask(gvt::PerformancePadMode::Sampler) == 1U);

        // Re-announcing the selected transition must not undo a user's bank
        // choice. Replaying semantic cues still uses the isolated slots.
        installBank();
        CHECK(bank->currentIndex() == 0);
        engine.deck(deckIndex).handleTransitionCue(0, true);
        CHECK(engine.deck(deckIndex).positionSec() == 4.0);
        engine.deck(deckIndex).handleTransitionCue(0, false);
        engine.deck(deckIndex).handleTransitionCue(1, true);
        CHECK(engine.deck(deckIndex).positionSec() == 8.0);
        engine.deck(deckIndex).handleTransitionCue(1, false);

        bool normalMenuAvailable = false;
        QTimer::singleShot(0, &widget, [&] {
            for (auto* menu : widget.findChildren<QMenu*>()) {
                if (!menu->isVisible()) continue;
                for (const auto* action : menu->actions()) {
                    if (action->text() == QStringLiteral("Clear captured loop"))
                        normalMenuAvailable = action->isEnabled();
                }
                menu->close(); // Inspect only; never clear even this fixture.
            }
        });
        CHECK(QMetaObject::invokeMethod(pad, "customContextMenuRequested",
                                       Qt::DirectConnection, Q_ARG(QPoint, QPoint())));
        CHECK(normalMenuAvailable);
        trigger(true);
        CHECK(lastEventIs(gvt::ControlId::SavedLoop1, 1.0));
        CHECK(engine.deck(deckIndex).positionSec() == 1.0);
        bank->setCurrentIndex(1);
        CHECK(lastEventIs(gvt::ControlId::SavedLoop1, 0.0));
        CHECK(!engine.deck(deckIndex).previewActive());
        const auto countAfterSwitch = padEvents.size();
        trigger(false); // A late release cannot leak into the new bank.
        CHECK(padEvents.size() == countAfterSwitch);
        trigger(true);
        const auto countWhileHeld = padEvents.size();
        installBank();
        CHECK(padEvents.size() == countWhileHeld);
        CHECK(engine.deck(deckIndex).previewActive());
        widget.clearTemporaryTransitionCues();
        CHECK(lastEventIs(gvt::ControlId::TransitionCue1, 0.0));
        CHECK(!engine.deck(deckIndex).previewActive());
        CHECK(bank->currentIndex() == 0 && !bank->isEnabled());
        CHECK(pad->text() == QStringLiteral("Normal"));
        CHECK(track->hotCues[0] == 0.5);
        CHECK(track->savedLoops[0].startSec == 1.0);
        CHECK(track->savedLoops[0].endSec == 2.0);
        CHECK(track->savedLoops[0].label == QStringLiteral("Normal"));
        CHECK(metadataChanges == 0);
        app.processEvents();
        CHECK(widget.sizeHint() == normalSize);
        CHECK(pad->geometry() == normalPadGeometry);
        widget.setPerformancePadMode(gvt::PerformancePadMode::HotCue);
    }
}
}

void custom_stem_echo_records_every_action_and_restores_without_touching_song_cues(
    QApplication& app) {
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    const auto track = makeTrack("Stem echo fixture", "gvfp1:echo-fixture");
    track->hotCues[0] = .5;
    track->savedLoops[0] = {1, 2, "Keep loop"};
    engine.deck(0).loadTrack(track);
    engine.deck(1).loadTrack(makeTrack("Incoming", "gvfp1:echo-in"));
    DeckWidget widget(0, &bus, &engine);
    widget.show();
    widget.setPerformancePadMode(PerformancePadMode::Sampler);
    auto* pad = widget.findChild<QPushButton*>("deck0PerformancePad1");
    CHECK(pad);
    if (!pad)
        return;
    int metadataChanges = 0;
    QObject::connect(&widget, &DeckWidget::trackPerformanceMetadataChanged, &widget,
                     [&](int) { ++metadataChanges; });
    const auto choose = [&](const QString& text) {
        bool found = false;
        QTimer::singleShot(0, &widget, [&] {
            for (auto* menu : widget.findChildren<QMenu*>()) {
                if (!menu->isVisible())
                    continue;
                for (auto* action : menu->findChildren<QAction*>())
                    if (action->text() == text) {
                        action->trigger();
                        found = true;
                        break;
                    }
                menu->close();
            }
        });
        CHECK(QMetaObject::invokeMethod(pad, "customContextMenuRequested", Qt::DirectConnection,
                                        Q_ARG(QPoint, QPoint())));
        CHECK(found);
    };
    choose("Vocal Echo");
    CHECK(pad->text() == "VOC ECHO");
    auto& deck = engine.deck(0);
    deck.fxType.store(1);
    deck.fxWet.store(.2);
    deck.fxBeats.store(2);
    deck.fxOn.store(false);
    deck.stemVocals.store(.8);
    deck.stemMelody.store(.7);
    deck.stemBass.store(.6);
    deck.stemDrums.store(.5);
    widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, true);
    CHECK(!deck.fxOn.load() && deck.stemMelody.load() == .7f);
    CHECK(widget.performancePadPressedMask() == 0);
    auto* feedback = widget.findChild<QLabel*>("deck0PadFeedback");
    CHECK(feedback && feedback->toolTip().contains("Prepare stems"));
    auto stems = std::make_shared<StemSet>();
    for (auto* pcm : {&stems->vocals, &stems->melody, &stems->bass, &stems->drums})
        pcm->resize(track->pcm.size(), 500);
    deck.attachStems(stems);
    deck.playing.store(true);
    for (const QString& name : {QString("Vocal Echo"), QString("Instrumental Echo")}) {
        choose(name);
        const bool vocal = name == "Vocal Echo";
        TransitionRecorder recorder(&bus, &engine);
        recorder.start(0);
        widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, true);
        CHECK(deck.fxType.load() == 0 && std::abs(deck.fxWet.load() - .5) < 1e-7 &&
              deck.fxOn.load());
        CHECK(deck.stemVocals.load() == (vocal ? 1 : 0));
        CHECK(deck.stemMelody.load() == (vocal ? 0 : 1) &&
              deck.stemBass.load() == (vocal ? 0 : 1) && deck.stemDrums.load() == (vocal ? 0 : 1));
        std::array<float, 512> audio{};
        engine.renderOffline(audio.data(), 256); // deliberately shorter than coalescing bucket
        widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, false);
        engine.renderOffline(audio.data(), 256);
        auto recorded = recorder.finish();
        CHECK(!deck.fxOn.load() && deck.fxType.load() == 1);
        CHECK(std::abs(deck.fxWet.load() - .2) < 1e-7 && deck.fxBeats.load() == 2);
        CHECK(deck.stemVocals.load() == .8f && deck.stemMelody.load() == .7f &&
              deck.stemBass.load() == .6f && deck.stemDrums.load() == .5f);
        for (auto id : {ControlId::FxType, ControlId::FxWet, ControlId::FxBeats, ControlId::FxOn,
                        ControlId::StemVocals, ControlId::StemMelody, ControlId::StemBass,
                        ControlId::StemDrums}) {
            std::vector<GvtEvent> events;
            for (const auto& event : recorded.events)
                if (event.control == id)
                    events.push_back(event);
            CHECK(events.size() == 2);
            for (const auto& event : events)
                CHECK(event.curve == Curve::Step &&
                      event.gestureControl == ControlId::PerformancePad1);
        }
        GvtFile parsed;
        QString error;
        CHECK(transitionParse(transitionSerialize(recorded), parsed, &error));
        CHECK(parsed.events.size() == recorded.events.size());
        CHECK(parsed.events.size() >= 16);
        if (parsed.events.size() < 16)
            continue;
        TransitionPlayer player(&bus, &engine);
        transitionPlayerUseExternalClock(&player, true);
        CHECK(player.arm(parsed, 0, true, &error));
        transitionPlayerAdvanceToBeat(&player,
                                      (parsed.events[7].beat + parsed.events[8].beat) * .5);
        CHECK(deck.fxOn.load() && deck.fxType.load() == 0 &&
              deck.stemVocals.load() == (vocal ? 1 : 0));
        transitionPlayerAdvanceToBeat(&player, parsed.events.back().beat + .001);
        CHECK(!deck.fxOn.load() && deck.fxType.load() == 1 && deck.stemMelody.load() == .7f);
        player.abort();
    }
    CHECK(track->hotCues[0] == .5 && track->savedLoops[0].label == "Keep loop");
    CHECK(metadataChanges == 0);
    // Restoring an already-enabled effect must retain the off/on pair even
    // when release happens in the same recording coalescing window.
    deck.fxOn.store(true);
    {
        TransitionRecorder recorder(&bus, &engine);
        recorder.start(0);
        widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, true);
        widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, false);
        const auto recorded = recorder.finish();
        std::vector<double> onValues;
        for (const auto& event : recorded.events)
            if (event.control == ControlId::FxOn)
                onValues.push_back(event.value);
        CHECK(onValues == std::vector<double>({1, 0, 1}));
        CHECK(deck.fxOn.load() && deck.fxType.load() == 1);
    }
    deck.fxOn.store(false);
    {
        DeckWidget reloaded(0, &bus, &engine);
        reloaded.setPerformancePadMode(PerformancePadMode::Sampler);
        CHECK(reloaded.findChild<QPushButton*>("deck0PerformancePad1")->text() == "INS ECHO");
    }
    // Changing bank restores a held macro; replacement audio must never inherit
    // an old pad's restore snapshot, including a reload of the same song object.
    widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, true);
    widget.setPerformancePadMode(PerformancePadMode::HotCue);
    CHECK(!deck.fxOn.load() && deck.stemVocals.load() == .8f);
    widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, true);
    deck.loadTrack(track);
    widget.trackChanged();
    widget.triggerPerformancePad(PerformancePadMode::Sampler, 0, false);
    CHECK(deck.stemVocals.load() == 1 && deck.stemMelody.load() == 1);
    choose("Saved loop / custom audio");
    CHECK(pad->text() == "Keep loo");
    CHECK(metadataChanges == 0);
    QSettings().remove("performancePads/deck0/sampler/pad1");
    widget.setPerformancePadMode(PerformancePadMode::HotCue);
    app.processEvents();
}

void live_reload_preserves_unsaved_edits_and_running_preview(QApplication& app) {
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    TrackLibrary library;
    TransitionStore store;
    TransitionRecorder recorder(&bus, &engine);
    TransitionPlayer player(&bus, &engine);
    const auto out = makeTrack("Reload outgoing", "gvfp1:reload-out");
    const auto in = makeTrack("Reload incoming", "gvfp1:reload-in");
    engine.deck(0).loadTrack(out); engine.deck(1).loadTrack(in);
    GvtFile file;
    file.name = "Live reload fixture";
    file.from.title = out->title; file.from.fingerprint = out->fingerprint;
    file.to.title = in->title; file.to.fingerprint = in->fingerprint;
    file.from.bpm = file.to.bpm = file.masterBpm = 120;
    file.from.durationSec = file.to.durationSec = 16;
    file.endBeat = 12;
    file.events = {{0, Role::ToDeck, ControlId::Play, 1, Curve::Step}};
    QString error;
    const auto path = store.save(file, &error); CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path, file, &error));
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &player);
    editor.openTransition(file); editor.hide(); app.processEvents();
    auto* doc = editor.findChild<TransitionEditorDocument*>();
    auto* timeline = editor.findChild<TransitionTimelineView*>();
    auto* reload = editor.findChild<QAction*>("transitionEditorReloadSaved");
    auto* play = editor.findChild<QPushButton*>("transitionEditorPlay");
    auto* stop = editor.findChild<QPushButton*>("transitionEditorStop");
    auto* yaml = editor.findChild<QPlainTextEdit*>("transitionEditorYaml");
    CHECK(doc && timeline && reload && play && stop && yaml);
    if (!doc || !timeline || !reload || !play || !stop || !yaml) return;
    const auto externalEdit = [&](const QString& name) {
        file.name = name;
        CHECK(transitionSaveFile(file, path, &error));
        store.reload(); app.processEvents();
    };
    timeline->setPlayheadBeat(3);
    externalEdit("Saved edit one");
    CHECK(doc->file().name == file.name && !doc->isDirty());
    CHECK(timeline->playheadBeat() == 3 && !reload->isEnabled());
    doc->mutate("Local edit", [](GvtFile& f) { f.name = "Keep unsaved"; });
    externalEdit("Saved edit two");
    CHECK(doc->file().name == "Keep unsaved" && doc->isDirty());
    CHECK(reload->isEnabled());
    doc->undoStack()->undo();
    externalEdit("Saved edit three");
    CHECK(doc->file().name == file.name && !reload->isEnabled());
    yaml->insertPlainText("# staged YAML\n");
    externalEdit("Saved edit four");
    CHECK(doc->file().name == "Saved edit three" && reload->isEnabled());
    yaml->document()->setModified(false);
    externalEdit("Saved edit five");
    CHECK(doc->file().name == file.name);
    play->click(); CHECK(engine.exclusivePreviewActive());
    externalEdit("Saved during playback");
    CHECK(engine.exclusivePreviewActive());
    CHECK(doc->file().name == "Saved edit five" && reload->isEnabled());
    stop->click(); CHECK(!engine.exclusivePreviewActive());
    externalEdit("Saved after playback");
    CHECK(doc->file().name == file.name && !reload->isEnabled());
    // Every external reload left the saved recipe untouched by the editor.
    GvtFile disk;
    CHECK(loadTransitionFile(path, disk, &error)); CHECK(disk.name == file.name);
    editor.close(); app.processEvents();
}

void tone_workspace_edits_notes_without_touching_automation_or_original_files(QApplication& app) {
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    TrackLibrary library;
    TransitionStore store;
    TransitionRecorder recorder(&bus,&engine);
    TransitionPlayer player(&bus,&engine);
    const auto out=makeTrack("Tone piano outgoing","gvfp1:tone-out");
    const auto in=makeTrack("Tone piano incoming","gvfp1:tone-in");
    for (int i=0;i<1500;++i) {
        const float v=.2f+.6f*std::abs(std::sin(i*.13));
        out->overviewPeaks.push_back(v);out->overviewLow.push_back(v);
        out->overviewMid.push_back(v*.8f);out->overviewHigh.push_back(v*.4f);
    }
    engine.deck(0).loadTrack(out);engine.deck(1).loadTrack(in);
    GvtFile file;
    file.name="Tone workspace synthetic fixture";
    file.from.title=out->title;file.from.fingerprint=out->fingerprint;
    file.to.title=in->title;file.to.fingerprint=in->fingerprint;
    file.from.bpm=file.to.bpm=file.masterBpm=120;
    file.from.durationSec=file.to.durationSec=16;
    file.endBeat=16;
    file.events={{0,Role::ToDeck,ControlId::Play,1,Curve::Step}};
    QString error;
    const auto path=store.save(file,&error);CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path,file,&error));
    QFile original(path);CHECK(original.open(QIODevice::ReadOnly));const auto bytes=original.readAll();original.close();
    TransitionEditorWindow editor(&engine,&library,&store,&recorder,&player);
    editor.setStyleSheet(appStyleSheet());
    editor.openTransition(file);editor.resize(1280,820);app.processEvents();
    CHECK(editor.width()<=1280);
    auto* workspace=editor.findChild<QTabWidget*>("transitionEditorWorkspace");
    auto* doc=editor.findChild<TransitionEditorDocument*>();
    auto* tone=editor.findChild<TonePlayEditor*>();
    auto* enabled=editor.findChild<QCheckBox*>("tonePlayEnabled");
    auto* replace=editor.findChild<QCheckBox*>("toneReplaceOutgoing");
    auto* roll=editor.findChild<QAbstractScrollArea*>("tonePianoRoll");
    auto* beat=editor.findChild<QDoubleSpinBox*>("toneNoteBeat");
    auto* duration=editor.findChild<QDoubleSpinBox*>("toneNoteDuration");
    auto* timeline=editor.findChild<TransitionTimelineView*>();
    CHECK(workspace&&doc&&tone&&enabled&&replace&&roll&&beat&&duration&&timeline);
    if(!workspace||!doc||!tone||!enabled||!replace||!roll||!beat||!duration||!timeline)return;
    workspace->setCurrentWidget(tone);enabled->setChecked(true);app.processEvents();
    CHECK(doc->file().tonePlay && !replace->isChecked());
    CHECK(doc->file().tonePlay->notes.size()==1);
    auto* toneVolume = editor.findChild<QSlider*>("toneVolumeFader");
    CHECK(toneVolume);
    if (toneVolume) {
        const double originalGain = doc->file().tonePlay->gain;
        toneVolume->setValue(25);
        CHECK(std::abs(doc->file().tonePlay->gain - .25) < 1e-9);
        doc->undoStack()->undo();
        CHECK(std::abs(doc->file().tonePlay->gain - originalGain) < 1e-9);
        CHECK(toneVolume->value() == qRound(originalGain * 100));
    }

    auto* viewport=roll->viewport();
    const int initialY=roll->verticalScrollBar()->value();
    QWheelEvent vertical(QPointF(300,100),QPointF(viewport->mapToGlobal(QPoint(300,100))),
        QPoint(),QPoint(0,-120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(viewport,&vertical);
    CHECK(roll->verticalScrollBar()->value()>initialY && roll->horizontalScrollBar()->value()==0);
    const int afterY=roll->verticalScrollBar()->value();
    QWheelEvent horizontal(QPointF(300,100),QPointF(viewport->mapToGlobal(QPoint(300,100))),
        QPoint(-25,0),QPoint(),Qt::NoButton,Qt::ShiftModifier,Qt::NoScrollPhase,false);
    QApplication::sendEvent(viewport,&horizontal);
    CHECK(roll->horizontalScrollBar()->value()==25 && roll->verticalScrollBar()->value()==afterY);
    roll->horizontalScrollBar()->setValue(0);roll->verticalScrollBar()->setValue(initialY);
    const auto mouse=[&](QEvent::Type type,QPoint at){
        sendMouse(viewport,type,at,viewport->mapToGlobal(at),Qt::LeftButton,
            type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton);
    };
    const int rootY=26+(96-60)*19-roll->verticalScrollBar()->value()+9;
    const QPoint noteAt(66+48*2+3,rootY-3*19);
    mouse(QEvent::MouseButtonDblClick,noteAt);app.processEvents();
    CHECK(doc->file().tonePlay->notes.size()==2);
    CHECK(doc->file().tonePlay->notes.back().pitch==63);
    CHECK(doc->file().tonePlay->notes.back().beat==2);
    beat->setValue(2.375);QMetaObject::invokeMethod(beat,"editingFinished",Qt::DirectConnection);
    CHECK(doc->file().tonePlay->notes.back().beat==2.375);
    duration->setValue(.75);QMetaObject::invokeMethod(duration,"editingFinished",Qt::DirectConnection);
    CHECK(doc->file().tonePlay->notes.back().duration==.75);
    // Move then resize a note; each drag is one undoable document operation.
    const QPoint start(66+int(48*2.375)+4,rootY-3*19);
    mouse(QEvent::MouseButtonPress,start);mouse(QEvent::MouseMove,start+QPoint(48,-19));mouse(QEvent::MouseButtonRelease,start+QPoint(48,-19));
    CHECK(doc->file().tonePlay->notes.back().beat==3.5); // quarter-beat snap
    CHECK(doc->file().tonePlay->notes.back().pitch==64);
    const QPoint edge(66+int(48*4.25)-2,rootY-4*19);
    mouse(QEvent::MouseButtonPress,edge);mouse(QEvent::MouseMove,edge+QPoint(24,0));mouse(QEvent::MouseButtonRelease,edge+QPoint(24,0));
    CHECK(doc->file().tonePlay->notes.back().duration==1.25);
    roll->setFocus();app.processEvents();
    QKeyEvent deletion(QEvent::KeyPress,Qt::Key_Delete,Qt::NoModifier);
    QApplication::sendEvent(roll,&deletion);
    CHECK(doc->file().tonePlay->notes.size()==1);
    CHECK(doc->file().events.size()==1);
    doc->undoStack()->undo();CHECK(doc->file().tonePlay->notes.size()==2);
    doc->mutate("Piano-only recipe",[](GvtFile& f){f.events.clear();});
    auto* vocalsOnly=editor.findChild<QCheckBox*>("toneVocalsOnly");
    CHECK(vocalsOnly);
    if (vocalsOnly) {
        vocalsOnly->setChecked(true);
        CHECK(doc->file().tonePlay->vocalsOnly);
        CHECK(doc->file().requirements.contains("tone-play-stem-source.v1"));
        doc->undoStack()->undo(); CHECK(!doc->file().tonePlay->vocalsOnly);
    }
    CHECK(doc->validationErrors().isEmpty());
    timeline->setPlayheadBeat(5);
    QMetaObject::invokeMethod(tone,"auditionRequested",Qt::DirectConnection,Q_ARG(int,60));
    CHECK(engine.exclusivePreviewActive());
    auto* stop=editor.findChild<QPushButton*>("transitionEditorStop");CHECK(stop);
    if(stop)stop->click();
    CHECK(timeline->playheadBeat()==5);
    CHECK(!engine.exclusivePreviewActive());
    CHECK(doc->file().tonePlay->notes.size()==2);
    // Background hold is independently editable/auditionable and undoable.
    auto* hold = editor.findChild<QCheckBox*>("toneSustainEnabled");
    auto* holdGain = editor.findChild<QDoubleSpinBox*>("toneHoldGain");
    auto* holdLength = editor.findChild<QDoubleSpinBox*>("toneHoldDuration");
    auto* region = editor.findChild<QCheckBox*>("toneEditSustainRegion");
    auto* previewHold = editor.findChild<QPushButton*>("tonePreviewSustain");
    CHECK(hold && holdGain && holdLength && region && previewHold);
    if (hold && holdGain && holdLength && region && previewHold) {
        const QJsonValue notes = serializeTonePlay(*doc->file().tonePlay).value("notes");
        hold->setChecked(true);
        CHECK(doc->file().tonePlay->sustain && region->isEnabled());
        CHECK(doc->file().requirements.contains("tone-play-sustain.v1"));
        holdGain->setValue(.22);
        QMetaObject::invokeMethod(holdGain,"editingFinished",Qt::DirectConnection);
        holdLength->setValue(8);
        QMetaObject::invokeMethod(holdLength,"editingFinished",Qt::DirectConnection);
        CHECK(doc->file().tonePlay->sustain->gain == .22);
        CHECK(doc->file().tonePlay->sustain->duration == 8);
        CHECK(serializeTonePlay(*doc->file().tonePlay)["notes"] == notes);
        const auto snippetStart = doc->file().tonePlay->sourceStartBeat;
        const auto snippetEnd = doc->file().tonePlay->sourceEndBeat;
        auto* waveform = editor.findChild<QWidget*>("toneSampleWaveform");
        CHECK(waveform);
        if (waveform) {
            region->setChecked(true);
            const double viewStart = waveform->property("viewStartBeat").toDouble();
            const double span = waveform->property("viewEndBeat").toDouble() - viewStart;
            const auto at = [&](double beat) {
                return QPoint(qRound(10+(beat-viewStart)/span*(waveform->width()-20)), 80);
            };
            const auto drag = [&](QEvent::Type type, double beat) {
                sendMouse(waveform,type,at(beat),waveform->mapToGlobal(at(beat)),Qt::LeftButton,
                          type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton);
            };
            drag(QEvent::MouseButtonPress,.22);
            drag(QEvent::MouseMove,.37);
            drag(QEvent::MouseButtonRelease,.37);
            CHECK(std::abs(doc->file().tonePlay->sustain->loopStartBeat-.22)<.002);
            CHECK(std::abs(doc->file().tonePlay->sustain->loopEndBeat-.37)<.002);
            CHECK(doc->file().tonePlay->sourceStartBeat==snippetStart);
            CHECK(doc->file().tonePlay->sourceEndBeat==snippetEnd);
            doc->undoStack()->undo();
            region->setChecked(false);
        }
        doc->undoStack()->undo(); CHECK(doc->file().tonePlay->sustain->duration != 8);
        doc->undoStack()->redo(); CHECK(doc->file().tonePlay->sustain->duration == 8);
        auto* continuation = editor.findChild<QCheckBox*>("toneContinueVocal");
        auto* continuationBeat = editor.findChild<QDoubleSpinBox*>("toneContinueVocalBeat");
        auto* holdPitch = editor.findChild<QComboBox*>("toneHoldPitch");
        CHECK(continuation && continuationBeat && holdPitch);
        if (continuation && continuationBeat && holdPitch) {
            continuation->setChecked(true);
            CHECK(doc->file().tonePlay->sustain->continueVocalFromBeat.has_value());
            CHECK(!holdPitch->isEnabled());
            CHECK(doc->file().requirements.contains("tone-play-vocal-continuation.v1"));
            continuationBeat->setValue(doc->file().tonePlay->sourceStartBeat + .01);
            QMetaObject::invokeMethod(continuationBeat,"editingFinished",Qt::DirectConnection);
            CHECK(*doc->file().tonePlay->sustain->continueVocalFromBeat == continuationBeat->value());
            doc->undoStack()->undo();
            doc->undoStack()->undo();
            CHECK(!doc->file().tonePlay->sustain->continueVocalFromBeat);
        }
        previewHold->click(); CHECK(engine.exclusivePreviewActive());
        if(stop)stop->click();
        CHECK(timeline->playheadBeat()==5);
        CHECK(!engine.exclusivePreviewActive());
        CHECK(serializeTonePlay(*doc->file().tonePlay)["notes"] == notes);
        auto* glide = editor.findChild<QCheckBox*>("toneHoldGlideEnabled");
        auto* toPitch = editor.findChild<QComboBox*>("toneHoldGlidePitch");
        auto* glideLength = editor.findChild<QDoubleSpinBox*>("toneHoldGlideDuration");
        auto* glideDelay = editor.findChild<QDoubleSpinBox*>("toneHoldGlideDelay");
        CHECK(glide && toPitch && glideLength && glideDelay);
        if (glide && toPitch && glideLength && glideDelay) {
            glide->setChecked(true);
            toPitch->setCurrentIndex(toPitch->findData(67));
            glideLength->setValue(3);
            QMetaObject::invokeMethod(glideLength,"editingFinished",Qt::DirectConnection);
            CHECK(doc->file().tonePlay->sustain->pitchGlide->toPitch == 67);
            CHECK(doc->file().tonePlay->sustain->pitchGlide->duration == 3);
            glideDelay->setValue(2);
            QMetaObject::invokeMethod(glideDelay,"editingFinished",Qt::DirectConnection);
            CHECK(doc->file().tonePlay->sustain->pitchGlide->delay == 2);
            CHECK(doc->file().requirements.contains("tone-play-glide-delay.v1"));
            CHECK(doc->file().requirements.contains("tone-play-glide.v1"));
            previewHold->click(); CHECK(engine.exclusivePreviewActive());
            if(stop)stop->click();
            CHECK(serializeTonePlay(*doc->file().tonePlay)["notes"] == notes);
            glide->setChecked(false);
            CHECK(!doc->file().tonePlay->sustain->pitchGlide);
            doc->undoStack()->undo(); CHECK(doc->file().tonePlay->sustain->pitchGlide.has_value());
            doc->undoStack()->redo(); CHECK(!doc->file().tonePlay->sustain->pitchGlide);
        }
    }
    auto* fx = editor.findChild<QCheckBox*>("toneEffectsEnabled");
    auto* reverb = editor.findChild<QDoubleSpinBox*>("toneReverb");
    auto* duck = editor.findChild<QDoubleSpinBox*>("toneHoldDucking");
    CHECK(fx && reverb && duck);
    if (fx && reverb && duck) {
        const QJsonValue notes = serializeTonePlay(*doc->file().tonePlay)["notes"];
        fx->setChecked(true);
        CHECK(doc->file().requirements.contains("tone-play-effects.v1"));
        reverb->setValue(.12);
        QMetaObject::invokeMethod(reverb,"editingFinished",Qt::DirectConnection);
        duck->setValue(.9);
        QMetaObject::invokeMethod(duck,"editingFinished",Qt::DirectConnection);
        CHECK(doc->file().tonePlay->effects->sustainDucking == .9);
        CHECK(doc->file().tonePlay->effects->reverb == .12);
        CHECK(serializeTonePlay(*doc->file().tonePlay)["notes"] == notes);
        doc->undoStack()->undo(); CHECK(doc->file().tonePlay->effects->sustainDucking == 0);
        doc->undoStack()->redo(); CHECK(doc->file().tonePlay->effects->sustainDucking == .9);
        QMetaObject::invokeMethod(tone,"auditionRequested",Qt::DirectConnection,Q_ARG(int,61));
        CHECK(engine.exclusivePreviewActive());
        if(stop)stop->click();
    }
    // Glide easing/target hold and sampler filtering are separate, undoable edits.
    auto* curve = editor.findChild<QComboBox*>("toneHoldGlideCurve");
    auto* targetHold = editor.findChild<QDoubleSpinBox*>("toneHoldGlideHold");
    auto* glideToggle = editor.findChild<QCheckBox*>("toneHoldGlideEnabled");
    auto* filter = editor.findChild<QCheckBox*>("toneFilterEnabled");
    auto* filterBeat = editor.findChild<QDoubleSpinBox*>("toneFilterBeat");
    auto* cutoff = editor.findChild<QDoubleSpinBox*>("toneFilterToHz");
    CHECK(curve && targetHold && glideToggle && filter && filterBeat && cutoff);
    if (curve && targetHold && glideToggle && filter && filterBeat && cutoff) {
        const QJsonValue notes = serializeTonePlay(*doc->file().tonePlay)["notes"];
        glideToggle->setChecked(true);
        curve->setCurrentIndex(curve->findData(true));
        CHECK(doc->file().tonePlay->sustain->pitchGlide->smooth);
        CHECK(doc->file().requirements.contains("tone-play-glide-curve.v1"));
        const double oldDuration = doc->file().tonePlay->sustain->duration;
        targetHold->setValue(targetHold->value() + 1);
        QMetaObject::invokeMethod(targetHold, "editingFinished", Qt::DirectConnection);
        CHECK(doc->file().tonePlay->sustain->duration == oldDuration + 1);
        doc->undoStack()->undo(); CHECK(doc->file().tonePlay->sustain->duration == oldDuration);
        filter->setChecked(true);
        CHECK(doc->file().tonePlay->filter && doc->file().tonePlay->filter->enabled);
        CHECK(doc->file().requirements.contains("tone-play-filter.v1"));
        filterBeat->setValue(2);
        QMetaObject::invokeMethod(filterBeat, "editingFinished", Qt::DirectConnection);
        cutoff->setValue(4000);
        QMetaObject::invokeMethod(cutoff, "editingFinished", Qt::DirectConnection);
        CHECK(doc->file().tonePlay->filter->beat == 2 && doc->file().tonePlay->filter->toHz == 4000);
        doc->undoStack()->undo(); CHECK(doc->file().tonePlay->filter->toHz == 6000);
        doc->undoStack()->redo(); CHECK(doc->file().tonePlay->filter->toHz == 4000);
        CHECK(serializeTonePlay(*doc->file().tonePlay)["notes"] == notes);
        QMetaObject::invokeMethod(tone, "sustainAuditionRequested", Qt::DirectConnection);
        CHECK(engine.exclusivePreviewActive());
        if (stop) stop->click();
    }
    // Tutor button is refused for tone-enabled files and explains why.
    auto toneFile=doc->file();toneFile.id.clear();toneFile.filePath.clear();
    const auto tonePath=store.save(toneFile,&error);CHECK(!tonePath.isEmpty());
    TransitionPanel panel(&bus,&engine,&store,&recorder,&player);
    panel.selectTransitionFile(tonePath);
    QPushButton* tutor=nullptr;
    for(auto* b:panel.findChildren<QPushButton*>())if(b->text()=="TUTOR VIEW")tutor=b;
    CHECK(tutor && !tutor->isEnabled() && tutor->toolTip().contains("tone play"));
    const auto screenshot=qgetenv("GRAVITINO_TONE_SCREENSHOT");
    if(!screenshot.isEmpty()){
        app.processEvents();CHECK(editor.grab().save(QString::fromUtf8(screenshot)));
        auto* scroll=editor.findChild<QScrollArea*>("toneWorkspaceScroll");
        CHECK(scroll);
        if(scroll){
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
            app.processEvents();
            CHECK(editor.grab().save(QString::fromUtf8(screenshot)+"-bottom.png"));
        }
    }
    CHECK(original.open(QIODevice::ReadOnly));CHECK(original.readAll()==bytes);
    CHECK(out->firstBeatSec==0 && out->bpm==120 && out->hotCues[0]<0);
    while(doc->undoStack()->canUndo())doc->undoStack()->undo();
    editor.close();
}

void tone_slices_zoom_without_edits_and_note_ranges_copy_with_short_gates(QApplication& app)
{
    using namespace gvt;
    TransitionEditorDocument document;
    GvtFile file;
    file.masterBpm = 120; file.endBeat = 32;
    file.tonePlay = TonePlayPattern{};
    file.tonePlay->sourceStartBeat = 8;
    file.tonePlay->sourceEndBeat = 9.5;
    file.tonePlay->notes = {{.5, .25, 60, .8}, {4.25, .125, 62, .6}, {8.5, .5, 64, .7}};
    document.reset(file);
    TonePlayEditor editor(&document);
    QObject::connect(&document, &TransitionEditorDocument::changed, &editor, &TonePlayEditor::refresh);
    QObject::connect(&editor, &TonePlayEditor::cursorRequested, &editor, &TonePlayEditor::setPlayhead);
    editor.setTrack(makeTrack("Slice navigation", "gvfp1:slice-navigation"));
    editor.resize(900, 800); editor.show(); app.processEvents();
    auto* source = editor.findChild<QWidget*>("toneSampleWaveform");
    auto* sourceScroll = editor.findChild<QScrollBar*>("toneSliceScroll");
    auto* roll = editor.findChild<QAbstractScrollArea*>("tonePianoRoll");
    auto* snap = editor.findChild<QComboBox*>("toneNoteSnap");
    auto* duration = editor.findChild<QDoubleSpinBox*>("toneNoteDuration");
    CHECK(source && sourceScroll && roll && snap && duration);
    if (!source || !sourceScroll || !roll || !snap || !duration) return;
    const auto click = [&](const char* name) {
        auto* button = editor.findChild<QPushButton*>(name); CHECK(button);
        if (button) button->click();
        app.processEvents();
    };
    const auto first = [&] { return source->property("viewStartBeat").toDouble(); };
    const auto span = [&] { return source->property("viewEndBeat").toDouble() - first(); };
    const auto wheel = [&](QWidget* target, QPoint at, QPoint pixels, QPoint angles, Qt::KeyboardModifiers mods) {
        QWheelEvent event(QPointF(at), QPointF(target->mapToGlobal(at)), pixels, angles,
                          Qt::NoButton, mods, Qt::NoScrollPhase, false);
        QApplication::sendEvent(target, &event);
    };
    const auto mouse = [&](QWidget* target, QEvent::Type type, QPoint at, Qt::KeyboardModifiers mods = Qt::NoModifier) {
        QMouseEvent event(type, QPointF(at), QPointF(target->mapToGlobal(at)), Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
        QApplication::sendEvent(target, &event);
    };
    const auto before = serializeTonePlay(*document.file().tonePlay);
    CHECK(span() < 4);
    click("toneWholeSong"); CHECK(std::abs(span() - 32) < 1e-8);
    const int pointer = source->width() * .4;
    const double fraction = (pointer - 10.0) / (source->width() - 20);
    const double anchor = first() + span() * fraction;
    wheel(source, {pointer, 70}, {}, {0, 120}, Qt::ControlModifier);
    CHECK(span() < 32);
    CHECK(std::abs(first() + span() * fraction - anchor) < 1e-8);
    const double zoomed = span();
    click("toneSliceZoomIn"); CHECK(span() < zoomed);
    click("toneSliceZoomOut"); CHECK(std::abs(span() - zoomed) < 1e-8);
    click("toneFitSlice");
    const double priorStart = first();
    wheel(source, {pointer, 70}, {-40, 0}, {}, Qt::NoModifier);
    CHECK(first() > priorStart);
    sourceScroll->setValue(sourceScroll->maximum());
    CHECK(std::abs(first() + span() - 32) < .002);
    CHECK(serializeTonePlay(*document.file().tonePlay) == before);
    CHECK(document.undoStack()->index() == 0);
    click("toneFitSlice");
    const auto sx = [&](double beat) { return qRound(10 + (beat - first()) / span() * (source->width() - 20)); };
    mouse(source, QEvent::MouseButtonPress, {sx(9.5) - 5, 30});
    mouse(source, QEvent::MouseMove, {sx(9.625), 65});
    mouse(source, QEvent::MouseButtonRelease, {sx(9.625), 65});
    CHECK(std::abs(document.file().tonePlay->sourceEndBeat - 9.625) < .01);
    CHECK(document.file().tonePlay->sourceStartBeat == 8);
    document.undoStack()->undo();
    CHECK(serializeTonePlay(*document.file().tonePlay) == before);

    auto* viewport = roll->viewport();
    const auto rx = [&](double beat) { return qRound(66 + beat * 48 - roll->horizontalScrollBar()->value()); };
    mouse(viewport, QEvent::MouseButtonPress, {rx(.1), 12});
    mouse(viewport, QEvent::MouseMove, {rx(7.9), 12});
    mouse(viewport, QEvent::MouseButtonRelease, {rx(7.9), 12});
    click("toneCopyNotes");
    const auto clipboard = QJsonDocument::fromJson(QApplication::clipboard()->mimeData()->data("application/x-gravitino-tone-notes")).object();
    CHECK(clipboard.value("length").toDouble() == 8);
    CHECK(clipboard.value("pattern").toObject().value("notes").toArray().size() == 2);
    mouse(viewport, QEvent::MouseButtonPress, {rx(8), 12});
    mouse(viewport, QEvent::MouseButtonRelease, {rx(8), 12});
    click("tonePasteNotes");
    CHECK(document.file().tonePlay->notes.size() == 5);
    if (document.file().tonePlay->notes.size() != 5) return;
    CHECK(document.file().tonePlay->notes[3].beat == 8.5);
    CHECK(document.file().tonePlay->notes[4].beat == 12.25);
    CHECK(document.file().tonePlay->notes[4].duration == .125 && document.file().tonePlay->notes[4].velocity == .6);
    QKeyEvent pasteKey(QEvent::KeyPress, Qt::Key_V, Qt::ControlModifier);
    QApplication::sendEvent(roll, &pasteKey);
    CHECK(document.file().tonePlay->notes.size() == 7);
    CHECK(document.file().tonePlay->notes.back().beat == 20.25);
    document.undoStack()->undo(); CHECK(document.file().tonePlay->notes.size() == 5);
    document.undoStack()->undo(); CHECK(document.file().tonePlay->notes.size() == 3);
    CHECK(serializeTonePlay(*document.file().tonePlay) == before);
    // Reverse bar selection preserves leading and trailing silence too.
    roll->horizontalScrollBar()->setValue(0);
    mouse(viewport, QEvent::MouseButtonPress, {rx(7.9), 12});
    mouse(viewport, QEvent::MouseMove, {rx(.1), 12});
    mouse(viewport, QEvent::MouseButtonRelease, {rx(.1), 12});
    QKeyEvent copyKey(QEvent::KeyPress, Qt::Key_C, Qt::ControlModifier);
    QApplication::sendEvent(roll, &copyKey);
    CHECK(QJsonDocument::fromJson(QApplication::clipboard()->mimeData()->data("application/x-gravitino-tone-notes")).object() == clipboard);
    // Box-selection and Shift-click adjust one group, not every note in the song.
    const int rootY = 26 + (96 - 60) * 19 - roll->verticalScrollBar()->value() + 9;
    mouse(viewport, QEvent::MouseButtonPress, {rx(.1), rootY + 15});
    mouse(viewport, QEvent::MouseMove, {rx(5), rootY - 50});
    mouse(viewport, QEvent::MouseButtonRelease, {rx(5), rootY - 50});
    click("toneCopyNotes");
    auto copied = [&] { return QJsonDocument::fromJson(QApplication::clipboard()->mimeData()->data("application/x-gravitino-tone-notes")).object(); };
    CHECK(copied().value("pattern").toObject().value("notes").toArray().size() == 2);
    mouse(viewport, QEvent::MouseButtonPress, {rx(.5) + 3, rootY}, Qt::ShiftModifier);
    mouse(viewport, QEvent::MouseButtonRelease, {rx(.5) + 3, rootY}, Qt::ShiftModifier);
    click("toneCopyNotes");
    CHECK(copied().value("pattern").toObject().value("notes").toArray().size() == 1);
    // A malformed external clipboard cannot change the document or sample.
    auto* malformed = new QMimeData;
    malformed->setData("application/x-gravitino-tone-notes", "{\"version\":1,\"length\":8,\"pattern\":{}}");
    QApplication::clipboard()->setMimeData(malformed);
    click("tonePasteNotes");
    CHECK(serializeTonePlay(*document.file().tonePlay) == before);
    // The smallest supported gate is now directly drawable, not forced to .25.
    snap->setCurrentIndex(snap->findData(1.0 / 64));
    mouse(viewport, QEvent::MouseButtonDblClick, {rx(2), rootY});
    CHECK(document.file().tonePlay->notes.back().duration == 1.0 / 64);
    CHECK(duration->singleStep() == 1.0 / 64);
    CHECK(duration->minimum() == 1.0 / 64);
    // Closely zoomed notes remain draggable and the right edge remains usable.
    editor.zoom(1024.0 / 48);
    roll->horizontalScrollBar()->setValue(1900);
    auto* wideSnap = snap;
    wideSnap->setCurrentIndex(wideSnap->findData(1.0 / 32));
    const int edge = qRound(66 + (2 + 1.0 / 64) * 1024 - 1900 - 1);
    mouse(viewport, QEvent::MouseButtonPress, {edge, rootY});
    mouse(viewport, QEvent::MouseMove, {edge + 16, rootY});
    mouse(viewport, QEvent::MouseButtonRelease, {edge + 16, rootY});
    CHECK(document.file().tonePlay->notes.back().duration == 1.0 / 32);
    CHECK(document.file().tonePlay->sourceStartBeat == 8 && document.file().tonePlay->sourceEndBeat == 9.5);
    editor.close();
}

void editor_add_loop_schedules_transport_and_undo_as_one_edit(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus, &engine); TransitionPlayer player(&bus, &engine);
    GvtFile file;
    file.name = "Loop creation fixture"; file.from.title = "Out"; file.to.title = "In";
    file.from.bpm = file.to.bpm = file.masterBpm = 120;
    file.from.durationSec = file.to.durationSec = 60;
    file.anchorFromBeat = 4; file.anchorToBeat = 8; file.endBeat = 6;
    file.initialComplete = true; file.initialFrom.captured = file.initialTo.captured = true;
    file.initialTo.positionBeat = 8;
    TransitionHotCue cue; cue.id = "jump"; cue.role = Role::FromDeck; cue.trackBeat = 12;
    file.transitionCues.push_back(cue);
    GvtEvent press {1, Role::FromDeck, ControlId::TransitionCue1, 1, Curve::Step}; press.cueId = cue.id;
    // Keep the cue held: the loop helper must latch before releasing its new pad.
    file.events = {press}; file.requirements = {"timeline.v1", "temporary-cues.v1", "timeline-end.v1"};
    QString error; auto path = store.save(file, &error); CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path, file, &error));
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &player);
    editor.openTransition(file); app.processEvents();
    auto* doc = editor.findChild<TransitionEditorDocument*>();
    auto* timeline = editor.findChild<TransitionTimelineView*>("transitionEditorTimeline");
    auto* action = editor.findChild<QAction*>("transitionEditorAddLoop");
    CHECK(doc && timeline && action); if (!doc || !timeline || !action) return;
    const auto original = transitionSerialize(doc->file());
    timeline->setPlayheadBeat(3);
    const auto runDialog = [&](const std::function<void(QDialog*)>& edit) {
        QTimer::singleShot(0, &editor, [&] {
            auto* dialog = editor.findChild<QDialog*>("transitionEditorAddLoopDialog");
            CHECK(dialog); if (dialog) edit(dialog);
        });
        action->trigger(); app.processEvents();
    };
    runDialog([&](QDialog* d) {
        CHECK(d->findChild<QLineEdit*>("addLoopSource")->text().toDouble() == 14);
        const auto screenshot = qgetenv("GRAVITINO_LOOP_DIALOG_SCREENSHOT");
        if (!screenshot.isEmpty()) CHECK(d->grab().save(QString::fromUtf8(screenshot)));
        d->findChild<QPushButton*>("addLoopPreset2")->click();
        auto* add = d->findChild<QPushButton*>("addLoopConfirm"); CHECK(add->isEnabled()); add->click();
    });
    CHECK(doc->file().transitionLoops.size() == 1);
    CHECK(doc->file().transitionLoops[0].startTrackBeat == 14);
    CHECK(doc->file().transitionLoops[0].endTrackBeat == 16);
    CHECK(doc->file().events.size() == 6); CHECK(doc->file().endBeat == 11);
    CHECK(doc->validationErrors().isEmpty());
    auto trace = buildTransitionTransportTrace(doc->file(), {}, {}, 13);
    auto repeated = trace.positionAt(Role::FromDeck, 7.5); CHECK(repeated && repeated->audible && repeated->loopPass >= 2);
    CHECK(repeated && !repeated->previewing && std::abs(repeated->sourceBeat - 14.5) < .001);
    auto exited = trace.positionAt(Role::FromDeck, 11.5); CHECK(exited && exited->audible && exited->loopId.isEmpty());
    doc->undoStack()->undo(); CHECK(transitionSerialize(doc->file()) == original);
    // The stopped incoming deck launches from its loop IN, then keeps playing
    // after exit instead of returning to its anchor on pad release.
    runDialog([&](QDialog* d) {
        d->findChild<QComboBox*>("addLoopRole")->setCurrentIndex(1);
        CHECK(d->findChild<QLineEdit*>("addLoopSource")->text().toDouble() == 8);
        d->findChild<QPushButton*>("addLoopConfirm")->click();
    });
    trace = buildTransitionTransportTrace(doc->file(), {}, {}, 13);
    repeated = trace.positionAt(Role::ToDeck, 8); CHECK(repeated && repeated->audible && !repeated->previewing && repeated->loopPass >= 2);
    exited = trace.positionAt(Role::ToDeck, 11.5); CHECK(exited && exited->audible && exited->loopId.isEmpty());
    doc->undoStack()->undo();
    doc->mutate("Incoming already playing", [](GvtFile& f) { f.initialTo.playing = true; });
    runDialog([&](QDialog* d) {
        d->findChild<QComboBox*>("addLoopRole")->setCurrentIndex(1);
        d->findChild<QComboBox*>("addLoopStartMode")->setCurrentIndex(1); // Explicit arm, no reseek.
        CHECK(d->findChild<QLineEdit*>("addLoopSource")->text().toDouble() == 11);
        d->findChild<QPushButton*>("addLoopConfirm")->click();
    });
    CHECK(std::none_of(doc->file().events.begin(), doc->file().events.end(), [](const auto& e) {
        return e.role == Role::ToDeck && e.control == ControlId::Play;
    }));
    trace = buildTransitionTransportTrace(doc->file(), {}, {}, 13);
    CHECK(std::abs(trace.positionAt(Role::ToDeck, 4)->sourceBeat - 12) < .001);
    doc->undoStack()->undo(); doc->undoStack()->undo();
    // Jump mode seeks to the exact fractional IN both ahead of and behind the
    // current playhead. On incoming it must latch the pad, never its anchor.
    doc->mutate("Incoming already playing", [](GvtFile& f) { f.initialTo.playing = true; });
    for (int deck : {0, 1}) for (double source : {2.44626227343747, 17.44626227343747}) {
        runDialog([&](QDialog* d) {
            d->findChild<QComboBox*>("addLoopRole")->setCurrentIndex(deck);
            d->findChild<QCheckBox*>("addLoopFollowPosition")->setChecked(false);
            auto* field = d->findChild<QLineEdit*>("addLoopSource");
            field->setText(QString::number(source, 'g', 17));
            QMetaObject::invokeMethod(field, "textEdited", Q_ARG(QString, field->text()));
            d->findChild<QPushButton*>("addLoopPreset0.5")->click();
            CHECK(d->findChild<QComboBox*>("addLoopStartMode")->currentData().toBool());
            auto* add = d->findChild<QPushButton*>("addLoopConfirm"); CHECK(add->isEnabled()); add->click();
        });
        trace = buildTransitionTransportTrace(doc->file(), {}, {}, 13);
        const Role role = deck == 0 ? Role::FromDeck : Role::ToDeck;
        auto at = trace.positionAt(role, 3);
        CHECK(at && at->audible && at->loopActive && !at->previewing);
        CHECK(at && std::abs(at->sourceBeat - source) < 1e-10);
        at = trace.positionAt(role, 3.75);
        CHECK(at && std::abs(at->sourceBeat - (source + .25)) < 1e-8);
        doc->undoStack()->undo();
    }
    doc->undoStack()->undo();
    // Definition-only creation adds no actions/end change; Cancel is inert.
    runDialog([&](QDialog* d) {
        d->findChild<QCheckBox*>("addLoopSchedule")->setChecked(false);
        d->findChild<QPushButton*>("addLoopConfirm")->click();
    });
    CHECK(doc->file().events.size() == file.events.size() && doc->file().endBeat == file.endBeat);
    doc->undoStack()->undo();
    runDialog([&](QDialog* d) { d->reject(); });
    CHECK(transitionSerialize(doc->file()) == original);
    // Invalid manual coordinates and exhausted shared pads cannot create a
    // broken recipe. Role switching still offers the other song's free bank.
    runDialog([&](QDialog* d) {
        d->findChild<QCheckBox*>("addLoopFollowPosition")->setChecked(false);
        auto* source = d->findChild<QLineEdit*>("addLoopSource"); source->setText("nan");
        QMetaObject::invokeMethod(source, "textEdited", Q_ARG(QString, QString("nan")));
        CHECK(!d->findChild<QPushButton*>("addLoopConfirm")->isEnabled()); d->reject();
    });
    doc->mutate("Fill temporary bank", [](GvtFile& f) {
        while(f.transitionCues.size()<8) { auto c=f.transitionCues[0]; c.id=QString("cue-%1").arg(f.transitionCues.size()); f.transitionCues.push_back(c); }
    });
    runDialog([&](QDialog* d) {
        CHECK(!d->findChild<QPushButton*>("addLoopConfirm")->isEnabled());
        d->findChild<QComboBox*>("addLoopRole")->setCurrentIndex(1);
        CHECK(d->findChild<QPushButton*>("addLoopConfirm")->isEnabled()); d->reject();
    });
    doc->undoStack()->undo();
    QFile saved(path); CHECK(saved.open(QIODevice::ReadOnly)); CHECK(QString::fromUtf8(saved.readAll()) == original);
    CHECK(!doc->isDirty()); editor.close();
}

void editor_multiple_loops_are_sequenced_without_stale_exits(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus, &engine); TransitionPlayer player(&bus, &engine);
    GvtFile file; file.name = "Multiple loop fixture";
    file.from.title = "Out"; file.to.title = "In";
    file.from.bpm = file.to.bpm = file.masterBpm = 120;
    file.from.durationSec = file.to.durationSec = 60; file.endBeat = 24;
    file.initialComplete = true; file.initialFrom.captured = file.initialTo.captured = true;
    TransitionSavedLoop loop; loop.id = "first"; loop.role = Role::FromDeck;
    loop.startTrackBeat = 4; loop.endTrackBeat = 8; file.transitionLoops.push_back(loop);
    GvtEvent press {4, Role::FromDeck, ControlId::TransitionCue1, 1, Curve::Step}; press.loopId = loop.id;
    auto release = press; release.value = 0;
    file.events = {press, release, {12, Role::FromDeck, ControlId::LoopExit, 1, Curve::Step}};
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &player);
    editor.openTransition(file); app.processEvents();
    auto* doc = editor.findChild<TransitionEditorDocument*>();
    auto* timeline = editor.findChild<TransitionTimelineView*>();
    auto* action = editor.findChild<QAction*>("transitionEditorAddLoop");
    auto* table = editor.findChild<QTableWidget*>("transitionEditorLoopSequence");
    CHECK(table && table->rowCount() == 1);
    const auto original = transitionSerialize(doc->file());
    const auto runDialog = [&](const std::function<void(QDialog*)>& edit) {
        QTimer::singleShot(0, &editor, [&] {
            auto* d = editor.findChild<QDialog*>("transitionEditorAddLoopDialog"); CHECK(d); if(d) edit(d);
        });
        action->trigger(); app.processEvents();
    };
    timeline->setPlayheadBeat(6);
    runDialog([&](QDialog* d) {
        auto* add = d->findChild<QPushButton*>("addLoopConfirm");
        CHECK(!add->isEnabled()); // Never silently overwrite the first loop.
        d->findChild<QCheckBox*>("addLoopReplaceActive")->setChecked(true);
        CHECK(!add->isEnabled()); // Its old exit at 12 would cut the new loop short.
        CHECK(d->findChild<QLabel*>("addLoopSummary")->text().contains("12"));
        d->findChild<QPushButton*>("addLoopUntilNext")->click();
        CHECK(add->isEnabled());
        CHECK(d->findChild<QDoubleSpinBox*>("addLoopDuration")->value() == 6);
        d->reject();
    });
    CHECK(transitionSerialize(doc->file()) == original);
    runDialog([&](QDialog* d) {
        d->findChild<QPushButton*>("addLoopAfterLast")->click();
        CHECK(d->findChild<QDoubleSpinBox*>("addLoopWhen")->value() == 12);
        d->findChild<QPushButton*>("addLoopPreset0.5")->click();
        auto* add = d->findChild<QPushButton*>("addLoopConfirm"); CHECK(add->isEnabled()); add->click();
    });
    auto trace = buildTransitionTransportTrace(doc->file(), {}, {}, 25);
    auto position = trace.positionAt(Role::FromDeck, 13.25);
    CHECK(position && position->loopActive && std::abs(position->loopEndBeat - position->loopStartBeat - .5) < 1e-6);
    CHECK(trace.positionAt(Role::FromDeck, 20.25)->loopActive == false);
    CHECK(table->rowCount() == 2);
    doc->undoStack()->undo(); CHECK(transitionSerialize(doc->file()) == original);
    // A different song can loop simultaneously without a false conflict.
    runDialog([&](QDialog* d) {
        d->findChild<QComboBox*>("addLoopRole")->setCurrentIndex(1);
        CHECK(d->findChild<QPushButton*>("addLoopConfirm")->isEnabled()); d->reject();
    });
    // Inserting before a future loop must exit BEFORE that next loop's press.
    timeline->setPlayheadBeat(0);
    runDialog([&](QDialog* d) {
        d->findChild<QDoubleSpinBox*>("addLoopDuration")->setValue(4);
        d->findChild<QPushButton*>("addLoopPreset1")->click();
        auto* add = d->findChild<QPushButton*>("addLoopConfirm"); CHECK(add->isEnabled()); add->click();
    });
    trace = buildTransitionTransportTrace(doc->file(), {}, {}, 25);
    position = trace.positionAt(Role::FromDeck, 8.25);
    CHECK(position && position->loopActive && position->loopId == "first");
    doc->undoStack()->undo();
    // Length changes create stages of ONE saved loop, not competing definitions.
    auto* beat = editor.findChild<QDoubleSpinBox*>("transitionEditorLoopSequenceBeat");
    beat->setValue(8); editor.findChild<QPushButton*>("transitionEditorLoopHalf")->click();
    CHECK(doc->file().transitionLoops.size() == 1); CHECK(table->rowCount() == 2);
    CHECK(table->item(1, 3)->text().toDouble() == 2);
    beat->setValue(10); editor.findChild<QPushButton*>("transitionEditorLoopHalf")->click();
    CHECK(table->rowCount() == 3); CHECK(table->item(2, 3)->text().toDouble() == 1);
    trace = buildTransitionTransportTrace(doc->file(), {}, {}, 25);
    position = trace.positionAt(Role::FromDeck, 11.25);
    CHECK(position && position->loopActive && position->loopEndBeat - position->loopStartBeat == 1);
    editor.findChild<QAction*>("transitionEditorShowLoopSequence")->trigger();
    editor.resize(1100, 760); app.processEvents();
    const auto screenshot = qgetenv("GRAVITINO_LOOP_SEQUENCE_SCREENSHOT");
    if (!screenshot.isEmpty()) CHECK(editor.grab().save(QString::fromUtf8(screenshot)));
    doc->undoStack()->undo(); doc->undoStack()->undo();
    CHECK(transitionSerialize(doc->file()) == original);
    beat->setValue(18); editor.findChild<QPushButton*>("transitionEditorLoopHalf")->click();
    CHECK(transitionSerialize(doc->file()) == original);
    CHECK(editor.findChild<QLabel*>("transitionEditorLoopSequenceHelp")->text().contains("no active"));
    editor.close();
}

void editor_event_types_and_auto_apply_keep_the_selected_action(QApplication& app)
{
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    TrackLibrary library;
    TransitionStore store;
    TransitionRecorder recorder(&bus, &engine);
    TransitionPlayer player(&bus, &engine);
    GvtFile original;
    original.name = "Editor auto-apply synthetic fixture";
    original.from.title = "Outgoing fixture";
    original.to.title = "Incoming fixture";
    original.from.bpm = original.to.bpm = original.masterBpm = 120;
    original.from.durationSec = original.to.durationSec = 16;
    original.endBeat = 16;
    original.requirements = {"timeline.v1", "temporary-cues.v1", "temporary-loops.v1"};
    TransitionHotCue cue;
    cue.id = "launch"; cue.role = Role::FromDeck; cue.trackBeat = 2;
    original.transitionCues.push_back(cue);
    TransitionSavedLoop loop;
    loop.id = "intro"; loop.role = Role::FromDeck;
    loop.startTrackBeat = 4; loop.endTrackBeat = 8;
    original.transitionLoops.push_back(loop);
    GvtEvent cueEvent {1, Role::FromDeck, ControlId::TransitionCue1, 1, Curve::Step};
    cueEvent.cueId = cue.id;
    GvtEvent loopEvent = cueEvent;
    loopEvent.beat = 2; loopEvent.cueId.clear(); loopEvent.loopId = loop.id;
    original.events = {cueEvent, loopEvent,
        {3, Role::FromDeck, ControlId::EqLow, 0.5, Curve::Linear},
        {4, Role::ToDeck, ControlId::Play, 1, Curve::Step}};
    QString error;
    const QString path = store.save(original, &error);
    CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path, original, &error));
    const auto readSource = [&] {
        QFile source(path);
        CHECK(source.open(QIODevice::ReadOnly));
        return source.readAll();
    };
    const QByteArray sourceBefore = readSource();
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &player);
    editor.openTransition(original);
    app.processEvents();
    auto* document = editor.findChild<TransitionEditorDocument*>();
    auto* table = editor.findChild<QTableWidget*>("transitionEditorEvents");
    auto* control = editor.findChild<QComboBox*>("transitionEditorEventControl");
    auto* role = editor.findChild<QComboBox*>("transitionEditorEventRole");
    auto* curve = editor.findChild<QComboBox*>("transitionEditorEventCurve");
    auto* gesture = editor.findChild<QComboBox*>("transitionEditorEventGesture");
    auto* padMode = editor.findChild<QComboBox*>("transitionEditorEventPadMode");
    auto* beat = editor.findChild<QDoubleSpinBox*>("transitionEditorEventBeat");
    auto* value = editor.findChild<QDoubleSpinBox*>("transitionEditorEventValue");
    auto* reference = editor.findChild<QLineEdit*>("transitionEditorEventReference");
    auto* apply = editor.findChild<QPushButton*>("transitionEditorApplyEvent");
    auto* automatic = editor.findChild<QCheckBox*>("transitionEditorAutoApplyEvent");
    CHECK(document && table && control && role && curve && gesture && padMode &&
          beat && value && reference && apply && automatic);
    if (!document || !table || !control || !role || !curve || !gesture || !padMode ||
        !beat || !value || !reference || !apply || !automatic) return;
    CHECK(automatic->isChecked());
    auto* undo = document->undoStack();
    for (int row : {0, 2, 1, 3, 0}) table->setCurrentCell(row, 0);
    CHECK(!document->isDirty() && undo->count() == 0);

    // Reproduce the stuck-type bug for both semantic cue and saved-loop IDs.
    automatic->setChecked(false);
    for (int row : {0, 1}) {
        document->reset(original);
        table->setCurrentCell(row, 0);
        CHECK(!reference->text().isEmpty());
        control->setCurrentIndex(control->findData(static_cast<int>(ControlId::StemMelody)));
        CHECK(document->file().events[row].control == ControlId::TransitionCue1);
        CHECK(reference->text().isEmpty() && !reference->isEnabled());
        apply->click();
        const auto& event = document->file().events[row];
        CHECK(event.control == ControlId::StemMelody);
        CHECK(event.cueId.isEmpty() && event.loopId.isEmpty());
        CHECK(document->file().transitionCues.size() == 1);
        CHECK(document->file().transitionLoops.size() == 1);
        CHECK(undo->count() == 1);
        undo->undo();
        CHECK(document->file().events[row].control == ControlId::TransitionCue1);
        CHECK(reference->isEnabled());
        CHECK(!document->isDirty());
        undo->redo();
        CHECK(document->file().events[row].control == ControlId::StemMelody);
    }

    document->reset(original);
    table->setCurrentCell(2, 0);
    automatic->setChecked(true);
    CHECK(undo->count() == 0); // enabling with unchanged fields isn't an edit
    for (ControlId stem : {ControlId::StemVocals, ControlId::StemMelody,
                           ControlId::StemBass, ControlId::StemDrums}) {
        document->reset(original);
        table->setCurrentCell(2, 0);
        control->setCurrentIndex(control->findData(static_cast<int>(stem)));
        CHECK(document->file().events[2].control == stem);
        CHECK(document->file().events[2].curve == Curve::Linear);
        CHECK(undo->count() == 1);
        apply->click();
        CHECK(undo->count() == 1); // no duplicate undo after auto-apply
        undo->undo();
        CHECK(document->file().events[2].control == ControlId::EqLow);
        CHECK(!document->isDirty());
        undo->redo();
        CHECK(document->file().events[2].control == stem);
    }
    value->setValue(0.25);
    CHECK(document->file().events[2].value == 0.25);
    CHECK(!value->keyboardTracking() && !beat->keyboardTracking());
    value->setFocus();
    value->findChild<QLineEdit*>()->setText("0.125");
    CHECK(document->file().events[2].value == 0.25); // don't apply half-typed numbers
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(value, &enter);
    CHECK(document->file().events[2].value == 0.125);
    beat->setValue(7.25);
    CHECK(table->currentRow() == 3);
    CHECK(document->file().events[3].beat == 7.25);
    CHECK(document->file().events[3].control == ControlId::StemDrums);
    curve->setCurrentIndex(curve->findData(static_cast<int>(Curve::SCurve)));
    CHECK(document->file().events[3].curve == Curve::SCurve);
    role->setCurrentIndex(role->findData(static_cast<int>(Role::ToDeck)));
    CHECK(document->file().events[3].role == Role::ToDeck);
    gesture->setCurrentIndex(gesture->findData(static_cast<int>(ControlId::PerformancePad1)));
    CHECK(document->file().events[3].gestureControl == ControlId::PerformancePad1);
    padMode->setCurrentIndex(padMode->findData(static_cast<int>(PerformancePadMode::PadFx1)));
    CHECK(document->file().events[3].gesturePadMode == static_cast<int>(PerformancePadMode::PadFx1));

    // Incomplete/invalid cue references remain a visible draft, with a useful
    // non-modal error. They must not change the model or open a dialog on typing.
    document->reset(original);
    table->setCurrentCell(2, 0);
    control->setCurrentIndex(control->findData(static_cast<int>(ControlId::TransitionCue1)));
    CHECK(document->file().events[2].control == ControlId::EqLow);
    CHECK(editor.statusBar()->currentMessage().startsWith("Not applied:"));
    reference->setText("missing-cue");
    QMetaObject::invokeMethod(reference, "editingFinished", Qt::DirectConnection);
    CHECK(document->file().events[2].control == ControlId::EqLow);
    reference->setText("launch");
    QMetaObject::invokeMethod(reference, "editingFinished", Qt::DirectConnection);
    CHECK(document->file().events[2].control == ControlId::TransitionCue1);
    CHECK(document->file().events[2].cueId == "launch");
    CHECK(undo->count() == 1);
    CHECK(!editor.statusBar()->currentMessage().startsWith("Not applied:"));

    // Turning auto-apply back on applies a staged edit, while no selection
    // remains a form for Add and must not alter any existing point.
    automatic->setChecked(false);
    value->setValue(0.0);
    CHECK(document->file().events[2].value == 0.5);
    automatic->setChecked(true);
    CHECK(document->file().events[2].value == 0.0);
    CHECK(readSource() == sourceBefore); // Apply isn't Save
    document->reset(original);
    table->setCurrentCell(-1, -1);
    value->setValue(0.75);
    CHECK(!document->isDirty());
    table->setCurrentCell(2, 0);
    const QByteArray screenshot = qgetenv("GRAVITINO_AUTO_APPLY_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        editor.resize(1100, 700);
        app.processEvents();
        CHECK(automatic->width() >= automatic->sizeHint().width());
        CHECK(automatic->geometry().right() < automatic->parentWidget()->width());
        CHECK(editor.grab().save(QString::fromUtf8(screenshot)));
    }
    editor.close();
}

void editor_audio_matches_perform_and_explains_the_two_beat_rulers(QApplication& app, bool tone = false)
{
    using namespace gvt;
    ControlBus bus, referenceBus;
    AudioEngine engine(&bus), reference(&referenceBus);
    TrackLibrary library;
    TransitionStore store;
    TransitionRecorder recorder(&bus, &engine);
    TransitionPlayer livePlayer(&bus, &engine), referencePlayer(&referenceBus, &reference);
    auto outgoing = makeTrack("Preview parity outgoing", "gvfp1:preview-parity-out");
    auto incoming = makeTrack("Preview parity incoming", "gvfp1:preview-parity-in");
    for (const auto& track : {outgoing, incoming})
        for (std::size_t i = 0; i < track->pcm.size(); ++i)
            track->pcm[i] = 0.1f * static_cast<float>(std::sin(i *
                (track == outgoing ? 0.025 : 0.031)));
    engine.deck(1).loadTrack(outgoing); // verify reversed physical roles
    engine.deck(0).loadTrack(incoming);
    reference.deck(0).loadTrack(outgoing);
    reference.deck(1).loadTrack(incoming);
    engine.crossfader.store(0.37f);
    engine.deck(1).trim.store(0.65f);
    engine.deck(1).preservePitch.store(true);
    GvtFile file;
    file.name = "Editor audition parity fixture";
    file.from.title = outgoing->title;
    file.from.fingerprint = outgoing->fingerprint;
    file.to.title = incoming->title;
    file.to.fingerprint = incoming->fingerprint;
    file.from.bpm = file.to.bpm = file.masterBpm = 120;
    file.from.durationSec = file.to.durationSec = 16;
    file.anchorFromBeat = 4;
    file.anchorToBeat = 8;
    file.initialComplete = true;
    file.initialFrom.captured = file.initialTo.captured = true;
    file.initialFrom.positionBeat = 1; // old editor wrongly previewed this
    file.initialFrom.playing = false;
    file.initialTo.positionBeat = 0;
    file.initialTo.fxWet = 0.25;
    file.endBeat = 4;
    TransitionHotCue cue;
    cue.id = "launch";
    cue.role = Role::ToDeck;
    cue.trackBeat = 2.125;
    file.transitionCues.push_back(cue);
    file.requirements << "timeline.v1" << "temporary-cues.v1" << "timeline-end.v1";
    GvtEvent press {0, Role::ToDeck, ControlId::TransitionCue1, 1, Curve::Step};
    press.cueId = cue.id;
    GvtEvent release = press;
    release.beat = 0.04;
    release.value = 0;
    file.events = {press,
        {0.02, Role::ToDeck, ControlId::Play, 1, Curve::Step}, release,
        {0.05, Role::ToDeck, ControlId::FxWet, 0.7, Curve::Linear}};
    if (tone) {
        TonePlayPattern pattern;
        pattern.sourceStartBeat = 2.125;
        pattern.sourceEndBeat = 2.625;
        pattern.notes = {{0,.125,60,.8},{.025,.125,67,.6}};
        TonePlaySustain sustain;
        sustain.loopStartBeat = 2.25; sustain.loopEndBeat = 2.5;
        sustain.beat = 0; sustain.duration = .15;
        pattern.sustain = sustain;
        pattern.effects = TonePlayEffects{};
        pattern.effects->tailBeats = 1;
        pattern.effects->sustainDucking = .8;
        file.tonePlay = pattern;
    }
    QString error;
    const QString path = store.save(file, &error);
    CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path, file, &error));
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &livePlayer);
    editor.openTransition(file);
    editor.resize(1200, 800);
    app.processEvents();
    auto* play = editor.findChild<QPushButton*>("transitionEditorPlay");
    auto* stop = editor.findChild<QPushButton*>("transitionEditorStop");
    auto* timeline = editor.findChild<TransitionTimelineView*>("transitionEditorTimeline");
    auto* table = editor.findChild<QTableWidget*>("transitionEditorEvents");
    auto* tabs = editor.findChild<QTabWidget*>("transitionEditorInspector");
    auto* meaning = editor.findChild<QLabel*>("transitionEditorEventMeaning");
    auto* source = editor.findChild<QPushButton*>("transitionEditorEditSource");
    auto* snap = editor.findChild<QComboBox*>("transitionEditorSnap");
    auto* initial = editor.findChild<QTableWidget*>("transitionEditorInitialState");
    CHECK(play && stop && timeline && table && tabs && meaning && source && snap && initial);
    if (!play || !stop || !timeline || !table || !tabs || !meaning || !source || !snap || !initial)
        return;
    CHECK(snap->currentData().toDouble() == 0.0);
    // The first interaction must really be unsnapped, before toggling the combo.
    const QPointF rulerPoint(135,10); // 31 pixels after beat zero, not a grid division.
    const auto clickRuler=[&] {
        QMouseEvent press(QEvent::MouseButtonPress,rulerPoint,rulerPoint,
            Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease,rulerPoint,rulerPoint,
            Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        QApplication::sendEvent(timeline,&press);
        QApplication::sendEvent(timeline,&release);
    };
    clickRuler();
    CHECK(std::fabs(timeline->playheadBeat()-31.0/timeline->pixelsPerBeat())<1e-9);
    snap->setCurrentIndex(snap->findData(.0625)); clickRuler();
    CHECK(std::fabs(timeline->playheadBeat()-std::round(31.0/timeline->pixelsPerBeat()/.0625)*.0625)<1e-9);
    snap->setCurrentIndex(snap->findData(0.0));
    timeline->setPlayheadBeat(0);
    CHECK(table->horizontalHeaderItem(0)->text().contains("When"));
    table->setCurrentCell(0, 0);
    app.processEvents();
    CHECK(meaning->text().contains("cue press"));
    CHECK(source->isEnabled());
    source->click();
    CHECK(tabs->tabText(tabs->currentIndex()) == "Cues / Loops");
    auto* definitions = editor.findChild<QTableWidget*>("transitionEditorPerformanceDefinitions");
    CHECK(definitions && definitions->currentColumn() == 3);
    CHECK(initial->item(1, 1)->text().toDouble() == file.anchorFromBeat);
    CHECK(!(initial->item(1, 1)->flags() & Qt::ItemIsEditable));
    CHECK(initial->item(0, 1)->text().toDouble() == 1.0);
    tabs->setCurrentIndex(1);
    const auto screenshot = qgetenv("GRAVITINO_EDITOR_SCREENSHOT");
    if (!screenshot.isEmpty()) {
        app.processEvents();
        CHECK(editor.grab().save(QString::fromUtf8(screenshot)));
    }
    copyTransitionPlaybackContext(engine, 1, referenceBus, reference);
    prepareTransitionSetup(referenceBus, reference, file, 0);
    positionTransitionPerform(reference, file, 0);
    transitionPlayerUseExternalClock(&referencePlayer, true);
    CHECK(referencePlayer.arm(file, 0, false, &error));
    referenceBus.dispatch({0, ControlId::Play, 1}, Origin::Replay);
    timeline->setPlayheadBeat(0);
    play->click(); // real editor reset / ring / exclusive MASTER path
    CHECK(engine.exclusivePreviewActive());
    std::array<float, 3072> expected {}, actual {};
    double beat = 0;
    for (int frame = 0; frame < 1536;) {
        transitionPlayerAdvanceToBeat(&referencePlayer, beat);
        const double bpm = reference.deck(0).effectiveBpm();
        const int frames = transitionRenderFrames(file, beat, bpm, 4, std::min(256, 1536-frame));
        reference.renderOffline(expected.data() + frame * 2, frames);
        beat += double(frames) / kSampleRate * bpm / 60.0;
        frame += frames;
    }
    engine.renderOffline(actual.data(), 1536);
    double maximumError = 0, energy = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        maximumError = std::max(maximumError, static_cast<double>(std::fabs(actual[i] - expected[i])));
        energy += std::fabs(actual[i]);
    }
    CHECK(maximumError < 1e-6 && energy > 1.0);
    // Waiting for GUI updates cannot advance the visible beat beyond the
    // consumed audio, even though production fills another buffer ahead.
    QEventLoop tick;
    QTimer::singleShot(40, &tick, &QEventLoop::quit);
    tick.exec();
    CHECK(std::fabs(timeline->playheadBeat() - beat) < 1e-9);
    CHECK(engine.deck(1).positionSec() == 0.0);
    CHECK(engine.deck(0).positionSec() == 0.0);
    CHECK(std::fabs(engine.crossfader.load() - 0.37f) < 1e-7);
    stop->click();
    CHECK(!engine.exclusivePreviewActive());
    CHECK(timeline->playheadBeat() == 0.0);
    // Editing WHEN on PLAY shifts the full cue gesture, not its source cue.
    auto* document = editor.findChild<TransitionEditorDocument*>();
    auto* eventBeat = editor.findChild<QDoubleSpinBox*>("transitionEditorEventBeat");
    auto* apply = editor.findChild<QPushButton*>("transitionEditorApplyEvent");
    auto* moveTogether = editor.findChild<QCheckBox*>("transitionEditorMoveLaunchTogether");
    CHECK(document && eventBeat && apply && moveTogether);
    if (document && eventBeat && apply && moveTogether) {
        table->setCurrentCell(1, 0);
        CHECK(moveTogether->isChecked() && moveTogether->isVisible());
        CHECK(source->isEnabled()); // PLAY links to the launch cue too
        eventBeat->setValue(0.22);
        apply->click();
        const auto& changed = document->file();
        CHECK(changed.events[0].control == ControlId::FxWet); // untouched event
        CHECK(std::fabs(changed.events[1].beat - 0.2) < 1e-9);
        CHECK(changed.events[2].control == ControlId::Play);
        CHECK(std::fabs(changed.events[2].beat - 0.22) < 1e-9);
        CHECK(std::fabs(changed.events[3].beat - 0.24) < 1e-9);
        CHECK(table->currentRow() == 2);
        CHECK(changed.transitionCues.front().trackBeat == 2.125);
        document->undoStack()->undo();
        CHECK(document->file().events[0].beat == 0.0);
        CHECK(!document->isDirty());
        table->setCurrentCell(1, 0);
        moveTogether->setChecked(false);
        eventBeat->setValue(0.025);
        apply->click();
        CHECK(document->file().events[0].beat == 0.0);
        CHECK(document->file().events[2].beat == 0.04);
        document->undoStack()->undo();
    }
    editor.close();
}

void editor_waits_for_the_preferred_audio_instead_of_auditioning_another_encode(QApplication& app)
{
    using namespace gvt;
    QTemporaryDir dir;
    const auto oldCatalog = qgetenv("GRAVITINO_CATALOG_PATH");
    const auto oldCache = qgetenv("GRAVITINO_CACHE_DIR");
    qputenv("GRAVITINO_CATALOG_PATH", dir.filePath("catalog.json").toUtf8());
    qputenv("GRAVITINO_CACHE_DIR", dir.filePath("cache").toUtf8());
    {
        auto a = makeTrack("Original", "gvfp1:default-original");
        auto b = makeTrack("Incoming", "gvfp1:default-incoming");
        auto alternate = makeTrack("Preferred", "gvfp1:default-alternate");
        a->filePath = dir.filePath("original.wav"); b->filePath = dir.filePath("incoming.wav");
        alternate->filePath = dir.filePath("preferred.wav");
        TrackLibrary library;
        for (const auto& track : {a, b, alternate}) {
            QFile file(track->filePath); CHECK(file.open(QIODevice::WriteOnly)); file.write("test fixture"); file.close();
            track->songId = library.songCatalog()->registerAsset(*track);
        }
        QString error;
        CHECK(library.songCatalog()->confirmBinding(a->filePath, a->songId, 0, &error));
        CHECK(library.songCatalog()->confirmBinding(b->filePath, b->songId, 0, &error));
        CHECK(library.songCatalog()->confirmBinding(alternate->filePath, a->songId, 0, &error));
        alternate->songId = a->songId;
        std::atomic_bool released = false;
        detail::setLibraryAnalyzerForTesting(library,
            [&](const QString& path, QString*, const detail::AnalysisProgress&) {
                if (path == alternate->filePath) {
                    while (!released.load()) QThread::msleep(1);
                    return alternate;
                }
                return path == a->filePath ? a : b;
            });
        library.scanFolder(dir.path());
        const auto wait = [&](const auto& predicate) {
            QElapsedTimer timer; timer.start();
            while (!predicate() && timer.elapsed() < 5000) { app.processEvents(); QThread::msleep(1); }
            return predicate();
        };
        for (int row = 0; row < library.trackCount(); ++row)
            if (library.pathAt(row) != alternate->filePath) library.prioritizeAnalysis(row);
        CHECK(wait([&] {
            int ready = 0; for (int row = 0; row < library.trackCount(); ++row) if (library.trackAt(row)) ++ready;
            return ready == 2;
        }));
        TransitionStore store; store.setSongCatalog(library.songCatalog());
        auto file = setFixtureTransition(a, b);
        CHECK(library.songCatalog()->confirmEndpointBinding(file.id, true, a->songId, &error));
        CHECK(store.setPreferredAssets(file, alternate->filePath, b->filePath, &error));
        ControlBus bus; AudioEngine engine(&bus);
        engine.deck(0).loadTrack(a); engine.deck(1).loadTrack(b);
        TransitionEditorWindow editor(&engine, &library, &store, nullptr, nullptr);
        editor.openTransition(file);
        auto* label = editor.findChild<QLabel*>("transitionEditorOutgoingAudio");
        CHECK(label && label->text().contains("unresolved"));
        released.store(true);
        CHECK(wait([&] { return label && label->text().contains("preferred.wav"); }));
        CHECK(engine.deck(0).track() == a && engine.deck(1).track() == b);
        auto* document = editor.findChild<TransitionEditorDocument*>();
        CHECK(document && !document->isDirty());
        editor.close();
    }
    qputenv("GRAVITINO_CATALOG_PATH", oldCatalog);
    qputenv("GRAVITINO_CACHE_DIR", oldCache);
}

void editor_audio_choices_distinguish_compatible_encodes_from_new_song_variants(QApplication& app)
{
    using namespace gvt;
    QTemporaryDir dir;
    const auto oldCatalog = qgetenv("GRAVITINO_CATALOG_PATH"), oldCache = qgetenv("GRAVITINO_CACHE_DIR");
    const auto oldDrafts = qgetenv("GRAVITINO_DRAFTS_DIR");
    qputenv("GRAVITINO_CATALOG_PATH", dir.filePath("catalog.json").toUtf8());
    qputenv("GRAVITINO_CACHE_DIR", dir.filePath("cache").toUtf8());
    qputenv("GRAVITINO_DRAFTS_DIR", dir.filePath("drafts").toUtf8());
    {
        auto a = makeTrack("Same title", "gvfp1:picker-original"), b = makeTrack("Incoming", "gvfp1:picker-incoming");
        auto alternate = makeTrack("Same title", "gvfp1:picker-alternate"), other = makeTrack("Other song", "gvfp1:picker-other");
        a->filePath = dir.filePath("original.wav"); b->filePath = dir.filePath("incoming.wav");
        alternate->filePath = dir.filePath("high-quality.wav"); other->filePath = dir.filePath("new-song.wav");
        other->bpm = 90;
        const std::array tracks{a, b, alternate, other};
        for (size_t t = 0; t < tracks.size(); ++t)
            for (size_t i = 0; i < tracks[t]->pcm.size(); ++i)
                tracks[t]->pcm[i] = .08f * static_cast<float>(std::sin(i * (.02 + .01 * t)));
        const auto bytes = [](const QString& path) {
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) return QByteArray{};
            return f.readAll();
        };
        TrackLibrary library; QString error;
        for (const auto& track : tracks) {
            QFile f(track->filePath); CHECK(f.open(QIODevice::WriteOnly)); f.write("audio fixture"); f.close();
            track->songId = library.songCatalog()->registerAsset(*track);
            CHECK(library.songCatalog()->confirmBinding(track->filePath, track->songId, 0, &error));
        }
        CHECK(library.songCatalog()->confirmBinding(alternate->filePath, a->songId, 0, &error));
        alternate->songId = a->songId;
        detail::setLibraryAnalyzerForTesting(library, [=](const QString& path, QString*, const detail::AnalysisProgress&) {
            for (const auto& track : tracks) if (track->filePath == path) return track;
            return TrackDataPtr{};
        });
        library.setAutoLoadingPaused(false); library.scanFolder(dir.path());
        const auto wait = [&](const auto& predicate) {
            QElapsedTimer timer; timer.start();
            while (!predicate() && timer.elapsed() < 5000) { app.processEvents(); QThread::msleep(1); }
            return predicate();
        };
        CHECK(wait([&] { int ready = 0; for (int row = 0; row < library.trackCount(); ++row) if (library.trackAt(row)) ++ready; return ready == 4; }));
        TransitionStore store; store.setSongCatalog(library.songCatalog());
        auto file = setFixtureTransition(a, b);
        file.initialTo.playing = true; file.initialTo.fader = .3;
        file.tonePlay = TonePlayPattern{};
        file.tonePlay->sourceStartBeat = 2; file.tonePlay->sourceEndBeat = 2.5;
        file.tonePlay->notes = {{0, .125, 60, .7}};
        CHECK(!store.save(file, &error).isEmpty());
        CHECK(library.songCatalog()->confirmEndpointBinding(file.id, true, a->songId, &error));
        CHECK(library.songCatalog()->confirmEndpointBinding(file.id, false, b->songId, &error));
        const auto sourceBytes = bytes(file.filePath), catalogBytes = bytes(library.songCatalog()->path());
        const auto cues = a->hotCues;
        ControlBus bus; AudioEngine engine(&bus);
        engine.deck(0).loadTrack(a); engine.deck(1).loadTrack(b);
        TransitionEditorWindow editor(&engine, &library, &store, nullptr, nullptr);
        editor.openTransition(file);
        auto* document = editor.findChild<TransitionEditorDocument*>();
        auto* out = editor.findChild<QPushButton*>("transitionEditorChooseOutgoingAudio");
        auto* in = editor.findChild<QPushButton*>("transitionEditorChooseIncomingAudio");
        auto* outLabel = editor.findChild<QLabel*>("transitionEditorOutgoingAudio");
        auto* inLabel = editor.findChild<QLabel*>("transitionEditorIncomingAudio");
        CHECK(document && out && in && outLabel && inLabel);
        const auto choose = [&](QPushButton* button, const QString& path, bool variant, bool apply) {
            QTimer::singleShot(0, &editor, [&] {
                auto* dialog = editor.findChild<QDialog*>("editorAudioChoiceDialog"); CHECK(dialog); if (!dialog) return;
                auto* mode = dialog->findChild<QComboBox*>("editorAudioMode");
                auto* table = dialog->findChild<QTableWidget*>("editorAudioCandidates");
                auto* use = dialog->findChild<QPushButton*>("editorAudioUse");
                auto* entry = dialog->findChild<QDoubleSpinBox*>("editorAudioEntryBeat");
                CHECK(mode && table && use && entry);
                if (!mode || !table || !use || !entry) { dialog->reject(); return; }
                mode->setCurrentIndex(variant ? 1 : 0);
                for (int row = 0; row < table->rowCount(); ++row) {
                    if (!variant && table->item(row, 0)->data(Qt::UserRole).toString() == other->filePath)
                        CHECK(table->isRowHidden(row));
                    if (table->item(row, 0)->data(Qt::UserRole).toString() == path) table->setCurrentCell(row, 0);
                }
                entry->setValue(4);
                CHECK(use->isEnabled());
                if (variant) { app.processEvents(); dialog->grab().save("/tmp/gravitino-editor-song-chooser.png"); }
                if (apply) {
                    use->click();
                    CHECK(!dialog->isVisible());
                }
                if (dialog->isVisible()) dialog->reject();
            });
            if (button) button->click();
        };
        choose(out, alternate->filePath, false, true);
        CHECK(outLabel && outLabel->text().contains("high-quality.wav"));
        CHECK(document && !document->isDirty());
        CHECK(transitionSerialize(document->file()) == transitionSerialize(file));
        CHECK(bytes(library.songCatalog()->path()) == catalogBytes);
        choose(in, other->filePath, true, false);
        CHECK(!document->isDirty() && inLabel->text().contains("incoming.wav"));
        choose(in, other->filePath, true, true);
        CHECK(document->isDirty() && document->file().id != file.id);
        CHECK(inLabel->text().contains("new-song.wav") && outLabel->text().contains("high-quality.wav"));
        CHECK(document->file().to.title == other->title && document->file().anchorToBeat == 4);
        CHECK(std::abs(document->file().initialTo.tempoRatio * other->bpm - 120) < 1e-10);
        CHECK(document->file().events[0].beat == file.events[0].beat);
        CHECK(serializeTonePlay(*document->file().tonePlay) == serializeTonePlay(*file.tonePlay));
        CHECK(engine.deck(0).track() == a && engine.deck(1).track() == b);
        CHECK(a->hotCues == cues && bytes(file.filePath) == sourceBytes);
        CHECK(bytes(library.songCatalog()->path()) == catalogBytes);
        // Both chosen songs and the outgoing sample must reach the actual
        // preview ring, not merely update labels while auditioning old PCM.
        {
            ControlBus referenceBus; AudioEngine reference(&referenceBus);
            TransitionPlayer referencePlayer(&referenceBus, &reference);
            reference.deck(0).loadTrack(alternate); reference.deck(1).loadTrack(other);
            copyTransitionPlaybackContext(engine, 0, referenceBus, reference);
            const auto variant = document->file();
            prepareTransitionSetup(referenceBus, reference, variant, 0);
            positionTransitionPerform(reference, variant, 0);
            transitionPlayerUseExternalClock(&referencePlayer, true);
            CHECK(referencePlayer.arm(variant, 0, false, &error));
            referenceBus.dispatch({0, ControlId::Play, 1}, Origin::Replay);
            auto* play = editor.findChild<QPushButton*>("transitionEditorPlay");
            auto* stop = editor.findChild<QPushButton*>("transitionEditorStop");
            CHECK(play && stop);
            if (play && stop) {
                play->click(); CHECK(engine.exclusivePreviewActive());
                std::array<float, 3072> expected{}, actual{};
                double beat = 0;
                for (int frame = 0; frame < 1536;) {
                    transitionPlayerAdvanceToBeat(&referencePlayer, beat);
                    const auto bpm = reference.deck(0).effectiveBpm();
                    const int frames = transitionRenderFrames(variant, beat, bpm, *variant.endBeat, std::min(256, 1536 - frame));
                    reference.renderOffline(expected.data() + 2 * frame, frames);
                    beat += frames * bpm / (kSampleRate * 60.0); frame += frames;
                }
                engine.renderOffline(actual.data(), 1536);
                double maxError = 0, energy = 0;
                for (size_t i = 0; i < actual.size(); ++i) {
                    maxError = std::max(maxError, double(std::abs(actual[i] - expected[i])));
                    energy += std::abs(actual[i]);
                }
                CHECK(maxError < 1e-6 && energy > 1);
                stop->click(); CHECK(!engine.exclusivePreviewActive());
                CHECK(engine.deck(0).track() == a && engine.deck(1).track() == b);
                CHECK(engine.deck(0).positionSec() == 0 && engine.deck(1).positionSec() == 0);
            }
        }
        document->undoStack()->undo();
        CHECK(document->file().id == file.id && inLabel->text().contains("incoming.wav"));
        CHECK(outLabel->text().contains("high-quality.wav"));
        document->undoStack()->redo();
        CHECK(inLabel->text().contains("new-song.wav"));
        const auto draftPath = dir.filePath("drafts/" + file.id + ".draft.json");
        CHECK(wait([&] { return QFileInfo::exists(draftPath); }));
        CHECK(!QFileInfo::exists(dir.filePath("drafts/" + document->file().id + ".draft.json")));
        const auto draft = QJsonDocument::fromJson(bytes(draftPath)).object();
        CHECK(draft.value("editor_audio").toObject().value("outgoing").toString() == alternate->filePath);
        const auto variantId = document->file().id;
        document->reset(file); // Simulate reopening saved source after interruption.
        QTimer::singleShot(0, &editor, [&] {
            auto* prompt = editor.findChild<QMessageBox*>(); CHECK(prompt);
            if (prompt && prompt->button(QMessageBox::Yes)) prompt->button(QMessageBox::Yes)->click();
        });
        editor.openTransition(file);
        CHECK(document->isDirty() && document->file().id == variantId);
        CHECK(inLabel->text().contains("new-song.wav") && outLabel->text().contains("high-quality.wav"));
        QTimer::singleShot(0, &editor, [&] {
            auto* input = editor.findChild<QInputDialog*>(); CHECK(input);
            if (input) { input->setTextValue("Picker variant fixture"); input->accept(); }
        });
        CHECK(QMetaObject::invokeMethod(&editor, "save", Qt::DirectConnection));
        const auto saved = document->file();
        CHECK(!document->isDirty() && saved.id != file.id && saved.filePath != file.filePath);
        CHECK(bytes(file.filePath) == sourceBytes && a->hotCues == cues);
        CHECK(store.endpointSongBinding(file, false) == b->songId);
        CHECK(store.endpointSongBinding(saved, false) == other->songId);
        CHECK(store.preferredAsset(saved, true) == alternate->filePath);
        CHECK(store.preferredAsset(saved, false) == other->filePath);
        CHECK(!QFileInfo::exists(draftPath));
        editor.openTransition(saved);
        CHECK(outLabel->text().contains("high-quality.wav") && inLabel->text().contains("new-song.wav"));
        editor.resize(1100, 700); app.processEvents();
        CHECK(out->isVisible() && in->isVisible());
        editor.grab().save("/tmp/gravitino-editor-audio-selectors.png");
        editor.close();
    }
    qputenv("GRAVITINO_CATALOG_PATH", oldCatalog); qputenv("GRAVITINO_CACHE_DIR", oldCache);
    qputenv("GRAVITINO_DRAFTS_DIR", oldDrafts);
}

void editor_drag_guides_follow_the_marker_not_the_pointer(QApplication& app)
{
    using namespace gvt;
    TransitionEditorDocument document;
    GvtFile file;
    file.sourceFormat = TransitionSourceFormat::PortableYaml;
    file.masterBpm = file.from.bpm = file.to.bpm = 120;
    file.initialComplete = true;
    file.initialFrom.captured = file.initialTo.captured = true;
    file.initialFrom.playing = true;
    file.endBeat = 16;
    TransitionHotCue cue;
    cue.id = "drag-cue";
    cue.role = Role::FromDeck;
    cue.trackBeat = 2;
    file.transitionCues.push_back(cue);
    TransitionSavedLoop loop;
    loop.id = "drag-loop";
    loop.role = Role::FromDeck;
    loop.startTrackBeat = 8;
    loop.endTrackBeat = 10;
    file.transitionLoops.push_back(loop);
    file.cues.push_back({6, "Drag label"});
    file.events = {
        {3, Role::ToDeck, ControlId::Play, 1, Curve::Step},
        {5, Role::FromDeck, ControlId::Fader, 0.5, Curve::Step}};
    document.reset(file);
    TransitionTimelineView view(&document);
    view.setTracks(makeTrack("Guide outgoing", "guide-out"),
                   makeTrack("Guide incoming", "guide-in"));
    view.setSnapBeats(1);
    view.resize(1100, 460);
    view.show();
    app.processEvents();
    const auto xAt = [](double beat) { return 104 + static_cast<int>(std::lround(beat * 28)); };
    const auto render = [&] {
        QImage image(view.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        view.render(&image);
        return image;
    };
    const auto hasGuide = [&](const QImage& image, double beat) {
        return image.pixelColor(xAt(beat), 190) == QColor(98, 224, 244) &&
               image.pixelColor(xAt(beat), view.height() - 5) == QColor(98, 224, 244);
    };
    const auto mouse = [&](QEvent::Type type, QPoint point,
                           Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QMouseEvent event(type, QPointF(point), QPointF(view.mapToGlobal(point)),
            type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
            modifiers);
        QApplication::sendEvent(&view, &event);
    };
    // Cue: press slightly off-center, then snap to a beat while dragging.
    mouse(QEvent::MouseButtonPress, QPoint(xAt(2) + 5, 70));
    CHECK(hasGuide(render(), 2));
    mouse(QEvent::MouseMove, QPoint(xAt(3.3), 70));
    CHECK(hasGuide(render(), 3));
    CHECK(document.file().transitionCues[0].trackBeat == 2); // not committed yet
    const auto screenshot = qgetenv("GRAVITINO_DRAG_SCREENSHOT");
    if (!screenshot.isEmpty()) CHECK(render().save(QString::fromUtf8(screenshot)));
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(3.3), 70));
    CHECK(document.file().transitionCues[0].trackBeat == 3);
    CHECK(!hasGuide(render(), 3));
    CHECK(document.undoStack()->count() == 1);
    document.undoStack()->undo();
    CHECK(document.file().transitionCues[0].trackBeat == 2);

    // Discrete action cards must themselves follow the temporary position.
    mouse(QEvent::MouseButtonPress, QPoint(xAt(3) + 4, 240));
    CHECK(hasGuide(render(), 3));
    mouse(QEvent::MouseMove, QPoint(xAt(4.4), 240));
    const QImage actionPreview = render();
    CHECK(hasGuide(actionPreview, 4));
    CHECK(actionPreview.pixelColor(xAt(4) + 4, 240) == QColor(232, 93, 117));
    CHECK(actionPreview.pixelColor(xAt(3) + 4, 240) != QColor(232, 93, 117));
    CHECK(document.file().events[0].beat == 3);
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(4.4), 240));
    CHECK(document.file().events[0].beat == 4);
    CHECK(!hasGuide(render(), 4));
    document.undoStack()->undo();

    // Automation and Option-drag bypass snapping; the guide follows the dot.
    mouse(QEvent::MouseButtonPress, QPoint(xAt(5), 303));
    mouse(QEvent::MouseMove, QPoint(xAt(7) + 7, 303), Qt::AltModifier);
    CHECK(hasGuide(render(), 7.25));
    CHECK(document.file().events[1].beat == 5);
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(7) + 7, 303));
    CHECK(document.file().events[1].beat == 7.25);
    document.undoStack()->undo();

    // Loop IN cannot cross OUT: the guide follows the clamped marker, not
    // the pointer or the requested snapped beat.
    mouse(QEvent::MouseButtonPress, QPoint(xAt(8), 70));
    mouse(QEvent::MouseMove, QPoint(xAt(12), 70));
    CHECK(hasGuide(render(), 9.75));
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(12), 70));
    CHECK(document.file().transitionLoops[0].startTrackBeat == 9.75);
    document.undoStack()->undo();

    mouse(QEvent::MouseButtonPress, QPoint(xAt(6), 10));
    mouse(QEvent::MouseMove, QPoint(xAt(7.1), 10));
    CHECK(hasGuide(render(), 7));
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(7.1), 10));
    CHECK(!hasGuide(render(), 7));
    document.undoStack()->undo();

    mouse(QEvent::MouseButtonPress, QPoint(xAt(16), 100));
    mouse(QEvent::MouseMove, QPoint(xAt(17.2), 100));
    CHECK(hasGuide(render(), 17));
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(17.2), 100));
    CHECK(!hasGuide(render(), 17));
    document.undoStack()->undo();

    // An unrolled loop contains several copies of a cue: stay on the copy
    // being dragged instead of jumping the guide back to the first pass.
    file.initialFrom.loopActive = true;
    file.initialFrom.loopStartBeat = 0;
    file.initialFrom.loopEndBeat = 4;
    file.transitionLoops.clear();
    document.reset(file);
    mouse(QEvent::MouseButtonPress, QPoint(xAt(10) + 4, 70));
    CHECK(hasGuide(render(), 10));
    mouse(QEvent::MouseMove, QPoint(xAt(11.2), 70));
    CHECK(hasGuide(render(), 11));
    CHECK(!hasGuide(render(), 3));
    mouse(QEvent::MouseButtonRelease, QPoint(xAt(11.2), 70));
    CHECK(document.file().transitionCues[0].trackBeat == 3);
    CHECK(!hasGuide(render(), 11));
    document.undoStack()->undo();
    view.close();
}

void editor_eq_gestures_stop_at_neutral_and_typed_boosts_are_preserved(QApplication& app)
{
    using namespace gvt;
    ControlBus bus;
    AudioEngine engine(&bus);
    TrackLibrary library;
    TransitionStore store;
    TransitionRecorder recorder(&bus, &engine);
    TransitionPlayer player(&bus, &engine);
    GvtFile original;
    original.name = "EQ safe editing synthetic fixture";
    original.from.title = "Synthetic outgoing";
    original.to.title = "Synthetic incoming";
    original.from.bpm = original.to.bpm = original.masterBpm = 120;
    original.from.durationSec = original.to.durationSec = 16;
    original.endBeat = 16;
    original.events = {{2, Role::FromDeck, ControlId::EqLow, 0.25, Curve::Step},
                       {8, Role::FromDeck, ControlId::EqLow, 0.5, Curve::Linear}};
    QString error;
    const QString path = store.save(original, &error);
    CHECK(!path.isEmpty());
    CHECK(loadTransitionFile(path, original, &error));
    const auto sourceBytes = [&] {
        QFile source(path);
        CHECK(source.open(QIODevice::ReadOnly));
        return source.readAll();
    };
    const QByteArray before = sourceBytes();
    TransitionEditorWindow editor(&engine, &library, &store, &recorder, &player);
    editor.openTransition(original);
    editor.resize(1100, 760);
    app.processEvents();
    auto* document = editor.findChild<TransitionEditorDocument*>();
    auto* table = editor.findChild<QTableWidget*>("transitionEditorEvents");
    auto* control = editor.findChild<QComboBox*>("transitionEditorEventControl");
    auto* value = editor.findChild<QDoubleSpinBox*>("transitionEditorEventValue");
    auto* timeline = editor.findChild<TransitionTimelineView*>();
    auto* automatic = editor.findChild<QCheckBox*>("transitionEditorAutoApplyEvent");
    CHECK(document && table && control && value && timeline && automatic);
    if (!document || !table || !control || !value || !timeline || !automatic) return;
    CHECK(automatic->isChecked());
    timeline->setSnapBeats(0);
    const auto mouse = [&](QEvent::Type type, double beat, int y) {
        const QPoint point(qRound(104 + beat * timeline->pixelsPerBeat()), y);
        sendMouse(timeline, type, point, timeline->mapToGlobal(point),
                  type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton);
    };
    const auto typeValue = [&](const QString& text) {
        auto* input = value->findChild<QLineEdit*>();
        CHECK(input);
        if (!input) return;
        input->setText(text);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(value, &enter);
    };
    for (Role role : {Role::FromDeck, Role::ToDeck}) {
        for (ControlId eq : {ControlId::EqLow, ControlId::EqMid, ControlId::EqHigh}) {
            GvtFile fixture = original;
            for (auto& event : fixture.events) { event.role = role; event.control = eq; }
            document->reset(fixture);
            table->setCurrentCell(1, 0);
            CHECK(value->value() == 0.5 && value->maximum() == 1);
            value->stepUp();
            CHECK(value->value() == 0.5 && !document->isDirty());
            value->stepDown();
            CHECK(std::fabs(value->value() - 0.49) < 1e-9);
            value->stepUp();
            value->stepUp();
            CHECK(value->value() == 0.5);
            QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
            QApplication::sendEvent(value, &up);
            CHECK(value->value() == 0.5);
            QWheelEvent wheel(QPointF(5, 5), QPointF(value->mapToGlobal(QPoint(5, 5))),
                              QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(value, &wheel);
            CHECK(value->value() == 0.5);

            // Explicit text is the opt-in to gain, and normal selection/Undo
            // must never rewrite it. Partial boosts remain expressible too.
            typeValue("1.0");
            CHECK(document->file().events[1].value == 1);
            table->setCurrentCell(0, 0);
            table->setCurrentCell(1, 0);
            CHECK(value->value() == 1);
            value->stepUp();
            CHECK(value->value() == 1);
            document->undoStack()->undo();
            CHECK(document->file().events[1].value == 0.5);
            document->undoStack()->redo();
            CHECK(document->file().events[1].value == 1);
            typeValue("0.75");
            CHECK(document->file().events[1].value == 0.75);

            // Normal lanes display 0..0.5: add/drag at the top is neutral.
            document->reset(fixture);
            mouse(QEvent::MouseButtonDblClick, 6, 267);
            CHECK(document->file().events.size() == 3);
            CHECK(document->file().events[1].value == 0.5);
            document->undoStack()->undo();
            mouse(QEvent::MouseButtonPress, 2, 302);
            mouse(QEvent::MouseMove, 3, 267);
            mouse(QEvent::MouseButtonRelease, 3, 267);
            CHECK(document->file().events[0].beat == 3);
            CHECK(document->file().events[0].value == 0.5);

            // Full-scale authored boosts remain distinct from neutral. Moving
            // one horizontally preserves gain; a vertical edit is safe again.
            fixture.events[0].value = 1;
            document->reset(fixture);
            mouse(QEvent::MouseButtonPress, 2, 273);
            mouse(QEvent::MouseMove, 3, 273);
            mouse(QEvent::MouseButtonRelease, 3, 273);
            CHECK(document->file().events[0].beat == 3);
            CHECK(document->file().events[0].value == 1);
            CHECK(document->file().events[1].value == 0.5);
            mouse(QEvent::MouseButtonPress, 3, 273);
            mouse(QEvent::MouseMove, 3, 267);
            mouse(QEvent::MouseButtonRelease, 3, 267);
            CHECK(document->file().events[0].value == 0.5);
            document->reset(fixture);
            mouse(QEvent::MouseButtonDblClick, 6, 267);
            CHECK(document->file().events[1].value == 0.5);
            CHECK(document->file().events[0].value == 1);

            // Converting a full fader/stem event to an EQ event opts into the
            // safe default, instead of silently retaining an accidental boost.
            fixture.events[0].control = ControlId::Fader;
            document->reset(fixture);
            table->setCurrentCell(0, 0);
            control->setCurrentIndex(control->findData(static_cast<int>(eq)));
            CHECK(document->file().events[0].value == 0.5);
            CHECK(document->file().events[0].control == eq);
        }

        // Both fixed LOW and assignable MID/HIGH automation controls peak at
        // neutral, while unrelated controls still reach their full range.
        const auto checkSlider = [&](QSlider* slider, ControlId id, double expected) {
            CHECK(slider);
            if (!slider) return;
            document->reset(original);
            timeline->setPlayheadBeat(4);
            slider->setValue(slider->maximum());
            QMetaObject::invokeMethod(slider, "sliderReleased", Qt::DirectConnection);
            const auto found = std::find_if(document->file().events.begin(),
                document->file().events.end(), [=](const GvtEvent& event) {
                    return event.beat == 4 && event.role == role && event.control == id;
                });
            CHECK(found != document->file().events.end());
            if (found != document->file().events.end()) CHECK(found->value == expected);
        };
        checkSlider(editor.findChild<QSlider*>(QStringLiteral("transitionEditorSlider_%1_%2")
            .arg(static_cast<int>(role)).arg(static_cast<int>(ControlId::EqLow))), ControlId::EqLow, .5);
        auto* selector = editor.findChild<QComboBox*>(QStringLiteral("transitionEditorAssignableControl_%1")
            .arg(static_cast<int>(role)));
        auto* slider = editor.findChild<QSlider*>(QStringLiteral("transitionEditorAssignableSlider_%1")
            .arg(static_cast<int>(role)));
        CHECK(selector);
        if (selector) {
            for (ControlId id : {ControlId::EqMid, ControlId::EqHigh, ControlId::FxWet, ControlId::StemVocals}) {
                selector->setCurrentIndex(selector->findData(static_cast<int>(id)));
                checkSlider(slider, id, id == ControlId::EqMid || id == ControlId::EqHigh ? .5 : 1);
            }
        }
    }
    for (ControlId id : {ControlId::Fader, ControlId::Filter, ControlId::FxWet, ControlId::StemVocals}) {
        auto fixture = original;
        for (auto& event : fixture.events) event.control = id;
        document->reset(fixture);
        table->setCurrentCell(1, 0);
        value->stepUp();
        CHECK(document->file().events[1].value == 1);
        mouse(QEvent::MouseButtonDblClick, 6, 267);
        CHECK(document->file().events[1].value == 1);
    }
    document->reset(original);
    table->setCurrentCell(1, 0);
    app.processEvents();
    const auto screenshot = qgetenv("GRAVITINO_EQ_SCREENSHOT");
    if (!screenshot.isEmpty()) CHECK(editor.grab().save(QString::fromUtf8(screenshot)));
    CHECK(sourceBytes() == before);
    CHECK(!document->isDirty());
    editor.close();
}

void deck_keyboard_shortcuts_follow_the_visible_workspace_without_stealing_typing(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus,&engine); TransitionPlayer player(&bus,&engine); MidiEngine midi(&bus,&engine);
    MainWindow window(&bus,&engine,&library,&store,&recorder,&player,&midi);
    engine.deck(0).loadTrack(makeTrack("Keyboard A","key-a"));engine.deck(1).loadTrack(makeTrack("Keyboard B","key-b"));
    window.show();window.activateWindow();window.setFocus();app.processEvents();
    int uiEvents=0;
    QObject::connect(&bus,&ControlBus::eventDispatched,&window,[&](const ControlEvent&,Origin origin){if(origin==Origin::Ui)++uiEvents;});
    auto key=[&](QWidget* recipient,int value,Qt::KeyboardModifiers modifiers=Qt::NoModifier,bool repeat=false) {
        QKeyEvent event(QEvent::KeyPress,value,modifiers,QString(QChar(value).toLower()),repeat);
        QApplication::sendEvent(recipient,&event);
    };
    key(&window,Qt::Key_E);CHECK(engine.deck(0).playing.load());CHECK(!engine.deck(1).playing.load());
    key(&window,Qt::Key_E,Qt::NoModifier,true);CHECK(engine.deck(0).playing.load());CHECK(uiEvents==1);
    key(&window,Qt::Key_E);CHECK(!engine.deck(0).playing.load());
    key(&window,Qt::Key_I);CHECK(engine.deck(1).playing.load());key(&window,Qt::Key_I);CHECK(!engine.deck(1).playing.load());
    engine.deck(0).seekSec(6);engine.deck(1).seekSec(7);
    key(&window,Qt::Key_W);CHECK(std::abs(engine.deck(0).positionSec()-2)<1e-6);
    key(&window,Qt::Key_R);CHECK(std::abs(engine.deck(0).positionSec()-6)<1e-6);
    key(&window,Qt::Key_U);CHECK(std::abs(engine.deck(1).positionSec()-3)<1e-6);
    key(&window,Qt::Key_O);CHECK(std::abs(engine.deck(1).positionSec()-7)<1e-6);
    const auto before=uiEvents;key(&window,Qt::Key_A,Qt::ControlModifier);key(&window,Qt::Key_S,Qt::ShiftModifier);CHECK(uiEvents==before);
    QLineEdit text(&window);text.show();text.setFocus();key(&text,Qt::Key_E);CHECK(text.text()=="e");CHECK(uiEvents==before);
    QDoubleSpinBox number(&window);number.show();number.setFocus();key(&number,Qt::Key_I);CHECK(uiEvents==before);
    QComboBox combo(&window);combo.addItems({"Apple","Date"});combo.show();combo.setFocus();key(&combo,Qt::Key_O);CHECK(uiEvents==before);
    QDialog other(&window);other.show();other.activateWindow();key(&other,Qt::Key_E);CHECK(uiEvents==before);other.hide();
    auto* live=window.findChild<LiveSetSession*>();auto* workspace=window.findChild<QComboBox*>("deckWorkspace");CHECK(live&&workspace);
    if(live&&workspace) {
        live->liveEngine()->deck(0).loadTrack(makeTrack("Live A","live-a"));
        live->liveEngine()->deck(1).loadTrack(makeTrack("Live B","live-b"));
        workspace->setCurrentIndex(1);window.activateWindow();window.setFocus();app.processEvents();
        key(&window,Qt::Key_E);CHECK(live->liveEngine()->deck(0).playing.load());CHECK(!engine.deck(0).playing.load());
        live->liveEngine()->deck(1).seekSec(7);key(&window,Qt::Key_U);CHECK(std::abs(live->liveEngine()->deck(1).positionSec()-3)<1e-6);
        CHECK(std::abs(engine.deck(1).positionSec()-7)<1e-6);CHECK(uiEvents==before);
        live->liveEngine()->deck(0).stop();workspace->setCurrentIndex(0);window.setFocus();app.processEvents();
    }
    struct SilentPreview : AudioPreviewSource {void read(float* p,int n) noexcept override {std::fill(p,p+2*n,0.f);}} preview;
    QString error;CHECK(engine.acquireExclusivePreview(&preview,&error));key(&window,Qt::Key_E);CHECK(!engine.deck(0).playing.load());CHECK(uiEvents==before);engine.releaseExclusivePreview(&preview);
}

void library_search_escape_and_click_away_restore_deck_hotkeys_without_clearing_the_filter(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus, &engine); TransitionPlayer player(&bus, &engine); MidiEngine midi(&bus, &engine);
    MainWindow window(&bus, &engine, &library, &store, &recorder, &player, &midi);
    auto* live = window.findChild<LiveSetSession*>();
    auto* workspace = window.findChild<QComboBox*>("deckWorkspace");
    CHECK(live && workspace); if (!live || !workspace) return;
    auto track = makeTrack("Search focus", "search-focus");
    track->hotCues[0] = .25;
    engine.deck(0).loadTrack(track);
    live->liveEngine()->deck(0).loadTrack(track);
    window.show(); window.activateWindow(); app.processEvents();
    const auto key = [&](int code, const QString& text = {}) {
        QKeyEvent event(QEvent::KeyPress, code, Qt::NoModifier, text);
        auto* focus = QApplication::focusWidget();
        QApplication::sendEvent(focus ? focus : &window, &event);
    };
    const auto mouse = [](QWidget* target, bool down) {
        const auto point = target->rect().center();
        sendMouse(target, down ? QEvent::MouseButtonPress : QEvent::MouseButtonRelease,
                  point, target->mapToGlobal(point), Qt::LeftButton,
                  down ? Qt::LeftButton : Qt::NoButton);
    };
    for (int index = 0; index < 2; ++index) {
        workspace->setCurrentIndex(index); app.processEvents();
        const auto prefix = index ? QStringLiteral("live_") : QString();
        auto* search = window.findChild<QLineEdit*>(prefix + "librarySearchField");
        auto* label = window.findChild<QLabel*>(prefix + "deck0OriginalBpm");
        auto* pad = window.findChild<QPushButton*>(prefix + "deck0PerformancePad1");
        auto* bpm = window.findChild<QLineEdit*>(prefix + "deck0BpmEdit");
        auto* tab = window.findChild<QPushButton*>(prefix + "transitionLibraryTab");
        auto* surface = window.findChild<DeckWidget*>(index ? "liveDeckWidget0" : "deckWidget0");
        CHECK(search && label && pad && bpm && tab && surface);
        if (!search || !label || !pad || !bpm || !tab || !surface) continue;
        auto& deck = (index ? live->liveEngine() : &engine)->deck(0);
        // These fixtures load directly on the engine, bypassing MainWindow's
        // normal trackChanged signal. Do not depend on a 30 Hz timer enabling
        // the BPM editor before the synthetic mouse click below.
        surface->trackChanged();
        surface->setPerformancePadMode(PerformancePadMode::HotCue);
        search->setText("Search"); search->setFocus(); search->end(false);
        key(Qt::Key_E, "e"); CHECK(search->text() == "Searche" && !deck.playing.load());
        key(Qt::Key_Escape); CHECK(!search->hasFocus() && search->text() == "Searche");
        key(Qt::Key_E); CHECK(deck.playing.load()); key(Qt::Key_E); CHECK(!deck.playing.load());

        search->setFocus(); mouse(label, true); mouse(label, false);
        CHECK(!search->hasFocus() && search->text() == "Searche");
        key(Qt::Key_E); CHECK(deck.playing.load()); key(Qt::Key_E);
        // The original click must still trigger a NoFocus performance pad.
        search->setFocus(); mouse(pad, true);
        CHECK(!search->hasFocus() && deck.previewActive());
        mouse(pad, false); CHECK(!deck.previewActive() && !deck.playing.load());
        CHECK(search->text() == "Searche");

        // Clicking inside search (or its embedded clear button) keeps typing.
        search->setFocus(); mouse(search, true); mouse(search, false);
        CHECK(search->hasFocus());
        auto* clear = search->findChild<QToolButton*>(); CHECK(clear);
        if (clear) {
            mouse(clear, true); mouse(clear, false);
            CHECK(search->hasFocus() && search->text().isEmpty());
        }
        search->setText("Kept filter");
        mouse(tab, true); mouse(tab, false);
        CHECK(tab->isChecked() && !search->hasFocus() && search->text() == "Kept filter");
        search->setFocus(); key(Qt::Key_Escape);
        CHECK(!search->hasFocus() && search->text() == "Kept filter");
        key(Qt::Key_E); CHECK(deck.playing.load()); key(Qt::Key_E);

        // Other editors still receive focus normally and keep hotkeys blocked.
        search->setFocus(); mouse(bpm, true); mouse(bpm, false);
        CHECK(bpm->hasFocus()); key(Qt::Key_E, "e"); CHECK(!deck.playing.load());
        key(Qt::Key_Escape); CHECK(bpm->hasFocus());
        bpm->setText("120"); window.setFocus();
    }
}

void keyboard_cue_pads_hold_latch_record_and_release_in_the_original_workspace(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus, &engine); TransitionPlayer player(&bus, &engine); MidiEngine midi(&bus, &engine);
    MainWindow window(&bus, &engine, &library, &store, &recorder, &player, &midi);
    const std::array tracks{makeTrack("Key cues A", "keyboard-cues-a"), makeTrack("Key cues B", "keyboard-cues-b")};
    const std::array<QString, 2> keys{"ASDFZXCV", "JKL;M,./"};
    std::array<DeckWidget*, 2> surfaces{window.findChild<DeckWidget*>("deckWidget0"), window.findChild<DeckWidget*>("deckWidget1")};
    for (int deck = 0; deck < 2; ++deck) {
        for (int pad = 0; pad < 8; ++pad) tracks[deck]->hotCues[pad] = .25 + pad;
        engine.deck(deck).loadTrack(tracks[deck]); engine.deck(deck).quantizeHotCues.store(false);
        CHECK(surfaces[deck]); if (!surfaces[deck]) return;
        surfaces[deck]->setPerformancePadMode(PerformancePadMode::HotCue);
        const auto buttons = surfaces[deck]->findChildren<QPushButton*>();
        for (bool back : {true, false}) {
            const auto key = deck == 0 ? (back ? "W" : "R") : (back ? "U" : "O");
            CHECK(std::any_of(buttons.begin(), buttons.end(), [&](const auto* button) {
                return button->toolTip().contains(back ? "Beat jump -8 beats" : "Beat jump 8 beats") &&
                    button->toolTip().endsWith(QString(": ") + key);
            }));
        }
    }
    window.show(); window.activateWindow(); window.setFocus(); app.processEvents();
    auto send = [&](int key, bool down = true, bool repeat = false, Qt::KeyboardModifiers modifiers = Qt::NoModifier, QWidget* recipient = nullptr) {
        QKeyEvent event(down ? QEvent::KeyPress : QEvent::KeyRelease, key, modifiers, QString(QChar(key).toLower()), repeat);
        QApplication::sendEvent(recipient ? recipient : &window, &event);
    };
    std::vector<ControlEvent> actions;
    QObject::connect(&bus, &ControlBus::eventDispatched, &window, [&](const ControlEvent& event, Origin origin) {
        if (origin == Origin::Ui) actions.push_back(event);
    });
    for (int deck = 0; deck < 2; ++deck) for (int pad = 0; pad < 8; ++pad) {
        actions.clear(); const int key = keys[deck][pad].unicode();
        send(key);
        CHECK(engine.deck(deck).previewActive() && engine.deck(deck).playing.load());
        CHECK(std::abs(engine.deck(deck).positionSec() - tracks[deck]->hotCues[pad]) < 1e-6);
        CHECK(!engine.deck(1 - deck).playing.load());
        const auto count = actions.size();
        send(key, true, true); send(key, false, true);
        CHECK(actions.size() == count && engine.deck(deck).previewActive());
        send(key, false, false, Qt::AltModifier); // modifier changes cannot strand a hold
        CHECK(!engine.deck(deck).playing.load() && !engine.deck(deck).previewActive());
        CHECK(actions.back().id == static_cast<ControlId>(int(ControlId::HotCue1) + pad) && actions.back().value == 0);
        auto* button = surfaces[deck]->findChild<QPushButton*>(QString("deck%1PerformancePad%2").arg(deck).arg(pad + 1));
        CHECK(button && button->toolTip().contains(QString("Keyboard: %1").arg(QChar(key))));
    }
    // Hold both decks, then latch each with its own new PLAY key. The emitted
    // gestures also remain transition-recordable, just like the mouse pads.
    recorder.start(0);
    send(Qt::Key_A); send(Qt::Key_J);
    CHECK(engine.deck(0).previewActive() && engine.deck(1).previewActive());
    send(Qt::Key_E); send(Qt::Key_I);
    CHECK(!engine.deck(0).previewActive() && !engine.deck(1).previewActive());
    send(Qt::Key_A, false); send(Qt::Key_J, false);
    CHECK(engine.deck(0).playing.load() && engine.deck(1).playing.load());
    const auto recorded = recorder.finish();
    CHECK(std::any_of(recorded.events.begin(), recorded.events.end(), [](const auto& event) {
        return event.gestureControl == ControlId::PerformancePad1 && event.value == 1;
    }));
    CHECK(std::count_if(recorded.events.begin(), recorded.events.end(), [](const auto& event) { return event.control == ControlId::Play; }) == 2);
    send(Qt::Key_E); send(Qt::Key_I);
    CHECK(!engine.deck(0).playing.load() && !engine.deck(1).playing.load());

    // A shifted punctuation key-up can have a different logical key code.
    QKeyEvent punctuationDown(QEvent::KeyPress, Qt::Key_Slash, Qt::NoModifier, 44, 44, 0, "/");
    QKeyEvent punctuationUp(QEvent::KeyRelease, Qt::Key_Question, Qt::ShiftModifier, 44, 44, 0, "?");
    QApplication::sendEvent(&window, &punctuationDown); CHECK(engine.deck(1).previewActive());
    QApplication::sendEvent(&window, &punctuationUp); CHECK(!engine.deck(1).previewActive());

    // Selected temporary CUSTOM cues use their own slots, never permanent cues.
    std::array<double, 8> starts, ends; starts.fill(-1); ends.fill(-1); starts[0] = 9.25;
    surfaces[0]->setTemporaryTransitionCues(starts, ends, {"Temporary"}, {});
    surfaces[0]->setPerformancePadMode(PerformancePadMode::Sampler);
    send(Qt::Key_A); CHECK(std::abs(engine.deck(0).positionSec() - 9.25) < 1e-6);
    send(Qt::Key_A, false); CHECK(actions.back().id == ControlId::TransitionCue1);
    CHECK(tracks[0]->hotCues[0] == .25);
    surfaces[0]->setPerformancePadMode(PerformancePadMode::HotCue);

    // Typing, dialogs and editor windows must not start pads or erase cues.
    QLineEdit search(&window); search.show(); search.setFocus(); app.processEvents();
    auto count = actions.size(); send(Qt::Key_C, true, false, Qt::NoModifier, &search);
    CHECK(search.text() == "c" && actions.size() == count);
    window.setFocus(); send(Qt::Key_A, true, false, Qt::MetaModifier);
    send(Qt::Key_S, true, false, Qt::ControlModifier); CHECK(actions.size() == count);
    QDialog dialog(&window); dialog.show(); dialog.activateWindow(); app.processEvents();
    send(Qt::Key_C, true, false, Qt::NoModifier, &dialog); CHECK(actions.size() == count);
    dialog.hide(); window.activateWindow(); window.setFocus(); app.processEvents();

    send(Qt::Key_A); CHECK(engine.deck(0).previewActive());
    search.setFocus(); app.processEvents(); CHECK(!engine.deck(0).previewActive());
    count = actions.size(); send(Qt::Key_A, false, false, Qt::NoModifier, &search); CHECK(actions.size() == count);
    window.setFocus(); send(Qt::Key_A);
    QEvent deactivate(QEvent::WindowDeactivate); QApplication::sendEvent(&window, &deactivate);
    CHECK(!engine.deck(0).previewActive()); send(Qt::Key_A, false);

    // A bank change releases the key's hold; its late key-up must not release
    // a subsequent pad press by another input device.
    send(Qt::Key_A); surfaces[0]->setPerformancePadMode(PerformancePadMode::PadFx1);
    surfaces[0]->triggerPerformancePad(PerformancePadMode::PadFx1, 0, true);
    CHECK(engine.deck(0).fxOn.load()); send(Qt::Key_A, false); CHECK(engine.deck(0).fxOn.load());
    surfaces[0]->triggerPerformancePad(PerformancePadMode::PadFx1, 0, false);
    surfaces[0]->setPerformancePadMode(PerformancePadMode::HotCue);
    surfaces[0]->triggerPerformancePad(PerformancePadMode::HotCue, 0, true);
    count = actions.size(); send(Qt::Key_A); send(Qt::Key_A, false);
    CHECK(actions.size() == count && engine.deck(0).previewActive());
    surfaces[0]->triggerPerformancePad(PerformancePadMode::HotCue, 0, false);

    send(Qt::Key_A);
    auto replacement = makeTrack("Replaced key source", "replaced-key-source"); replacement->hotCues[0] = 2;
    engine.deck(0).loadTrack(replacement); surfaces[0]->trackChanged();
    surfaces[0]->triggerPerformancePad(PerformancePadMode::HotCue, 0, true);
    send(Qt::Key_A, false); CHECK(engine.deck(0).previewActive());
    surfaces[0]->triggerPerformancePad(PerformancePadMode::HotCue, 0, false);
    engine.deck(0).loadTrack(tracks[0]); surfaces[0]->trackChanged();

    auto* live = window.findChild<LiveSetSession*>(); auto* workspace = window.findChild<QComboBox*>("deckWorkspace");
    CHECK(live && workspace);
    if (live && workspace) {
        auto track = makeTrack("Live key cue", "live-key-cue"); track->hotCues[7] = 3.25;
        live->liveEngine()->deck(1).loadTrack(track); live->liveEngine()->deck(1).quantizeHotCues.store(false);
        auto* liveSurface = window.findChild<DeckWidget*>("liveDeckWidget1"); CHECK(liveSurface);
        if (liveSurface) liveSurface->setPerformancePadMode(PerformancePadMode::HotCue);
        send(Qt::Key_A); workspace->setCurrentIndex(1);
        CHECK(!engine.deck(0).previewActive()); send(Qt::Key_A, false);
        window.setFocus(); count = actions.size(); send(Qt::Key_Slash);
        CHECK(live->liveEngine()->deck(1).previewActive());
        CHECK(std::abs(live->liveEngine()->deck(1).positionSec() - 3.25) < 1e-6);
        CHECK(actions.size() == count);
        workspace->setCurrentIndex(0); CHECK(!live->liveEngine()->deck(1).previewActive());
        window.setFocus(); send(Qt::Key_Slash, false); CHECK(!engine.deck(1).playing.load());
    }
    for (int deck = 0; deck < 2; ++deck) for (int pad = 0; pad < 8; ++pad)
        CHECK(tracks[deck]->hotCues[pad] == .25 + pad);
    struct SilentPreview : AudioPreviewSource { void read(float* p, int n) noexcept override { std::fill(p, p + n * 2, 0.f); } } preview;
    QString error; CHECK(engine.acquireExclusivePreview(&preview, &error)); count = actions.size();
    send(Qt::Key_A); send(Qt::Key_A, false); CHECK(actions.size() == count);
    engine.releaseExclusivePreview(&preview);
}

void shift_pad_keys_remove_only_the_visible_song_hot_cue_without_playing(QApplication& app)
{
    using namespace gvt;
    ControlBus bus; AudioEngine engine(&bus); TrackLibrary library; TransitionStore store;
    TransitionRecorder recorder(&bus, &engine); TransitionPlayer player(&bus, &engine); MidiEngine midi(&bus, &engine);
    MainWindow window(&bus, &engine, &library, &store, &recorder, &player, &midi);
    auto* live = window.findChild<LiveSetSession*>();
    auto* workspace = window.findChild<QComboBox*>("deckWorkspace");
    CHECK(live && workspace); if (!live || !workspace) return;
    const std::array<QString, 2> shiftedKeys{"ASDFZXCV", "JKL:M<>?"};
    std::array<std::array<TrackDataPtr, 2>, 2> tracks;
    int actions = 0;
    for (int space = 0; space < 2; ++space) {
        auto* target = space ? live->liveEngine() : &engine;
        QObject::connect(space ? live->liveBus() : &bus, &ControlBus::eventDispatched, &window,
            [&](const ControlEvent&, Origin origin) { if (origin == Origin::Ui) ++actions; });
        for (int deck = 0; deck < 2; ++deck) {
            tracks[space][deck] = makeTrack("Shift cue", QString("shift-cue-%1-%2").arg(space).arg(deck));
            for (int pad = 0; pad < 8; ++pad) tracks[space][deck]->hotCues[pad] = .25 + pad;
            target->deck(deck).loadTrack(tracks[space][deck]);
            target->deck(deck).quantizeHotCues.store(false);
            target->deck(deck).seekSec(6);
        }
    }
    window.show(); window.activateWindow(); window.setFocus(); app.processEvents();
    const auto key = [&](int code, bool down = true, Qt::KeyboardModifiers modifiers = Qt::ShiftModifier, bool repeat = false) {
        QKeyEvent event(down ? QEvent::KeyPress : QEvent::KeyRelease, code, modifiers, QString(QChar(code)), repeat);
        auto* focus = QApplication::focusWidget();
        auto* active = QApplication::activeWindow();
        QApplication::sendEvent(focus ? focus : (active ? active : &window), &event);
    };
    for (int space = 0; space < 2; ++space) {
        workspace->setCurrentIndex(space); window.setFocus(); app.processEvents();
        auto* target = space ? live->liveEngine() : &engine;
        for (int deck = 0; deck < 2; ++deck) {
            auto* surface = window.findChild<DeckWidget*>(QString(space ? "liveDeckWidget%1" : "deckWidget%1").arg(deck));
            CHECK(surface); if (!surface) continue;
            surface->setPerformancePadMode(PerformancePadMode::HotCue);
            int removals = 0;
            const auto connection = QObject::connect(surface, &DeckWidget::hotCueRemovalRequested, &window,
                [&](int, int) { ++removals; });
            for (int pad = 0; pad < 8; ++pad) {
                const auto untouchedDeck = tracks[space][1 - deck]->hotCues;
                const auto hiddenDeck = tracks[1 - space][deck]->hotCues;
                const auto beforeActions = actions;
                key(shiftedKeys[deck][pad].unicode());
                CHECK(tracks[space][deck]->hotCues[pad] == -1 && removals == pad + 1);
                CHECK(tracks[space][1 - deck]->hotCues == untouchedDeck);
                CHECK(tracks[1 - space][deck]->hotCues == hiddenDeck);
                CHECK(actions == beforeActions && !target->deck(deck).playing.load());
                CHECK(std::abs(target->deck(deck).positionSec() - 6) < 1e-6);
                key(shiftedKeys[deck][pad].unicode(), true, Qt::ShiftModifier, true);
                key(shiftedKeys[deck][pad].unicode(), false);
                CHECK(removals == pad + 1 && surface->performancePadPressedMask() == 0);
            }
            QObject::disconnect(connection);
        }
    }
    workspace->setCurrentIndex(0); window.setFocus(); app.processEvents();
    auto* surface = window.findChild<DeckWidget*>("deckWidget0"); CHECK(surface); if (!surface) return;
    tracks[0][0]->hotCues[0] = .25;
    const auto beforeActions = actions;
    // Letters typed with Shift (and other shortcut modifiers) are not cue edits.
    auto* search = window.findChild<QLineEdit*>("librarySearchField"); CHECK(search);
    if (search) {
        search->setText({}); search->setFocus(); key(Qt::Key_A);
        CHECK(search->text() == "A" && tracks[0][0]->hotCues[0] == .25);
    }
    window.setFocus();
    key(Qt::Key_A, true, Qt::ShiftModifier | Qt::ControlModifier);
    key(Qt::Key_A, true, Qt::ShiftModifier | Qt::MetaModifier);
    key(Qt::Key_E); // Shift does not play or jump either deck.
    key(Qt::Key_I);
    CHECK(actions == beforeActions && tracks[0][0]->hotCues[0] == .25);
    QDialog dialog(&window); dialog.show(); dialog.activateWindow(); app.processEvents();
    key(Qt::Key_A); CHECK(tracks[0][0]->hotCues[0] == .25);
    dialog.hide(); window.activateWindow(); window.setFocus(); app.processEvents();

    // No fallback to clearing a hidden HOT CUE when CUSTOM/FX is selected.
    std::array<double, 8> starts, ends; starts.fill(-1); ends.fill(-1); starts[0] = 4.25;
    surface->setTemporaryTransitionCues(starts, ends, {"Protected"}, {});
    for (const auto mode : {PerformancePadMode::Sampler, PerformancePadMode::PadFx1}) {
        surface->setPerformancePadMode(mode); key(Qt::Key_A);
        CHECK(tracks[0][0]->hotCues[0] == .25 && surface->performancePadPressedMask() == 0);
        CHECK(actions == beforeActions && !engine.deck(0).playing.load());
    }
    surface->setPerformancePadMode(PerformancePadMode::Sampler);
    key(Qt::Key_A, true, Qt::NoModifier);
    CHECK(engine.deck(0).previewActive() && std::abs(engine.deck(0).positionSec() - 4.25) < 1e-6);
    key(Qt::Key_A, false, Qt::NoModifier);
    surface->setPerformancePadMode(PerformancePadMode::HotCue);
    // Holding a cue, then adding Shift, must not erase it or strand preview.
    key(Qt::Key_A, true, Qt::NoModifier); key(Qt::Key_A);
    CHECK(tracks[0][0]->hotCues[0] == .25 && engine.deck(0).previewActive());
    key(Qt::Key_A, false); CHECK(!engine.deck(0).previewActive());
    struct SilentPreview : AudioPreviewSource { void read(float* p, int n) noexcept override { std::fill(p, p + n * 2, 0.f); } } preview;
    QString error; CHECK(engine.acquireExclusivePreview(&preview, &error));
    key(Qt::Key_A); CHECK(tracks[0][0]->hotCues[0] == .25);
    engine.releaseExclusivePreview(&preview);
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("GravitinoTests"));
    QCoreApplication::setApplicationName(QStringLiteral("test_ui_layout"));
    QTemporaryDir settingsDirectory;
    CHECK(settingsDirectory.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       settingsDirectory.path());
    qputenv("GRAVITINO_TRANSITIONS_DIR",
            (settingsDirectory.path() + QStringLiteral("/transitions"))
                .toUtf8());

    checkBeatSyncButtons(app);
    deck_keyboard_shortcuts_follow_the_visible_workspace_without_stealing_typing(app);
    library_search_escape_and_click_away_restore_deck_hotkeys_without_clearing_the_filter(app);
    keyboard_cue_pads_hold_latch_record_and_release_in_the_original_workspace(app);
    shift_pad_keys_remove_only_the_visible_song_hot_cue_without_playing(app);
    typed_bpm_controls_playback_without_rewriting_grids(app);
    checkCustomBankSwitching(app);
    jog_scroll_preserves_transport_and_supports_trackpads();
    custom_loop_click_jumps_back_after_out_and_replays(app);
    custom_stem_echo_records_every_action_and_restores_without_touching_song_cues(app);
    tone_slices_zoom_without_edits_and_note_ranges_copy_with_short_gates(app);
    checkVirtualKnobOrientation();
    editor_drag_guides_follow_the_marker_not_the_pointer(app);
    checkPrimeRetries(app);
    {
        const QByteArray previousDirectory = qgetenv("GRAVITINO_TRANSITIONS_DIR");
        QTemporaryDir parityDirectory;
        qputenv("GRAVITINO_TRANSITIONS_DIR", parityDirectory.path().toUtf8());
        editor_audio_matches_perform_and_explains_the_two_beat_rulers(app);
        editor_audio_matches_perform_and_explains_the_two_beat_rulers(app, true);
        editor_waits_for_the_preferred_audio_instead_of_auditioning_another_encode(app);
        editor_audio_choices_distinguish_compatible_encodes_from_new_song_variants(app);
        tone_workspace_edits_notes_without_touching_automation_or_original_files(app);
        editor_event_types_and_auto_apply_keep_the_selected_action(app);
        editor_add_loop_schedules_transport_and_undo_as_one_edit(app);
        editor_multiple_loops_are_sequenced_without_stale_exits(app);
        editor_eq_gestures_stop_at_neutral_and_typed_boosts_are_preserved(app);
        live_reload_preserves_unsaved_edits_and_running_preview(app);
        qputenv("GRAVITINO_TRANSITIONS_DIR", previousDirectory);
    }

    gvt::ControlBus bus;
    gvt::ControlId lastMousePlatterControl = gvt::ControlId::Count;
    double lastMousePlatterValue = 0.0;
    int mousePlatterTouchEvents = 0;
    QObject::connect(
        &bus, &gvt::ControlBus::eventDispatched,
        [&lastMousePlatterControl, &lastMousePlatterValue,
         &mousePlatterTouchEvents](
            const gvt::ControlEvent& event, gvt::Origin origin) {
            if (origin != gvt::Origin::Ui || event.deck != 0 ||
                (event.id != gvt::ControlId::Jog &&
                 event.id != gvt::ControlId::PlatterScratch &&
                 event.id != gvt::ControlId::PlatterTouch))
                return;
            lastMousePlatterControl = event.id;
            lastMousePlatterValue = event.value;
            if (event.id == gvt::ControlId::PlatterTouch)
                ++mousePlatterTouchEvents;
        });
    gvt::AudioEngine engine(&bus);
    gvt::TrackLibrary library;
    gvt::TransitionStore store;
    gvt::TransitionRecorder transitionRecorder(&bus, &engine);
    gvt::TransitionPlayer transitionPlayer(&bus, &engine);
    gvt::MidiEngine midi(&bus, &engine);

    gvt::GvtFile sample;
    sample.name = QStringLiteral("Progress UI fixture");
    sample.from.title = QStringLiteral("Outgoing fixture");
    sample.from.fingerprint = QStringLiteral("gvfp1:outgoing-fingerprint");
    sample.from.bpm = 120.0;
    sample.from.durationSec = 16.0;
    sample.to.title = QStringLiteral("Incoming fixture");
    sample.to.fingerprint = QStringLiteral("gvfp1:incoming-fingerprint");
    sample.to.bpm = 120.0;
    sample.to.durationSec = 16.0;
    sample.anchorFromBeat = 100.0;
    sample.anchorToBeat = 200.0;
    sample.masterBpm = 120.0;
    sample.initialComplete = true;
    sample.initialFrom.captured = true;
    sample.initialFrom.fader = 0.25;
    sample.initialFrom.eqHigh = 0.8;
    sample.initialFrom.quantizeCaptured = true;
    sample.initialFrom.quantize = false;
    sample.initialTo.captured = true;
    sample.events = {
        {2.0, gvt::Role::ToDeck, gvt::ControlId::Play, 1.0,
         gvt::Curve::Step},
        {4.0, gvt::Role::Mixer, gvt::ControlId::Crossfader, 1.0,
         gvt::Curve::Step},
    };
    sample.endBeat = 8.0;
    sample.requirements = {QStringLiteral("timeline.v1"),
                           QStringLiteral("timeline-end.v1")};
    QString saveError;
    const QString portableSamplePath = store.save(sample, &saveError);
    CHECK(!portableSamplePath.isEmpty());
    const QString legacyPath = store.directory() +
        QStringLiteral("/progress-ui-fixture.gvt");
    CHECK(gvtSaveFile(sample, legacyPath, &saveError));
    store.reload();
    CHECK(store.all().size() == 2);

    // The editor's typed working document is undoable and delegates final
    // schema/reference validation to the normal safe portable reader.
    {
        gvt::TransitionEditorDocument document;
        document.reset(sample);
        CHECK(!document.isDirty());
        CHECK(document.validationErrors().isEmpty());
        document.mutate(QStringLiteral("shorten end"), [](gvt::GvtFile& file) {
            file.endBeat = 3.0;
        });
        CHECK(document.isDirty());
        CHECK(document.validationErrors().isEmpty());
        document.undoStack()->undo();
        CHECK(document.validationErrors().isEmpty());
        CHECK(!document.isDirty());
        document.mutate(QStringLiteral("broken semantic reference"),
                        [](gvt::GvtFile& file) {
            file.events.front().role = gvt::Role::ToDeck;
            file.events.front().control = gvt::ControlId::TransitionCue1;
            file.events.front().cueId = QStringLiteral("missing-cue");
        });
        CHECK(document.validationErrors().join(QStringLiteral(" ")).contains(
            QStringLiteral("unknown cue"), Qt::CaseInsensitive));
    }
    auto outgoingTrack =
        makeTrack(sample.from.title, sample.from.fingerprint);
    outgoingTrack->firstBeatSec = 0.5;
    outgoingTrack->canonicalBeatOffset = 0.25;
    engine.deck(0).loadTrack(outgoingTrack);
    engine.deck(1).loadTrack(
        makeTrack(sample.to.title, sample.to.fingerprint));
    engine.deck(0).tempoRatio.store(0.98);
    engine.deck(0).track()->hotCues[0] = 1.0;

    {
        gvt::MainWindow window(&bus, &engine, &library, &store,
                               &transitionRecorder, &transitionPlayer, &midi);
        auto* workspace=window.findChild<QComboBox*>("deckWorkspace");
        auto* live=window.findChild<gvt::LiveSetSession*>();
        CHECK(workspace && live);
        auto* plannerButton=window.findChild<QPushButton*>("setPlannerButton");
        CHECK(plannerButton);
        CHECK(window.findChild<QPushButton*>("live_setPlannerButton"));
        if(plannerButton){
            const auto position=engine.deck(0).positionSec();
            plannerButton->click();app.processEvents();
            auto* planner=window.findChild<gvt::SetPlannerWindow*>();
            CHECK(planner && planner->isVisible());
            CHECK(engine.deck(0).positionSec()==position);
            CHECK(!live->running());
            if(planner)planner->close();
        }
        if(workspace && live) {
            const auto prepPosition=engine.deck(0).positionSec();
            bus.dispatch({0,gvt::ControlId::Fader,.71},gvt::Origin::Ui);
            live->liveEngine()->deck(0).loadTrack(makeTrack("Live only","live-only"));
            live->liveBus()->dispatch({0,gvt::ControlId::Fader,.23},gvt::Origin::System);
            live->liveEngine()->deck(0).seekSec(3);
            workspace->setCurrentIndex(1); app.processEvents();
            CHECK(midi.pendingTakeovers().empty()); // no physical controller, no pickup gate
            CHECK(window.findChild<gvt::DeckWidget*>("liveDeckWidget0"));
            CHECK(engine.deck(0).positionSec()==prepPosition);
            CHECK(std::abs(engine.deck(0).fader.load()-.71)<.001);
            workspace->setCurrentIndex(0); app.processEvents();
            CHECK(live->liveEngine()->deck(0).positionSec()==3);
            CHECK(std::abs(live->liveEngine()->deck(0).fader.load()-.23)<.001);
            // A real queued recipe projects the same human/annotated cues onto
            // the live overview and detailed waveforms, independently of prep.
            QTemporaryDir liveDirectory;
            auto queued=setFixtureRequest(liveDirectory.path()); queued.transitions.resize(1);
            queued.transitions[0].cues.push_back({1.0,"Live cue fixture"});
            QString liveError;
            CHECK(live->start(queued,&liveError));
            QElapsedTimer deadline; deadline.start();
            while(live->status().contains("Loading") && deadline.elapsed()<5000) {
                app.processEvents(); QThread::msleep(1);
            }
            CHECK(live->currentTransition());
            const auto projected=gvt::TransitionPanel::waveformCues(queued.transitions[0],
                {live->transitionTrack(0),live->transitionTrack(1)},0);
            CHECK(projected[0].labels.join(" ").contains("Live cue fixture"));
            CHECK(projected[1].labels.join(" ").contains("Live cue fixture"));
            CHECK(projected[0].seconds.contains(4.5));
            CHECK(projected[1].seconds.contains(1.5));
            workspace->setCurrentIndex(1); window.resize(1200,720); window.show(); app.processEvents();
            live->liveEngine()->deck(0).seekSec(3.5);
            auto* liveWave=window.findChild<gvt::DetailWaveformView*>("live_detailWaveformView");
            auto* liveDeck=window.findChild<gvt::DeckWidget*>("liveDeckWidget0");
            auto* overview=liveDeck->findChild<gvt::WaveformView*>();
            CHECK(liveWave && overview);
            CHECK(window.findChild<QLabel*>("liveTransitionStatus")->text().contains("Transition at beat"));
            if(liveWave && overview) {
                live->transitionMarkersChanged();
                const auto detailWithCues=liveWave->grab().toImage();
                const auto overviewWithCues=overview->grab().toImage();
                liveWave->setTransitionEntry(0,-1); liveWave->setTransitionCues(0,{},{});
                liveDeck->setTransitionEntry(-1); liveDeck->setTransitionCues({},{});
                CHECK(liveWave->grab().toImage()!=detailWithCues);
                CHECK(overview->grab().toImage()!=overviewWithCues);
                live->transitionMarkersChanged();
                CHECK(liveWave->grab().toImage()==detailWithCues);
                CHECK(overview->grab().toImage()==overviewWithCues);
            }
            live->stop(); CHECK(live->leave(&liveError));
            CHECK(window.findChild<QLabel*>("liveTransitionStatus")->text().isEmpty());
            workspace->setCurrentIndex(0); app.processEvents();
            CHECK(engine.deck(0).positionSec()==prepPosition);
        }
        auto* libraryToggle = window.findChild<QPushButton*>(
            QStringLiteral("libraryVisibilityToggle"));
        CHECK(libraryToggle != nullptr);
        CHECK(libraryToggle && window.statusBar()->isAncestorOf(libraryToggle));
        CHECK(window.findChild<QPushButton*>(
                  QStringLiteral("masterRecordButton")) == nullptr);
        auto* libraryPanel = window.findChild<gvt::LibraryWidget*>("libraryWidget");
        auto* crateTree = window.findChild<QTreeWidget*>(
            QStringLiteral("libraryCrateTree"));
        auto* trackTable = window.findChild<QTableView*>(
            QStringLiteral("trackLibraryTable"));
        auto* recommendedFilter = window.findChild<QCheckBox*>(
            QStringLiteral("recommendedLibraryFilter"));
        auto* hardwareStatus = window.findChild<QLabel*>(
            QStringLiteral("hardwareSyncStatus"));
        auto* showHardware = window.findChild<QCheckBox*>(
            QStringLiteral("showHardwareState"));
        auto* getHardwareState = window.findChild<QPushButton*>(
            QStringLiteral("getHardwareState"));
        auto* freezeHardware = window.findChild<QCheckBox*>(
            QStringLiteral("freezeHardwareInput"));
        auto* liveHardwareStatus=window.findChild<QLabel*>("liveHardwareSyncStatus");
        auto* liveShowHardware=window.findChild<QCheckBox*>("liveShowHardwareState");
        auto* liveFreezeHardware=window.findChild<QCheckBox*>("liveFreezeHardwareInput");
        auto* liveGetHardware=window.findChild<QPushButton*>("liveGetHardwareState");
        auto* tutorView = window.findChild<QPushButton*>(
            QStringLiteral("transitionTutorView"));
        window.resize(1200, 720);
        window.show();
        app.processEvents();
        auto* prepDeck=window.findChild<gvt::DeckWidget*>("deckWidget0");
        CHECK(prepDeck && prepDeck->height()>=prepDeck->minimumSizeHint().height());
        CHECK(libraryPanel != nullptr);
        CHECK(crateTree != nullptr);
        CHECK(recommendedFilter != nullptr);
        CHECK(recommendedFilter && recommendedFilter->isChecked());
        CHECK(hardwareStatus != nullptr);
        CHECK(hardwareStatus && hardwareStatus->text() ==
                                    QStringLiteral("HW UNKNOWN"));
        CHECK(showHardware != nullptr);
        CHECK(showHardware && showHardware->isChecked());
        CHECK(showHardware && !showHardware->isEnabled());
        CHECK(getHardwareState != nullptr);
        CHECK(getHardwareState && !getHardwareState->isEnabled());
        CHECK(freezeHardware != nullptr);
        CHECK(freezeHardware && !freezeHardware->isChecked());
        CHECK(freezeHardware && !freezeHardware->isEnabled());
        CHECK(liveHardwareStatus&&liveHardwareStatus->text()==hardwareStatus->text());
        CHECK(liveShowHardware&&liveShowHardware->isChecked()&&!liveShowHardware->isEnabled());
        CHECK(liveFreezeHardware&&!liveFreezeHardware->isChecked()&&!liveFreezeHardware->isEnabled());
        CHECK(liveGetHardware&&!liveGetHardware->isEnabled());
        CHECK(tutorView != nullptr);

        CHECK(QMetaObject::invokeMethod(
            &window, "onMidiConnection", Qt::DirectConnection,
            Q_ARG(bool, true),
            Q_ARG(QString, QStringLiteral("Test FLX4"))));
        CHECK(showHardware && showHardware->isEnabled());
        CHECK(getHardwareState && getHardwareState->isEnabled());
        CHECK(freezeHardware && freezeHardware->isEnabled());
        CHECK(liveShowHardware&&liveShowHardware->isEnabled());CHECK(liveGetHardware&&liveGetHardware->isEnabled());
        CHECK(liveFreezeHardware&&liveFreezeHardware->isEnabled());
        auto* hardwareWorkspace=window.findChild<QComboBox*>("deckWorkspace");CHECK(hardwareWorkspace);
        if(hardwareWorkspace)hardwareWorkspace->setCurrentIndex(1);app.processEvents();
        CHECK(liveShowHardware&&liveShowHardware->isVisible());CHECK(showHardware&&!showHardware->isVisible());
        if(liveShowHardware)liveShowHardware->click();CHECK(showHardware&&!showHardware->isChecked());
        if(liveShowHardware)liveShowHardware->click();CHECK(showHardware&&showHardware->isChecked());
        if(liveFreezeHardware)liveFreezeHardware->click();CHECK(midi.hardwareInputFrozen());CHECK(freezeHardware&&freezeHardware->isChecked());
        if(liveFreezeHardware)liveFreezeHardware->click();CHECK(!midi.hardwareInputFrozen());CHECK(freezeHardware&&!freezeHardware->isChecked());
        if(hardwareWorkspace)hardwareWorkspace->setCurrentIndex(0);app.processEvents();

        // Manual freeze is session state, survives the no-controller state,
        // and prevents opening Tutor until explicitly cleared. While Tutor
        // is open, the freeze control itself cannot be enabled.
        if (freezeHardware) freezeHardware->click();
        CHECK(midi.hardwareInputFrozen());
        CHECK(hardwareStatus && hardwareStatus->text().contains(
                                     QStringLiteral("FROZEN")));
        if (tutorView) tutorView->click();
        CHECK(tutorView && !tutorView->isChecked());
        if (freezeHardware) freezeHardware->click();
        CHECK(!midi.hardwareInputFrozen());
        // WET is on each deck, unlike the EQ/fader controls in the mixer.
        // Unfreezing must make its pending hardware pickup visible there.
        for (auto* deckWidget : window.findChildren<gvt::DeckWidget*>()) {
            if(deckWidget->objectName().startsWith("live")) continue;
            QWidget* wet = deckWidget->controlWidget(gvt::ControlId::FxWet);
            CHECK(wet != nullptr);
            QWidget* pickup = wet ? wet->findChild<QWidget*>(
                QStringLiteral("pickupTargetOverlay")) : nullptr;
            CHECK(pickup && pickup->isVisible());
            CHECK(pickup && pickup->geometry() == wet->rect());
        }
        if (tutorView) tutorView->click();
        CHECK(tutorView && tutorView->isChecked());
        CHECK(freezeHardware && !freezeHardware->isEnabled());
        CHECK(liveFreezeHardware&&!liveFreezeHardware->isEnabled());
        auto* tutorialSurface =
            window.findChild<gvt::Flx4TutorialWidget*>();
        CHECK(tutorialSurface != nullptr);
        if (tutorialSurface) {
            for (int deck = 0; deck < 2; ++deck) {
                const QRectF shift = tutorialSurface
                    ->property(deck == 0 ? "deck0ShiftRect"
                                         : "deck1ShiftRect").toRectF();
                const QRectF cue = tutorialSurface
                    ->property(deck == 0 ? "deck0CueRect"
                                         : "deck1CueRect").toRectF();
                const QRectF play = tutorialSurface
                    ->property(deck == 0 ? "deck0PlayRect"
                                         : "deck1PlayRect").toRectF();
                CHECK(shift.center().x() == cue.center().x());
                CHECK(cue.center().x() == play.center().x());
                CHECK(shift.bottom() < cue.top());
                CHECK(cue.bottom() < play.top());
                CHECK(shift.width() < cue.width());
                CHECK(cue.width() < play.width());
            }
            CHECK(!tutorialSurface->property("vinylModeDrawn").toBool());
        }
        if (tutorView) tutorView->click();
        CHECK(tutorView && !tutorView->isChecked());
        CHECK(freezeHardware && freezeHardware->isEnabled());
        CHECK(QMetaObject::invokeMethod(
            &window, "onMidiConnection", Qt::DirectConnection,
            Q_ARG(bool, false), Q_ARG(QString, QString())));
        CHECK(showHardware && !showHardware->isEnabled());
        CHECK(getHardwareState && !getHardwareState->isEnabled());
        CHECK(freezeHardware && !freezeHardware->isEnabled());
        CHECK(liveShowHardware&&!liveShowHardware->isEnabled());CHECK(liveGetHardware&&!liveGetHardware->isEnabled());
        CHECK(crateTree && crateTree->topLevelItemCount() >= 2);
        CHECK(crateTree &&
              crateTree->topLevelItem(1)->text(0).startsWith(
                  QStringLiteral("Undone")));
        CHECK(crateTree && crateTree->property("undoneCount").toInt() == 0);
        auto* trackProxy = trackTable
            ? qobject_cast<QSortFilterProxyModel*>(trackTable->model())
            : nullptr;
        CHECK(trackProxy != nullptr);
        CHECK(trackProxy && trackProxy->sortRole() == Qt::UserRole);
        CHECK(libraryPanel && !libraryPanel->isHidden());
        if (libraryToggle) libraryToggle->click();
        CHECK(libraryPanel && libraryPanel->isHidden());
        CHECK(libraryToggle && libraryToggle->text().contains(
                                   QStringLiteral("SHOW LIBRARY")));
        if (libraryToggle) libraryToggle->click();
        CHECK(libraryPanel && !libraryPanel->isHidden());
        CHECK(libraryToggle && libraryToggle->text().contains(
                                   QStringLiteral("HIDE LIBRARY")));
        auto* transitionTab = window.findChild<QPushButton*>(
            QStringLiteral("transitionLibraryTab"));
        auto* newTransition = window.findChild<QPushButton*>(
            QStringLiteral("newTransitionButton"));
        auto* transitionGraph = window.findChild<QPushButton*>(
            QStringLiteral("transitionGraphButton"));
        auto* librarySearch = window.findChild<QLineEdit*>(
            QStringLiteral("librarySearchField"));
        auto* legacyFilter = window.findChild<QCheckBox*>(
            QStringLiteral("legacyTransitionFilter"));
        auto* portableFilter = window.findChild<QCheckBox*>(
            QStringLiteral("portableTransitionFilter"));
        auto* transitionTable = window.findChild<QTableView*>(
            QStringLiteral("transitionLibraryTable"));
        CHECK(transitionTab != nullptr);
        CHECK(newTransition != nullptr);
        CHECK(transitionGraph != nullptr);
        CHECK(librarySearch != nullptr);
        CHECK(legacyFilter != nullptr);
        CHECK(portableFilter != nullptr);
        CHECK(transitionTable != nullptr);
        if (transitionTab) transitionTab->click();
        app.processEvents();
        CHECK(legacyFilter && legacyFilter->isVisible());
        CHECK(portableFilter && portableFilter->isVisible());
        CHECK(transitionGraph && transitionGraph->isVisible());
        const int graphRight = transitionGraph
                                   ? transitionGraph
                                         ->mapTo(&window,
                                                 transitionGraph->rect().topRight())
                                         .x()
                                   : 0;
        const int graphLeft = transitionGraph
                                  ? transitionGraph
                                        ->mapTo(&window,
                                                transitionGraph->rect().topLeft())
                                        .x()
                                  : 0;
        const int searchRight = librarySearch
                                    ? librarySearch
                                          ->mapTo(&window,
                                                  librarySearch->rect().topRight())
                                          .x()
                                    : 0;
        const int newLeft = newTransition
                                ? newTransition
                                      ->mapTo(&window,
                                              newTransition->rect().topLeft())
                                      .x()
                                : 0;
        CHECK(transitionGraph && newTransition && graphRight <= newLeft);
        CHECK(librarySearch && transitionGraph && searchRight <= graphLeft);
        CHECK(legacyFilter && !legacyFilter->isChecked());
        CHECK(portableFilter && portableFilter->isChecked());
        CHECK(transitionTable && transitionTable->model()->rowCount() == 1);
        if (legacyFilter) legacyFilter->setChecked(true);
        CHECK(transitionTable && transitionTable->model()->rowCount() == 2);
        if (portableFilter) portableFilter->setChecked(false);
        CHECK(transitionTable && transitionTable->model()->rowCount() == 1);
        if (legacyFilter) legacyFilter->setChecked(false);
        CHECK(transitionTable && transitionTable->model()->rowCount() == 0);
        if (portableFilter) portableFilter->setChecked(true);
        CHECK(transitionTable && transitionTable->model()->rowCount() == 1);

        // The graph button consumes chrome-row search space immediately to
        // the left of New and opens a distinct force-directed planning window.
        if (transitionGraph) transitionGraph->click();
        app.processEvents();
        auto* graphWindow = window.findChild<QWidget*>(
            QStringLiteral("transitionGraphWindow"));
        auto* graphCanvas = graphWindow
            ? graphWindow->findChild<QWidget*>(
                  QStringLiteral("transitionGraphCanvas"))
            : nullptr;
        auto* graphZoom = graphWindow
            ? graphWindow->findChild<QSlider*>(
                  QStringLiteral("transitionGraphZoomSlider"))
            : nullptr;
        CHECK(graphWindow != nullptr);
        CHECK(graphWindow && graphWindow->isWindow());
        CHECK(graphWindow && graphWindow->isVisible());
        CHECK(graphCanvas != nullptr);
        CHECK(graphZoom != nullptr);
        CHECK(graphZoom && graphZoom->value() == 100);
        CHECK(graphZoom && graphZoom->minimum() == 35);
        CHECK(graphZoom && graphZoom->maximum() == 250);
        CHECK(graphCanvas && graphCanvas->property("nodeCount").toInt() == 2);
        CHECK(graphCanvas && graphCanvas->property("edgeCount").toInt() == 2);
        CHECK(graphCanvas &&
              graphCanvas->property("edgeLabelCount").toInt() == 2);
        CHECK(graphCanvas &&
              graphCanvas->property("currentDeckANode").toInt() == 0);
        CHECK(graphCanvas &&
              graphCanvas->property("currentDeckBNode").toInt() == 1);
        if (graphZoom) graphZoom->setValue(150);
        app.processEvents();
        CHECK(graphCanvas &&
              graphCanvas->property("zoomPercent").toInt() == 150);
        if (graphCanvas) {
            const QPoint nodeCenter =
                graphCanvas->property("node0Center").toPointF().toPoint();
            sendMouse(graphCanvas, QEvent::MouseMove, nodeCenter,
                      graphCanvas->mapToGlobal(nodeCenter), Qt::NoButton,
                      Qt::NoButton);
            app.processEvents();
            CHECK(graphCanvas->property("hoveredNodeIndex").toInt() == 0);
            CHECK(graphCanvas->property("hoverRouteNodeCount").toInt() == 2);
            CHECK(graphCanvas->property("hoverRouteDurationSeconds")
                      .toDouble() > 0.0);

            // Exercise real drag event paths. In particular, these must not
            // ask macOS to synthesize a new Qt cursor at mouse-down time.
            const QPoint draggedCenter = nodeCenter + QPoint(36, 24);
            sendMouse(graphCanvas, QEvent::MouseButtonPress, nodeCenter,
                      graphCanvas->mapToGlobal(nodeCenter), Qt::LeftButton,
                      Qt::LeftButton);
            sendMouse(graphCanvas, QEvent::MouseMove, draggedCenter,
                      graphCanvas->mapToGlobal(draggedCenter), Qt::NoButton,
                      Qt::LeftButton);
            sendMouse(graphCanvas, QEvent::MouseButtonRelease, draggedCenter,
                      graphCanvas->mapToGlobal(draggedCenter), Qt::LeftButton,
                      Qt::NoButton);
            app.processEvents();
            const QPoint movedCenter =
                graphCanvas->property("node0Center").toPointF().toPoint();
            CHECK((movedCenter - nodeCenter).manhattanLength() > 10);

            const QPoint emptyStart(8, graphCanvas->height() - 8);
            const QPoint emptyEnd = emptyStart + QPoint(28, -18);
            const QPointF oldPan = graphCanvas->property("panOffset").toPointF();
            sendMouse(graphCanvas, QEvent::MouseButtonPress, emptyStart,
                      graphCanvas->mapToGlobal(emptyStart), Qt::LeftButton,
                      Qt::LeftButton);
            sendMouse(graphCanvas, QEvent::MouseMove, emptyEnd,
                      graphCanvas->mapToGlobal(emptyEnd), Qt::NoButton,
                      Qt::LeftButton);
            sendMouse(graphCanvas, QEvent::MouseButtonRelease, emptyEnd,
                      graphCanvas->mapToGlobal(emptyEnd), Qt::LeftButton,
                      Qt::NoButton);
            CHECK(graphCanvas->property("panOffset").toPointF() != oldPan);
        }
        if (graphWindow) graphWindow->close();
        auto* midiStatus = window.findChild<QLabel*>(
            QStringLiteral("midiConnectionStatus"));
        CHECK(midiStatus != nullptr);
        const int libraryRight = libraryToggle
                                     ? libraryToggle
                                           ->mapTo(window.statusBar(),
                                                   libraryToggle->rect().topRight())
                                           .x()
                                     : 0;
        const int midiLeft = midiStatus
                                 ? midiStatus
                                       ->mapTo(window.statusBar(),
                                               midiStatus->rect().topLeft())
                                       .x()
                                 : 0;
        CHECK(libraryToggle && midiStatus && libraryRight <= midiLeft);
        window.statusBar()->showMessage(
            QStringLiteral("Tutor view opened — temporary status text"));
        app.processEvents();
        CHECK(libraryToggle && libraryToggle->isVisible());
        window.statusBar()->clearMessage();

        // A mouse can reproduce the controller's HOT CUE hold + PLAY latch:
        // press a mapped pad, drag onto PLAY, then release there.
        auto* pad = window.findChild<QPushButton*>(
            QStringLiteral("deck0PerformancePad1"));
        auto* play = window.findChild<QPushButton*>(
            QStringLiteral("deck0PlayButton"));
        auto* wheel = window.findChild<QWidget*>(
            QStringLiteral("deck0JogWheel"));
        auto* deckPanel = window.findChild<QWidget*>(
            QStringLiteral("deckWidget0"));
        auto* beatCounter = window.findChild<QLabel*>(
            QStringLiteral("deck0BeatCounter"));
        auto* customMode = window.findChild<QPushButton*>(
            QStringLiteral("deck0PerformanceModesampler"));
        auto* hotCueMode = window.findChild<QPushButton*>(
            QStringLiteral("deck0PerformanceModehotCue"));
        auto* padFeedback = window.findChild<QLabel*>(
            QStringLiteral("deck0PadFeedback"));
        auto* loopIn = window.findChild<QPushButton*>(
            QStringLiteral("deck0LoopInButton"));
        CHECK(pad != nullptr);
        CHECK(play != nullptr);
        CHECK(wheel != nullptr);
        CHECK(deckPanel != nullptr);
        CHECK(beatCounter != nullptr);
        CHECK(customMode != nullptr);
        CHECK(hotCueMode != nullptr);
        CHECK(padFeedback != nullptr);
        CHECK(loopIn != nullptr);

        // Setup guidance carries exact target geometry for the tempo slider,
        // a channel fader, a centered dial, and a discrete state control.
        auto* setupTransitionPanel =
            window.findChild<gvt::TransitionPanel*>();
        CHECK(setupTransitionPanel != nullptr);
        if (setupTransitionPanel)
            setupTransitionPanel->selectTransitionFile(portableSamplePath);
        app.processEvents();
        const QList<QWidget*> setupTargets =
            window.findChildren<QWidget*>(QStringLiteral("setupTargetOverlay"));
        CHECK(setupTargets.size() >= 4);
        auto hasSetupTarget = [&setupTargets](QWidget* parent, double fraction,
                                               const QString& tooltipPart) {
            return std::any_of(
                setupTargets.begin(), setupTargets.end(),
                [=](QWidget* overlay) {
                    return overlay && overlay->parentWidget() == parent &&
                           std::fabs(overlay->property("targetFraction")
                                         .toDouble() - fraction) < 0.02 &&
                           overlay->property("targetText").toString().contains(
                               tooltipPart);
                });
        };
        auto* typedDeckPanel = qobject_cast<gvt::DeckWidget*>(deckPanel);
        auto* mixerPanel = window.findChild<gvt::MixerWidget*>("mixerWidget");
        CHECK(typedDeckPanel != nullptr);
        CHECK(mixerPanel != nullptr);
        CHECK(typedDeckPanel && hasSetupTarget(
                  typedDeckPanel->controlWidget(gvt::ControlId::Tempo), 0.5,
                  QStringLiteral("×1.000")));
        CHECK(mixerPanel && hasSetupTarget(
                  mixerPanel->controlWidget(0, gvt::ControlId::Fader),
                  0.25, QStringLiteral("25.0%")));
        CHECK(mixerPanel && hasSetupTarget(
                  mixerPanel->controlWidget(0, gvt::ControlId::EqHigh),
                  0.8, QStringLiteral("80.0%")));
        CHECK(typedDeckPanel && hasSetupTarget(
                  typedDeckPanel->controlWidget(gvt::ControlId::Quantize),
                  0.0, QStringLiteral("Off")));

        // An unchanged PRIME tempo target must be reprojected as soon as the
        // range changes, including when it was clipped at either old limit.
        for (int deckIndex : {0, 1}) {
            auto* deckWidget = window.findChild<gvt::DeckWidget*>(
                QStringLiteral("deckWidget%1").arg(deckIndex));
            auto* range = window.findChild<QToolButton*>(
                QStringLiteral("deck%1TempoRange").arg(deckIndex));
            CHECK(deckWidget && range && range->menu());
            if (!deckWidget || !range || !range->menu()) continue;
            const double initialRange = engine.deck(deckIndex).tempoRange.load();
            const double initialRatio = engine.deck(deckIndex).tempoRatio.load();
            bus.dispatch({deckIndex, gvt::ControlId::TempoRange, 0.08}, gvt::Origin::Ui);
            const QList<gvt::ControlEvent> targets {
                {deckIndex, gvt::ControlId::Tempo, deckIndex == 0 ? 1.12 : 0.88}};
            CHECK(QMetaObject::invokeMethod(
                &window, "refreshSetupMismatchUi", Qt::DirectConnection,
                Q_ARG(QList<gvt::ControlEvent>, targets)));
            auto targetFraction = [&] {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                const auto overlays = deckWidget->controlWidget(gvt::ControlId::Tempo)
                    ->findChildren<QWidget*>(QStringLiteral("setupTargetOverlay"));
                CHECK(overlays.size() == 1);
                return overlays.isEmpty() ? -1.0
                    : overlays.front()->property("targetFraction").toDouble();
            };
            CHECK(std::fabs(targetFraction() - (deckIndex == 0 ? 1.0 : 0.0)) < 0.001);
            // Exercise the actual range-menu action, then a hardware event.
            for (auto* action : range->menu()->actions())
                if (std::fabs(action->data().toDouble() - 0.16) < 1.0e-9)
                    action->trigger();
            CHECK(std::fabs(targetFraction() - (deckIndex == 0 ? 0.875 : 0.125)) < 0.001);
            bus.dispatch({deckIndex, gvt::ControlId::TempoRange, 0.5}, gvt::Origin::Midi);
            CHECK(std::fabs(targetFraction() - (deckIndex == 0 ? 0.62 : 0.38)) < 0.001);
            CHECK(engine.deck(deckIndex).tempoRatio.load() == initialRatio);
            bus.dispatch({deckIndex, gvt::ControlId::TempoRange, initialRange}, gvt::Origin::Ui);
        }
        const QList<gvt::ControlEvent> noTargets;
        CHECK(QMetaObject::invokeMethod(
            &window, "refreshSetupMismatchUi", Qt::DirectConnection,
            Q_ARG(QList<gvt::ControlEvent>, noTargets)));
        engine.deck(0).tempoRatio.store(1.0);

        // The beat counter uses the same canonical grid (including the local
        // catalog offset) that portable transition coordinates use.
        engine.deck(0).seekSec(1.1);
        CHECK(deckPanel && QMetaObject::invokeMethod(
              deckPanel, "refresh", Qt::DirectConnection));
        CHECK(beatCounter && beatCounter->text() == QStringLiteral("BEAT 1.45"));
        engine.deck(0).seekSec(0.125);
        CHECK(deckPanel && QMetaObject::invokeMethod(
              deckPanel, "refresh", Qt::DirectConnection));
        CHECK(beatCounter && beatCounter->text() == QStringLiteral("BEAT -0.50"));
        outgoingTrack->bpm = 0.0;
        CHECK(deckPanel && QMetaObject::invokeMethod(
              deckPanel, "refresh", Qt::DirectConnection));
        CHECK(beatCounter && beatCounter->text() == QStringLiteral("BEAT —"));
        outgoingTrack->bpm = 120.0;

        // A transient, deliberately long CUSTOM hint is constrained to the
        // existing feedback row and cannot widen the deck or move controls.
        if (deckPanel && customMode && padFeedback && loopIn) {
            const int widthBefore = deckPanel->sizeHint().width();
            const QPoint loopBefore = loopIn->mapTo(deckPanel, QPoint());
            customMode->click();
            app.processEvents();
            CHECK(padFeedback->toolTip().contains(QStringLiteral("CUSTOM")));
            CHECK(deckPanel->sizeHint().width() == widthBefore);
            CHECK(loopIn->mapTo(deckPanel, QPoint()) == loopBefore);
            if (hotCueMode) hotCueMode->click();
        }

        engine.deck(0).stop();
        engine.deck(0).seekSec(0.25);
        app.processEvents();
        if (pad && play) {
            const QPoint padLocal = pad->rect().center();
            const QPoint padGlobal = pad->mapToGlobal(padLocal);
            sendMouse(pad, QEvent::MouseButtonPress, padLocal, padGlobal,
                      Qt::LeftButton, Qt::LeftButton);
            CHECK(engine.deck(0).previewActive());
            const QPoint playGlobal = play->mapToGlobal(play->rect().center());
            const QPoint overPlay = pad->mapFromGlobal(playGlobal);
            sendMouse(pad, QEvent::MouseMove, overPlay, playGlobal,
                      Qt::NoButton, Qt::LeftButton);
            CHECK(play->property("hotCueDropTarget").toBool());
            sendMouse(pad, QEvent::MouseButtonRelease, overPlay, playGlobal,
                      Qt::LeftButton, Qt::NoButton);
            CHECK(!engine.deck(0).previewActive());
            CHECK(engine.deck(0).playing.load());
            CHECK(!play->property("hotCueDropTarget").toBool());

            // Releasing on the pad retains ordinary momentary-preview
            // behavior; only a drop over PLAY latches it.
            engine.deck(0).stop();
            engine.deck(0).seekSec(0.25);
            sendMouse(pad, QEvent::MouseButtonPress, padLocal, padGlobal,
                      Qt::LeftButton, Qt::LeftButton);
            CHECK(engine.deck(0).previewActive());
            sendMouse(pad, QEvent::MouseButtonRelease, padLocal, padGlobal,
                      Qt::LeftButton, Qt::NoButton);
            CHECK(!engine.deck(0).previewActive());
            CHECK(!engine.deck(0).playing.load());
        }

        // While playing, bottom-left is forward and top-right is backward.
        // Projection is incremental, so reversing within one drag reverses
        // naturally; movement on the perpendicular diagonal is ignored.
        if (wheel) {
            engine.deck(0).seekSec(1.0);
            engine.deck(0).play();
            const QPoint center = wheel->rect().center();
            const QPoint bottomLeft = center + QPoint(-24, 24);
            const QPoint topRight = center + QPoint(24, -24);
            const QPoint bottomRight = center + QPoint(20, 20);
            lastMousePlatterControl = gvt::ControlId::Count;
            sendMouse(wheel, QEvent::MouseButtonPress, center,
                      wheel->mapToGlobal(center), Qt::LeftButton,
                      Qt::LeftButton);
            CHECK(engine.deck(0).playing.load());
            sendMouse(wheel, QEvent::MouseMove, bottomLeft,
                      wheel->mapToGlobal(bottomLeft), Qt::NoButton,
                      Qt::LeftButton);
            CHECK(lastMousePlatterControl ==
                  gvt::ControlId::PlatterScratch);
            CHECK(lastMousePlatterValue > 0.67);
            CHECK(lastMousePlatterValue < 0.69);
            const double playingAdjustment =
                engine.deck(0).positionSec() - 1.0;
            CHECK(std::fabs(playingAdjustment) < 1e-9); // queued, never a seek
            CHECK(engine.deck(0).playing.load());

            sendMouse(wheel, QEvent::MouseMove, center,
                      wheel->mapToGlobal(center), Qt::NoButton,
                      Qt::LeftButton);
            CHECK(lastMousePlatterValue < -0.67);
            CHECK(lastMousePlatterValue > -0.69);
            CHECK(std::fabs(engine.deck(0).positionSec() - 1.0) < 0.001);
            sendMouse(wheel, QEvent::MouseMove, topRight,
                      wheel->mapToGlobal(topRight), Qt::NoButton,
                      Qt::LeftButton);
            CHECK(lastMousePlatterValue < -0.67);
            CHECK(lastMousePlatterValue > -0.69);
            CHECK(std::fabs(engine.deck(0).positionSec() - 1.0) < 1e-9);
            CHECK(deckPanel && QMetaObject::invokeMethod(
                  deckPanel, "refresh", Qt::DirectConnection));
            const double expectedRotation =
                std::fmod(engine.deck(0).positionSec() * 200.0, 360.0);
            CHECK(std::fabs(wheel->property("rotationDegrees").toDouble() -
                            expectedRotation) < 0.1);
            float scratchAudio[512 * 2] {};
            engine.renderOffline(scratchAudio, 512);
            CHECK(engine.deck(0).positionSec() >
                  0.993 + 512.0 / gvt::kSampleRate);
            CHECK(engine.deck(0).positionSec() < 1.0 + 512.0 / gvt::kSampleRate);
            sendMouse(wheel, QEvent::MouseButtonRelease, topRight,
                      wheel->mapToGlobal(topRight), Qt::LeftButton,
                      Qt::NoButton);
            CHECK(engine.deck(0).playing.load());

            engine.deck(0).stop();
            engine.deck(0).seekSec(1.0);
            lastMousePlatterControl = gvt::ControlId::Count;
            sendMouse(wheel, QEvent::MouseButtonPress, center,
                      wheel->mapToGlobal(center), Qt::LeftButton,
                      Qt::LeftButton);
            sendMouse(wheel, QEvent::MouseMove, bottomRight,
                      wheel->mapToGlobal(bottomRight), Qt::NoButton,
                      Qt::LeftButton);
            CHECK(lastMousePlatterControl == gvt::ControlId::Count);
            CHECK(std::fabs(engine.deck(0).positionSec() - 1.0) < 0.001);
            sendMouse(wheel, QEvent::MouseButtonRelease, bottomRight,
                      wheel->mapToGlobal(bottomRight), Qt::LeftButton,
                      Qt::NoButton);

            // A paused deck gets the same direct fine positioning and remains
            // paused throughout the gesture.
            engine.deck(0).stop();
            engine.deck(0).seekSec(1.0);
            lastMousePlatterControl = gvt::ControlId::Count;
            sendMouse(wheel, QEvent::MouseButtonPress, center,
                      wheel->mapToGlobal(center), Qt::LeftButton,
                      Qt::LeftButton);
            CHECK(!engine.deck(0).playing.load());
            sendMouse(wheel, QEvent::MouseMove, bottomLeft,
                      wheel->mapToGlobal(bottomLeft), Qt::NoButton,
                      Qt::LeftButton);
            CHECK(lastMousePlatterControl ==
                  gvt::ControlId::PlatterScratch);
            CHECK(lastMousePlatterValue > 0.67);
            CHECK(lastMousePlatterValue < 0.69);
            const double mouseAdjustment =
                engine.deck(0).positionSec() - 1.0;
            CHECK(mouseAdjustment > 0.0065);
            CHECK(mouseAdjustment < 0.0071);
            sendMouse(wheel, QEvent::MouseButtonRelease, bottomLeft,
                      wheel->mapToGlobal(bottomLeft), Qt::LeftButton,
                      Qt::NoButton);
            CHECK(!engine.deck(0).playing.load());
            CHECK(mousePlatterTouchEvents == 0);
        }

        auto* table = window.findChild<QTableWidget*>(
            QStringLiteral("transitionEventSequence"));
        auto* human = window.findChild<QPushButton*>(
            QStringLiteral("humanSequenceMode"));
        auto* raw = window.findChild<QPushButton*>(
            QStringLiteral("rawSequenceMode"));
        auto* showCues = window.findChild<QCheckBox*>(
            QStringLiteral("showImportantTransitionCues"));
        CHECK(table != nullptr);
        CHECK(human && human->isChecked());
        CHECK(raw && !raw->isChecked());
        CHECK(showCues && showCues->isChecked());
        CHECK(showCues && showCues->isVisible());
        CHECK(headerText(table, 0) == QStringLiteral("Outgoing Beat"));
        CHECK(headerText(table, 1) == QStringLiteral("Outgoing Action"));
        CHECK(headerText(table, 2) == QStringLiteral("Incoming Action"));
        CHECK(headerText(table, 3) == QStringLiteral("Incoming Beat"));
        CHECK(headerText(table, 4) == QStringLiteral("Label"));
        CHECK(table && table->rowCount() == 2);
        CHECK(table && table->item(0, 1) &&
              table->item(0, 1)->text().contains(
                  QStringLiteral("TRANSITION STARTS")));
        CHECK(table && table->item(0, 0) &&
              table->item(0, 0)->data(Qt::UserRole).toInt() == -1);

        auto* transitionPanel = window.findChild<gvt::TransitionPanel*>();
        CHECK(transitionPanel != nullptr);
        std::array<int, 2> importantCueCounts {-1, -1};
        if (transitionPanel) {
            QObject::connect(
                transitionPanel, &gvt::TransitionPanel::cueMarkersChanged,
                [&importantCueCounts](int deck, const QList<double>& seconds,
                                      const QStringList&) {
                    if (deck >= 0 && deck < 2)
                        importantCueCounts[static_cast<std::size_t>(deck)] =
                            seconds.size();
                });
        }
        if (showCues) showCues->setChecked(false);
        CHECK(importantCueCounts[0] == 0);
        CHECK(importantCueCounts[1] == 0);
        if (showCues) showCues->setChecked(true);
        CHECK(importantCueCounts[0] == 0);
        CHECK(importantCueCounts[1] == 1);
        CHECK(transitionPanel && QMetaObject::invokeMethod(
              transitionPanel, "onProgress", Qt::DirectConnection,
              Q_ARG(double, 1.0), Q_ARG(double, 4.0)));
        CHECK(table && table->property("timelineProgressRow").toInt() == 0);
        CHECK(table && std::fabs(
                  table->property("timelineProgressFraction").toDouble() -
                  0.5) < 0.01);

        if (raw) raw->click();
        CHECK(raw && raw->isChecked());
        CHECK(showCues && !showCues->isVisible());
        CHECK(headerText(table, 0) == QStringLiteral("Beat"));
        CHECK(headerText(table, 1) == QStringLiteral("Target"));
        CHECK(headerText(table, 2) == QStringLiteral("Action"));
        CHECK(headerText(table, 3) == QStringLiteral("Value"));
        CHECK(headerText(table, 4) == QStringLiteral("Cue label"));
        CHECK(table && table->rowCount() == 2);
        CHECK(table && table->item(0, 2) &&
              table->item(0, 2)->text() ==
                  QStringLiteral("Transition starts"));
        CHECK(table && table->property("timelineProgressRow").toInt() == 0);
        CHECK(transitionPanel && QMetaObject::invokeMethod(
              transitionPanel, "onProgress", Qt::DirectConnection,
              Q_ARG(double, 2.0), Q_ARG(double, 4.0)));
        CHECK(table && table->property("timelineProgressRow").toInt() == 1);

        if (human) human->click();
        CHECK(human && human->isChecked());
        CHECK(showCues && showCues->isVisible());
        CHECK(headerText(table, 0) == QStringLiteral("Outgoing Beat"));

        // The main-control Tutorial layer starts from authored initial state,
        // follows linear/S-curve values in real time, and never derives a
        // target from preserved compatibility-only crossfader data.
        gvt::GvtFile tutorialSample = sample;
        tutorialSample.id.clear();
        tutorialSample.filePath.clear();
        tutorialSample.sourceFormat =
            gvt::TransitionSourceFormat::Unsaved;
        tutorialSample.name = QStringLiteral("Tutorial targets UI fixture");
        tutorialSample.anchorFromBeat = 0.0;
        tutorialSample.anchorToBeat = 0.0;
        tutorialSample.initialFrom.positionBeat = 0.0;
        tutorialSample.initialFrom.cueBeat = 0.0;
        tutorialSample.initialFrom.fader = 0.2;
        tutorialSample.initialFrom.fxWet = 0.75;
        tutorialSample.initialTo.positionBeat = 0.0;
        tutorialSample.initialTo.cueBeat = 0.0;
        tutorialSample.initialTo.eqLow = 0.8;
        tutorialSample.initialTo.fxWet = 0.25;
        tutorialSample.events = {
            {0.0, gvt::Role::FromDeck, gvt::ControlId::Fader, 0.2,
             gvt::Curve::Step},
            {0.0, gvt::Role::ToDeck, gvt::ControlId::EqLow, 0.8,
             gvt::Curve::Step},
            {1.0, gvt::Role::Mixer, gvt::ControlId::Crossfader, 0.9,
             gvt::Curve::Step},
            {4.0, gvt::Role::FromDeck, gvt::ControlId::Fader, 0.8,
             gvt::Curve::Linear},
            {4.0, gvt::Role::ToDeck, gvt::ControlId::EqLow, 0.2,
             gvt::Curve::SCurve},
        };
        tutorialSample.endBeat = 8.0;
        const QString tutorialSamplePath =
            store.save(tutorialSample, &saveError);
        CHECK(!tutorialSamplePath.isEmpty());
        app.processEvents();
        if (transitionPanel)
            transitionPanel->selectTransitionFile(tutorialSamplePath);
        engine.deck(0).fader.store(1.0);
        engine.deck(1).eqLow.store(0.0);
        engine.deck(0).fxWet.store(0.5);
        engine.deck(1).fxWet.store(0.5);
        engine.crossfader.store(0.37f);
        QList<gvt::ControlEvent> tutorialTargets;
        if (transitionPanel) {
            QObject::connect(
                transitionPanel,
                &gvt::TransitionPanel::tutorialTargetsChanged,
                [&tutorialTargets](const QList<gvt::ControlEvent>& targets) {
                    tutorialTargets = targets;
                });
        }
        auto* tutorialPerform = window.findChild<QPushButton*>(
            QStringLiteral("transitionPerform"));
        auto* tutorialPrime = window.findChild<QPushButton*>(
            QStringLiteral("transitionPrime"));
        auto* tutorialAbort = window.findChild<QPushButton*>(
            QStringLiteral("transitionAbort"));
        auto* primeSetupStatus = window.findChild<QLabel*>(
            QStringLiteral("transitionSetupStatus"));
        CHECK(tutorialPerform != nullptr);
        CHECK(tutorialPrime != nullptr);
        CHECK(tutorialAbort != nullptr);
        if (tutorView && !tutorView->isChecked()) tutorView->click();

        // Tutor PRIME is strict and does not silently move the musical
        // controls. Its failed target set persists, resolves control by
        // control, and a second explicit click is needed after correction.
        engine.deck(0).stop();
        engine.deck(0).seekSec(0.0);
        if (transitionPanel) {
            for (QTimer* timer : transitionPanel->findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(
                        timer, "timeout", Qt::DirectConnection);
        }
        CHECK(tutorialPrime && tutorialPrime->isEnabled());
        if (tutorialPrime) tutorialPrime->click();
        CHECK(!transitionPlayer.isActive());
        CHECK(std::fabs(engine.crossfader.load() - 0.37) < 1e-6);
        CHECK(primeSetupStatus && primeSetupStatus->text().contains(
                                        QStringLiteral("PRIME not armed")));
        const int failedTargetCount = window.findChildren<QWidget*>(
            QStringLiteral("setupTargetOverlay")).size();
        CHECK(failedTargetCount >= 3);
        const auto wetSetupTarget = [&window](int deck) -> QWidget* {
            auto* deckWidget = window.findChild<gvt::DeckWidget*>(
                QStringLiteral("deckWidget%1").arg(deck));
            QWidget* wet = deckWidget
                ? deckWidget->controlWidget(gvt::ControlId::FxWet) : nullptr;
            return wet ? wet->findChild<QWidget*>(
                QStringLiteral("setupTargetOverlay")) : nullptr;
        };
        for (int deck = 0; deck < 2; ++deck) {
            QWidget* target = wetSetupTarget(deck);
            CHECK(target && target->isVisible());
            CHECK(target && std::fabs(
                target->property("targetFraction").toDouble() -
                (deck == 0 ? 0.75 : 0.25)) < 1e-9);
        }
        engine.deck(0).fader.store(0.2);
        if (transitionPanel) {
            for (QTimer* timer : transitionPanel->findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(
                        timer, "timeout", Qt::DirectConnection);
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        const int oneResolvedCount = window.findChildren<QWidget*>(
            QStringLiteral("setupTargetOverlay")).size();
        CHECK(oneResolvedCount > 0 && oneResolvedCount < failedTargetCount);
        engine.deck(0).eqHigh.store(0.8);
        engine.deck(0).quantizeHotCues.store(false);
        engine.deck(1).eqLow.store(0.8);
        engine.deck(0).fxWet.store(0.75);
        engine.deck(1).fxWet.store(0.25);
        if (transitionPanel) {
            for (QTimer* timer : transitionPanel->findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(
                        timer, "timeout", Qt::DirectConnection);
        }
        if (tutorialPrime) tutorialPrime->click();
        CHECK(transitionPlayer.isActive());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(wetSetupTarget(0) == nullptr);
        CHECK(wetSetupTarget(1) == nullptr);
        CHECK(std::fabs(engine.crossfader.load() - 0.37) < 1e-6);
        if (tutorialAbort) tutorialAbort->click();
        CHECK(!transitionPlayer.isActive());
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        CHECK(window.findChildren<QWidget*>(
                  QStringLiteral("setupTargetOverlay")).isEmpty());

        // Discrete loop mismatches must name the actual FLX4 gesture instead
        // of leaving a beginner with the opaque "loop on/off" field name.
        engine.deck(1).loopStartSec.store(0.0);
        engine.deck(1).loopEndSec.store(2.0);
        engine.deck(1).loopActive.store(true);
        if (transitionPanel) {
            for (QTimer* timer : transitionPanel->findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(
                        timer, "timeout", Qt::DirectConnection);
        }
        CHECK(tutorialPrime && tutorialPrime->isEnabled());
        if (tutorialPrime) tutorialPrime->click();
        CHECK(!transitionPlayer.isActive());
        CHECK(primeSetupStatus && primeSetupStatus->text().contains(
            QStringLiteral("press 4 BEAT/EXIT on Deck B to turn it OFF")));
        engine.deck(1).loopActive.store(false);

        // Tutor Perform accepts the deliberately restored imperfect state as
        // advisory guidance and produces the live green targets below.
        engine.deck(0).fader.store(1.0);
        engine.deck(0).eqHigh.store(0.5);
        engine.deck(0).quantizeHotCues.store(true);
        engine.deck(1).eqLow.store(0.0);
        if (tutorialPerform) tutorialPerform->click();
        CHECK(transitionPlayer.isActive());
        CHECK(transitionPanel && QMetaObject::invokeMethod(
              transitionPanel, "onProgress", Qt::DirectConnection,
              Q_ARG(double, 2.0), Q_ARG(double, 8.0)));
        if (transitionPanel) {
            for (QTimer* timer : transitionPanel->findChildren<QTimer*>())
                if (timer->interval() == 50)
                    QMetaObject::invokeMethod(
                        timer, "timeout", Qt::DirectConnection);
        }
        const auto targetValue = [&tutorialTargets](
                                     int deck, gvt::ControlId control) {
            const auto found = std::find_if(
                tutorialTargets.begin(), tutorialTargets.end(),
                [=](const gvt::ControlEvent& target) {
                    return target.deck == deck && target.id == control;
                });
            return found == tutorialTargets.end()
                       ? std::numeric_limits<double>::quiet_NaN()
                       : found->value;
        };
        CHECK(std::fabs(targetValue(0, gvt::ControlId::Fader) - 0.5) <
              1e-9);
        CHECK(std::fabs(targetValue(1, gvt::ControlId::EqLow) - 0.5) <
              1e-9);
        CHECK(std::none_of(
            tutorialTargets.begin(), tutorialTargets.end(),
            [](const gvt::ControlEvent& target) {
                return target.id == gvt::ControlId::Crossfader;
            }));
        CHECK(std::fabs(engine.crossfader.load() - 0.37) < 1e-6);
        CHECK(window.findChildren<QWidget*>(
                  QStringLiteral("tutorialTargetOverlay")).size() >= 2);
        if (tutorialAbort) tutorialAbort->click();
        CHECK(!transitionPlayer.isActive());
        CHECK(tutorialTargets.isEmpty());
        if (tutorView && tutorView->isChecked()) tutorView->click();

        // Stem-dependent imports are visibly blocked until their required
        // deck stems are prepared, and the action routes through MainWindow's
        // normal stem preparation path.
        gvt::GvtFile stemSample = sample;
        stemSample.id.clear();
        stemSample.filePath.clear();
        stemSample.sourceFormat = gvt::TransitionSourceFormat::Unsaved;
        stemSample.name = QStringLiteral("Stem preparation UI fixture");
        stemSample.events.insert(
            stemSample.events.begin() + 1,
            {3.0, gvt::Role::ToDeck, gvt::ControlId::StemVocals, 0.0,
             gvt::Curve::Step});
        const QString stemPath = store.save(stemSample, &saveError);
        CHECK(!stemPath.isEmpty());
        app.processEvents();
        int preparedDeck = -1;
        if (transitionPanel) {
            QObject::connect(
                transitionPanel,
                &gvt::TransitionPanel::stemPreparationRequested,
                [&preparedDeck](int deck) { preparedDeck = deck; });
            transitionPanel->selectTransitionFile(stemPath);
        }
        app.processEvents();
        auto* prepareStems = window.findChild<QPushButton*>(
            QStringLiteral("transitionPrepareStems"));
        auto* perform = window.findChild<QPushButton*>(
            QStringLiteral("transitionPerform"));
        auto* setupStatus = window.findChild<QLabel*>(
            QStringLiteral("transitionSetupStatus"));
        CHECK(prepareStems && prepareStems->isVisible());
        CHECK(prepareStems && prepareStems->isEnabled());
        CHECK(perform && !perform->isEnabled());
        CHECK(setupStatus && setupStatus->text().contains(
                                   QStringLiteral("uses stems"),
                                   Qt::CaseInsensitive));
        if (prepareStems) prepareStems->click();
        CHECK(preparedDeck == 1);

        // Library/context Edit opens the full visual editor window rather
        // than the retired source-only dialog.
        auto* editor = window.findChild<gvt::TransitionEditorWindow*>();
        CHECK(editor != nullptr);
        const auto portable = std::find_if(
            store.all().begin(), store.all().end(), [](const gvt::GvtFile& file) {
                return file.sourceFormat ==
                           gvt::TransitionSourceFormat::PortableYaml &&
                       file.name == QStringLiteral("Progress UI fixture");
            });
        CHECK(portable != store.all().end());
        if (editor && portable != store.all().end()) {
            editor->openTransition(*portable);
            app.processEvents();
            CHECK(editor->isVisible());
            CHECK(editor->isWindow());
            auto* editorTimeline = editor->findChild<gvt::TransitionTimelineView*>(
                QStringLiteral("transitionEditorTimeline"));
            CHECK(editorTimeline != nullptr);
            auto* editorEvents = editor->findChild<QTableWidget*>(
                QStringLiteral("transitionEditorEvents"));
            CHECK(editorEvents != nullptr);
            CHECK(editorEvents && editorEvents->rowCount() == 2);
            CHECK(editorEvents && !editorEvents->isRowHidden(0));
            CHECK(editorEvents && editorEvents->isRowHidden(1));
            auto* inspector = editor->findChild<QTabWidget*>(
                QStringLiteral("transitionEditorInspector"));
            // All sections remain reachable in a compact window, with direct
            // precise controls for the two fields users previously could not find.
            {
                auto* doc = editor->findChild<gvt::TransitionEditorDocument*>();
                auto* section = editor->findChild<QComboBox*>("transitionEditorSection");
                auto* tempoShortcut = editor->findChild<QPushButton*>("transitionEditorTempoShortcut");
                auto* loopsShortcut = editor->findChild<QPushButton*>("transitionEditorLoopsShortcut");
                auto* fieldsShortcut = editor->findChild<QPushButton*>("transitionEditorFieldsShortcut");
                auto* ratio = editor->findChild<QLineEdit*>("transitionEditorIncomingTempoRatio");
                auto* applyTempo = editor->findChild<QPushButton*>("transitionEditorApplyIncomingTempo");
                auto* start = editor->findChild<QLineEdit*>("transitionEditorDefinitionStart");
                auto* end = editor->findChild<QLineEdit*>("transitionEditorDefinitionEnd");
                auto* length = editor->findChild<QLabel*>("transitionEditorLoopLength");
                auto* applyPosition = editor->findChild<QPushButton*>("transitionEditorApplyDefinitionPosition");
                auto* fields = editor->findChild<gvt::TransitionFieldsEditor*>();
                CHECK(doc && section && tempoShortcut && loopsShortcut && fieldsShortcut && ratio &&
                      applyTempo && start && end && length && applyPosition && fields && inspector);
                if (doc && section && tempoShortcut && loopsShortcut && fieldsShortcut && ratio &&
                    applyTempo && start && end && length && applyPosition && fields && inspector) {
                    CHECK(section->count() == inspector->count());
                    editor->resize(1100, 700);
                    app.processEvents();
                    CHECK(editor->size() == QSize(1100, 700));
                    const auto visibleInEditor = [&](QWidget* widget) {
                        return widget->isVisible() && editor->rect().contains(
                            QRect(widget->mapTo(editor, QPoint{}), widget->size()));
                    };
                    CHECK(visibleInEditor(section));
                    CHECK(visibleInEditor(tempoShortcut));
                    CHECK(visibleInEditor(loopsShortcut));
                    CHECK(visibleInEditor(fieldsShortcut));
                    const auto capture = [&](const char* name) {
                        const auto directory = qEnvironmentVariable("GRAVITINO_EDITOR_QA_DIR");
                        if (!directory.isEmpty()) {
                            QImage image(editor->size(), QImage::Format_ARGB32_Premultiplied);
                            image.fill(Qt::transparent);
                            editor->render(&image);
                            CHECK(image.save(directory + '/' + QString::fromLatin1(name) + ".png"));
                        }
                    };
                    tempoShortcut->click();
                    app.processEvents();
                    CHECK(section->currentText() == "Initial State");
                    CHECK(visibleInEditor(ratio));
                    ratio->setText("0.9999777201933706");
                    applyTempo->click();
                    CHECK(doc->file().initialTo.tempoRatio == 0.9999777201933706);
                    capture("tempo");
                    doc->undoStack()->undo();

                    doc->mutate("Add loop editor fixture", [](gvt::GvtFile& file) {
                        gvt::TransitionSavedLoop loop;
                        loop.id = "incoming-loop-1";
                        loop.label = "LOOP 1";
                        loop.role = gvt::Role::ToDeck;
                        loop.startTrackBeat = 0.0466821378107263;
                        loop.endTrackBeat = 8.0;
                        file.transitionLoops = {loop};
                        file.transitionCues.clear();
                        file.cues.clear();
                    });
                    loopsShortcut->click();
                    app.processEvents();
                    CHECK(section->currentText() == "Cues / Loops");
                    CHECK(visibleInEditor(end));
                    CHECK(start->text().toDouble() == 0.0466821378107263);
                    end->setText("8.0466821378107263");
                    applyPosition->click();
                    CHECK(doc->file().transitionLoops[0].startTrackBeat == 0.0466821378107263);
                    CHECK(doc->file().transitionLoops[0].endTrackBeat == 8.0466821378107263);
                    CHECK(length->text().contains("8 beats"));
                    capture("loops");
                    doc->undoStack()->undo();
                    doc->undoStack()->undo();

                    fieldsShortcut->click();
                    app.processEvents();
                    CHECK(section->currentText() == "All fields");
                    CHECK(fields->isVisible());
                    CHECK(fields->setField({"metadata", "author"}, "Synthetic GUI author"));
                    CHECK(fields->applyPending());
                    CHECK(doc->file().author == "Synthetic GUI author");
                    doc->undoStack()->undo();
                    CHECK(doc->file().author == portable->author);
                    CHECK(!fields->hasPendingChanges());
                    CHECK(fields->fields().value("metadata").toObject().value("author").toString() == portable->author);
                    // Delete within the field tree must not delete a timeline event.
                    auto* fieldTree = fields->findChild<QTreeWidget*>("transitionFieldsTree");
                    fieldTree->setFocus();
                    const auto eventsBefore = doc->file().events.size();
                    QKeyEvent deletion(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
                    QApplication::sendEvent(fieldTree, &deletion);
                    CHECK(doc->file().events.size() == eventsBefore);
                    capture("all-fields");
                    CHECK(!doc->isDirty());
                    editor->resize(1450, 900);
                    inspector->setCurrentIndex(0);
                    app.processEvents();
                }
            }
            auto* sourceBeat = editor->findChild<QLabel*>(
                QStringLiteral("transitionEditorEventSourceBeat"));
            auto* eventBeat = editor->findChild<QDoubleSpinBox*>(
                QStringLiteral("transitionEditorEventBeat"));
            auto* applyEvent = editor->findChild<QPushButton*>(
                QStringLiteral("transitionEditorApplyEvent"));
            auto* deleteEvent = editor->findChild<QPushButton*>(
                QStringLiteral("transitionEditorDeleteEvent"));
            CHECK(deleteEvent != nullptr);
            if (editorTimeline && editorEvents && inspector && sourceBeat) {
                inspector->setCurrentIndex(0);
                const QPoint eventPoint(104 + 2 * 28,
                                        28 + 2 * 92 + 54 / 2);
                sendMouse(editorTimeline, QEvent::MouseButtonPress,
                          eventPoint, editorTimeline->mapToGlobal(eventPoint),
                          Qt::LeftButton, Qt::LeftButton);
                app.processEvents();
                CHECK(inspector->tabText(inspector->currentIndex()) ==
                      QStringLiteral("Events"));
                CHECK(editorEvents->currentRow() == 0);
                CHECK(sourceBeat->text() != QStringLiteral("—"));
                const QPoint movedPoint(104 + 6 * 28, eventPoint.y());
                sendMouse(editorTimeline, QEvent::MouseMove,
                          movedPoint, editorTimeline->mapToGlobal(movedPoint),
                          Qt::NoButton, Qt::LeftButton);
                sendMouse(editorTimeline, QEvent::MouseButtonRelease,
                          movedPoint, editorTimeline->mapToGlobal(movedPoint),
                          Qt::LeftButton, Qt::NoButton);
                auto* editorDocument =
                    editor->findChild<gvt::TransitionEditorDocument*>();
                CHECK(editorDocument != nullptr);
                CHECK(editorEvents->currentRow() == 1);
                if (editorDocument) {
                    editorDocument->undoStack()->undo();
                    editorEvents->setCurrentCell(0, 0);
                    if (eventBeat && applyEvent) {
                        eventBeat->setValue(7.0);
                        applyEvent->click();
                        app.processEvents();
                        CHECK(editorEvents->currentRow() == 1);
                        editorDocument->undoStack()->undo();
                        editorEvents->setCurrentCell(0, 0);
                    }
                }
            }

            // Moving the editor cursor exposes and centers the next
            // executable event. Action-card deletion keeps chronological
            // following; deleting a sole automation point clears its lane.
            auto* editorDocument =
                editor->findChild<gvt::TransitionEditorDocument*>();
            if (editorTimeline && editorEvents && editorDocument &&
                deleteEvent) {
                editorDocument->mutate(
                    QStringLiteral("Add event-follow fixtures"),
                    [](gvt::GvtFile& file) {
                        file.events.push_back(
                            {5.0, gvt::Role::FromDeck,
                             gvt::ControlId::Fader, 0.5,
                             gvt::Curve::Step});
                        file.events.push_back(
                            {6.0, gvt::Role::ToDeck,
                             gvt::ControlId::EqLow, 0.25,
                             gvt::Curve::Step});
                        std::stable_sort(
                            file.events.begin(), file.events.end(),
                            [](const gvt::GvtEvent& left,
                               const gvt::GvtEvent& right) {
                                return left.beat < right.beat;
                            });
                    });
                const QPoint cursorPoint(
                    104 + static_cast<int>(4.5 *
                                            editorTimeline->pixelsPerBeat()),
                    48);
                sendMouse(editorTimeline, QEvent::MouseButtonPress,
                          cursorPoint,
                          editorTimeline->mapToGlobal(cursorPoint),
                          Qt::LeftButton, Qt::LeftButton);
                app.processEvents();
                CHECK(editorEvents->currentRow() == 2);
                CHECK(inspector &&
                      inspector->tabText(inspector->currentIndex()) ==
                          QStringLiteral("Events"));

                editorEvents->setCurrentCell(0, 0);
                deleteEvent->click();
                CHECK(editorEvents->rowCount() == 3);
                CHECK(editorEvents->currentRow() == 1);
                deleteEvent->click();
                CHECK(editorEvents->rowCount() == 2);
                CHECK(editorEvents->currentRow() == -1);
                editorDocument->undoStack()->undo();
                editorDocument->undoStack()->undo();
                editorDocument->undoStack()->undo();
                CHECK(editorEvents->rowCount() == 2);

                editorDocument->mutate(
                    QStringLiteral("Add keyboard-delete fixture"),
                    [](gvt::GvtFile& file) {
                        file.events.push_back(
                            {5.0, gvt::Role::FromDeck,
                             gvt::ControlId::Fader, 0.5,
                             gvt::Curve::Step});
                        std::stable_sort(
                            file.events.begin(), file.events.end(),
                            [](const gvt::GvtEvent& left,
                               const gvt::GvtEvent& right) {
                                return left.beat < right.beat;
                            });
                    });
                editorEvents->setCurrentCell(0, 0);
                editorEvents->setFocus();
                QKeyEvent deletePress(QEvent::KeyPress, Qt::Key_Delete,
                                      Qt::NoModifier);
                QApplication::sendEvent(editorEvents, &deletePress);
                CHECK(editorEvents->rowCount() == 2);
                CHECK(editorEvents->currentRow() == 1);
                editorDocument->undoStack()->undo();
                editorDocument->undoStack()->undo();
                CHECK(editorEvents->rowCount() == 2);

                // Repeated point deletion stays in the same deck/control
                // stream despite interleaved controls, decks, curves and ties.
                for (const auto control : {gvt::ControlId::EqLow, gvt::ControlId::Fader,
                                           gvt::ControlId::Tempo, gvt::ControlId::FxWet}) {
                    editorDocument->mutate("Add independent automation lanes",
                        [control](gvt::GvtFile& file) {
                            file.events = {
                                {1.0, gvt::Role::FromDeck, control, 0.5, gvt::Curve::Step},
                                {2.0, gvt::Role::ToDeck, control, 0.5, gvt::Curve::Step},
                                {4.0, gvt::Role::FromDeck, gvt::ControlId::EqHigh, 0.5, gvt::Curve::Step},
                                {4.0, gvt::Role::FromDeck, control, 0.7, gvt::Curve::Linear},
                                {4.5, gvt::Role::Mixer, gvt::ControlId::Crossfader, 0.5, gvt::Curve::Step},
                                {5.0, gvt::Role::FromDeck, gvt::ControlId::EqHigh, 0.6, gvt::Curve::Linear},
                                {6.0, gvt::Role::ToDeck, control, 0.8, gvt::Curve::Linear},
                                {7.0, gvt::Role::FromDeck, control, 0.9, gvt::Curve::SCurve},
                                {8.0, gvt::Role::FromDeck, gvt::ControlId::EqHigh, 0.7, gvt::Curve::Linear}
                            };
                        });
                    const auto original = gvt::transitionSerialize(editorDocument->file());
                    const auto expectPoint = [&](int row, double beat) {
                        CHECK(editorEvents->currentRow() == row);
                        const auto& events = editorDocument->file().events;
                        CHECK(row >= 0 && row < static_cast<int>(events.size()));
                        if (row >= 0 && row < static_cast<int>(events.size())) {
                            CHECK(events[row].role == gvt::Role::FromDeck);
                            CHECK(events[row].control == control);
                            CHECK(events[row].beat == beat);
                            CHECK(eventBeat && eventBeat->value() == beat);
                        }
                    };
                    editorEvents->setCurrentCell(0, 0);
                    deleteEvent->click();
                    expectPoint(2, 4.0);
                    editorEvents->setFocus();
                    QKeyEvent deletePoint(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
                    QApplication::sendEvent(editorEvents, &deletePoint);
                    expectPoint(5, 7.0);
                    QKeyEvent backspacePoint(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
                    QApplication::sendEvent(editorEvents, &backspacePoint);
                    CHECK(editorEvents->rowCount() == 6);
                    CHECK(editorEvents->currentRow() == -1);
                    CHECK(editorEvents->selectedItems().isEmpty());
                    CHECK(!deleteEvent->isEnabled());
                    const auto remaining = gvt::transitionSerialize(editorDocument->file());
                    QApplication::sendEvent(editorEvents, &deletePoint);
                    CHECK(gvt::transitionSerialize(editorDocument->file()) == remaining);
                    editorDocument->undoStack()->undo();
                    editorDocument->undoStack()->undo();
                    editorDocument->undoStack()->undo();
                    CHECK(gvt::transitionSerialize(editorDocument->file()) == original);

                    // Deleting the final point falls back within that lane,
                    // skipping both the other deck and the other knob.
                    editorEvents->setCurrentCell(7, 0);
                    deleteEvent->click();
                    expectPoint(3, 4.0);
                    editorDocument->undoStack()->undo();
                    CHECK(gvt::transitionSerialize(editorDocument->file()) == original);
                    editorDocument->undoStack()->undo();
                    CHECK(editorEvents->rowCount() == 2);
                }
            }
            CHECK(editor->findChild<QTableWidget*>(
                      QStringLiteral("transitionEditorPerformanceDefinitions")) != nullptr);
            CHECK(editor->findChild<QPlainTextEdit*>(
                      QStringLiteral("transitionEditorYaml")) != nullptr);
            auto* editorPlay = editor->findChild<QPushButton*>(
                QStringLiteral("transitionEditorPlay"));
            auto* editorStop = editor->findChild<QPushButton*>(
                QStringLiteral("transitionEditorStop"));
            CHECK(editorPlay != nullptr);
            CHECK(editorStop != nullptr);
            CHECK(editorPlay &&
                  editorPlay->text().contains(QStringLiteral("(C)")));
            if (editorTimeline) {
                auto* timelineScroll = qobject_cast<QScrollArea*>(
                    editorTimeline->parentWidget()->parentWidget());
                CHECK(timelineScroll != nullptr);
                if (timelineScroll) {
                    editorTimeline->setPixelsPerBeat(80.0);
                    timelineScroll->horizontalScrollBar()->setValue(0);
                    QWheelEvent scrollWheel(
                        QPointF(500, 50),
                        QPointF(editorTimeline->mapToGlobal(QPoint(500, 50))),
                        QPoint(), QPoint(0, -120), Qt::NoButton,
                        Qt::NoModifier, Qt::NoScrollPhase, false);
                    QApplication::sendEvent(editorTimeline, &scrollWheel);
                    CHECK(timelineScroll->horizontalScrollBar()->value() == 0);
                    if (timelineScroll->verticalScrollBar()->maximum() > 0)
                        CHECK(timelineScroll->verticalScrollBar()->value() > 0);
                    const int verticalAfter = timelineScroll->verticalScrollBar()->value();
                    QWheelEvent shiftWheel(
                        QPointF(500, 50),
                        QPointF(editorTimeline->mapToGlobal(QPoint(500, 50))),
                        QPoint(), QPoint(0, -120), Qt::NoButton,
                        Qt::ShiftModifier, Qt::NoScrollPhase, false);
                    QApplication::sendEvent(editorTimeline, &shiftWheel);
                    CHECK(timelineScroll->horizontalScrollBar()->value() > 0);
                    CHECK(timelineScroll->verticalScrollBar()->value() == verticalAfter);

                    const double beforeZoom = editorTimeline->pixelsPerBeat();
                    const double pointerViewportX =
                        500.0 - timelineScroll->horizontalScrollBar()->value();
                    const double beatUnderPointerBefore =
                        (500.0 - 104.0) / beforeZoom;
                    QWheelEvent zoomWheel(
                        QPointF(500, 50),
                        QPointF(editorTimeline->mapToGlobal(QPoint(500, 50))),
                        QPoint(), QPoint(0, 120), Qt::NoButton,
                        Qt::ControlModifier, Qt::NoScrollPhase, false);
                    QApplication::sendEvent(editorTimeline, &zoomWheel);
                    CHECK(editorTimeline->pixelsPerBeat() > beforeZoom);
                    const double beatUnderPointerAfter =
                        (pointerViewportX +
                         timelineScroll->horizontalScrollBar()->value() - 104.0) /
                        editorTimeline->pixelsPerBeat();
                    CHECK(std::fabs(beatUnderPointerAfter -
                                    beatUnderPointerBefore) < 0.02);
                }
            }
            if (editorPlay && editorStop) {
                engine.crossfader.store(0.37f);
                editorTimeline->setPlayheadBeat(1.25);
                editorPlay->click();
                app.processEvents();
                CHECK(engine.exclusivePreviewActive());
                CHECK(std::fabs(engine.crossfader.load() - 0.37) < 1e-6);
                CHECK(editorPlay->text().contains(QStringLiteral("PAUSE")));
                editorTimeline->setPlayheadBeat(3.0);
                editorStop->click();
                app.processEvents();
                CHECK(!engine.exclusivePreviewActive());
                CHECK(std::fabs(editorTimeline->playheadBeat() - 1.25) <
                      1e-9);
                CHECK(editorPlay->text().contains(QStringLiteral("(C)")));

                if (editorTimeline) {
                    // C and Space still work after clicking STOP: focused
                    // buttons are not text-entry fields. C is momentary and
                    // its release returns to the stored cue.
                    editorStop->setFocus();
                    QKeyEvent cuePress(QEvent::KeyPress, Qt::Key_C,
                                       Qt::NoModifier);
                    QApplication::sendEvent(editorStop, &cuePress);
                    app.processEvents();
                    CHECK(engine.exclusivePreviewActive());
                    editorTimeline->setPlayheadBeat(3.0);
                    QKeyEvent cueRelease(QEvent::KeyRelease, Qt::Key_C,
                                         Qt::NoModifier);
                    QApplication::sendEvent(editorStop, &cueRelease);
                    app.processEvents();
                    CHECK(!engine.exclusivePreviewActive());
                    CHECK(std::fabs(editorTimeline->playheadBeat() - 1.25) <
                          1e-9);

                    QKeyEvent buttonSpace(QEvent::KeyPress, Qt::Key_Space,
                                          Qt::NoModifier);
                    QApplication::sendEvent(editorStop, &buttonSpace);
                    app.processEvents();
                    CHECK(engine.exclusivePreviewActive());
                    editorStop->click();
                    app.processEvents();
                    CHECK(!engine.exclusivePreviewActive());

                    editorTimeline->setFocus();
                    QKeyEvent latchCuePress(QEvent::KeyPress, Qt::Key_C,
                                            Qt::NoModifier);
                    QApplication::sendEvent(editor, &latchCuePress);
                    QKeyEvent spacePress(QEvent::KeyPress, Qt::Key_Space,
                                         Qt::NoModifier);
                    QApplication::sendEvent(editor, &spacePress);
                    QApplication::sendEvent(editor, &cueRelease);
                    app.processEvents();
                    CHECK(engine.exclusivePreviewActive());
                    QApplication::sendEvent(editor, &spacePress);
                    app.processEvents();
                    CHECK(!engine.exclusivePreviewActive());
                }
            }
            editor->close();
        }

        engine.deck(0).loadTrack(nullptr);
        CHECK(deckPanel && QMetaObject::invokeMethod(
              deckPanel, "refresh", Qt::DirectConnection));
        CHECK(beatCounter && beatCounter->text() == QStringLiteral("BEAT —"));
    }

    {
        gvt::MasterRecorder masterRecorder;
        gvt::MainWindow window(&bus, &engine, &library, &store,
                               &transitionRecorder, &transitionPlayer, &midi,
                               &masterRecorder);
        auto* master = window.findChild<QPushButton*>(
            QStringLiteral("masterRecordButton"));
        auto* libraryToggle = window.findChild<QPushButton*>(
            QStringLiteral("libraryVisibilityToggle"));
        CHECK(master != nullptr);
        CHECK(libraryToggle != nullptr);
        CHECK(master && window.statusBar()->isAncestorOf(master));
        CHECK(libraryToggle && window.statusBar()->isAncestorOf(libraryToggle));
        window.resize(1200, 720);
        window.show();
        app.processEvents();
        const int masterRight = master
                                    ? master->mapTo(window.statusBar(),
                                                    master->rect().topRight())
                                          .x()
                                    : 0;
        const int libraryLeft = libraryToggle
                                    ? libraryToggle
                                          ->mapTo(window.statusBar(),
                                                  libraryToggle->rect().topLeft())
                                          .x()
                                    : 0;
        CHECK(master && libraryToggle && masterRight <= libraryLeft);
    }

    if (failures) return 1;
    std::puts("test_ui_layout: layout, sequence, and mouse deck controls passed");
    return 0;
}
