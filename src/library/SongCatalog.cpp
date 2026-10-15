// SongCatalog persistence and matching. Asset paths/hashes are local facts;
// transition documents contain only portable endpoint evidence.

#include "SongCatalog.h"
#include "AudioAlignment.h"
#include "../analysis/TrackData.h"
#include "../transitions/Transition.h"

#include <QDir>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <map>

namespace gvt {
namespace {

QString defaultCatalogPath()
{
    const QByteArray overridePath = qgetenv("GRAVITINO_CATALOG_PATH");
    if (!overridePath.isEmpty()) return QFile::decodeName(overridePath);
    return QDir::homePath() + QStringLiteral("/.gravitino/catalog.json");
}

QString normalizedPath(const QString& path)
{
    return QFileInfo(path).absoluteFilePath();
}

bool arrangementCompatible(const QJsonObject& asset, const TrackData& track)
{
    const QString stored = asset.value(
        QStringLiteral("structureFingerprint")).toString();
    if (structureFingerprintSimilarity(stored, track.structureFingerprint) < 0.88)
        return false;
    const double storedBpm = asset.value(QStringLiteral("bpm")).toDouble();
    if (storedBpm > 0.0 && track.bpm > 0.0 &&
        std::fabs(storedBpm - track.bpm) > std::max(0.35, storedBpm * 0.01))
        return false;
    const double storedDuration = asset.value(
        QStringLiteral("audibleDurationSec")).toDouble();
    const double trackDuration = track.audibleDurationSec > 0.0
                                     ? track.audibleDurationSec
                                     : track.durationSec;
    return storedDuration <= 0.0 || trackDuration <= 0.0 ||
           std::fabs(storedDuration - trackDuration) <=
               std::max(2.0, storedDuration * 0.015);
}

TrackData trackFromAsset(const QJsonObject& asset)
{
    TrackData track;
    track.filePath = asset.value(QStringLiteral("path")).toString();
    track.title = asset.value(QStringLiteral("title")).toString();
    track.artist = asset.value(QStringLiteral("artist")).toString();
    track.isrc = asset.value(QStringLiteral("isrc")).toString();
    track.musicBrainzRecording = asset.value(
        QStringLiteral("musicBrainzRecording")).toString();
    track.bpm = asset.value(QStringLiteral("bpm")).toDouble();
    track.firstBeatSec = asset.value(QStringLiteral("firstBeatSec")).toDouble();
    track.canonicalBeatOffset = asset.value(QStringLiteral("canonicalBeatOffset")).toDouble();
    track.isAlignedReplacement = asset.value("alignment").isObject();
    track.assetSha256 = asset.value(QStringLiteral("assetSha256")).toString();
    track.durationSec = asset.value(QStringLiteral("durationSec")).toDouble();
    track.audibleDurationSec = asset.value(
        QStringLiteral("audibleDurationSec")).toDouble();
    track.fingerprint = asset.value(QStringLiteral("fingerprint")).toString();
    track.structureFingerprint = asset.value(
        QStringLiteral("structureFingerprint")).toString();
    return track;
}

} // namespace

struct SongCatalog::Impl {
    QString path;
    QJsonObject assets; // absolute path -> local asset record
    QJsonObject bindings; // transition-id:role -> canonical local song id
    QJsonObject preferredAssets; // transition-id:role -> absolute asset path
    QJsonObject originalRoot; // preserve extension fields on local catalog edits
    std::map<QString, std::vector<CatalogTransitionLink>> graph;

    void load()
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) return;
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        if (!document.isObject()) return;
        const QJsonObject root = document.object();
        if (root.value(QStringLiteral("version")).toInt() != 1) return;
        originalRoot = root;
        assets = root.value(QStringLiteral("assets")).toObject();
        bindings = root.value(QStringLiteral("bindings")).toObject();
        preferredAssets = root.value(QStringLiteral("preferredAssets")).toObject();
    }

    bool save(QString* error) const
    {
        if (error) error->clear();
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            if (error) *error = QStringLiteral("could not create catalog directory");
            return false;
        }
        QJsonObject root = originalRoot;
        root.insert(QStringLiteral("version"), 1);
        root.insert(QStringLiteral("assets"), assets);
        root.insert(QStringLiteral("bindings"), bindings);
        root.insert(QStringLiteral("preferredAssets"), preferredAssets);
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            if (error) *error = file.errorString();
            return false;
        }
        const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
        if (file.write(bytes) != bytes.size() || !file.commit()) {
            if (error) *error = file.errorString();
            return false;
        }
        return true;
    }
};

