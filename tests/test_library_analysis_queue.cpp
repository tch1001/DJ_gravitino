// Protects interactive analysis priority, truthful progress, and safe deferred
// deck loads using gated workers and isolated audio/cache fixtures.
#include "library/TrackLibrary.h"
#include "library/LibraryAnalysisInternal.h"
#include "ui/LibraryWidget.h"
#include "ui/TransitionStatusCache.h"
#include "ui/Theme.h"
#include "control/ControlBus.h"
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QPersistentModelIndex>
#include <QSettings>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; \
} } while (0)

bool until(const std::function<bool()>& condition)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < 5000) {
        QCoreApplication::processEvents();
        QThread::msleep(1);
    }
    return condition();
}

QString fixtures(const QString& root, const QString& folder, int begin, int end)
{
    const QString dir = root + '/' + folder;
    CHECK(QDir().mkpath(dir));
    for (int i = begin; i < end; ++i) {
        QFile file(dir + QStringLiteral("/%1.wav").arg(i, 2, 10, QLatin1Char('0')));
        CHECK(file.open(QIODevice::WriteOnly));
        file.write("synthetic worker fixture");
    }
    return dir;
}

struct Workers {
    std::array<std::atomic<int>, 32> calls{};
    std::array<std::atomic<bool>, 32> released{};
    std::array<std::atomic<bool>, 32> fail{};
    std::array<std::atomic<double>, 32> fraction{};
    gvt::detail::LibraryAnalyzer analyzer()
    {
        return [this](const QString& path, QString* error,
                      const gvt::detail::AnalysisProgress& progress) {
            const int n = QFileInfo(path).baseName().toInt();
            ++calls[n];
            while (!released[n]) {
                progress(fraction[n], QStringLiteral("Waveform"));
                QThread::msleep(1);
            }
            if (fail[n]) {
                *error = QStringLiteral("Broken test audio");
                return gvt::TrackDataPtr{};
            }
            auto track = std::make_shared<gvt::TrackData>();
            track->filePath = path;
            track->title = QStringLiteral("Track %1").arg(n);
            track->pcm.resize(128, .1f);
            track->bpm = 120;
            track->fingerprint = QStringLiteral("gvfp1:queue-%1").arg(n);
            progress(.99, QStringLiteral("Finishing"));
            return track;
        };
    }
    void releaseAll() { for (auto& release : released) release = true; }
};

void load_requests_skip_background_work_and_do_not_duplicate(const QString& root)
{
    Workers work;
    gvt::TrackLibrary library;
    library.setAutoLoadingPaused(false);
    gvt::detail::setLibraryAnalyzerForTesting(library, work.analyzer());
    library.scanFolder(fixtures(root, "priority", 0, 8));
    CHECK(until([&] { return work.calls[0] && work.calls[1] && work.calls[2]; }));
    CHECK(!work.calls[3]);
    CHECK(library.index(7, 5).data().toString().contains("Queued"));
    CHECK(library.index(7, 5).data(gvt::TrackLibrary::AnalysisProgressRole).toDouble() == 0);
    CHECK(!library.prioritizeAnalysis(-1));
    CHECK(!library.prioritizeAnalysis(99));
    CHECK(library.prioritizeAnalysis(7));
    CHECK(until([&] { return work.calls[7] == 1; }));
    CHECK(!work.calls[3]); // fourth slot really is available to the clicked song
    CHECK(library.prioritizeAnalysis(7));
    CHECK(work.calls[7] == 1);
    work.fraction[7] = .47;
    CHECK(until([&] { return library.index(7, 5).data(
        gvt::TrackLibrary::AnalysisProgressRole).toDouble() == .47; }));
    work.fraction[7] = .1; // regressing reports cannot make the UI go backwards
    QElapsedTimer throttle;
    throttle.start();
    CHECK(until([&] { return throttle.elapsed() > 150; }));
    CHECK(library.index(7, 5).data(gvt::TrackLibrary::AnalysisProgressRole).toDouble() == .47);
    CHECK(library.prioritizeAnalysis(5));
    CHECK(library.prioritizeAnalysis(6));
    CHECK(library.prioritizeAnalysis(6));
    work.released[7] = true;
    CHECK(until([&] { return work.calls[6] == 1; }));
    CHECK(!work.calls[5]);
    CHECK(library.trackAt(7));
    CHECK(library.index(7, 5).data(gvt::TrackLibrary::AnalysisProgressRole).toDouble() == 1);
    work.released[6] = true;
    CHECK(until([&] { return work.calls[5] == 1; }));
    work.releaseAll();
    CHECK(until([&] {
        for (int i = 0; i < 8; ++i) if (!library.trackAt(i)) return false;
        return true;
    }));
    for (int i = 0; i < 8; ++i) CHECK(work.calls[i] == 1);
}

