// Portrait exports must remain read-only, cancellable and synchronized to the
// same private playback engine rather than a screenshot or a second scheduler.
#include "SetRenderFixtures.h"
#include "video/TransitionVideo.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/TransitionPlayerExt.h"
#include "ui/TransitionVideoDialog.h"
#include "midi/Flx4SurfaceLayout.h"
#include "performance/PerformancePads.h"
#include <QApplication>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <cstdio>
#include <cstring>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); ++failures; } } while (0)
QByteArray bytes(const QString& path) { QFile f(path); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{}; }
}
int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir directory;
    CHECK(directory.isValid());
    qputenv("GRAVITINO_CACHE_DIR", directory.filePath("cache").toUtf8());
    using namespace gvt;
    auto out = setFixtureTrack(directory.path(), "Outgoing", 220);
    auto in = setFixtureTrack(directory.path(), "Incoming", 330);
    CHECK(out && in); if (!out || !in) return 1;
    auto file = setFixtureTransition(out, in);
    QString error;
    const QString recipePath = directory.filePath("fixture.transition");
    CHECK(saveTransitionFile(file, recipePath, &error));
    CHECK(loadTransitionFile(recipePath, file, &error));
    CHECK(file.filePath == recipePath);
    const QByteArray before = bytes(recipePath), audioBefore = bytes(out->filePath);
    CHECK(!before.isEmpty());
    SetRenderRequest request;
    request.transitions = {file}; request.assets = {setAssetProfile(*out), setAssetProfile(*in)};
    request.catalogPath = directory.filePath("catalog.json"); request.stemsRoot = directory.filePath("stems");
    request.keyLock = false;
    TransitionVideoOptions options; options.width = 360; options.leadInBeats = options.tailBeats = 0;
    TransitionVideoFrame frame;
    frame.decks[0].playing = true; frame.decks[0].beat = 8; frame.decks[0].seconds = 4;
    frame.decks[0].bpm = frame.decks[1].bpm = 120;
    detail::computeBandOverviews(out->pcm, out->overviewLow, out->overviewMid, out->overviewHigh);
    detail::computeBandOverviews(in->pcm, in->overviewLow, in->overviewMid, in->overviewHigh);
    const auto normal = drawTransitionVideoFrame(file, {out, in}, frame, options);
    CHECK(normal.size() == QSize(360, 640));
    // Presentation fills the frame with equal margins, not an asymmetric
    // platform-safe inset. Check rasterized cards at every supported width.
    const auto qa = qEnvironmentVariable("GRAVITINO_VIDEO_QA_DIR");
    for (int width : {360, 720, 1080}) {
        auto layoutOptions = options; layoutOptions.width = width;
        const auto layout = drawTransitionVideoFrame(file, {}, frame, layoutOptions);
        CHECK(layout.size() == QSize(width, width * 16 / 9));
        const QColor cardFill(25, 28, 44);
        for (int logicalY : {120, 310, 1240, 1400, 1850}) {
            const int y = qRound(logicalY * width / 1080.0);
            int first = width, last = -1, spans = 0;
            bool inside = false;
            for (int x = 0; x < width; ++x) {
                const bool filled = layout.pixelColor(x, y) == cardFill;
                if (filled) {
                    first = std::min(first, x); last = x;
                    if (!inside) ++spans;
                }
                inside = filled;
            }
            CHECK(last > first);
            CHECK(first <= width * .04 && width - 1 - last <= width * .04);
            CHECK(std::abs(first - (width - 1 - last)) <= 2);
            (void)spans;
        }
        if (!qa.isEmpty()) {
            CHECK(drawTransitionVideoFrame(file, {out, in}, frame, layoutOptions)
                .save(qa + QString("/mixer-%1.png").arg(width)));
            auto pianoFile = file; pianoFile.tonePlay = TonePlayPattern{};
            pianoFile.tonePlay->notes = {{0, .25, 60, 1}, {.5, .125, 62, .8}};
            CHECK(drawTransitionVideoFrame(pianoFile, {out, in}, frame, layoutOptions)
                .save(qa + QString("/piano-%1.png").arg(width)));
        }
    }
    auto renamed = file; renamed.name = "A redundant title banner should never occupy the video";
    CHECK(drawTransitionVideoFrame(renamed, {out, in}, frame, options) == normal);
    frame.decks[0].stems[0] = 0; frame.decks[0].eq[0] = 0; frame.decks[0].fader = .25;
    frame.decks[0].looping = true; frame.decks[0].loopBeats = 4;
    CHECK(drawTransitionVideoFrame(file, {out, in}, frame, options) != normal);
    auto tones = file; tones.tonePlay = TonePlayPattern{};
    tones.tonePlay->notes = {{0, .25, 60, 1}, {.5, .125, 62, .8}};
    CHECK(drawTransitionVideoFrame(tones, {out, in}, frame, options) != normal);
    auto mixerOnly = options; mixerOnly.showTonePlay = false;
    CHECK(drawTransitionVideoFrame(tones, {out, in}, frame, mixerOnly) !=
          drawTransitionVideoFrame(tones, {out, in}, frame, options));
    if (!qa.isEmpty()) CHECK(normal.save(qa + "/synthetic-frame.png"));
    showTransitionVideoExport(file, nullptr);
    app.processEvents();
    QDialog* dialog = nullptr;
    for (auto* w : QApplication::topLevelWidgets())
        if (w->objectName() == "transitionVideoExportDialog") dialog = qobject_cast<QDialog*>(w);
    CHECK(dialog);
    if (dialog) {
        CHECK(dialog->findChild<QDoubleSpinBox*>("transitionVideoLeadIn")->value() == 8);
        CHECK(dialog->findChild<QDoubleSpinBox*>("transitionVideoTail")->value() == 8);
        if (!qa.isEmpty()) CHECK(dialog->grab().save(qa + "/dialog.png"));
        dialog->close(); app.processEvents();
    }
    // An actual physical move, an unsupported action, and a pad-macro gesture.
    auto guidance=file; guidance.events.clear(); guidance.tonePlay.reset();
    guidance.events.push_back({16,Role::ToDeck,ControlId::Fader,.4,Curve::Step});
    guidance.events.push_back({18,Role::FromDeck,ControlId::StemVocals,0,Curve::Step});
    guidance.events.push_back({20,Role::FromDeck,ControlId::BeatJump,3,Curve::Step});
    auto pad=GvtEvent{22,Role::ToDeck,ControlId::StemBass,0,Curve::Step};
    pad.gestureControl=ControlId::PerformancePad3; pad.gesturePadMode=int(PerformancePadMode::PadFx1);
    guidance.events.push_back(pad);
    auto cues=transitionVideoActions(guidance); CHECK(cues.size()==4);
    CHECK(cues[0].hardware && cues[0].hardware->surface==Flx4SurfaceControl::ChannelFader);
    CHECK(!transitionVideoActionVisible(cues[0],7.999)); CHECK(transitionVideoActionVisible(cues[0],8));
    CHECK(transitionVideoActionVisible(cues[0],16)); CHECK(!transitionVideoActionVisible(cues[0],16.501));
    CHECK(!cues[1].hardware && !cues[2].hardware);
    CHECK(cues[3].hardware && cues[3].hardware->surface==Flx4SurfaceControl::PerformancePad && cues[3].hardware->pad==2);
    CHECK(flx4Surface::targetRect(*cues[3].hardware,1)==flx4Surface::padRect(1,2));
    auto impulses=guidance;
    impulses.events={{4,Role::FromDeck,ControlId::BeatJump,-4,Curve::Step},
        {8,Role::FromDeck,ControlId::LoopAuto,4,Curve::Step},
        {12,Role::FromDeck,ControlId::LoopAuto,8,Curve::Step}};
    const auto taps=transitionVideoActions(impulses); CHECK(taps.size()==3);
    if(taps.size()==3) {
        CHECK(taps[0].hardware && taps[0].hardware->padMode==Flx4PadMode::BeatJump);
        CHECK(taps[1].hardware && taps[1].hardware->surface==Flx4SurfaceControl::FourBeatExit);
        CHECK(!taps[2].hardware);
        CHECK(taps[0].start==4 && taps[0].end==4);
    }
    auto ramp=guidance; ramp.events={{8,Role::FromDeck,ControlId::Fader,1,Curve::Step},{16,Role::FromDeck,ControlId::Fader,0,Curve::Linear}};
    const auto moves=transitionVideoActions(ramp); CHECK(moves.size()==1);
    CHECK(moves[0].start==8 && moves[0].end==16); CHECK(transitionVideoActionVisible(moves[0],0));
    CHECK(transitionVideoActionVisible(moves[0],15.9)); CHECK(!transitionVideoActionVisible(moves[0],16.1));
    const auto toneCues=transitionVideoActions(tones); int pianoCues=0;
    for(const auto& a:toneCues) if(a.tone) {++pianoCues; CHECK(!a.hardware);}
    CHECK(pianoCues==2);
    if(!qa.isEmpty()) {
        auto demo=frame;demo.beat=10;demo.decks[0].playing=true;demo.decks[1].bpm=128;
        auto large=options;large.width=1080;
        CHECK(drawTransitionVideoFrame(guidance,{out,in},demo,large).save(qa+"/countdown.png"));
        demo.beat=16; CHECK(drawTransitionVideoFrame(guidance,{out,in},demo,large).save(qa+"/action-now.png"));
    }
    if (transitionVideoEncoder().isEmpty()) {
        std::printf("FFmpeg unavailable: encoding integration skipped; drawing/UI checked\n");
        return failures ? 1 : 0;
    }
    const auto output = directory.filePath("video.mp4");
    auto result = renderTransitionVideo(request, options, output);
    if (!result.completed) std::fprintf(stderr, "%s\n", qUtf8Printable(result.error));
    CHECK(result.completed);
    if (!result.completed) return 1;
    CHECK(result.manifest["frames"].toInt() == 34);
    CHECK(result.manifest["audio_frames"].toInt() == 54400);
    CHECK(!result.poster.isNull());
    CHECK(bytes(file.filePath) == before && bytes(out->filePath) == audioBefore);
    CHECK(out->hotCues[0] == .25 && out->bpm == 120 && out->firstBeatSec == 0);
    const auto movie = bytes(output);
    CHECK(!renderTransitionVideo(request, options, output).completed);
    CHECK(bytes(output) == movie);

    // Decode AAC and compare with the real player (codec tolerance only).
    QProcess decode;
    decode.start(transitionVideoEncoder(), {"-v", "error", "-i", output, "-f", "f32le", "-ac", "2", "-ar", "48000", "pipe:1"});
    CHECK(decode.waitForFinished(30000)); CHECK(decode.exitCode() == 0);
    const auto decoded = decode.readAllStandardOutput();
    CHECK(decoded.size() >= 54400 * 2 * int(sizeof(float)));
    ControlBus bus; AudioEngine engine(&bus); TransitionPlayer player(&bus, &engine);
    engine.deck(0).loadTrack(out); engine.deck(1).loadTrack(in);
    prepareTransitionSetup(bus, engine, file, 0); positionTransitionPerform(engine, file, 0);
    transitionPlayerUseExternalClock(&player, true);
    CHECK(player.arm(file, 0, true, &error)); bus.dispatch({0, ControlId::Play, 1}, Origin::Replay);
    double beat = 0, squareError = 0, energy = 0; int position = 0;
    std::array<float, 512> buffer{};
    while (beat < *file.endBeat) {
        transitionPlayerAdvanceToBeat(&player, beat);
        int count = transitionRenderFrames(file, beat, 120, *file.endBeat, std::min(256, 1600 - position % 1600));
        engine.renderOffline(buffer.data(), count);
        for (int n = 0; n < count * 2 && (position * 2 + n + 1) * int(sizeof(float)) <= decoded.size(); ++n) {
            float sample; std::memcpy(&sample, decoded.constData() + (position * 2 + n) * sizeof(float), sizeof(float));
            CHECK(std::isfinite(sample));
            squareError += std::pow(sample - buffer[size_t(n)], 2);
            energy += std::pow(buffer[size_t(n)], 2);
        }
        position += count; beat += double(count) / kSampleRate * 2;
    }
    CHECK(energy > 1 && squareError / energy < .02);
    player.abort();

    // Lead-in/tail are export-only. Existing loops begin at their authored
    // entry instead of inventing an earlier pass; end padding is < one frame.
    auto loopRequest = request;
    auto& loopFile = loopRequest.transitions[0]; loopFile.filePath.clear();
    loopFile.initialFrom.loopActive = true;
    loopFile.initialFrom.loopStartBeat = 8; loopFile.initialFrom.loopEndBeat = 10;
    auto padded = options; padded.leadInBeats = 4; padded.tailBeats = 2;
    const auto loopResult = renderTransitionVideo(loopRequest, padded, directory.filePath("loop.mp4"));
    CHECK(loopResult.completed);
    CHECK(loopResult.manifest["lead_in_seconds"].toDouble() == 0);
    CHECK(loopResult.manifest["tail_seconds"].toDouble() >= 1);
    CHECK(loopResult.manifest["tail_seconds"].toDouble() < 1 + 1.0 / 30);
    padded.leadInBeats = 32;
    const auto leadResult = renderTransitionVideo(request, padded, directory.filePath("lead.mp4"));
    CHECK(leadResult.completed);
    CHECK(leadResult.manifest["lead_in_seconds"].toDouble() == 4); // clipped to the source start
    CHECK(bytes(recipePath) == before);

    const auto cancelPath = directory.filePath("cancel.mp4");
    auto cancel = renderTransitionVideo(request, options, cancelPath, {}, [] { return true; });
    CHECK(cancel.cancelled && !QFileInfo::exists(cancelPath));
    bool cancelling = false;
    cancel = renderTransitionVideo(request, options, cancelPath,
        [&](double fraction, const QString&) { if (fraction >= .4) cancelling = true; }, [&] { return cancelling; });
    CHECK(cancel.cancelled && !QFileInfo::exists(cancelPath));
    CHECK(QDir(directory.path()).entryList({".gravitino-video-*"}, QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
    auto bad = request; bad.transitions[0].filePath.clear();
    bad.transitions[0].requirements << "unknown-video-test.v1";
    CHECK(renderTransitionVideo(bad, options, cancelPath).error.contains("capabilities"));
    bad = request; bad.transitions[0].filePath.clear(); bad.transitions[0].initialFrom.stemVocals = 0;
    CHECK(renderTransitionVideo(bad, options, cancelPath).error.contains("Prepare stems"));
    bad = request; bad.assets[0] = setAssetProfile(*out); bad.assets[0]->assetSha256 = "changed";
    CHECK(renderTransitionVideo(bad, options, cancelPath).error.contains("changed"));
    auto changed = file; changed.name = "An external edit";
    CHECK(saveTransitionFile(changed, recipePath, &error));
    CHECK(renderTransitionVideo(request, options, cancelPath).error.contains("changed on disk"));
    CHECK(bytes(out->filePath) == audioBefore);
    std::printf("Portrait video: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
