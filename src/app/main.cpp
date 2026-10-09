#include <QApplication>
#include <QDir>
#include <QDebug>
#include <QLockFile>
#include <QMessageBox>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>

#include "../audio/AudioEngine.h"
#include "../control/ControlBus.h"
#include "../library/TrackLibrary.h"
#include "../analysis/StemSeparator.h"
#include "../audio/MasterRecorder.h"
#include "../midi/MidiEngine.h"
#include "../transitions/TransitionEngine.h"
#include "../transitions/SetRenderer.h"
#include <QJsonDocument>
#include "../ui/MainWindow.h"
#include "../ui/SetRenderWindow.h"
#include "../ui/QtAccessibilityWorkaround.h"
#include "../ui/Theme.h"
#include "../video/TransitionVideo.h"
#include "../ui/TransitionVideoDialog.h"
#include "SelfTest.h"
#include "../ipc/LocalServer.h"

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    gvt::installQtAccessibilityWorkaround();
    app.setApplicationName(QStringLiteral("Gravitino"));
    app.setOrganizationName(QStringLiteral("Gravitino"));

    qRegisterMetaType<gvt::ControlEvent>();
    qRegisterMetaType<gvt::Origin>();

    const QStringList args = app.arguments();
    if (args.contains("--set-builder")) {
        // This utility owns no realtime audio device, so it may run alongside
        // the main DJ app without violating the single MASTER-owner rule.
        app.setStyleSheet(gvt::appStyleSheet());
        gvt::TransitionStore store; store.reload(); gvt::StemSeparator stems;
        gvt::SetRenderWindow window(nullptr,&store,&stems);
        const auto path=args.value(args.indexOf("--set-builder")+1);
        if(!path.isEmpty() && !path.startsWith("--")) window.openSet(path);
        if(args.contains("--recording")) window.showRecording(args.value(args.indexOf("--recording")+1));
        window.show(); return app.exec();
    }
    if (args.contains(QStringLiteral("--selftest")))
        return gvt::runSelfTest(args); // headless: no window, no live device
    if (args.contains("--export-video")) {
        gvt::GvtFile file; QString error;
        if (!gvt::loadTransitionFile(args.value(args.indexOf("--export-video") + 1), file, &error)) {
            std::fprintf(stderr, "%s\n", qUtf8Printable(error)); return 1;
        }
        gvt::showTransitionVideoExport(file, nullptr);
        return app.exec();
    }
    if (args.contains("--render-transition-video")) {
        const auto argument = [&](const QString& key, const QString& fallback = QString()) {
            return args.contains(key) ? args.value(args.indexOf(key) + 1) : fallback;
        };
        gvt::SetRenderRequest request; gvt::GvtFile file; QString error;
        if (!gvt::loadTransitionFile(argument("--render-transition-video"), file, &error)) {
            std::fprintf(stderr, "%s\n", qUtf8Printable(error)); return 1;
        }
        request.transitions = {file}; request.keyLock = !args.contains("--no-key-lock");
        request.catalogPath = argument("--catalog"); request.stemsRoot = argument("--stems-root");
        request.assetPaths = {argument("--outgoing-audio"), argument("--incoming-audio")};
        gvt::TransitionVideoOptions options;
        bool widthOk, leadOk, tailOk;
        options.width = argument("--width", "1080").toInt(&widthOk);
        options.leadInBeats = argument("--lead-in", "8").toDouble(&leadOk);
        options.tailBeats = argument("--tail", "8").toDouble(&tailOk);
        options.showTonePlay = !args.contains("--show-mixer");
        if (!widthOk || !leadOk || !tailOk || argument("--output").isEmpty()) {
            std::fprintf(stderr, "Use --output NEW.mp4 [--width 720|1080] [--lead-in BEATS] [--tail BEATS]\n"); return 1;
        }
        const auto result = gvt::renderTransitionVideo(request, options, argument("--output"),
            [](double fraction, const QString& status) {
                std::printf("%5.1f%% %s\n", fraction * 100, qUtf8Printable(status)); std::fflush(stdout);
            });
        if (!result.completed) { std::fprintf(stderr, "%s\n", qUtf8Printable(result.error)); return 1; }
        std::printf("MP4 ready: %s (%.3f seconds)\n", qUtf8Printable(result.outputPath), result.manifest["duration_seconds"].toDouble());
        return 0;
    }
    if (args.contains("--render-set") || args.contains("--check-set")) {
        const bool check = args.contains("--check-set");
        const int index = args.indexOf(check ? "--check-set" : "--render-set");
        gvt::SetRenderRequest request; QString error;
        if (!gvt::readSetRequest(args.value(index+1), request, &error)) {
            std::fprintf(stderr,"%s\n",qUtf8Printable(error)); return 1;
        }
        const auto plan = gvt::planTransitionSet(request);
        for (const auto& e:plan.errors) std::fprintf(stderr,"%s\n",qUtf8Printable(e));
        if (!plan.valid()) return 1;
        std::printf("%zu transitions / %zu songs, estimated %.1f minutes\n",
            request.transitions.size(),plan.tracks.size(),plan.estimatedSeconds/60);
        if (check) return 0;
        const auto output = args.value(args.indexOf("--output")+1);
        if (!args.contains("--output") || output.isEmpty()) {
            std::fprintf(stderr,"--output <new.wav> is required\n"); return 1;
        }
        const auto result = gvt::renderTransitionSet(request,output,[](double fraction,const QString& status) {
            std::printf("%5.1f%% %s\n",fraction*100,qUtf8Printable(status)); std::fflush(stdout);
        });
        if (!result.completed) { std::fprintf(stderr,"%s\n",qUtf8Printable(result.error)); return 1; }
        std::printf("WAV ready: %s (%.3f seconds)\n",qUtf8Printable(output),result.manifest.value("duration_seconds").toDouble());
        return 0;
    }
    if (args.contains(QStringLiteral("--convert-transitions"))) {
        gvt::TransitionStore store;
        QStringList converted;
        QStringList errors;
        const int count = store.convertAllLegacy(&converted, &errors);
        std::printf("Transition directory: %s\n",
                    qUtf8Printable(store.directory()));
        for (const QString& path : converted)
            std::printf("converted: %s\n", qUtf8Printable(path));
        for (const QString& error : errors)
            std::fprintf(stderr, "conversion failed: %s\n",
                         qUtf8Printable(error));
        std::printf("Converted %d legacy transition%s; %lld error%s.\n",
                    count, count == 1 ? "" : "s",
                    static_cast<long long>(errors.size()),
                    errors.size() == 1 ? "" : "s");
        return errors.isEmpty() ? 0 : 1;
    }
    if (args.contains(QStringLiteral("--upgrade-transition-loops"))) {
        gvt::TransitionStore store;
        QStringList upgraded;
        QStringList errors;
        const int count = store.upgradePortableSavedLoops(&upgraded, &errors);
        std::printf("Transition directory: %s\n",
                    qUtf8Printable(store.directory()));
        for (const QString& path : upgraded)
            std::printf("upgraded: %s\n", qUtf8Printable(path));
        for (const QString& error : errors)
            std::fprintf(stderr, "upgrade failed: %s\n",
                         qUtf8Printable(error));
        std::printf("Upgraded %d portable transition%s; %lld error%s.\n",
                    count, count == 1 ? "" : "s",
                    static_cast<long long>(errors.size()),
                    errors.size() == 1 ? "" : "s");
        return errors.isEmpty() ? 0 : 1;
    }

    // Two GUI processes would each open their own CoreAudio stream. A hidden
    // older process can then sound exactly like one deck is playing two tracks
    // at once, even though each process has only one source per deck. Hold a
    // per-user lock for the full GUI lifetime so only one audio engine exists.
    const QString lockPath = QDir(
        QStandardPaths::writableLocation(QStandardPaths::TempLocation))
        .filePath(QStringLiteral("gravitino-dj-gui.lock"));
    QLockFile instanceLock(lockPath);
    if (!instanceLock.tryLock(0)) {
        QMessageBox::information(
            nullptr, QObject::tr("Gravitino is already running"),
            QObject::tr("Another Gravitino window already owns the audio "
                        "output. Close or use that window before opening a "
                        "new one."));
        return 0;
    }

    app.setStyleSheet(gvt::appStyleSheet());

    // Engine-side objects are heap-allocated with process lifetime (never
    // deleted): TransitionStore/Recorder/Player use pImpl without a declared
    // destructor in their pinned headers, so destroying them from this TU
    // would not compile — and none of these should die before the UI anyway.
    auto* bus = new gvt::ControlBus;
    auto* engine = new gvt::AudioEngine(bus);
    auto* library = new gvt::TrackLibrary;
    library->scanFolder(QString()); // default: ~/Music
    auto* store = new gvt::TransitionStore;
    store->reload();
    auto* recorder = new gvt::TransitionRecorder(bus, engine);
    auto* player = new gvt::TransitionPlayer(bus, engine);
    auto* midi = new gvt::MidiEngine(bus, engine);
    midi->start();
    auto* masterRec = new gvt::MasterRecorder;
    engine->masterTap.store(masterRec);
    auto* stems = new gvt::StemSeparator;

    QString audioError;
    const QString preferredOutput =
        QSettings().value(QStringLiteral("audio/outputDevice")).toString();
    bool audioOk = engine->start(preferredOutput, &audioError);

    gvt::MainWindow win(bus, engine, library, store, recorder, player, midi,
                        masterRec, stems);
    win.show();
    if(!args.contains("--no-ipc")) {
        QString ipcError;
        if(!win.startLocalControl(gvt::LocalServer::defaultPath(),&ipcError))
            qWarning().noquote()<<"Local IPC unavailable:"<<ipcError;
    }

    if (args.contains(QStringLiteral("--cue-test"))) {
        QTimer::singleShot(1500, &win, [engine] {
            engine->startHeadphoneTest(4000);
        });
        QTimer::singleShot(2200, &win, [engine] {
            qInfo().noquote() << "FLX4 headphone diagnostic signal peak:"
                              << engine->headphoneSignalLevel();
        });
    }

    // Dev flag: --autoload "<substr for deck A>" "<substr for deck B>" loads
    // the first library tracks whose path matches each substring once analyzed
    // (defaults: Demo Track 1 / Demo Track 2). Used for automated UI testing.
    if (args.contains(QStringLiteral("--autoload"))) {
        const int ai = args.indexOf(QStringLiteral("--autoload"));
        const QString wantA = args.value(ai + 1).isEmpty() || args.value(ai + 1).startsWith("--")
                                  ? QStringLiteral("Demo Track 1") : args.value(ai + 1);
        const QString wantB = args.value(ai + 2).isEmpty() || args.value(ai + 2).startsWith("--")
                                  ? QStringLiteral("Demo Track 2") : args.value(ai + 2);
        auto* poll = new QTimer(&win);
        QObject::connect(poll, &QTimer::timeout, [&win, library, engine, poll, wantA, wantB]() {
            static bool loadedA = false, loadedB = false;
            for (int r = 0; r < library->trackCount(); ++r) {
                const QString p = library->pathAt(r);
                gvt::TrackDataPtr t;
                if (!loadedA && p.contains(wantA, Qt::CaseInsensitive) && (t = library->trackAt(r))) {
                    engine->deck(0).loadTrack(t); win.notifyTrackLoaded(0); loadedA = true;
                }
                if (!loadedB && p.contains(wantB, Qt::CaseInsensitive) && (t = library->trackAt(r))) {
                    engine->deck(1).loadTrack(t); win.notifyTrackLoaded(1); loadedB = true;
                }
            }
            if (loadedA && loadedB) poll->stop();
        });
        poll->start(500);
    }

    if (!audioOk) {
        QMessageBox::warning(
            &win, QObject::tr("Audio device unavailable"),
            QObject::tr("Couldn't start audio output:\n%1\n\n"
                        "Gravitino will reconnect automatically when this output returns. "
                        "You can also select another device in Settings > Audio Output.")
                .arg(audioError));
    }

    return app.exec();
}