SongCatalog::SongCatalog(const QString& path)
    : impl_(std::make_shared<Impl>())
{
    impl_->path = path.isEmpty() ? defaultCatalogPath()
                                 : QFileInfo(path).absoluteFilePath();
    impl_->load();
}

QString SongCatalog::path() const { return impl_->path; }

bool SongCatalog::isAlignedReplacement(const QString& path) const
{
    return impl_->assets.value(normalizedPath(path)).toObject().value("alignment").isObject();
}

QStringList SongCatalog::alignedAssetsForRoot(const QString& libraryRoot) const
{
    const auto prefix = QDir::cleanPath(QFileInfo(libraryRoot).absoluteFilePath()) + '/';
    QSet<QString> songs;
    for (auto it = impl_->assets.begin(); it != impl_->assets.end(); ++it)
        if (it.key().startsWith(prefix)) songs.insert(it.value().toObject().value("songId").toString());
    songs.remove(QString());
    QStringList result;
    for (auto it = impl_->assets.begin(); it != impl_->assets.end(); ++it) {
        const auto asset = it.value().toObject();
        const QFileInfo file(it.key());
        if (asset.value("alignment").isObject() && songs.contains(asset.value("songId").toString()) &&
            file.isFile() && file.isReadable()) result.append(it.key());
    }
    return result;
}

bool SongCatalog::validateRelocation(const QMap<QString, QString>& paths, QString* error) const
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    QFile file(impl_->path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) return fail("Cannot read the song catalog.");
        const auto document = QJsonDocument::fromJson(file.readAll());
        const auto root = document.object();
        if (!document.isObject() || root.value("version").toInt() != 1 ||
            !root.value("assets").isObject() || !root.value("bindings").isObject() ||
            root.value("assets").toObject() != impl_->assets ||
            root.value("bindings").toObject() != impl_->bindings ||
            root.value("preferredAssets").toObject() != impl_->preferredAssets)
            return fail("The song catalog changed outside Gravitino or is unreadable. Restart before changing song bindings or moving songs.");
    } else if (!impl_->assets.isEmpty() || !impl_->bindings.isEmpty() || !impl_->preferredAssets.isEmpty()) {
        return fail("The song catalog is missing. Restore it before changing song bindings or moving songs.");
    }
    for (auto it = paths.begin(); it != paths.end(); ++it) {
        if (!impl_->assets.contains(it.value())) continue;
        auto source = impl_->assets.value(it.key()).toObject();
        auto target = impl_->assets.value(it.value()).toObject();
        source.remove("path"); target.remove("path");
        const auto hash = source.value("assetSha256").toString();
        if (source.isEmpty() || (source != target &&
            (hash.isEmpty() || hash != target.value("assetSha256").toString() ||
             source.value("songId") != target.value("songId"))))
            return fail(QStringLiteral("Another song has saved catalog data at %1. Choose a different folder.").arg(it.value()));
    }
    return true;
}

bool SongCatalog::relocateAssets(const QMap<QString, QString>& paths, QString* error)
{
    if (!validateRelocation(paths, error)) return false;
    const auto before = impl_->assets;
    const auto preferencesBefore = impl_->preferredAssets;
    // Read root extensions freshly too: only the assets map is being changed.
    QFile file(impl_->path);
    if (file.open(QIODevice::ReadOnly))
        impl_->originalRoot = QJsonDocument::fromJson(file.readAll()).object();
    for (auto it = paths.begin(); it != paths.end(); ++it) {
        if (!impl_->assets.contains(it.key())) continue;
        auto asset = impl_->assets.take(it.key()).toObject();
        asset.insert("path", it.value());
        impl_->assets.insert(it.value(), asset);
    }
    for (auto it = impl_->preferredAssets.begin(); it != impl_->preferredAssets.end(); ++it)
        if (paths.contains(it.value().toString())) it.value() = paths.value(it.value().toString());
    if (impl_->save(error)) return true;
    impl_->assets = before;
    impl_->preferredAssets = preferencesBefore;
    return false;
}

