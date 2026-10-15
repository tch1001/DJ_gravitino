// Folder organization must relocate paths, never reinterpret saved musical
// setup. All audio, caches, catalogs and GUI interactions here are disposable.
#include "library/TrackLibrary.h"
#include "library/LibraryAnalysisInternal.h"
#include "ui/LibraryWidget.h"
#include "ui/Theme.h"
#include "control/ControlBus.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableView>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <sys/stat.h>

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
using namespace gvt;

QByteArray bytes(const QString& path) { QFile f(path); CHECK(f.open(QIODevice::ReadOnly)); return f.readAll(); }
void put(const QString& path, const QByteArray& data) {
    CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile f(path); CHECK(f.open(QIODevice::WriteOnly)); CHECK(f.write(data) == data.size());
}
QJsonObject json(const QString& path) { return QJsonDocument::fromJson(bytes(path)).object(); }
QString cacheFor(const QString& path) {
    return QString::fromUtf8(qgetenv("GRAVITINO_CACHE_DIR")) + '/' +
        QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha1).toHex() + ".json";
}
bool until(const std::function<bool()>& condition) {
    QElapsedTimer timer; timer.start();
    while (!condition() && timer.elapsed() < 6000) { QApplication::processEvents(); QThread::msleep(1); }
    return condition();
}
struct Fixture {
    QTemporaryDir temp;
    QString base, root;
    Fixture() {
        CHECK(temp.isValid()); base = QFileInfo(temp.path()).canonicalFilePath(); root = base + "/Music";
        CHECK(QDir().mkpath(root));
        qputenv("GRAVITINO_CACHE_DIR", (base + "/cache").toUtf8());
        qputenv("GRAVITINO_CATALOG_PATH", (base + "/catalog/catalog.json").toUtf8());
        qputenv("GRAVITINO_TRANSITIONS_DIR", (base + "/recipes").toUtf8());
        put(base + "/catalog/catalog.json", R"({"version":1,"assets":{},"bindings":{},"future-field":{"keep":true}})");
    }
    QString song(const QString& name) {
        const auto path = root + '/' + name;
        put(path, "fixture audio " + name.toUtf8());
        QJsonObject o{{"path", path}, {"mtime", double(QFileInfo(path).lastModified().toMSecsSinceEpoch())},
            {"bpm", 130.0139534883725}, {"firstBeatSec", 0.9571111803290826},
            {"analyzedBpm", 65.0}, {"analyzedFirstBeatSec", 1.1}, {"beatGridSource", "user"},
            {"hotCues", QJsonArray{-1., .75, 1.23456789, 20.}},
            {"savedLoops", QJsonArray{QJsonObject{{"startSec", 1.4}, {"endSec", 3.4}, {"label", "Intro"}}}},
            {"future", QJsonObject{{"keep", "unknown setup"}}},
            {"assetSha256", QString::fromLatin1(QCryptographicHash::hash(bytes(path), QCryptographicHash::Sha256).toHex())}};
        put(cacheFor(path), QJsonDocument(o).toJson());
        return path;
    }
};

TrackDataPtr track(const QString& path) {
    auto t = std::make_shared<TrackData>(); t->filePath = path;
    t->title = QFileInfo(path).baseName(); t->pcm.resize(128, .1f);
    t->bpm = 130.0139534883725; t->firstBeatSec = .9571111803290826;
    t->durationSec = 180; t->hotCues[2] = 1.23456789;
    t->savedLoops[0] = {1.4, 3.4, "Intro"};
    t->assetSha256 = QString::fromLatin1(QCryptographicHash::hash(bytes(path), QCryptographicHash::Sha256).toHex());
    return t;
}
void analyze(TrackLibrary& library, const QString& root) {
    detail::setLibraryAnalyzerForTesting(library, [](const QString& path, QString*, const detail::AnalysisProgress&) { return track(path); });
    library.setAutoLoadingPaused(false);
    library.scanFolder(root);
    CHECK(until([&] {
        for (int i=0;i<library.trackCount();++i) if (!library.trackAt(i)) return false;
        return true;
    }));
}
QTreeWidgetItem* folderItem(QTreeWidget* tree, const QString& path) {
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->data(0, Qt::UserRole).toString() == path) return *it;
    return nullptr;
}

