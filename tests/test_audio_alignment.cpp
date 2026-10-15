// Replacement alignment must preserve authored setup and keep every portable
// coordinate on the same musical instant, including preview and set rendering.
#include "library/AudioAlignment.h"
#include "audio/AudioDeviceTestAccess.h"
#include "library/TrackLibrary.h"
#include "library/LibraryAnalysisInternal.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/SetRenderer.h"
#include "ui/AudioAlignmentDialog.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QWheelEvent>
#include <cstdio>
#include <limits>

namespace {
using namespace gvt;
int failures=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); ++failures; } } while(0)
bool near(double a,double b) {return std::abs(a-b)<1e-8;}
QByteArray bytes(const QString& path) {QFile f(path); CHECK(f.open(QIODevice::ReadOnly));return f.readAll();}
void put(const QString& path,const QByteArray& data) {QDir().mkpath(QFileInfo(path).absolutePath());QFile f(path);CHECK(f.open(QIODevice::WriteOnly));CHECK(f.write(data)==data.size());}
QJsonObject json(const QString& path) {return QJsonDocument::fromJson(bytes(path)).object();}
QString cacheFor(const QString& path) {return qEnvironmentVariable("GRAVITINO_CACHE_DIR")+'/'+QCryptographicHash::hash(path.toUtf8(),QCryptographicHash::Sha1).toHex()+".json";}
bool until(const std::function<bool()>& ready) {QElapsedTimer t;t.start();while(!ready()&&t.elapsed()<5000){QApplication::processEvents();QThread::msleep(2);}return ready();}

TrackDataPtr fixture(const QString& path,bool replacement) {
    auto t=std::make_shared<TrackData>();t->filePath=path;t->title="Alignment test song";t->artist="Fixture";
    t->bpm=replacement?120.01:120.002;t->firstBeatSec=replacement?.25:.42;
    // Same transition section, but a substantially longer ending on the new encode.
    t->durationSec=replacement?32.2:12;t->audibleDurationSec=12;
    t->fingerprint=replacement?"gvfp1:2222222222222222":"gvfp1:1111111111111111";
    t->assetSha256=QString::fromLatin1(QCryptographicHash::hash(bytes(path),QCryptographicHash::Sha256).toHex());
    t->decodedAudioSha256=t->assetSha256;
    t->hotCues[2]=1.23456789;t->savedLoops[1]={2.25,4.25,"Permanent loop"};
    t->pcm.resize(size_t(t->durationSec*kSampleRate)*2);
    for(size_t i=0;i<t->pcm.size()/2;++i) {
        const int64_t frame=int64_t(i)-(replacement?9600:0);
        t->pcm[2*i]=t->pcm[2*i+1]=frame<0?0:.2*std::sin(frame*440*6.283185307179586/kSampleRate);
    }
    t->overviewPeaks.resize(1200);t->overviewLow.resize(1200);t->overviewMid.resize(1200);t->overviewHigh.resize(1200);
    for(int i=0;i<1200;++i){const auto sec=i*t->durationSec/1200-(replacement?.2:0);
        t->overviewPeaks[i]=sec<0?0:.2+.6*std::abs(std::sin(sec*5));t->overviewLow[i]=t->overviewPeaks[i];t->overviewMid[i]=.55*t->overviewPeaks[i];t->overviewHigh[i]=.25*t->overviewPeaks[i];}
    return t;
}
void cache(const TrackData& t) {
    QJsonArray cues;for(double cue:t.hotCues)cues.append(cue);
    QJsonArray loops;for(const auto& l:t.savedLoops)loops.append(QJsonObject{{"startSec",l.startSec},{"endSec",l.endSec},{"label",l.label}});
    put(cacheFor(t.filePath),QJsonDocument(QJsonObject{{"path",t.filePath},
        {"mtime",double(QFileInfo(t.filePath).lastModified().toMSecsSinceEpoch())},
        {"bpm",t.bpm},{"firstBeatSec",t.firstBeatSec},{"hotCues",cues},{"savedLoops",loops},
        {"assetSha256",t.assetSha256},{"decodedAudioSha256",t.decodedAudioSha256},
        {"future-grid-field","preserve me"}}).toJson());
}