void long_recordings_load_on_demand_and_clear_safely(const QString& root)
{
    using namespace gvt;
    const auto dir=root+"/long-audio"; CHECK(QDir().mkpath(dir));
    const std::array<double,4> durations{600.0,600.001,1200.0,1800.0};
    const auto create=[&](int n,const QString& folder) {
        CHECK(QDir().mkpath(folder));
        const auto path=folder+QStringLiteral("/%1.wav").arg(n,2,10,QLatin1Char('0'));
        QFile file(path); CHECK(file.open(QIODevice::WriteOnly));
        QDataStream out(&file); out.setByteOrder(QDataStream::LittleEndian);
        const auto bytes=quint32(std::llround(durations[n]*1000)*2);
        file.write("RIFF",4); out << quint32(36+bytes); file.write("WAVEfmt ",8);
        out << quint32(16) << quint16(1) << quint16(1) << quint32(1000) << quint32(2000) << quint16(2) << quint16(16);
        file.write("data",4); out << bytes; CHECK(file.resize(44+bytes));
        return path;
    };
    for(int n=0;n<3;++n) create(n,dir);
    std::array<std::atomic<int>,4> calls{};
    TrackLibrary library;
    library.setAutoLoadingPaused(false);
    const detail::LibraryAnalyzer analyzer=[&](const QString& path,QString*,const detail::AnalysisProgress&) {
        const int n=QFileInfo(path).baseName().toInt(); ++calls[n];
        auto track=std::make_shared<TrackData>(); track->filePath=path;
        track->title=QStringLiteral("Recording %1").arg(n); track->durationSec=durations[n];
        track->bpm=123.456; track->firstBeatSec=.375; track->camelotKey="8A";
        track->fingerprint=QStringLiteral("gvfp1:long-%1").arg(n);
        track->hotCues[0]=42.5; track->savedLoops[0]={12.0,16.0,"Keep"};
        track->pcm.resize(32768,.25f); track->overviewPeaks.resize(32,.5f);
        return track;
    };
    detail::setLibraryAnalyzerForTesting(library,analyzer);
    int checked=0,total=0;
    QObject::connect(&library,&TrackLibrary::scanProgress,&library,[&](int done,int count){checked=done; total=count;});
    library.scanFolder(dir);
    CHECK(until([&]{return checked==3;}));
    CHECK(calls[0]==1 && calls[1]==0 && calls[2]==0);
    CHECK(library.trackAt(0)); // Exactly 10 minutes remains an ordinary track.
    CHECK(!library.trackAt(1) && !library.trackAt(2));
    CHECK(library.profileAt(1) && library.profileAt(1)->durationSec>600.0);
    CHECK(library.index(1,4).data(Qt::UserRole).toDouble()>600.0);
    CHECK(library.index(1,5).data().toString().contains("not loaded"));
    CHECK(!library.index(1,5).data(TrackLibrary::AnalysisProgressRole).isValid());
    // Import alone must not allocate a long recording either.
    CHECK(library.addAudioFiles({create(3,root+"/long-import")})==1);
    CHECK(until([&]{return checked==4;})); CHECK(total==4 && calls[3]==0);
    ControlBus bus; AudioEngine engine(&bus); TransitionStore store;
    LibraryWidget widget(&library,&engine,&store); widget.show();
    auto* table=widget.findChild<QTableView*>("trackLibraryTable");
    auto* load=widget.findChild<QPushButton*>("libraryLoadA");
    auto* clear=widget.findChild<QPushButton*>("libraryClearLongAudio");
    auto* status=widget.findChild<QLabel*>("libraryMemoryStatus");
    CHECK(table && load && clear && status);
    if(!table || !load || !clear || !status) return;
    // Explicit Load hydrates a deferred track using the usual safe pending load.
    auto* proxy=qobject_cast<QSortFilterProxyModel*>(table->model()); CHECK(proxy);
    table->setCurrentIndex(proxy->mapFromSource(library.index(1,0)));
    load->click(); CHECK(until([&]{return bool(engine.deck(0).track());}));
    CHECK(calls[1]==1 && engine.deck(0).track()==library.trackAt(1));
    library.prioritizeAnalysis(2); CHECK(until([&]{return bool(library.trackAt(2));}));
    auto pendingReference=library.trackAt(2); // editor/render references are protected too
    auto result=library.clearLongAudioFromRam();
    CHECK(result.cleared==0 && result.inUse==2 && result.bytesFreed==0);
    pendingReference.reset();
    clear->click(); CHECK(!library.trackAt(2));
    CHECK(library.trackAt(1) && !engine.deck(0).track()->pcm.empty());
    CHECK(status->text().contains("1 long recordings cleared"));
    const auto profile=library.profileAt(2);
    CHECK(profile && profile->pcm.empty() && profile->overviewPeaks.empty());
    CHECK(profile->bpm==123.456 && profile->firstBeatSec==.375 && profile->camelotKey=="8A");
    CHECK(profile->hotCues[0]==42.5 && profile->savedLoops[0].label=="Keep");
    CHECK(library.index(2,0).data().toString()=="Recording 2");
    CHECK(library.index(2,2).data(Qt::UserRole).toDouble()==123.456);
    CHECK(checked==total && calls[2]==1); // Clearing never schedules a reload.
    CHECK(library.prioritizeAnalysis(2));
    CHECK(until([&]{return calls[2]==2 && bool(library.trackAt(2));}));
    CHECK(checked==total); // Reloads do not inflate the scan count.
    engine.deck(0).loadTrack({});
    result=library.clearLongAudioFromRam();
    CHECK(result.cleared==2 && result.bytesFreed>0 && result.inUse==0);
    CHECK(library.trackAt(0) && !library.trackAt(1) && !library.trackAt(2));
    library.scanFolder(dir);
    CHECK(checked==4 && total==4 && calls[0]==1);
    CHECK(!library.trackAt(1) && !library.trackAt(2)); // Reopen keeps cleared audio unloaded.
    // A fresh scan still honors LOAD arriving during its header probe.
    TrackLibrary fresh;
    fresh.setAutoLoadingPaused(false);
    detail::setLibraryAnalyzerForTesting(fresh,analyzer);
    fresh.scanFolder(dir); CHECK(fresh.prioritizeAnalysis(1));
    CHECK(until([&]{return bool(fresh.trackAt(1));}));
    CHECK(calls[1]==2 && !fresh.trackAt(2));
}