void moves_keep_exact_setup_bindings_unknown_fields_and_loaded_tracks() {
    Fixture f;
    const auto a=f.song("Indian/A.mp3"), b=f.song("Indian/Nested/B.flac");
    const auto sourceSetup=bytes(cacheFor(a)), audio=bytes(a);
    put(f.base+"/recipes/keep.transition", "Never change this recipe");
    put(f.root+"/Indian/Indian.m3u8", "#EXTM3U\nA.mp3\nNested/B.flac\n");
    TrackLibrary library; analyze(library,f.root);
    auto aTrack=library.trackAt(0); CHECK(aTrack->filePath==a);
    const auto id=aTrack->songId; QString error;
    auto* catalog=library.songCatalog();
    CHECK(catalog->confirmBinding(a,id,.375,&error));
    CHECK(catalog->confirmEndpointBinding("edge",true,id,&error));
    GvtFile edge; edge.id="edge"; edge.filePath=f.base+"/recipes/keep.transition";
    catalog->rebuildTransitionGraph({edge});
    const auto graph=catalog->transitionsForSong(id);
    CHECK(graph.size()==1);
    ControlBus bus; AudioEngine engine(&bus); engine.deck(0).loadTrack(aTrack);
    CHECK(library.createFolder(f.root,"Sets",&error));
    CHECK(library.moveFolder(f.root+"/Indian",f.root+"/Sets/Indian",&error));
    const auto moved=f.root+"/Sets/Indian/A.mp3";
    auto expected=QJsonDocument::fromJson(sourceSetup).object(); expected["path"]=moved;
    CHECK(json(cacheFor(moved))==expected);
    CHECK(bytes(cacheFor(a))==sourceSetup); // exact recovery copy retained
    CHECK(bytes(moved)==audio && !QFileInfo::exists(a));
    CHECK(engine.deck(0).track()==aTrack && aTrack->filePath==moved);
    CHECK(aTrack->bpm==130.0139534883725 && aTrack->hotCues[2]==1.23456789);
    CHECK(aTrack->savedLoops[0].startSec==1.4 && aTrack->songId==id);
    CHECK(catalog->canonicalBeatOffsetForAsset(moved)==.375);
    CHECK(catalog->songIdForEndpoint("edge",true)==id);
    CHECK(catalog->assetsForSong(id)==QStringList{moved});
    CHECK(catalog->transitionsForSong(id).size()==graph.size());
    CHECK(json(catalog->path()).value("future-field").toObject().value("keep").toBool());
    CHECK(bytes(f.base+"/recipes/keep.transition")=="Never change this recipe");
    CHECK(bytes(f.root+"/Sets/Indian/Indian.m3u8")=="#EXTM3U\nA.mp3\nNested/B.flac\n");
    CHECK(library.folderPaths().contains(f.root+"/Sets/Indian/Nested"));
    CHECK(library.moveTracks({moved,f.root+"/Sets/Indian/Nested/B.flac"},f.root,&error));
    CHECK(library.pathAt(0)==f.root+"/A.mp3");
    CHECK(library.pathAt(1)==f.root+"/B.flac");
    // Moving back can reuse an archived cache only with exact identity proof.
    CHECK(library.moveTracks({f.root+"/A.mp3"},f.root+"/Sets/Indian",&error));
    CHECK(json(cacheFor(moved))==expected);
    SongCatalog reloaded(catalog->path());
    CHECK(reloaded.songIdForAsset(moved)==id);
    CHECK(reloaded.songIdForEndpoint("edge",true)==id);
    CHECK(QDir(f.base+"/cache/library-moves").entryList(QDir::Dirs|QDir::NoDotAndDotDot).size()==3);
    CHECK(bytes(f.base+"/recipes/keep.transition")=="Never change this recipe");
}

