// PINNED INTERFACE — library model + transition store.
#pragma once
#include <QAbstractTableModel>
#include "../analysis/TrackData.h"
#include "../transitions/Transition.h"
#include "SongCatalog.h"

namespace gvt {

// Scans MP3/FLAC/WAV/AIFF audio, analyzes in background threads, and caches
// derived analysis separately from the effective grid and authored cue/loop
// state in ~/.gravitino/cache/.
// Columns: Title, Artist, BPM, Key, Duration, Status.
class TrackLibrary : public QAbstractTableModel {
    Q_OBJECT
public:
    explicit TrackLibrary(QObject* parent = nullptr);
    ~TrackLibrary() override;
    // Reopening the same root appends only new paths, preserving loaded audio,
    // pending requests and row identity. A different root starts a fresh scan.
    void scanFolder(const QString& dir);     // async analysis; default ~/Music
    // Add crowd-request files to this session without resetting existing rows,
    // deck references or in-flight work. New files get interactive priority.
    int addAudioFiles(const QStringList& paths, QStringList* errors=nullptr);
    // Promote an unfinished track (or retry an error). At most four workers,
    // with one slot reserved for interactive load requests. GUI thread only.
    bool prioritizeAnalysis(int row);
    // Starts paused each session. Pause cancels background work at its
    // next progress checkpoint; explicit LOAD requests continue while paused.
    bool autoLoadingPaused() const;
    void setAutoLoadingPaused(bool paused);
    // Long audio (>10 minutes) stays metadata-only until explicitly requested.
    // GUI-thread eviction only; externally held tracks (decks/editor/workers)
    // are skipped, and saved audio/analysis/grid/cue files are never modified.
    static constexpr double longAudioSeconds = 600.0;
    struct ClearLongAudioResult {
        int cleared = 0;
        int inUse = 0;
        quint64 bytesFreed = 0;
    };
    ClearLongAudioResult clearLongAudioFromRam();
    enum AnalysisRole {
        AnalysisProgressRole = Qt::UserRole + 100, // fraction 0..1; invalid if deferred
        AnalysisActiveRole,                       // false while queued/done
        AnalysisErrorRole                        // full diagnostic string
    };
    int  trackCount() const;
    TrackDataPtr trackAt(int row) const;     // null while analyzing or unloaded
    // Ready track or cached identity, for discovery/queuing only. Playback must
    // use trackAt() and revalidate matching after analysis succeeds.
    TrackDataPtr profileAt(int row) const;
    QString pathAt(int row) const;
    QStringList compatibleAssetPaths(int row) const;
    std::vector<CatalogTransitionLink> transitionsForTrack(int row) const;
    void rebuildTransitionGraph(const class TransitionStore& transitions);
    SongCatalog* songCatalog();

    // Explicit same-arrangement replacement. Only the replacement grid and
    // local catalog change; original grids, cues, audio and recipes stay intact.
    // Caller must stop playback/preview and close editors before applying.
    bool alignReplacement(const QString& referencePath, const QString& replacementPath,
                          double referenceSeconds, double replacementSeconds,
                          const class TransitionStore& transitions, QString* error);

    // Real on-disk folders under the scanned root, including empty subfolders.
    // GUI-thread operations; moves refuse active analysis and never edit audio
    // tags or transition documents. Cache/catalog migration preserves setup.
    QString rootDirectory() const;
    QStringList folderPaths() const;
    void refreshFolders();
    bool createFolder(const QString& parent, const QString& name, QString* error);
    bool moveTracks(const QStringList& paths, const QString& destination, QString* error);
    bool moveFolder(const QString& source, const QString& destination, QString* error);

    // Persist corrected bpm/firstBeatSec into the existing analysis cache.
    // `corrected` must be a ready track in this library. The shared live
    // TrackData is updated and the BPM model cell emits dataChanged.
    bool persistBeatGrid(const TrackData& corrected, QString* error = nullptr);

    // Persist user-authored hot cues and saved-loop slots without replacing
    // newer analysis/grid metadata held by the library after a rescan.
    bool persistPerformanceMetadata(
        const TrackData& updated, QString* error = nullptr);

    int rowCount(const QModelIndex& = {}) const override;
    int columnCount(const QModelIndex& = {}) const override;
    QVariant data(const QModelIndex&, int role) const override;
    QVariant headerData(int, Qt::Orientation, int role) const override;
signals:
    void trackReady(int row);
    void scanProgress(int analyzed, int total);
    void autoLoadingPausedChanged(bool paused);
    // Emitted after the rebuildable song -> transition reverse index changes.
    // Smart library views use this to refresh transition coverage.
    void transitionGraphChanged();
    void foldersChanged();
    void pathsRelocated(const QMap<QString, QString>& paths);
private:
    void dispatchAnalysis();
    bool relocate(const QMap<QString, QString>& files,
                  const QMap<QString, QString>& audioPaths, QString* error);
};

// Portable .transition files and readable legacy .gvt files.
class TransitionStore : public QObject {
    Q_OBJECT
public:
    explicit TransitionStore(QObject* parent = nullptr);
    ~TransitionStore() override;
    void reload();
    QString directory() const;
    const std::vector<GvtFile>& all() const;
    void setSongCatalog(SongCatalog* catalog);
    // Confirmed binding (including legacy identity fallback), or empty. GUI
    // status caches use this to invalidate only endpoints whose binding changed.
    QString endpointSongBinding(const GvtFile& file, bool outgoing) const;
    QString preferredAsset(const GvtFile& file, bool outgoing) const;
    bool setPreferredAssets(const GvtFile& file, const QString& outgoingPath,
                            const QString& incomingPath, QString* error = nullptr);
    bool matchesEndpoint(const GvtFile& file, bool outgoing,
                         const TrackData& track) const;
    // Transitions matching an ordered (from, to) pair, best match first.
    std::vector<const GvtFile*> matching(const TrackData& from, const TrackData& to) const;
    QString save(GvtFile& f, QString* error);  // names file from f.name; returns path
    // Update metadata/cues without changing the managed file name.
    bool update(const GvtFile& f, QString* error);
    // Rename updates metadata and the sanitized portable filename. Renaming a
    // legacy file creates a portable copy and leaves the source untouched.
    QString renameTransition(const GvtFile& f, const QString& newName,
                             QString* error);
    bool deleteTransition(const GvtFile& f, QString* error);
    // Create one portable copy for every legacy source that does not already
    // have a migrated counterpart. Legacy files are never overwritten.
    int convertAllLegacy(QStringList* convertedPaths = nullptr,
                         QStringList* errors = nullptr);
    // Promote recoverable raw saved-loop events in existing portable files to
    // transition-owned loop definitions. Files are updated atomically.
    int upgradePortableSavedLoops(QStringList* upgradedPaths = nullptr,
                                  QStringList* errors = nullptr);
signals:
    // Emitted before all()/matching() pointers are invalidated by a reload.
    void aboutToChange();
    void changed();
private:
    struct Impl; std::unique_ptr<Impl> impl_;
};

} // namespace gvt