void fractional_landmarks_and_bpm_rounding_do_not_drift() {
    TrackData a,b;a.bpm=128.001;a.firstBeatSec=.42;a.canonicalBeatOffset=.375;a.durationSec=220;
    b.bpm=128.04;b.firstBeatSec=.35;b.durationSec=220.2;
    AudioAlignment result;QString error;
    CHECK(calculateAudioAlignment(a,b,10.4,10.6,&result,&error));
    b.bpm=result.bpm;b.firstBeatSec=result.firstBeatSeconds;b.canonicalBeatOffset=result.canonicalBeatOffset;
    for(double sec:{0.,.41,10.4,180.,219.}) CHECK(near(b.secAtCanonicalBeat(a.canonicalBeatAtSec(sec)),sec+.2));
    CHECK(near(b.secAtBeat(16)-a.secAtBeat(16),.2)); // quantize uses this phase
    CHECK(a.canonicalBeatAtSec(0)<0);
    CHECK(!calculateAudioAlignment(a,b,-1,0,&result,&error));
    CHECK(!calculateAudioAlignment(a,b,0,std::numeric_limits<double>::quiet_NaN(),&result,&error));
    b.bpm=140;CHECK(!calculateAudioAlignment(a,b,10,10.2,&result,&error));
    b.bpm=128;b.durationSec=260;CHECK(calculateAudioAlignment(a,b,10,10.2,&result,&error));
    b.durationSec=80;CHECK(calculateAudioAlignment(a,b,10,10.2,&result,&error));
}

void coverage_checks_the_used_audio_not_the_whole_song_length() {
    TrackData original,replacement;
    original.bpm=replacement.bpm=120;original.firstBeatSec=.42;
    original.durationSec=254.188854;replacement.durationSec=275.992396;
    GvtFile f;f.name="Coverage fixture";f.sourceFormat=TransitionSourceFormat::PortableYaml;
    f.from.bpm=f.to.bpm=f.masterBpm=120;f.endBeat=16;f.anchorFromBeat=100;f.anchorToBeat=200;
    AudioAlignment alignment;QString error;
    CHECK(calculateAudioAlignment(original,replacement,1.205349,.338371,&alignment,&error));
    auto coverage=transitionAudioCoverage(f,true,original);
    CHECK(coverage.error.isEmpty()&&coverage.uses.size()==1);
    CHECK(near(coverage.uses[0].firstSeconds,50.42));
    CHECK(near(coverage.uses[0].lastSeconds,58.42));
    CHECK(validateAudioAlignmentCoverage(coverage,alignment,replacement.durationSec,&error));
    CHECK(validateAudioAlignmentCoverage(coverage,alignment,60,&error)); // shorter outro is also fine
    CHECK(!validateAudioAlignmentCoverage(coverage,alignment,55,&error));
    CHECK(error.contains(f.name)&&error.contains("outgoing")&&error.contains("needs replacement audio"));

    // Many loop passes need only the short loop's source, not timeline-length audio.
    f.initialComplete=true;f.initialFrom.captured=true;
    f.initialFrom.loopActive=true;f.initialFrom.loopStartBeat=100;f.initialFrom.loopEndBeat=104;f.endBeat=64;
    coverage=transitionAudioCoverage(f,true,original);
    CHECK(near(coverage.uses[0].lastSeconds,52.42));
    replacement.durationSec=4;
    CHECK(calculateAudioAlignment(original,replacement,50.42,1,&alignment,&error));
    CHECK(validateAudioAlignmentCoverage(coverage,alignment,4,&error));

    // An unused pad does not require unrelated source audio, but playing it does.
    TransitionHotCue cue;cue.id="earlier";cue.role=Role::FromDeck;cue.trackBeat=20;
    f.transitionCues.push_back(cue);
    CHECK(validateAudioAlignmentCoverage(transitionAudioCoverage(f,true,original),alignment,4,&error));
    GvtEvent press{8,Role::FromDeck,ControlId::TransitionCue1,1,Curve::Step};press.cueId=cue.id;
    f.events.push_back(press);
    CHECK(!validateAudioAlignmentCoverage(transitionAudioCoverage(f,true,original),alignment,4,&error));
    CHECK(error.contains("Coverage fixture"));
    f.events.clear();
    f.events.push_back({8,Role::FromDeck,ControlId::BeatJump,100,Curve::Step});
    CHECK(!validateAudioAlignmentCoverage(transitionAudioCoverage(f,true,original),alignment,4,&error));
    f.events.clear();
    f.tonePlay=TonePlayPattern{};f.tonePlay->sourceStartBeat=20;f.tonePlay->sourceEndBeat=21;
    CHECK(!validateAudioAlignmentCoverage(transitionAudioCoverage(f,true,original),alignment,4,&error));
    f.tonePlay.reset();

    // A delayed incoming launch does not advance from its unused initial cursor.
    f.initialTo.captured=true;f.initialTo.positionBeat=0;f.endBeat=16;
    f.events={{12,Role::ToDeck,ControlId::Play,1,Curve::Step}};
    replacement.durationSec=4;
    CHECK(calculateAudioAlignment(original,replacement,100.42,1,&alignment,&error));
    coverage=transitionAudioCoverage(f,false,original);
    CHECK(coverage.uses.size()==1&&near(coverage.uses[0].firstSeconds,100.42));
    CHECK(near(coverage.uses[0].lastSeconds,102.42));
    CHECK(validateAudioAlignmentCoverage(coverage,alignment,3,&error));
    f.events.push_back({14,Role::ToDeck,ControlId::Tempo,2,Curve::Step});
    CHECK(!validateAudioAlignmentCoverage(transitionAudioCoverage(f,false,original),alignment,3,&error));
    // Saved-loop semantic allocation uses exactly the same source projection.
    TransitionSavedLoop loop;loop.id="intro";loop.role=Role::ToDeck;loop.startTrackBeat=200;loop.endTrackBeat=204;
    f.transitionLoops.push_back(loop);
    GvtEvent launch{12,Role::ToDeck,ControlId::SavedLoop1,1,Curve::Step};launch.loopId="intro";
    f.events={launch};f.endBeat=64;
    CHECK(validateAudioAlignmentCoverage(transitionAudioCoverage(f,false,original),alignment,3,&error));
    f.events.push_back({20,Role::ToDeck,ControlId::LoopExit,1,Curve::Step});
    CHECK(!validateAudioAlignmentCoverage(transitionAudioCoverage(f,false,original),alignment,3,&error));
    f.endBeat=1000000;
    CHECK(!transitionAudioCoverage(f,false,original).error.isEmpty());
}