QString SongCatalog::preferredAsset(const QString& transitionId, bool outgoing) const
{
    return impl_->preferredAssets.value(transitionId +
        (outgoing ? ":outgoing" : ":incoming")).toString();
}

bool SongCatalog::setPreferredAssets(const QString& transitionId, const QString& outgoingPath,
                                     const QString& incomingPath, QString* error)
{
    if (error) error->clear();
    if (transitionId.isEmpty()) {
        if (error) *error = "The transition has no stable identity.";
        return false;
    }
    if (!validateRelocation({}, error)) return false;
    for (const auto& path : {outgoingPath, incomingPath}) {
        if (!path.isEmpty() && (!impl_->assets.contains(normalizedPath(path)) ||
                               !QFileInfo(path).isFile() || !QFileInfo(path).isReadable())) {
            if (error) *error = "The selected audio file is unavailable or is not in the catalog: " + path;
            return false;
        }
    }
    const auto before = impl_->preferredAssets;
    QFile file(impl_->path);
    if (file.open(QIODevice::ReadOnly))
        impl_->originalRoot = QJsonDocument::fromJson(file.readAll()).object();
    const auto set = [&](bool outgoing, const QString& path) {
        const auto key = transitionId + (outgoing ? ":outgoing" : ":incoming");
        if (path.isEmpty()) impl_->preferredAssets.remove(key);
        else impl_->preferredAssets.insert(key, normalizedPath(path));
    };
    set(true, outgoingPath);
    set(false, incomingPath);
    if (impl_->save(error)) return true;
    impl_->preferredAssets = before;
    return false;
}

std::shared_ptr<TrackData> SongCatalog::assetProfile(const QString& path) const
{
    const auto asset = impl_->assets.value(normalizedPath(path)).toObject();
    if (asset.isEmpty()) return {};
    auto track = std::make_shared<TrackData>(trackFromAsset(asset));
    track->songId = asset.value("songId").toString();
    return track;
}

QString SongCatalog::registerAsset(const TrackData& track, QString* error)
{
    const QString path = normalizedPath(track.filePath);
    QJsonObject existing = impl_->assets.value(path).toObject();
    QString songId = existing.value(QStringLiteral("songId")).toString();
    const bool confirmed = existing.value(QStringLiteral("confirmed")).toBool();
    const double existingOffset = existing.value(
        QStringLiteral("canonicalBeatOffset")).toDouble();
    if (songId.isEmpty() || !confirmed) {
        songId.clear();
        for (auto it = impl_->assets.begin(); it != impl_->assets.end(); ++it) {
            const QJsonObject candidate = it.value().toObject();
            if (arrangementCompatible(candidate, track)) {
                songId = candidate.value(QStringLiteral("songId")).toString();
                if (!songId.isEmpty()) break;
            }
        }
    }
    if (songId.isEmpty())
        songId = QUuid::createUuid().toString(QUuid::WithoutBraces);

    QJsonObject asset = existing; // retain manual alignment provenance/extensions
    asset.insert(QStringLiteral("path"), path);
    asset.insert(QStringLiteral("songId"), songId);
    asset.insert(QStringLiteral("confirmed"), confirmed);
    asset.insert(QStringLiteral("canonicalBeatOffset"), existingOffset);
    asset.insert(QStringLiteral("title"), track.title);
    asset.insert(QStringLiteral("artist"), track.artist);
    asset.insert(QStringLiteral("isrc"), track.isrc);
    asset.insert(QStringLiteral("musicBrainzRecording"),
                 track.musicBrainzRecording);
    asset.insert(QStringLiteral("bpm"), track.bpm);
    asset.insert(QStringLiteral("firstBeatSec"), track.firstBeatSec);
    asset.insert(QStringLiteral("durationSec"), track.durationSec);
    asset.insert(QStringLiteral("audibleDurationSec"),
                 track.audibleDurationSec);
    asset.insert(QStringLiteral("fingerprint"), track.fingerprint);
    asset.insert(QStringLiteral("structureFingerprint"),
                 track.structureFingerprint);
    asset.insert(QStringLiteral("assetSha256"), track.assetSha256);
    impl_->assets.insert(path, asset);
    if (!impl_->save(error)) return {};
    return songId;
}