void reopening_a_folder_only_adds_new_files(const QString& root)
{
    using namespace gvt;
    Workers work;
    work.released[0]=true;
    TrackLibrary library;
    library.setAutoLoadingPaused(false);
    detail::setLibraryAnalyzerForTesting(library,work.analyzer());
    const auto dir=fixtures(root,"incremental",0,6);
    library.scanFolder(dir);
    CHECK(until([&]{return library.trackAt(0) && work.calls[1] && work.calls[2] && work.calls[3];}));
    auto loaded=library.trackAt(0);
    QPersistentModelIndex existing(library.index(0,0));
    int resets=0,checked=0,total=0;
    QObject::connect(&library,&TrackLibrary::modelReset,&library,[&]{++resets;});
    QObject::connect(&library,&TrackLibrary::scanProgress,&library,[&](int done,int count){checked=done;total=count;});
    ControlBus bus; AudioEngine engine(&bus); TransitionStore store;
    LibraryWidget widget(&library,&engine,&store);
    auto* table=widget.findChild<QTableView*>("trackLibraryTable");
    auto* load=widget.findChild<QPushButton*>("libraryLoadA");
    CHECK(table && load);
    if (!table || !load) return;
    auto* proxy=qobject_cast<QSortFilterProxyModel*>(table->model()); CHECK(proxy);
    table->setCurrentIndex(proxy->mapFromSource(library.index(5,0)));
    load->click(); CHECK(until([&]{return work.calls[5]==1;}));
    fixtures(root,"incremental",6,7); // Download a request while existing jobs run.
    library.scanFolder(dir+"/.");
    library.scanFolder(dir);
    CHECK(resets==0 && existing.isValid() && library.trackAt(0)==loaded);
    CHECK(library.trackCount()==7 && checked==1 && total==7);
    CHECK(table->currentIndex().data().toString()==library.index(5,0).data().toString());
    CHECK(work.calls[0]==1 && work.calls[1]==1 && work.calls[2]==1 && work.calls[3]==1 && work.calls[5]==1);
    work.releaseAll();
    CHECK(until([&]{return checked==7 && bool(engine.deck(0).track());}));
    CHECK(engine.deck(0).track()==library.trackAt(5)); // Pending LOAD survived the reopen.
    library.scanFolder(dir);
    for(int i=0;i<7;++i) CHECK(work.calls[i]==1);
    CHECK(resets==0 && library.trackAt(0)==loaded);
}

void every_launch_starts_paused_and_manual_loads_still_work(const QString& root)
{
    using namespace gvt;
    Workers work;
    // A Resume saved by an older version must not start background workers.
    QSettings().setValue("library/autoLoadingPaused", false);
    TrackLibrary library;
    CHECK(library.autoLoadingPaused());
    detail::setLibraryAnalyzerForTesting(library,work.analyzer());
    { TrackLibrary nextLaunch; CHECK(nextLaunch.autoLoadingPaused()); }
    int checked=0,total=0,ready=0;
    QObject::connect(&library,&TrackLibrary::scanProgress,&library,[&](int done,int count){checked=done;total=count;});
    QObject::connect(&library,&TrackLibrary::trackReady,&library,[&](int){++ready;});
    library.scanFolder(fixtures(root,"pause",0,6));
    CHECK(library.addAudioFiles({fixtures(root,"paused-import",10,11)+"/10.wav"})==1);
    QCoreApplication::processEvents();
    for(int i=0;i<32;++i) CHECK(work.calls[i]==0);
    CHECK(library.index(0,5).data().toString().contains("paused"));
    ControlBus bus; AudioEngine engine(&bus); TransitionStore store;
    LibraryWidget widget(&library,&engine,&store); widget.show();
    auto* table=widget.findChild<QTableView*>("trackLibraryTable");
    auto* load=widget.findChild<QPushButton*>("libraryLoadA");
    auto* pause=widget.findChild<QPushButton*>("libraryPauseAutoLoading");
    CHECK(table && load && pause);
    if(!table || !load || !pause) { library.setAutoLoadingPaused(false); return; }
    CHECK(pause->isChecked() && pause->text()=="Resume auto loading");
    auto* proxy=qobject_cast<QSortFilterProxyModel*>(table->model()); CHECK(proxy);
    table->setCurrentIndex(proxy->mapFromSource(library.index(5,0)));
    work.released[5]=true;
    load->click(); CHECK(until([&]{return bool(engine.deck(0).track());}));
    CHECK(library.autoLoadingPaused() && work.calls[5]==1 && checked==1 && ready==1);
    CHECK(work.calls[0]==0 && work.calls[10]==0);
    const auto loaded=library.trackAt(5);
    pause->click();
    CHECK(!library.autoLoadingPaused() && pause->text()=="Pause auto loading");
    // Imports keep priority when resumed, followed by ordinary background jobs.
    CHECK(until([&]{return work.calls[10] && work.calls[0] && work.calls[1];}));
    CHECK(library.prioritizeAnalysis(4));
    CHECK(until([&]{return work.calls[4]==1;}));
    pause->click();
    // Promote a just-cancelled background job before processing its completion.
    work.released[1]=true;
    CHECK(library.prioritizeAnalysis(1));
    CHECK(until([&]{
        return library.trackAt(1) && !library.index(0,5).data(TrackLibrary::AnalysisActiveRole).toBool() &&
            !library.index(6,5).data(TrackLibrary::AnalysisActiveRole).toBool();
    }));
    CHECK(work.calls[1]==2 && checked==2 && ready==2 && total==7);
    CHECK(library.index(4,5).data(TrackLibrary::AnalysisActiveRole).toBool());
    work.released[4]=true;
    CHECK(until([&]{return bool(library.trackAt(4));}));
    CHECK(work.calls[4]==1 && checked==3 && ready==3); // In-flight manual LOAD was not cancelled.
    CHECK(library.trackAt(5)==loaded && engine.deck(0).track()==loaded);
    CHECK(library.index(0,5).data(TrackLibrary::AnalysisErrorRole).toString().isEmpty());
    CHECK(library.index(0,5).data().toString().contains("paused"));
    { TrackLibrary nextLaunch; CHECK(nextLaunch.autoLoadingPaused()); }
    work.releaseAll(); pause->click();
    CHECK(until([&]{return checked==7;}));
    CHECK(ready==7 && work.calls[5]==1 && work.calls[4]==1 && work.calls[0]==2 && work.calls[10]==2);
    { TrackLibrary nextLaunch; CHECK(nextLaunch.autoLoadingPaused()); }
    CHECK(!library.autoLoadingPaused()); // A new session does not pause this one.
}