void alignment_is_local_auditionable_and_preserves_recipes_and_cues() {
    QTemporaryDir dir;CHECK(dir.isValid());
    const auto root=QFileInfo(dir.path()).canonicalFilePath();
    const auto catalogPath=root+"/catalog.json";
    qputenv("GRAVITINO_CATALOG_PATH",catalogPath.toUtf8());qputenv("GRAVITINO_CACHE_DIR",(root+"/cache").toUtf8());
    qputenv("GRAVITINO_TRANSITIONS_DIR",(root+"/transitions").toUtf8());
    put(catalogPath,R"({"version":1,"assets":{},"bindings":{},"future-field":"keep"})");
    const auto original=root+"/music/original.mp3", replacement=root+"/downloads/replacement.flac";
    put(original,"original audio fixture");put(replacement,"replacement audio fixture");
    auto a=fixture(original,false),b=fixture(replacement,true);cache(*a);cache(*b);
    const auto originalCache=bytes(cacheFor(original)),newCache=bytes(cacheFor(replacement));
    TrackLibrary library;
    detail::setLibraryAnalyzerForTesting(library,[a,b](const QString& p,QString*,const detail::AnalysisProgress&){return p==a->filePath?a:b;});
    library.scanFolder(root+"/music");library.addAudioFiles({replacement});library.setAutoLoadingPaused(false);
    CHECK(until([&]{return library.trackCount()==2&&library.trackAt(0)&&library.trackAt(1);}));
    CHECK(a->songId!=b->songId);
    TransitionStore store;store.setSongCatalog(library.songCatalog());
    GvtFile f;f.name="Original transition";f.masterBpm=a->bpm;f.endBeat=4;
    f.from.title=a->title;f.from.artist=a->artist;f.from.fingerprint=a->fingerprint;f.from.bpm=a->bpm;f.from.durationSec=a->durationSec;
    f.to=f.from;f.anchorFromBeat=4.25;f.anchorToBeat=8.75;
    f.initialComplete=true;f.initialFrom.captured=f.initialTo.captured=true;
    f.initialFrom.positionBeat=4.25;f.initialFrom.loopActive=true;f.initialFrom.loopStartBeat=4;f.initialFrom.loopEndBeat=8;
    f.initialTo.positionBeat=8.75;
    TransitionHotCue cue;cue.id="launch";cue.role=Role::ToDeck;cue.trackBeat=8.75;f.transitionCues.push_back(cue);
    TransitionSavedLoop loop;loop.id="intro";loop.role=Role::FromDeck;loop.startTrackBeat=4;loop.endTrackBeat=8;f.transitionLoops.push_back(loop);
    GvtEvent event{0,Role::ToDeck,ControlId::TransitionCue1,1,Curve::Step};event.cueId="launch";f.events.push_back(event);
    QString error;CHECK(!store.save(f,&error).isEmpty());CHECK(error.isEmpty());store.reload();
    if(f.filePath.isEmpty())return;
    const auto recipe=bytes(f.filePath);
    CHECK(store.matchesEndpoint(f,true,*a));CHECK(!store.matchesEndpoint(f,true,*b));
    ControlBus bus;AudioEngine engine(&bus);engine.deck(0).loadTrack(a);engine.deck(1).loadTrack(b);
    const double anchor=a->secAtCanonicalBeat(f.anchorFromBeat);
    {
        AudioAlignmentDialog dialog(&library,&engine,&store,original,f.anchorFromBeat,[]{return QString();});
        dialog.show();QApplication::processEvents();CHECK(dialog.setReplacementFile(replacement,&error));
        auto* source=dialog.findChild<QDoubleSpinBox*>("alignmentOriginalSeconds");
        auto* target=dialog.findChild<QDoubleSpinBox*>("alignmentReplacementSeconds");
        auto* beat=dialog.findChild<QDoubleSpinBox*>("alignmentOriginalBeat");
        auto* confirm=dialog.findChild<QCheckBox*>("alignmentConfirm");
        auto* apply=dialog.findChild<QPushButton*>("saveAudioAlignment");
        auto* status=dialog.findChild<QLabel*>("alignmentStatus");
        CHECK(source&&target&&beat&&confirm&&apply);CHECK(std::abs(source->value()-anchor)<1e-6);CHECK(near(beat->value(),4.25));
        CHECK(!apply->isEnabled());target->setValue(source->value()+.2);confirm->setChecked(true);CHECK(apply->isEnabled());
        CHECK(status->text().contains("transition audio ranges fit"));
        target->setValue(source->value()+30);CHECK(!apply->isEnabled());
        CHECK(status->text().contains(f.name)&&status->text().contains("needs replacement audio"));
        target->setValue(source->value()+.2);CHECK(apply->isEnabled());
        auto* zoom=dialog.findChild<QSlider*>("alignmentZoom");zoom->setValue(100);
        auto* wave=dialog.findChild<QWidget*>("alignmentReplacementWave");
        const auto before=target->value();
        QWheelEvent wheel(QPointF(200,50),wave->mapToGlobal(QPoint(200,50)),QPoint(),QPoint(0,120),Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(wave,&wheel);CHECK(target->value()<before);
        QWheelEvent zoomEvent(QPointF(200,50),wave->mapToGlobal(QPoint(200,50)),QPoint(),QPoint(0,-120),Qt::NoButton,Qt::ControlModifier,Qt::NoScrollPhase,false);
        const auto point=target->value();QApplication::sendEvent(wave,&zoomEvent);CHECK(zoom->value()<100);CHECK(target->value()==point);
        target->setValue(source->value()+.2);zoom->setValue(25);
        auto* listen=dialog.findChild<QPushButton*>("alignmentListenReplacement");listen->click();CHECK(engine.exclusivePreviewActive());
        float audio[512];engine.renderOffline(audio,256);CHECK(std::any_of(std::begin(audio),std::end(audio),[](float x){return std::abs(x)>.001;}));
        float phones[512];detail::AudioDeviceTestAccess::renderSplitOutput(engine,audio,phones,256);
        CHECK(std::any_of(std::begin(phones),std::end(phones),[](float x){return std::abs(x)>.001;}));
        for(int i=0;i<512;++i)CHECK(audio[i]==phones[i]);
        CHECK(!engine.deck(0).playing.load()&&!engine.deck(1).playing.load());
        listen->click();CHECK(!engine.exclusivePreviewActive());
        auto* listenOriginal=dialog.findChild<QPushButton*>("alignmentListenOriginal");
        listenOriginal->click();CHECK(engine.exclusivePreviewActive());
        detail::AudioDeviceTestAccess::renderSplitOutput(engine,audio,phones,256);
        CHECK(std::any_of(std::begin(phones),std::end(phones),[](float x){return std::abs(x)>.001;}));
        for(int i=0;i<512;++i)CHECK(audio[i]==phones[i]);
        listenOriginal->click();CHECK(!engine.exclusivePreviewActive());
        if(!qEnvironmentVariable("GRAVITINO_ALIGNMENT_SCREENSHOT").isEmpty())
            CHECK(dialog.grab().save(qEnvironmentVariable("GRAVITINO_ALIGNMENT_SCREENSHOT")));
        dialog.reject();CHECK(!engine.exclusivePreviewActive());
    }
    CHECK(bytes(cacheFor(original))==originalCache);CHECK(bytes(cacheFor(replacement))==newCache);CHECK(bytes(f.filePath)==recipe);
    const auto originalBpm=a->bpm,originalFirst=a->firstBeatSec;
    CHECK(library.alignReplacement(original,replacement,anchor,anchor+.2,store,&error));CHECK(error.isEmpty());
    CHECK(near(a->bpm,originalBpm)&&near(a->firstBeatSec,originalFirst));CHECK(b->bpm==a->bpm);CHECK(b->songId==a->songId);
    CHECK(b->isAlignedReplacement);CHECK(store.matchesEndpoint(f,true,*b)&&store.matchesEndpoint(f,false,*b));
    for(double value:{-0.125,4.25,8.75,20.125}) CHECK(near(transitionSecAtBeat(f,*b,value)-transitionSecAtBeat(f,*a,value),.2));
    CHECK(bytes(f.filePath)==recipe);CHECK(bytes(cacheFor(original))==originalCache);
    CHECK(json(cacheFor(replacement))["hotCues"]==QJsonDocument::fromJson(newCache).object()["hotCues"]);
    CHECK(json(cacheFor(replacement))["savedLoops"]==QJsonDocument::fromJson(newCache).object()["savedLoops"]);
    CHECK(json(cacheFor(replacement))["future-grid-field"].toString()=="preserve me");
    CHECK(json(catalogPath)["future-field"].toString()=="keep");CHECK(!QDir(root+"/alignment-backups").entryList({"*.json"},QDir::Files).isEmpty());
    CHECK(!QDir(root+"/cache/preserved").entryList({"*.json"},QDir::Files).isEmpty());
    SongCatalog reloaded(catalogPath);CHECK(reloaded.isAlignedReplacement(replacement));CHECK(reloaded.assetsForSong(a->songId).size()==2);
    CHECK(near(reloaded.assetProfile(replacement)->secAtCanonicalBeat(4.25),anchor+.2));
    CHECK(reloaded.songIdForEndpoint(f.id,true)==a->songId);
    {
        TrackLibrary reopened;reopened.scanFolder(root+"/music");
        CHECK(reopened.autoLoadingPaused());CHECK(reopened.trackCount()==2);
        bool found=false;
        for(int i=0;i<reopened.trackCount();++i) if(reopened.pathAt(i)==replacement) {
            const auto profile=reopened.profileAt(i);found=true;CHECK(profile&&profile->isAlignedReplacement);
            if(profile) CHECK(near(profile->secAtCanonicalBeat(4.25),anchor+.2));
        }
        CHECK(found);
        CHECK(reloaded.alignedAssetsForRoot(root+"/unrelated").isEmpty());
    }
    const auto profiles=readSetCatalog(catalogPath,&error);CHECK(profiles.size()==2);
    for(const auto& t:profiles) if(t->filePath==replacement) {CHECK(t->isAlignedReplacement);CHECK(near(t->secAtCanonicalBeat(4.25),anchor+.2));}
    auto legacy=f;legacy.sourceFormat=TransitionSourceFormat::LegacyGvt;
    CHECK(!store.matchesEndpoint(legacy,true,*b));CHECK(store.matchesEndpoint(legacy,true,*a));
    // Shared live/editor setup must map the loop and cue with the same offset.
    ControlBus firstBus,secondBus;AudioEngine first(&firstBus),second(&secondBus);
    first.deck(0).loadTrack(a);first.deck(1).loadTrack(a);second.deck(0).loadTrack(b);second.deck(1).loadTrack(b);
    prepareTransitionSetup(firstBus,first,f,0);prepareTransitionSetup(secondBus,second,f,0);
    positionTransitionPerform(first,f,0);positionTransitionPerform(second,f,0);
    CHECK(near(second.deck(0).positionSec()-first.deck(0).positionSec(),.2));
    CHECK(near(second.deck(0).loopStartSec.load()-first.deck(0).loopStartSec.load(),.2));
    CHECK(near(second.deck(0).loopEndSec.load()-first.deck(0).loopEndSec.load(),.2));
    first.deck(0).play();second.deck(0).play();
    double largestDifference=0,energy=0;
    for(int block=0;block<450;++block) {
        float originalAudio[512],replacementAudio[512];
        first.renderOffline(originalAudio,256);second.renderOffline(replacementAudio,256);
        for(int i=0;i<512;++i){largestDifference=std::max(largestDifference,double(std::abs(originalAudio[i]-replacementAudio[i])));energy+=originalAudio[i]*originalAudio[i];}
    }
    CHECK(energy>1);CHECK(largestDifference<1e-5); // includes a loop wrap
    CHECK(near(b->hotCues[2],1.23456789)&&near(b->savedLoops[1].startSec,2.25));
    const auto alignedCache=bytes(cacheFor(replacement)),alignedCatalog=bytes(catalogPath);
    const auto blockedBackup=root+"/alignment-backups/catalog-"+
        QString::fromLatin1(QCryptographicHash::hash(alignedCatalog,QCryptographicHash::Sha256).toHex())+".json";
    put(blockedBackup,"corrupted fixture backup");
    CHECK(!library.alignReplacement(original,replacement,anchor,anchor+.3,store,&error));
    CHECK(bytes(cacheFor(replacement))==alignedCache&&bytes(catalogPath)==alignedCatalog);
    CHECK(near(b->firstBeatSec,a->firstBeatSec+.2)); // failed second-file save rolled back
    CHECK(QFile::remove(blockedBackup));
    CHECK(!library.alignReplacement(original,original,anchor,anchor,store,&error));
    CHECK(!library.alignReplacement(original,replacement,anchor,anchor+29,store,&error));
    CHECK(error.contains(f.name));
    CHECK(bytes(cacheFor(replacement))==alignedCache&&bytes(catalogPath)==alignedCatalog);
    put(replacement,"changed audio");CHECK(!library.alignReplacement(original,replacement,anchor,anchor+.2,store,&error));
    CHECK(bytes(cacheFor(replacement))==alignedCache&&bytes(catalogPath)==alignedCatalog);
    put(replacement,"replacement audio fixture");
    // Stale catalog/grid changes are refused, never overwritten.
    auto changedGrid=json(cacheFor(original));changedGrid["firstBeatSec"]=9.0;
    put(cacheFor(original),QJsonDocument(changedGrid).toJson());
    CHECK(!library.alignReplacement(original,replacement,anchor,anchor+.3,store,&error));
    CHECK(json(cacheFor(original))["firstBeatSec"].toDouble()==9.0);
    CHECK(bytes(cacheFor(replacement))==alignedCache&&bytes(catalogPath)==alignedCatalog);
    put(cacheFor(original),originalCache);
    auto stale=json(catalogPath);stale["bindings"]=QJsonObject{{"external:incoming","different"}};put(catalogPath,QJsonDocument(stale).toJson());
    const auto external=bytes(catalogPath);
    CHECK(!library.alignReplacement(original,replacement,anchor,anchor+.3,store,&error));
    CHECK(bytes(cacheFor(replacement))==alignedCache&&bytes(catalogPath)==external);
}
}
int main(int argc,char** argv) {
    qputenv("QT_QPA_PLATFORM","offscreen");QApplication app(argc,argv);app.setStyleSheet(gvt::appStyleSheet());
    fractional_landmarks_and_bpm_rounding_do_not_drift();coverage_checks_the_used_audio_not_the_whole_song_length();
    alignment_is_local_auditionable_and_preserves_recipes_and_cues();
    if(failures)return 1;std::puts("test_audio_alignment: portable replacement, audition and preservation passed");return 0;
}
