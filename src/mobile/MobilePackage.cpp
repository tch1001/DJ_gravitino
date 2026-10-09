// Packages only an explicitly chosen transition. Imported grids are immutable
// playback profiles, never new analysis or writes into the desktop catalog.
#include "MobilePackage.h"
#include "analysis/AnalysisInternal.h"
#include "transitions/TransitionTransportTrace.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace gvt {
namespace {
bool fail(QString* error, const QString& message) { if (error) *error = message; return false; }
bool safeName(const QString& name) {
    static const QRegularExpression pattern("^[A-Za-z0-9][A-Za-z0-9_.-]{0,100}$");
    return pattern.match(name).hasMatch() && !name.contains("..");
}
bool write(const QString& path, const QByteArray& bytes) {
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}
bool number(const QJsonObject& o, const char* key, double low, double high) {
    const auto v = o.value(QLatin1String(key));
    return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble() >= low && v.toDouble() <= high;
}
}
bool mobileNeedsStems(const GvtFile& f, Role role) {
    if (role == Role::FromDeck && tonePlayNeedsVocalStems(f.tonePlay)) return true;
    const auto& s = role == Role::FromDeck ? f.initialFrom : f.initialTo;
    if (f.initialComplete && s.captured &&
        (s.stemVocals < .999 || s.stemMelody < .999 || s.stemBass < .999 || s.stemDrums < .999)) return true;
    return std::any_of(f.events.begin(), f.events.end(), [role](const auto& e) {
        return e.role == role && (e.control == ControlId::StemVocals || e.control == ControlId::StemMelody ||
            e.control == ControlId::StemBass || e.control == ControlId::StemDrums);
    });
}
QJsonObject mobileTrackProfile(const TrackData& t) {
    QJsonArray cues, loops;
    for (double cue : t.hotCues) cues.append(cue);
    for (const auto& loop : t.savedLoops)
        loops.append(QJsonObject{{"start",loop.startSec},{"end",loop.endSec},{"label",loop.label}});
    return {{"title",t.title},{"artist",t.artist},{"key",t.camelotKey},
        {"bpm",t.bpm},{"firstBeatSeconds",t.firstBeatSec},{"canonicalOffset",t.canonicalBeatOffset},
        {"durationSeconds",t.durationSec},{"fingerprint",t.fingerprint},
        {"hotCues",cues},{"savedLoops",loops}};
}
bool mobileReadProfile(const QJsonObject& p, TrackData& t, QString* error) {
    if (!number(p,"bpm",20,400) || !number(p,"firstBeatSeconds",-3600,3600) ||
        !number(p,"canonicalOffset",-100000,100000) || !number(p,"durationSeconds",.01,1800) ||
        !p.value("title").isString() || !p.value("hotCues").isArray() || !p.value("savedLoops").isArray())
        return fail(error,"Invalid or unsupported mobile song profile.");
    t.title=p["title"].toString(); t.artist=p["artist"].toString(); t.camelotKey=p["key"].toString();
    t.bpm=p["bpm"].toDouble(); t.firstBeatSec=p["firstBeatSeconds"].toDouble();
    t.canonicalBeatOffset=p["canonicalOffset"].toDouble(); t.durationSec=p["durationSeconds"].toDouble();
    t.beatGridSource="shared-immutable"; t.fingerprint=p["fingerprint"].toString();
    const auto cues=p["hotCues"].toArray(), loops=p["savedLoops"].toArray();
    if (cues.size()!=8 || loops.size()!=8) return fail(error,"Expected eight cue/loop slots.");
    for (int i=0;i<8;++i) {
        if (!cues[i].isDouble() || !std::isfinite(cues[i].toDouble()) ||
            cues[i].toDouble() < -1 || cues[i].toDouble() > t.durationSec)
            return fail(error,"Invalid cue position.");
        const auto l=loops[i].toObject();
        if (!number(l,"start",-1,t.durationSec) || !number(l,"end",-1,t.durationSec) ||
            (l["start"].toDouble() >= 0 && l["end"].toDouble() <= l["start"].toDouble()))
            return fail(error,"Invalid saved-loop range.");
        t.hotCues[i]=cues[i].toDouble();
        t.savedLoops[i]={l["start"].toDouble(),l["end"].toDouble(),l["label"].toString()};
    }
    return true;
}
bool exportMobilePackage(const GvtFile& file, const std::array<TrackDataPtr,2>& tracks,
                         const QString& destination, const QString& stemsRoot,
                         const std::array<bool,2>& keyLock, const std::array<double,2>& trim,
                         QString* error) {
    if (QFileInfo::exists(destination)) return fail(error,"Export destination already exists.");
    if (!tracks[0] || !tracks[1] || !file.unsupportedRequirements.isEmpty())
        return fail(error,"Both songs must be ready and the transition must be supported.");
    QFile original(file.filePath);
    if (!original.open(QIODevice::ReadOnly) || original.size()>4*1024*1024)
        return fail(error,"Cannot read the saved transition. Save it first.");
    const QByteArray recipe=original.readAll();
    GvtFile checked;
    if (!loadTransitionFile(file.filePath,checked,error)) return false;
    if (transitionSerialize(checked)!=transitionSerialize(file))
        return fail(error,"Transition changed on disk. Select it again before sharing.");
    if (!original.seek(0) || original.readAll()!=recipe)
        return fail(error,"Transition changed during export. Select it again before sharing.");
    std::vector<GvtEvent> resolved;
    if (!resolveTransitionPlaybackEvents(file,tracks[0],tracks[1],resolved,error)) return false;
    QJsonArray endpoints, assets;
    struct Copy { QString from,name,expectedHash; };
    std::vector<Copy> copies;
    double memory=0;
    const QString recipeName=file.sourceFormat==TransitionSourceFormat::LegacyGvt ? "recipe.gvt" : "recipe.transition";
    for (int i=0;i<2;++i) {
        const auto& t=*tracks[i];
        TrackData validated;
        if (!mobileReadProfile(mobileTrackProfile(t),validated,error)) return false;
        const bool stems=mobileNeedsStems(file,i==0?Role::FromDeck:Role::ToDeck);
        memory+=t.durationSec*kSampleRate*(stems?16:8);
        const QString prefix=i==0?"outgoing":"incoming";
        const QString name=prefix+"."+QFileInfo(t.filePath).suffix().toLower();
        if (!safeName(name) || t.assetSha256.isEmpty() || detail::assetFileHash(t.filePath)!=t.assetSha256)
            return fail(error,"Song changed since it was loaded. Reload it before sharing; the saved grid will not be changed.");
        copies.push_back({t.filePath,name,t.assetSha256});
        QJsonObject p=mobileTrackProfile(t);
        p["audio"]=name; p["keyLock"]=keyLock[i]; p["trim"]=trim[i];
        QJsonArray stemNames;
        if (stems) {
            const QString folder=stemsRoot+'/'+t.fingerprint.section(':',-1);
            for (const char* stem : {"vocals","other","bass","drums"}) {
                const QString source=folder+'/'+stem+".wav", target=prefix+"-"+stem+".wav";
                if (!QFileInfo::exists(source)) return fail(error,"Prepare stems for "+t.title+" before sharing.");
                copies.push_back({source,target,detail::assetFileHash(source)}); stemNames.append(target);
            }
        }
        p["stems"]=stemNames; endpoints.append(p);
    }
    if (memory>650.0*1024*1024) return fail(error,"These songs and stems exceed the first mobile version's 650 MB decoded-audio limit.");
    if (!QDir().mkpath(destination)) return fail(error,"Cannot create mobile export folder.");
    const auto addAsset=[&](const QString& name) {
        const QString path=destination+'/'+name;
        assets.append(QJsonObject{{"name",name},{"bytes",double(QFileInfo(path).size())},
                                  {"sha256",detail::assetFileHash(path)}});
    };
    if (!write(destination+'/'+recipeName,recipe)) return fail(error,"Cannot copy transition.");
    addAsset(recipeName);
    for (const auto& c:copies) {
        if (!QFile::copy(c.from,destination+'/'+c.name)) return fail(error,"Cannot copy "+c.name);
        if (c.expectedHash.isEmpty() || detail::assetFileHash(destination+'/'+c.name)!=c.expectedHash)
            return fail(error,"Source changed during export: "+c.name+". Try sharing again.");
        addAsset(c.name);
    }
    const QJsonObject manifest{{"format","gravitino.mobile"},{"version",1},
        {"id",QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"name",file.name},
        {"recipe",recipeName},{"tracks",endpoints},{"assets",assets}};
    if (!write(destination+"/manifest.json",QJsonDocument(manifest).toJson())) return fail(error,"Cannot save manifest.");
    QJsonObject verified;
    return validateMobilePackage(destination,verified,error);
}
bool validateMobilePackage(const QString& directory, QJsonObject& manifest, QString* error) {
    const QDir dir(directory);
    QFile f(dir.filePath("manifest.json"));
    if (QFileInfo(f).isSymLink() || !f.open(QIODevice::ReadOnly) || f.size()>1024*1024)
        return fail(error,"Missing or oversized manifest.");
    QJsonParseError parse;
    const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);
    if (parse.error!=QJsonParseError::NoError || !doc.isObject()) return fail(error,"Invalid manifest JSON.");
    manifest=doc.object();
    if (manifest["format"]!="gravitino.mobile" || manifest["version"].toDouble()!=1 ||
        !manifest["assets"].isArray() || !manifest["tracks"].isArray()) return fail(error,"Unsupported mobile package version.");
    const auto assets=manifest["assets"].toArray(), tracks=manifest["tracks"].toArray();
    if (assets.size()<3 || assets.size()>11 || tracks.size()!=2) return fail(error,"Invalid package asset count.");
    QSet<QString> names; double total=0;
    static const QRegularExpression hashPattern("^[a-f0-9]{64}$");
    for (const auto& v:assets) {
        const auto a=v.toObject(); const QString name=a["name"].toString();
        if (!safeName(name) || name=="manifest.json" || names.contains(name) ||
            !number(a,"bytes",1,512.0*1024*1024) || std::floor(a["bytes"].toDouble())!=a["bytes"].toDouble() ||
            !hashPattern.match(a["sha256"].toString()).hasMatch()) return fail(error,"Invalid asset descriptor.");
        names.insert(name); total+=a["bytes"].toDouble();
        const QFileInfo info(dir.filePath(name));
        if (total>2.0*1024*1024*1024 || info.isSymLink() || !info.isFile() ||
            info.size()!=qint64(a["bytes"].toDouble()) || detail::assetFileHash(info.absoluteFilePath())!=a["sha256"].toString())
            return fail(error,"Asset integrity check failed: "+name);
    }
    if (!names.contains(manifest["recipe"].toString())) return fail(error,"Recipe is not in the manifest.");
    GvtFile recipe;
    if (!loadTransitionFile(dir.filePath(manifest["recipe"].toString()),recipe,error)) return false;
    if (!recipe.unsupportedRequirements.isEmpty()) return fail(error,"Unsupported required capabilities: "+recipe.unsupportedRequirements.join(", "));
    double memory=0;
    for (int i=0;i<2;++i) {
        const auto p=tracks[i].toObject(); TrackData t;
        if (!mobileReadProfile(p,t,error)) return false;
        if (!names.contains(p["audio"].toString()) || !number(p,"trim",0,1) ||
            !p["keyLock"].isBool() || !p["stems"].isArray()) return fail(error,"Incomplete playback profile.");
        const auto stems=p["stems"].toArray();
        if ((!stems.empty() && stems.size()!=4) || (mobileNeedsStems(recipe,i==0?Role::FromDeck:Role::ToDeck) && stems.size()!=4))
            return fail(error,"Required stems are missing.");
        for (const auto& s:stems) if (!names.contains(s.toString())) return fail(error,"Stem is not in the manifest.");
        memory+=t.durationSec*kSampleRate*(stems.empty()?8:16);
    }
    if (memory>650.0*1024*1024) return fail(error,"Package exceeds mobile decoded-audio limit.");
    return true;
}
} // namespace gvt