void transition_click_prioritizes_both_songs_and_waits_for_verified_audio(const QString& root)
{
    using namespace gvt;
    Workers work;
    ControlBus bus; AudioEngine engine(&bus);
    TrackLibrary library;
    library.setAutoLoadingPaused(false); TransitionStore transitions;
    const auto dir = fixtures(root, "transition-priority", 0, 9);
    for (int n : {7, 8}) {
        TrackData profile;
        profile.filePath = dir + QStringLiteral("/%1.wav").arg(n, 2, 10, QLatin1Char('0'));
        profile.title = QStringLiteral("Track %1").arg(n);
        profile.fingerprint = QStringLiteral("gvfp1:queue-%1").arg(n);
        profile.bpm = 120; profile.durationSec = 16;
        CHECK(!library.songCatalog()->registerAsset(profile).isEmpty());
    }
    detail::setLibraryAnalyzerForTesting(library, work.analyzer());
    library.scanFolder(dir);
    GvtFile file;
    file.name = "Priority both sides"; file.masterBpm = 120; file.endBeat = 8;
    file.from.title = "Track 7"; file.from.fingerprint = "gvfp1:queue-7";
    file.to.title = "Track 8"; file.to.fingerprint = "gvfp1:queue-8";
    file.from.bpm = file.to.bpm = 120; file.from.durationSec = file.to.durationSec = 16;
    QString error; CHECK(!transitions.save(file, &error).isEmpty());
    LibraryWidget widget(&library, &engine, &transitions);
    auto* tab = widget.findChild<QPushButton*>("transitionLibraryTab");
    auto* table = widget.findChild<QTableView*>("transitionLibraryTable");
    CHECK(tab && table);
    if (!tab || !table) { work.releaseAll(); return; }
    tab->click();
    int selected = 0;
    QObject::connect(&widget, &LibraryWidget::transitionSelected, &widget,
        [&](const QString& path) { if (!path.isEmpty()) ++selected; });
    const auto click = [&] {
        CHECK(QMetaObject::invokeMethod(&widget, "onTransitionClicked", Qt::DirectConnection,
            Q_ARG(QModelIndex, table->model()->index(0, 0))));
    };
    CHECK(table->model()->headerData(7, Qt::Horizontal).toString() == "Status");
    CHECK(until([&] { return table->model()->index(0, 7).data().toString().contains("Queued"); }));
    click();
    CHECK(until([&] { return work.calls[7] == 1; }));
    CHECK(!engine.deck(0).track() && !engine.deck(1).track() && selected == 0);
    CHECK(until([&] { return table->model()->index(0, 7).data().toString().contains("priority"); }));
    work.released[7] = true;
    CHECK(until([&] { return work.calls[8] == 1; }));
    CHECK(!engine.deck(0).track() && !engine.deck(1).track());
    work.released[8] = true;
    CHECK(until([&] { return selected == 1; }));
    CHECK(engine.deck(0).track() == library.trackAt(7));
    CHECK(engine.deck(1).track() == library.trackAt(8));
    CHECK(until([&] { return table->model()->index(0, 7).data().toString() == "Ready (2/2 songs)"; }));
    work.releaseAll();
    CHECK(until([&] { return bool(library.trackAt(6)); }));
    QString removeError; CHECK(transitions.deleteTransition(file, &removeError));
}

void progress_never_repeats_matching_and_invalidations_stay_local()
{
    using Cache = gvt::detail::TransitionStatusCache;
    Cache cache;
    constexpr int edges = 120, tracks = 500;
    cache.reset(edges, tracks);
    int calls = 0;
    const auto drain = [&] {
        while (cache.hasPending()) cache.processOne([&](int edge, bool outgoing, int track) {
            ++calls;
            return track == edge + (outgoing ? 0 : 1);
        });
    };
    drain();
    CHECK(calls == edges * 2 * tracks);
    for (int edge = 0; edge < edges; ++edge) cache.takeDirty(edge);
    for (int repeat = 0; repeat < 1000; ++repeat) cache.progressChanged(7);
    CHECK(!cache.hasPending());
    CHECK(cache.takeDirty(6) && cache.takeDirty(7));
    CHECK(!cache.takeDirty(8));
    CHECK(cache.row(7).endpoints[0][7] == Cache::Match::Yes);
    calls = 0;
    cache.invalidateTrack(7);
    cache.invalidateTrack(7); // one pending check, even during progress storms
    drain();
    CHECK(calls == edges * 2);
    calls = 0;
    cache.invalidateEndpoint(6, 1);
    drain();
    CHECK(calls == tracks);
    calls = 0;
    cache.appendTracks(tracks + 1);
    drain();
    CHECK(calls == edges * 2);
    // A rescan/store reload cancels all pending references to old row indices.
    cache.invalidateTrack(499);
    cache.reset(1, 2);
    calls = 0;
    drain();
    CHECK(calls == 4);
}