bool SongCatalog::confirmBinding(const QString& assetPath,
                                 const QString& songId,
                                 double canonicalBeatOffset, QString* error)
{
    const QString path = normalizedPath(assetPath);
    if (songId.trimmed().isEmpty() || !std::isfinite(canonicalBeatOffset)) {
        if (error) *error = QStringLiteral("invalid song binding");
        return false;
    }
    QJsonObject asset = impl_->assets.value(path).toObject();
    if (asset.isEmpty()) {
        if (error) *error = QStringLiteral("asset is not registered");
        return false;
    }
    asset.insert(QStringLiteral("songId"), songId);
    asset.insert(QStringLiteral("confirmed"), true);
    asset.insert(QStringLiteral("canonicalBeatOffset"), canonicalBeatOffset);
    impl_->assets.insert(path, asset);
    return impl_->save(error);
}

bool SongCatalog::alignReplacement(const TrackData& reference, const TrackData& replacement,
                                   const AudioAlignment& alignment,
                                   const std::vector<CatalogTransitionLink>& endpoints,
                                   QString* error)
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (!validateRelocation({}, error)) return false;
    AudioAlignment checked;
    if (!calculateAudioAlignment(reference, replacement, alignment.referenceSeconds,
                                 alignment.replacementSeconds, &checked, error)) return false;
    const auto refPath = normalizedPath(reference.filePath);
    const auto newPath = normalizedPath(replacement.filePath);
    auto ref = impl_->assets.value(refPath).toObject();
    auto asset = impl_->assets.value(newPath).toObject();
    const auto song = ref.value("songId").toString();
    if (refPath == newPath || song.isEmpty() || asset.isEmpty() ||
        reference.assetSha256.isEmpty() || replacement.assetSha256.isEmpty() ||
        ref.value("assetSha256").toString() != reference.assetSha256 ||
        asset.value("assetSha256").toString() != replacement.assetSha256)
        return fail(QStringLiteral("Audio identity changed or is unregistered. Reload both files before aligning."));
    const auto previousSong = asset.value("songId").toString();
    if (previousSong != song) {
        for (auto it = impl_->bindings.begin(); it != impl_->bindings.end(); ++it)
            if (it.value().toString() == previousSong)
                return fail(QStringLiteral("The replacement already has confirmed transitions for a different song. Use a separate file so those bindings remain intact."));
    }
    for (const auto& endpoint : endpoints) {
        const auto existing = songIdForEndpoint(endpoint.transitionId, endpoint.outgoing);
        if (endpoint.transitionId.isEmpty() || (!existing.isEmpty() && existing != song))
            return fail(QStringLiteral("A transition binding changed. Reopen alignment before saving."));
    }
    QFile file(impl_->path);
    if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Cannot back up the song catalog."));
    const auto bytes = file.readAll();
    const auto backupDir = QFileInfo(impl_->path).absolutePath() + "/alignment-backups";
    const auto backupPath = backupDir + "/catalog-" +
        QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()) + ".json";
    QFile prior(backupPath);
    if (prior.exists()) {
        if (!prior.open(QIODevice::ReadOnly) || prior.readAll() != bytes)
            return fail(QStringLiteral("Cannot verify the catalog safety backup."));
    } else {
        QSaveFile backup(backupPath);
        if (!QDir().mkpath(backupDir) || !backup.open(QIODevice::WriteOnly) ||
            backup.write(bytes) != bytes.size() || !backup.commit())
            return fail(QStringLiteral("Cannot save the catalog safety backup; no binding was changed."));
    }
    const auto oldAssets = impl_->assets;
    const auto oldBindings = impl_->bindings;
    impl_->originalRoot = QJsonDocument::fromJson(bytes).object();
    // Confirm the reference too, so future analysis cannot regroup it.
    ref.insert("confirmed", true);
    impl_->assets.insert(refPath, ref);
    asset.insert("songId", song);
    asset.insert("confirmed", true);
    asset.insert("bpm", checked.bpm);
    asset.insert("firstBeatSec", checked.firstBeatSeconds);
    asset.insert("canonicalBeatOffset", checked.canonicalBeatOffset);
    asset.insert("alignment", QJsonObject{{"referencePath", refPath},
        {"referenceAssetSha256", reference.assetSha256},
        {"referenceSeconds", checked.referenceSeconds}, {"replacementSeconds", checked.replacementSeconds},
        {"canonicalBeat", checked.canonicalBeat}, {"bpm", checked.bpm}});
    impl_->assets.insert(newPath, asset);
    for (const auto& endpoint : endpoints)
        impl_->bindings.insert(endpoint.transitionId + (endpoint.outgoing ? ":outgoing" : ":incoming"), song);
    if (impl_->save(error)) return true;
    impl_->assets = oldAssets;
    impl_->bindings = oldBindings;
    return false;
}