void unsafe_moves_fail_without_touching_audio_or_setup() {
    Fixture f; const auto a=f.song("One/Same.mp3"), b=f.song("Two/Same.mp3");
    TrackLibrary library; analyze(library,f.root); QString error;
    CHECK(library.createFolder(f.root,"Empty",&error));
    const auto catalog=bytes(library.songCatalog()->path()), setup=bytes(cacheFor(a));
    CHECK(!library.moveTracks({a,b},f.root+"/Empty",&error));
    CHECK(!library.moveTracks({a},f.root+"/Two",&error));
    CHECK(!library.moveTracks({a},f.base,&error));
    CHECK(!library.moveFolder(f.root,f.root+"/Empty/All",&error));
    CHECK(!library.moveFolder(f.root+"/One",f.root+"/One/Recursive",&error));
    CHECK(!library.createFolder(f.root,"../escape",&error));
    CHECK(!library.createFolder(f.root,".hidden",&error));
    CHECK(!library.createFolder(f.root,"One",&error));
    CHECK(QFile::link(f.root+"/One",f.root+"/Link"));
    CHECK(!library.moveTracks({a},f.root+"/Link",&error));
    CHECK(!library.moveFolder(f.root+"/Link",f.root+"/Renamed",&error));
    put(f.root+"/One/precious.transition","recipe");
    CHECK(!library.moveFolder(f.root+"/One",f.root+"/Renamed",&error));
    CHECK(QFileInfo::exists(a) && QFileInfo::exists(b));
    CHECK(bytes(cacheFor(a))==setup && bytes(library.songCatalog()->path())==catalog);
    // Foreign cache data must not be overwritten just because its audio is gone.
    put(cacheFor(f.root+"/Empty/Same.mp3"), R"({"assetSha256":"different","bpm":99})");
    CHECK(!library.moveTracks({a},f.root+"/Empty",&error));
    CHECK(json(cacheFor(f.root+"/Empty/Same.mp3")).value("bpm").toDouble()==99);
    // Corruption/externally changed catalog fail closed, not silently rebuilt.
    put(library.songCatalog()->path(),"broken");
    CHECK(!library.moveTracks({a},f.root,&error));
    CHECK(bytes(library.songCatalog()->path())=="broken" && bytes(cacheFor(a))==setup);
    put(library.songCatalog()->path(),catalog);
    put(cacheFor(a),"corrupt cache");
    CHECK(!library.moveTracks({a},f.root,&error));
    CHECK(bytes(cacheFor(a))=="corrupt cache" && QFileInfo::exists(a));
}

void failed_catalog_commit_rolls_audio_and_destination_cache_back() {
    Fixture f; const auto path=f.song("Original/song.wav");
    TrackLibrary library; analyze(library,f.root); QString error;
    const auto catalog=bytes(library.songCatalog()->path()), cache=bytes(cacheFor(path));
    CHECK(library.createFolder(f.root,"Target",&error));
    const auto dir=QFileInfo(library.songCatalog()->path()).absolutePath();
    CHECK(::chmod(QFile::encodeName(dir).constData(),0500)==0);
    const bool moved=library.moveTracks({path},f.root+"/Target",&error);
    CHECK(::chmod(QFile::encodeName(dir).constData(),0700)==0);
    CHECK(!moved);
    CHECK(QFileInfo::exists(path) && !QFileInfo::exists(f.root+"/Target/song.wav"));
    CHECK(!QFileInfo::exists(cacheFor(f.root+"/Target/song.wav")));
    CHECK(bytes(library.songCatalog()->path())==catalog && bytes(cacheFor(path))==cache);
    CHECK(library.pathAt(0)==path && library.trackAt(0)->filePath==path);
}