void alternate_audio_is_suggested_and_local_defaults_never_replace_playing_audio(const QString& root)
{
    using namespace gvt;
    const auto oldTransitions = qgetenv("GRAVITINO_TRANSITIONS_DIR");
    qputenv("GRAVITINO_TRANSITIONS_DIR", (root + "/alternate-transitions").toUtf8());
    Workers work; work.releaseAll();
    TrackLibrary library;
    library.setAutoLoadingPaused(false);
    detail::setLibraryAnalyzerForTesting(library, work.analyzer());
    library.scanFolder(fixtures(root, "alternates", 0, 4));
    CHECK(until([&] { return library.trackAt(0) && library.trackAt(1) && library.trackAt(2) && library.trackAt(3); }));
    auto a = library.trackAt(0), b = library.trackAt(1);
    auto alternateA = library.trackAt(2), alternateB = library.trackAt(3);
    if (!a || !b || !alternateA || !alternateB) return;
    TransitionStore store; store.setSongCatalog(library.songCatalog());
    GvtFile file;
    file.name = "ZZZ confirmed alternate"; file.masterBpm = 120; file.endBeat = 4;
    file.from.title = a->title; file.from.fingerprint = a->fingerprint; file.from.bpm = 120;
    file.to.title = b->title; file.to.fingerprint = b->fingerprint; file.to.bpm = 120;
    file.from.durationSec = file.to.durationSec = 16;
    QString error;
    CHECK(!store.save(file, &error).isEmpty());
    GvtFile other = file; other.id.clear(); other.filePath.clear(); other.name = "AAA unrelated";
    CHECK(!store.save(other, &error).isEmpty());
    QFile recipe(file.filePath); CHECK(recipe.open(QIODevice::ReadOnly)); const auto before = recipe.readAll(); recipe.close();
    ControlBus bus; AudioEngine engine(&bus);
    LibraryWidget widget(&library, &engine, &store); widget.resize(1000, 600); widget.show();
    auto* tab = widget.findChild<QPushButton*>("transitionLibraryTab");
    auto* table = widget.findChild<QTableView*>("transitionLibraryTable");
    CHECK(tab && table); if (!tab || !table) return;
    tab->click(); table->sortByColumn(3, Qt::AscendingOrder);
    engine.deck(0).loadTrack(alternateA); engine.deck(0).playing.store(true);
    CHECK(until([&] { return table->model()->index(0, 3).data().toString() == other.name; }));
    CHECK(!isReliableTrackMatch(matchTrack(file.from, *alternateA)));
    for (const auto& [original, alternate] : {std::pair{a, alternateA}, std::pair{b, alternateB}}) {
        CHECK(library.songCatalog()->confirmBinding(alternate->filePath, original->songId, 0, &error));
        alternate->songId = original->songId;
        alternate->isAlignedReplacement = true;
    }
    QElapsedTimer priorityRefresh; priorityRefresh.start();
    CHECK(until([&] { return priorityRefresh.elapsed() > 150; }));
    CHECK(!table->model()->index(0, 0).data(Qt::UserRole + 1).toBool());
    CHECK(library.songCatalog()->confirmEndpointBinding(file.id, true, a->songId, &error));
    CHECK(library.songCatalog()->confirmEndpointBinding(file.id, false, b->songId, &error));
    library.rebuildTransitionGraph(store);
    CHECK(until([&] { return table->model()->index(0, 3).data().toString() == file.name; }));
    CHECK(table->model()->index(0, 0).data(Qt::UserRole + 1).toBool());
    table->sortByColumn(3, Qt::DescendingOrder);
    CHECK(table->model()->index(0, 3).data().toString() == file.name);
    auto legacy = file; legacy.sourceFormat = TransitionSourceFormat::LegacyGvt;
    CHECK(!store.matchesEndpoint(legacy, true, *alternateA));
    // Both endpoints independently offer both files, with paths distinguishing encodes.
    table->setCurrentIndex(table->model()->index(0, 0));
    QTimer::singleShot(0, &widget, [&] {
        auto* dialog = widget.findChild<QDialog*>("transitionDefaultAudioDialog");
        CHECK(dialog); if (!dialog) return;
        auto* out = dialog->findChild<QComboBox*>("defaultOutgoingAudio");
        auto* in = dialog->findChild<QComboBox*>("defaultIncomingAudio");
        auto* save = dialog->findChild<QPushButton*>("saveDefaultAudio");
        CHECK(out && in && save);
        if (!out || !in || !save) { dialog->reject(); return; }
        CHECK(out->count() == 3 && in->count() == 3);
        out->setCurrentIndex(out->findData(alternateA->filePath));
        in->setCurrentIndex(in->findData(alternateB->filePath));
        CHECK(save->isEnabled());
        dialog->grab().save("/tmp/gravitino-default-audio-test.png");
        save->click();
        if (dialog->isVisible()) dialog->reject(); // Never hang on a failed assertion.
    });
    CHECK(QMetaObject::invokeMethod(&widget, "chooseSelectedDefaultAudio", Qt::DirectConnection));
    CHECK(store.preferredAsset(file, true) == alternateA->filePath);
    CHECK(store.preferredAsset(file, false) == alternateB->filePath);
    SongCatalog reloaded(library.songCatalog()->path());
    CHECK(reloaded.preferredAsset(file.id, true) == alternateA->filePath);
    CHECK(!store.setPreferredAssets(file, b->filePath, alternateB->filePath, &error));
    CHECK(store.preferredAsset(file, true) == alternateA->filePath);
    // Selection honors defaults while stopped, then preserves a different compatible playing file.
    engine.deck(0).playing.store(false);
    auto click = [&] {
        int row = 0;
        while (row < table->model()->rowCount() && table->model()->index(row, 3).data().toString() != file.name) ++row;
        CHECK(row < table->model()->rowCount());
        CHECK(QMetaObject::invokeMethod(&widget, "onTransitionClicked", Qt::DirectConnection,
            Q_ARG(QModelIndex, table->model()->index(row, 0))));
    };
    click();
    CHECK(engine.deck(0).track() == alternateA && engine.deck(1).track() == alternateB);
    click(); // deselect, allowing another explicit load
    engine.deck(0).loadTrack(a); engine.deck(0).playing.store(true);
    click();
    CHECK(engine.deck(0).track() == a && engine.deck(0).playing.load());
    CHECK(engine.deck(1).track() == alternateB);
    engine.deck(0).playing.store(false);
    click(); // deselect
    const auto hidden = alternateA->filePath + ".unavailable";
    CHECK(QFile::rename(alternateA->filePath, hidden));
    click(); // unavailable default falls back to the remaining compatible file
    CHECK(engine.deck(0).track() == a && engine.deck(1).track() == alternateB);
    table->setCurrentIndex(table->model()->index(0, 0));
    QTimer::singleShot(0, &widget, [&] {
        auto* dialog = widget.findChild<QDialog*>("transitionDefaultAudioDialog");
        CHECK(dialog); if (!dialog) return;
        auto* out = dialog->findChild<QComboBox*>("defaultOutgoingAudio");
        auto* save = dialog->findChild<QPushButton*>("saveDefaultAudio");
        CHECK(out && out->currentText().contains("Unavailable"));
        CHECK(save && !save->isEnabled());
        if (out) out->setCurrentIndex(0);
        CHECK(save && save->isEnabled());
        dialog->reject(); // cancel keeps the saved preference
    });
    CHECK(QMetaObject::invokeMethod(&widget, "chooseSelectedDefaultAudio", Qt::DirectConnection));
    CHECK(store.preferredAsset(file, true) == alternateA->filePath);
    CHECK(QFile::rename(hidden, alternateA->filePath));
    CHECK(store.setPreferredAssets(file, {}, {}, &error));
    CHECK(store.preferredAsset(file, true).isEmpty() && store.preferredAsset(file, false).isEmpty());
    CHECK(recipe.open(QIODevice::ReadOnly)); CHECK(recipe.readAll() == before);
    qputenv("GRAVITINO_TRANSITIONS_DIR", oldTransitions);
}