bool SongCatalog::confirmEndpointBinding(const QString& transitionId,
                                         bool outgoing,
                                         const QString& songId,
                                         QString* error)
{
    if (transitionId.trimmed().isEmpty() || songId.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("invalid transition endpoint binding");
        return false;
    }
    const QString key = transitionId +
        (outgoing ? QStringLiteral(":outgoing") : QStringLiteral(":incoming"));
    impl_->bindings.insert(key, songId);
    return impl_->save(error);
}

QString SongCatalog::songIdForEndpoint(const QString& transitionId,
                                       bool outgoing) const
{
    const QString key = transitionId +
        (outgoing ? QStringLiteral(":outgoing") : QStringLiteral(":incoming"));
    return impl_->bindings.value(key).toString();
}

QString SongCatalog::songIdForAsset(const QString& assetPath) const
{
    return impl_->assets.value(normalizedPath(assetPath)).toObject()
        .value(QStringLiteral("songId")).toString();
}

QStringList SongCatalog::assetsForSong(const QString& songId) const
{
    QStringList paths;
    for (auto it = impl_->assets.begin(); it != impl_->assets.end(); ++it)
        if (it.value().toObject().value(QStringLiteral("songId")).toString() == songId &&
            QFileInfo::exists(it.key()))
            paths.append(it.key());
    paths.sort();
    return paths;
}

double SongCatalog::canonicalBeatOffsetForAsset(const QString& assetPath) const
{
    return impl_->assets.value(normalizedPath(assetPath)).toObject()
        .value(QStringLiteral("canonicalBeatOffset")).toDouble();
}

void SongCatalog::rebuildTransitionGraph(
    const std::vector<GvtFile>& transitions)
{
    impl_->graph.clear();
    for (const GvtFile& transition : transitions) {
        for (const auto& endpoint :
             {std::pair<const GvtTrackRef*, bool>{&transition.from, true},
              std::pair<const GvtTrackRef*, bool>{&transition.to, false}}) {
            QString matchedSong = songIdForEndpoint(
                transition.id, endpoint.second);
            if (matchedSong.isEmpty() && !transition.legacySourceId.isEmpty())
                matchedSong = songIdForEndpoint(
                    transition.legacySourceId, endpoint.second);
            MatchQuality best = MatchQuality::None;
            for (auto it = impl_->assets.begin(); matchedSong.isEmpty() &&
                 it != impl_->assets.end(); ++it) {
                const QJsonObject asset = it.value().toObject();
                const TrackData track = trackFromAsset(asset);
                const MatchQuality quality = matchTrack(*endpoint.first, track);
                if (quality > best &&
                    transitionTrackMatchReliable(transition, *endpoint.first,
                                                 track)) {
                    best = quality;
                    matchedSong = asset.value(QStringLiteral("songId")).toString();
                }
            }
            if (matchedSong.isEmpty()) continue;
            auto& links = impl_->graph[matchedSong];
            const CatalogTransitionLink link {
                transition.id, transition.filePath, endpoint.second};
            const bool duplicate = std::any_of(
                links.begin(), links.end(), [&link](const auto& existing) {
                    return existing.transitionId == link.transitionId &&
                           existing.outgoing == link.outgoing;
                });
            if (!duplicate) links.push_back(link);
        }
    }
}

std::vector<CatalogTransitionLink> SongCatalog::transitionsForSong(
    const QString& songId) const
{
    const auto found = impl_->graph.find(songId);
    return found == impl_->graph.end() ? std::vector<CatalogTransitionLink>{}
                                      : found->second;
}

} // namespace gvt