void active_analysis_is_protected_but_queued_tracks_can_move() {
    Fixture f; for(int i=0;i<6;++i) f.song(QString::number(i)+".wav");
    TrackLibrary library; library.setAutoLoadingPaused(false); std::atomic_bool released=false;
    detail::setLibraryAnalyzerForTesting(library,[&](const QString& path,QString*,const detail::AnalysisProgress& progress) {
        while(!released) { progress(.2,"Working"); QThread::msleep(2); }
        return track(path);
    });
    library.scanFolder(f.root); QString error;
    CHECK(library.createFolder(f.root,"Queue",&error));
    CHECK(!library.moveTracks({f.root+"/0.wav"},f.root+"/Queue",&error));
    CHECK(error.contains("analyzed"));
    CHECK(library.moveTracks({f.root+"/5.wav"},f.root+"/Queue",&error));
    // A cancelled generation can still be holding the old source path.
    QTemporaryDir empty;
    library.scanFolder(empty.path()); // Same-root reopen no longer cancels jobs.
    library.scanFolder(f.root);
    CHECK(!library.moveTracks({f.root+"/0.wav"},f.root+"/Queue",&error));
    released=true;
    CHECK(until([&] { for(int i=0;i<6;++i) if(!library.trackAt(i)) return false; return true; }));
    CHECK(library.trackAt(5)->filePath==f.root+"/Queue/5.wav");
    CHECK(QFileInfo::exists(f.root+"/Queue/5.wav"));
}

void the_real_analyzer_reloads_moved_user_grids_and_cues_unchanged() {
    Fixture f; const auto source=f.root+"/Real.wav";
    // Real PCM exercises cache identity checks, not the synthetic analyzer.
    QFile wav(source); CHECK(wav.open(QIODevice::WriteOnly));
    QDataStream out(&wav); out.setByteOrder(QDataStream::LittleEndian);
    constexpr int frames=kSampleRate*8;
    wav.write("RIFF"); out<<quint32(36+frames*4); wav.write("WAVEfmt ");
    out<<quint32(16)<<quint16(1)<<quint16(2)<<quint32(kSampleRate)<<quint32(kSampleRate*4)<<quint16(4)<<quint16(16);
    wav.write("data"); out<<quint32(frames*4);
    for(int i=0;i<frames;++i) {
        const auto value=qint16(8000*std::sin(2*3.141592653589793*440*i/kSampleRate));
        out<<value<<value;
    }
    wav.close();
    QString error,id,fingerprint; QJsonObject expected;
    const auto target=f.root+"/Moved/Real.wav";
    {
        TrackLibrary library; library.setAutoLoadingPaused(false); library.scanFolder(f.root);
        CHECK(until([&]{return bool(library.trackAt(0));}));
        if(!library.trackAt(0)) return;
        auto edited=*library.trackAt(0); edited.bpm=129.125; edited.firstBeatSec=-.35;
        CHECK(library.persistBeatGrid(edited,&error));
        edited=*library.trackAt(0); edited.hotCues[3]=1.23456789; edited.savedLoops[2]={.75,4.75,"Real loop"};
        CHECK(library.persistPerformanceMetadata(edited,&error));
        id=library.trackAt(0)->songId; fingerprint=library.trackAt(0)->fingerprint;
        CHECK(library.songCatalog()->confirmBinding(source,id,.125,&error));
        CHECK(library.songCatalog()->confirmEndpointBinding("recipe",true,id,&error));
        expected=json(cacheFor(source)); expected["path"]=target;
        CHECK(library.createFolder(f.root,"Moved",&error));
        CHECK(library.moveTracks({source},f.root+"/Moved",&error));
        CHECK(json(cacheFor(target))==expected);
    }
    {
        TrackLibrary reopened; reopened.setAutoLoadingPaused(false); reopened.scanFolder(f.root);
        CHECK(until([&]{return bool(reopened.trackAt(0));}));
        const auto restored=reopened.trackAt(0); if(!restored) return;
        CHECK(restored->filePath==target && restored->bpm==129.125 && restored->firstBeatSec==-.35);
        CHECK(restored->hotCues[3]==1.23456789 && restored->savedLoops[2].startSec==.75);
        CHECK(restored->savedLoops[2].endSec==4.75 && restored->savedLoops[2].label=="Real loop");
        CHECK(restored->songId==id && restored->fingerprint==fingerprint && restored->canonicalBeatOffset==.125);
        CHECK(reopened.songCatalog()->songIdForEndpoint("recipe",true)==id);
        CHECK(json(cacheFor(target))==expected);
    }
}