void searching_and_painting_do_not_rescan_songs_during_analysis(const QString& root)
{
    using namespace gvt;
    const auto previousTransitions = qgetenv("GRAVITINO_TRANSITIONS_DIR");
    const auto previousCatalog = qgetenv("GRAVITINO_CATALOG_PATH");
    qputenv("GRAVITINO_TRANSITIONS_DIR", (root + "/search-transitions").toUtf8());
    qputenv("GRAVITINO_CATALOG_PATH", (root + "/search-catalog.json").toUtf8());
    struct CountingLibrary : TrackLibrary {
        mutable int statusReads = 0;
        QVariant data(const QModelIndex& index, int role) const override
        {
            if (index.column() == 5) ++statusReads;
            return TrackLibrary::data(index, role);
        }
    } library;
    library.setAutoLoadingPaused(false);
    Workers work;
    const auto dir = fixtures(root, "search-audio", 0, 24);
    std::vector<TrackDataPtr> profiles;
    for (int i = 0; i < 24; ++i) {
        auto profile = std::make_shared<TrackData>();
        profile->filePath = dir + QStringLiteral("/%1.wav").arg(i, 2, 10, QLatin1Char('0'));
        profile->title = i == 21 ? "Le Gayi" : QStringLiteral("Track %1").arg(i);
        profile->fingerprint = QStringLiteral("gvfp1:queue-%1").arg(i);
        QByteArray bytes(256, 0);
        for (int j = 0; j < bytes.size(); ++j) bytes[j] = char((i * 71 + j * (i + 31)) % 256);
        profile->structureFingerprint = "gvsf2:" + QString::fromLatin1(bytes.toHex());
        profile->bpm = 120; profile->durationSec = 16;
        profile->songId = library.songCatalog()->registerAsset(*profile);
        CHECK(!profile->songId.isEmpty());
        profiles.push_back(profile);
    }
    detail::setLibraryAnalyzerForTesting(library,
        [analyze = work.analyzer(), profiles](const QString& path, QString* error,
                                            const detail::AnalysisProgress& progress) {
            auto track = analyze(path, error, progress);
            const int row = QFileInfo(path).baseName().toInt();
            if (track && row < static_cast<int>(profiles.size())) {
                // A retry decodes the same audio as its cached identity, not a
                // structurally different replacement with a new canonical ID.
                track->structureFingerprint = profiles[row]->structureFingerprint;
                track->durationSec = profiles[row]->durationSec;
                track->title = profiles[row]->title;
            }
            return track;
        });
    library.scanFolder(dir);
    TransitionStore transitions;
    transitions.setSongCatalog(library.songCatalog());
    QDir().mkpath(transitions.directory());
    for (int edge = 0; edge < 120; ++edge) {
        GvtFile file;
        file.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        file.name = QStringLiteral("Search fixture %1").arg(edge);
        file.masterBpm = 120; file.endBeat = 8;
        for (int side = 0; side < 2; ++side) {
            auto& ref = side == 0 ? file.from : file.to;
            const auto& profile = profiles[21 + side];
            ref.title = profile->title; ref.fingerprint = profile->fingerprint;
            ref.bpm = 120; ref.durationSec = 16;
            ref.fingerprints.push_back({"gravitino-structure-2", profile->structureFingerprint});
        }
        QString error;
        CHECK(saveTransitionFile(file, transitions.directory() + QStringLiteral("/%1.transition").arg(edge), &error));
    }
    transitions.reload();
    ControlBus bus; AudioEngine engine(&bus);
    LibraryWidget widget(&library, &engine, &transitions);
    auto* table = widget.findChild<QTableView*>("transitionLibraryTable");
    auto* search = widget.findChild<QLineEdit*>("librarySearchField");
    auto* proxy = qobject_cast<QSortFilterProxyModel*>(table->model());
    auto* model = proxy->sourceModel();
    CHECK(until([&] {
        for (int edge = 0; edge < model->rowCount(); ++edge)
            if (!model->index(edge, 7).data().toString().contains("Queued")) return false;
        return true;
    }));
    library.statusReads = 0;
    for (int repeat = 0; repeat < 40; ++repeat) {
        for (const auto& query : {"l", "le", "le g", "le gayi", "no such song", ""}) {
            search->setText(query); // includes the hidden transition page
            CHECK(table->model()->rowCount() == (QString(query) == "no such song" ? 0 : 120));
        }
        for (int edge = 0; edge < model->rowCount(); ++edge)
            for (int role : {Qt::DisplayRole, Qt::ToolTipRole, Qt::UserRole})
                CHECK(model->index(edge, 7).data(role).isValid());
    }
    CHECK(library.statusReads == 0); // table reads cannot trigger endpoint scans
    int changes = 0;
    QObject::connect(model, &QAbstractItemModel::dataChanged, &widget,
        [&](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {
            ++changes;
            CHECK(!roles.empty() && !roles.contains(proxy->filterRole()));
        });
    for (int repeat = 0; repeat < 500; ++repeat)
        library.dataChanged(library.index(21, 5), library.index(21, 5));
    CHECK(changes == 0); // no synchronous, whole-model change storm
    QElapsedTimer settle; settle.start();
    CHECK(until([&] { return settle.elapsed() > 150; }));
    CHECK(changes == 0); // unchanged progress does not dirty the view

    // Confirmed bindings override evidence and invalidate only that endpoint.
    const auto& file = transitions.all().front();
    CHECK(library.songCatalog()->confirmEndpointBinding(file.id, true, "unavailable-song"));
    library.transitionGraphChanged();
    CHECK(until([&] { return model->index(0, 7).data().toString().contains("Missing"); }));
    CHECK(!model->index(1, 7).data().toString().contains("Missing"));
    CHECK(library.songCatalog()->confirmEndpointBinding(file.id, true, profiles[21]->songId));
    library.transitionGraphChanged();
    CHECK(until([&] { return model->index(0, 7).data().toString().contains("OUT: Queued"); }));
    library.prioritizeAnalysis(21);
    CHECK(until([&] { return work.calls[21] == 1; }));
    work.fail[21] = true; work.released[21] = true;
    CHECK(until([&] { return model->index(0, 7).data().toString().contains("Broken test audio"); }));
    work.fail[21] = false;
    library.prioritizeAnalysis(21);
    CHECK(until([&] { return model->index(0, 7).data().toString().contains("OUT: Ready"); }));
    library.prioritizeAnalysis(22); work.released[22] = true;
    CHECK(until([&] { return model->index(0, 7).data().toString() == "Ready (2/2 songs)"; }));
    // Rescan drops ready matches; newly arriving audio re-resolves them safely.
    library.scanFolder(fixtures(root, "search-rescan", 26, 28));
    work.releaseAll();
    CHECK(until([&] { return model->index(0, 7).data().toString().contains("Missing"); }));
    qputenv("GRAVITINO_TRANSITIONS_DIR", previousTransitions);
    qputenv("GRAVITINO_CATALOG_PATH", previousCatalog);
}

void request_import_keeps_existing_tracks_and_workers(const QString& root)
{
    Workers work;
    gvt::TrackLibrary library;
    library.setAutoLoadingPaused(false);
    gvt::detail::setLibraryAnalyzerForTesting(library,work.analyzer());
    const auto old=fixtures(root,"import-old",0,4);
    library.scanFolder(old);
    CHECK(until([&]{return work.calls[0] && work.calls[1] && work.calls[2];}));
    const auto request=fixtures(root,"import-new",10,12);
    const auto path=request+"/10.wav";
    QStringList errors;
    CHECK(library.addAudioFiles({path,path,request+"/missing.wav"},&errors)==1);
    CHECK(errors.size()==1); CHECK(library.trackCount()==5);
    CHECK(library.pathAt(0)==old+"/00.wav");
    CHECK(until([&]{return work.calls[10]==1;}));
    CHECK(work.calls[0]==1 && !work.calls[3]);
    work.released[10]=true;
    CHECK(until([&]{return bool(library.trackAt(4));}));
    const auto ready=library.trackAt(4);
    CHECK(library.addAudioFiles({path,request+"/11.wav"})==1);
    CHECK(library.trackAt(4)==ready && library.trackCount()==6);
    work.releaseAll();
    CHECK(until([&]{return bool(library.trackAt(5));}));
}

void errors_retry_and_rescans_cancel_old_results(const QString& root)
{
    Workers work;
    gvt::TrackLibrary library;
    library.setAutoLoadingPaused(false);
    gvt::detail::setLibraryAnalyzerForTesting(library, work.analyzer());
    library.scanFolder(fixtures(root, "errors", 0, 4));
    work.fail[3] = true;
    work.released[3] = true;
    library.prioritizeAnalysis(3);
    CHECK(until([&] { return !library.index(3, 5).data(
        gvt::TrackLibrary::AnalysisErrorRole).toString().isEmpty(); }));
    CHECK(!library.trackAt(3));
    CHECK(library.index(3, 5).data(Qt::ToolTipRole).toString().contains("Broken test audio"));
    work.fail[3] = false;
    library.prioritizeAnalysis(3);
    CHECK(until([&] { return bool(library.trackAt(3)); }));
    CHECK(work.calls[3] == 2);
    int finished = 0;
    QObject::connect(&library, &gvt::TrackLibrary::trackReady, &library,
        [&](int row) { ++finished; CHECK(library.pathAt(row).contains("new-scan")); });
    library.scanFolder(fixtures(root, "new-scan", 10, 12));
    work.released[10] = work.released[11] = true;
    CHECK(until([&] { return library.trackAt(0) && library.trackAt(1); }));
    CHECK(finished == 2);
    CHECK(library.trackAt(0)->title == "Track 10");
    // Destructor must cancel active work and must not destroy the pool on a worker.
    QElapsedTimer shutdown;
    shutdown.start();
    {
        gvt::TrackLibrary quitting;
        quitting.setAutoLoadingPaused(false);
        gvt::detail::setLibraryAnalyzerForTesting(quitting, work.analyzer());
        quitting.scanFolder(fixtures(root, "shutdown", 20, 24));
        CHECK(until([&] { return work.calls[20] == 1; }));
    }
    CHECK(shutdown.elapsed() < 2000);
    QCoreApplication::processEvents();
}

void queued_loads_follow_the_requested_song_not_selection(const QString& root)
{
    Workers work;
    gvt::ControlBus bus;
    gvt::AudioEngine engine(&bus); // no audio device
    gvt::TrackLibrary library;
    library.setAutoLoadingPaused(false);
    gvt::TransitionStore transitions;
    gvt::detail::setLibraryAnalyzerForTesting(library, work.analyzer());
    library.scanFolder(fixtures(root, "ui", 0, 9));
    gvt::LibraryWidget widget(&library, &engine, &transitions);
    widget.resize(1000, 420);
    widget.show();
    auto* table = widget.findChild<QTableView*>("trackLibraryTable");
    auto* load = widget.findChild<QPushButton*>("libraryLoadA");
    auto* proxy = qobject_cast<QSortFilterProxyModel*>(table->model());
    const auto select = [&](int row) { table->setCurrentIndex(proxy->mapFromSource(library.index(row, 0))); };
    select(7);
    CHECK(load->isEnabled());
    load->click();
    CHECK(until([&] { return work.calls[7] == 1; }));
    work.fraction[7] = .47;
    CHECK(until([&] { return library.index(7, 5).data(
        gvt::TrackLibrary::AnalysisProgressRole).toDouble() == .47; }));
    if (!qgetenv("GRAVITINO_ANALYSIS_SCREENSHOT").isEmpty())
        CHECK(widget.grab().save(QString::fromUtf8(qgetenv("GRAVITINO_ANALYSIS_SCREENSHOT"))));
    select(8); // selecting another row alone must not redirect the pending load
    table->sortByColumn(0, Qt::DescendingOrder);
    work.released[7] = true;
    CHECK(until([&] { return engine.deck(0).track() == library.trackAt(7) && library.trackAt(7); }));
    CHECK(!engine.deck(0).playing.load());
    CHECK(!engine.deck(1).track());
    const auto previous = engine.deck(0).track();
    select(6);
    widget.loadSelectedTo(0);
    CHECK(until([&] { return work.calls[6] == 1; }));
    engine.deck(0).playing.store(true);
    work.released[6] = true;
    CHECK(until([&] { return bool(library.trackAt(6)); }));
    CHECK(engine.deck(0).track() == previous);
    engine.deck(0).playing.store(false);
    // Replacing a queued request wins, regardless of which worker finishes first.
    select(5);
    CHECK(QMetaObject::invokeMethod(&widget, "onDoubleClicked", Qt::DirectConnection,
                                   Q_ARG(QModelIndex, table->currentIndex())));
    select(4);
    widget.loadSelectedTo(0);
    work.released[5] = true;
    CHECK(until([&] { return bool(library.trackAt(5)); }));
    CHECK(engine.deck(0).track() == previous);
    work.released[4] = true;
    CHECK(until([&] { return engine.deck(0).track() == library.trackAt(4) && library.trackAt(4); }));
    select(8);
    widget.loadSelectedTo(1);
    widget.setEnabled(false); // e.g. editor MASTER lease disables the live UI
    work.released[8] = true;
    CHECK(until([&] { return bool(library.trackAt(8)); }));
    CHECK(!engine.deck(1).track());
    widget.setEnabled(true);
    // The engine lease itself must guard deferred loads, even without disabled UI.
    struct Preview : gvt::AudioPreviewSource {
        void read(float*, int) noexcept override {}
    } preview;
    select(0);
    widget.loadSelectedTo(1);
    CHECK(engine.acquireExclusivePreview(&preview));
    work.released[0] = true;
    CHECK(until([&] { return bool(library.trackAt(0)); }));
    CHECK(!engine.deck(1).track());
    engine.releaseExclusivePreview(&preview);
    select(1);
    widget.loadSelectedTo(1);
    library.scanFolder(fixtures(root, "ui-rescan", 10, 12));
    work.released[10] = work.released[11] = true;
    CHECK(until([&] { return library.trackAt(0) && library.trackAt(1); }));
    CHECK(!engine.deck(1).track());
    work.releaseAll();
}

void real_analysis_progress_does_not_change_audio_or_grids(const QString& root)
{
    const QString path = root + "/real.wav";
    {
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly));
        QDataStream out(&file);
        out.setByteOrder(QDataStream::LittleEndian);
        constexpr int frames = 48000 * 6;
        file.write("RIFF", 4); out << quint32(36 + frames * 4);
        file.write("WAVEfmt ", 8);
        out << quint32(16) << quint16(1) << quint16(2) << quint32(48000)
            << quint32(192000) << quint16(4) << quint16(16);
        file.write("data", 4); out << quint32(frames * 4);
        for (int i = 0; i < frames; ++i) {
            const qint16 sample = (i % 24000 < 200) ? 16000 : 0;
            out << sample << sample;
        }
    }
    double previous = 0;
    int updates = 0;
    QStringList stages;
    QString error;
    const auto measured = gvt::detail::loadAndAnalyzeWithProgress(path, &error,
        [&](double p, const QString& stage) {
            CHECK(p >= previous && p <= 1.0);
            previous = p;
            ++updates;
            if (!stages.contains(stage)) stages << stage;
        });
    const auto ordinary = gvt::loadAndAnalyzeTrack(path, &error);
    CHECK(measured && ordinary);
    if (measured && ordinary) {
        CHECK(measured->pcm == ordinary->pcm);
        CHECK(measured->overviewPeaks == ordinary->overviewPeaks);
        CHECK(measured->overviewLow == ordinary->overviewLow);
        CHECK(measured->bpm == ordinary->bpm);
        CHECK(measured->firstBeatSec == ordinary->firstBeatSec);
        CHECK(measured->camelotKey == ordinary->camelotKey);
        CHECK(measured->structureFingerprint == ordinary->structureFingerprint);
    }
    CHECK(updates > 20);
    for (const char* stage : {"Decoding", "Waveform", "Fingerprint", "BPM", "Key", "Finishing"})
        CHECK(stages.contains(stage));
    // Cancelling a decode safely releases its native decoder, then it can reopen.
    bool cancelled = false;
    std::vector<float> pcm;
    try {
        gvt::detail::decodeAudioStereo48k(path, pcm, &error, [](double p) { if (p > 0) throw 1; });
    } catch (int) { cancelled = true; }
    CHECK(cancelled);
    CHECK(gvt::detail::decodeAudioStereo48k(path, pcm, &error));
}
}

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setStyleSheet(gvt::appStyleSheet());
    QTemporaryDir temporary;
    CHECK(temporary.isValid());
    if (!temporary.isValid()) return 1;
    QCoreApplication::setOrganizationName("GravitinoTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temporary.path());
    qputenv("GRAVITINO_CACHE_DIR", temporary.filePath("cache").toUtf8());
    qputenv("GRAVITINO_CATALOG_PATH", temporary.filePath("catalog.json").toUtf8());
    qputenv("GRAVITINO_TRANSITIONS_DIR", temporary.filePath("transitions").toUtf8());
    load_requests_skip_background_work_and_do_not_duplicate(temporary.path());
    long_recordings_load_on_demand_and_clear_safely(temporary.path());
    reopening_a_folder_only_adds_new_files(temporary.path());
    every_launch_starts_paused_and_manual_loads_still_work(temporary.path());
    transition_click_prioritizes_both_songs_and_waits_for_verified_audio(temporary.path());
    alternate_audio_is_suggested_and_local_defaults_never_replace_playing_audio(temporary.path());
    progress_never_repeats_matching_and_invalidations_stay_local();
    searching_and_painting_do_not_rescan_songs_during_analysis(temporary.path());
    request_import_keeps_existing_tracks_and_workers(temporary.path());
    errors_retry_and_rescans_cancel_old_results(temporary.path());
    queued_loads_follow_the_requested_song_not_selection(temporary.path());
    real_analysis_progress_does_not_change_audio_or_grids(temporary.path());
    std::printf("library analysis queue: %d failures\n", failures);
    return failures ? 1 : 0;
}
