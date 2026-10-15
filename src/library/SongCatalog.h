// SongCatalog groups local audio assets into canonical arrangements and
// derives reverse transition edges without ever modifying audio-file tags.
#pragma once

#include <QString>
#include <QStringList>
#include <QMap>
#include <memory>
#include <vector>

namespace gvt {

struct TrackData;
struct GvtFile;
struct AudioAlignment;

struct CatalogTransitionLink {
    QString transitionId;
    QString filePath;
    bool outgoing = false;
};

class SongCatalog {
public:
    explicit SongCatalog(const QString& path = {});

    QString path() const;
    // Cached identity only; never proof that PCM is ready or the file unchanged.
    std::shared_ptr<TrackData> assetProfile(const QString& path) const;
    QString registerAsset(const TrackData& track, QString* error = nullptr);
    bool confirmBinding(const QString& assetPath, const QString& songId,
                        double canonicalBeatOffset,
                        QString* error = nullptr);
    bool confirmEndpointBinding(const QString& transitionId, bool outgoing,
                                const QString& songId,
                                QString* error = nullptr);
    QString songIdForEndpoint(const QString& transitionId,
                              bool outgoing) const;
    QString songIdForAsset(const QString& assetPath) const;
    QStringList assetsForSong(const QString& songId) const;
    // Per-transition/endpoint local load preferences; never portable recipe data.
    QString preferredAsset(const QString& transitionId, bool outgoing) const;
    bool setPreferredAssets(const QString& transitionId, const QString& outgoingPath,
                            const QString& incomingPath, QString* error = nullptr);
    double canonicalBeatOffsetForAsset(const QString& assetPath) const;
    bool isAlignedReplacement(const QString& assetPath) const;
    QStringList alignedAssetsForRoot(const QString& libraryRoot) const;

    // One atomic catalog update, with a preserved pre-edit copy. Endpoint
    // links must come from portable transitions matched to the reference.
    bool alignReplacement(const TrackData& reference, const TrackData& replacement,
                          const AudioAlignment& alignment,
                          const std::vector<CatalogTransitionLink>& endpoints,
                          QString* error);

    // Library file moves retain arrangement IDs, offsets and endpoint bindings.
    // Refuse collisions or externally changed catalog data; never rematch audio.
    bool validateRelocation(const QMap<QString, QString>& paths, QString* error) const;
    bool relocateAssets(const QMap<QString, QString>& paths, QString* error);

    void rebuildTransitionGraph(const std::vector<GvtFile>& transitions);
    std::vector<CatalogTransitionLink> transitionsForSong(
        const QString& songId) const;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace gvt