void gui_creates_nested_folders_and_moves_multiple_selected_songs() {
    Fixture f; f.song("Bollywood/Le Gayi.mp3"); f.song("Bollywood/Chaiyya Chaiyya.mp3");
    TrackLibrary library; analyze(library,f.root); TransitionStore store;
    ControlBus bus; AudioEngine engine(&bus);
    LibraryWidget widget(&library,&engine,&store); widget.resize(940,360); widget.show();
    auto* tree=widget.findChild<QTreeWidget*>("libraryCrateTree");
    auto* table=widget.findChild<QTableView*>("trackLibraryTable");
    auto* create=widget.findChild<QPushButton*>("libraryNewFolderButton");
    auto* move=widget.findChild<QPushButton*>("libraryMoveSongsButton");
    CHECK(tree && table && create && move);
    CHECK(table->selectionMode()==QAbstractItemView::ExtendedSelection);
    // Root remains Music even when every song is inside the same subfolder.
    CHECK(folderItem(tree,f.root+"/Bollywood")!=nullptr);
    tree->setCurrentItem(folderItem(tree,f.root+"/Bollywood"));
    QTimer::singleShot(0,[&] {
        auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget()); CHECK(dialog);
        if(dialog) { dialog->setTextValue("Warm-up"); dialog->accept(); }
    });
    create->click();
    const auto target=f.root+"/Bollywood/Warm-up";
    auto* child=folderItem(tree,target); CHECK(child && child->parent());
    CHECK(tree->currentItem()==child && table->model()->rowCount()==0);
    tree->setCurrentItem(folderItem(tree,f.root+"/Bollywood"));
    table->selectAll(); CHECK(move->isEnabled());
    QTimer::singleShot(0,[&] {
        auto* dialog=qobject_cast<QInputDialog*>(QApplication::activeModalWidget()); CHECK(dialog);
        if(dialog) { dialog->setTextValue("Bollywood/Warm-up"); dialog->accept(); }
    });
    move->click();
    CHECK(QFileInfo::exists(target+"/Le Gayi.mp3"));
    CHECK(QFileInfo::exists(target+"/Chaiyya Chaiyya.mp3"));
    CHECK(table->model()->rowCount()==2);
    CHECK(tree->currentItem()->data(0,Qt::UserRole).toString()==target);
    // A playing deck and an application-level lease both refuse moves.
    table->selectAll(); engine.deck(0).playing=true;
    QTimer::singleShot(0,[] { auto* d=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); CHECK(d); if(d) d->accept(); });
    move->click(); engine.deck(0).playing=false;
    widget.setFileOperationGuard([] { return "Save the open editor first"; });
    QTimer::singleShot(0,[] { auto* d=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()); CHECK(d && d->text().contains("editor")); if(d) d->accept(); });
    move->click();
    CHECK(QFileInfo::exists(target+"/Le Gayi.mp3"));
    QString error;
    CHECK(library.moveFolder(f.root+"/Bollywood",f.root+"/Indian",&error));
    CHECK(tree->currentItem()->data(0,Qt::UserRole).toString()==f.root+"/Indian/Warm-up");
    CHECK(table->model()->rowCount()==2);
    CHECK(library.createFolder(f.root,"Empty folder",&error));
    CHECK(folderItem(tree,f.root+"/Empty folder"));
    library.refreshFolders();
    CHECK(folderItem(tree,f.root+"/Indian/Warm-up")->parent()->isExpanded());
    const auto screenshot=qgetenv("GRAVITINO_FOLDERS_SCREENSHOT");
    if(!screenshot.isEmpty()) { QApplication::processEvents(); CHECK(widget.grab().save(QString::fromUtf8(screenshot))); }
}
}

// Independent of any real "Unfiled" folder, and useful before analysis finishes.
void unfiled_is_a_live_root_only_view_not_a_real_folder() {
    Fixture f;
    const auto rootSong = f.song("Root song.mp3");
    f.song("acacia/Filed song.mp3");
    f.song("Indian/Nested/Deep song.mp3");
    put(f.base + "/Elsewhere/External.mp3", "external audio");
    TrackLibrary library; library.setAutoLoadingPaused(false);
    detail::setLibraryAnalyzerForTesting(library, [](const QString& path, QString*, const detail::AnalysisProgress&) { return track(path); });
    library.scanFolder(f.root);
    TransitionStore store; ControlBus bus; AudioEngine engine(&bus);
    LibraryWidget widget(&library, &engine, &store);
    auto* tree = widget.findChild<QTreeWidget*>("libraryCrateTree");
    auto* table = widget.findChild<QTableView*>("trackLibraryTable");
    auto* search = widget.findChild<QLineEdit*>("librarySearchField");
    const auto unfiled = [&]() -> QTreeWidgetItem* {
        for (QTreeWidgetItemIterator it(tree); *it; ++it)
            if ((*it)->data(0, Qt::UserRole + 2).toBool()) return *it;
        return nullptr;
    };
    CHECK(unfiled()); tree->setCurrentItem(unfiled());
    CHECK(tree->property("unfiledCount").toInt() == 1);
    CHECK(table->model()->rowCount() == 1); // visible while queued/analyzing
    CHECK(until([&] { return library.trackAt(0) && library.trackAt(1) && library.trackAt(2); }));
    search->setText("Root song"); CHECK(table->model()->rowCount() == 1);
    search->setText("Filed song"); CHECK(table->model()->rowCount() == 0);
    search->clear();
    QString error;
    CHECK(library.moveTracks({rootSong}, f.root + "/acacia", &error));
    CHECK(tree->currentItem() == unfiled() && table->model()->rowCount() == 0);
    CHECK(tree->property("unfiledCount").toInt() == 0);
    CHECK(!QFileInfo::exists(f.root + "/Unfiled"));
    const auto newSong = f.song("New arrival.mp3");
    CHECK(library.addAudioFiles({newSong, f.base + "/Elsewhere/External.mp3"}) == 2);
    CHECK(tree->currentItem() == unfiled());
    CHECK(table->model()->rowCount() == 1 && tree->property("unfiledCount").toInt() == 1);
    CHECK(until([&] { return library.trackAt(3) && library.trackAt(4); }));
    CHECK(library.createFolder(f.root, "Unfiled", &error));
    tree->setCurrentItem(folderItem(tree, f.root + "/Unfiled"));
    CHECK(table->model()->rowCount() == 0);
    tree->setCurrentItem(tree->topLevelItem(0));
    CHECK(table->model()->rowCount() == 5);
    tree->setCurrentItem(tree->topLevelItem(1)); // Undone
    CHECK(table->model()->rowCount() == 5);
    tree->setCurrentItem(unfiled());
    library.refreshFolders();
    CHECK(tree->currentItem() == unfiled() && table->model()->rowCount() == 1);
    // Rescans preserve the smart view but switch to the new scan root.
    library.scanFolder(f.root + "/acacia");
    CHECK(tree->currentItem() == unfiled() && table->model()->rowCount() == 2);
    CHECK(tree->property("unfiledCount").toInt() == 2);
}

int main(int argc,char** argv) {
    qputenv("QT_QPA_PLATFORM","offscreen"); QApplication app(argc,argv);
    QTemporaryDir settings; QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    QApplication::setOrganizationName("GravitinoFolderTests"); QApplication::setApplicationName("Folders");
    app.setStyleSheet(gvt::appStyleSheet());
    moves_keep_exact_setup_bindings_unknown_fields_and_loaded_tracks();
    unsafe_moves_fail_without_touching_audio_or_setup();
    failed_catalog_commit_rolls_audio_and_destination_cache_back();
    active_analysis_is_protected_but_queued_tracks_can_move();
    the_real_analyzer_reloads_moved_user_grids_and_cues_unchanged();
    gui_creates_nested_folders_and_moves_multiple_selected_songs();
    unfiled_is_a_live_root_only_view_not_a_real_folder();
    if(failures) return 1;
    std::puts("test_library_folders: safe organization and GUI passed"); return 0;
}
