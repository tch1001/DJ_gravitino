#include "LibraryWidget.h"
#include "FitButton.h"
#include "Theme.h"
#include "TransitionGraphWindow.h"
#include "TransitionStatusCache.h"
#include "MobileShareDialog.h"
#include "TransitionVideoDialog.h"
#include "AudioAlignmentDialog.h"
#include "../library/TrackRecommendation.h"

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMenu>
#include <QPainter>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QStyle>
#include <QTableView>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

namespace gvt {

constexpr int kRecommendationTierRole = Qt::UserRole + 40;

// --------------------------------------------------------- CrateFilterProxy

// Composes two filters over the TrackLibrary model:
//  - a crate path prefix ("" = All Tracks): the track's file path must live
//    under that directory;
//  - the search box regexp over Title (col 0) and Artist (col 1).
class CrateFilterProxy : public QSortFilterProxyModel {
public:
    CrateFilterProxy(TrackLibrary* lib, AudioEngine* engine, QObject* parent)
        : QSortFilterProxyModel(parent), lib_(lib), engine_(engine)
    {
        setProperty("recommendationsEnabled", true);
        setProperty("recommendationsActive", false);
    }

    // dir = crate directory (no trailing slash); empty = no path filter.
    void setCratePath(const QString& dir)
    {
        beginFilterChange();
        undoneOnly_ = false;
        unfiledOnly_ = false;
        cratePrefix_ = dir.isEmpty() ? QString()
                                     : dir + QStringLiteral("/");
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    void setUndoneOnly(bool enabled)
    {
        beginFilterChange();
        undoneOnly_ = enabled;
        unfiledOnly_ = false;
        if (enabled) cratePrefix_.clear();
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    bool undoneOnly() const noexcept { return undoneOnly_; }

    void setUnfiledOnly(bool enabled)
    {
        beginFilterChange();
        unfiledOnly_ = enabled;
        undoneOnly_ = false;
        cratePrefix_.clear();
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    bool unfiledOnly() const noexcept { return unfiledOnly_; }

    void refreshTransitionCoverage()
    {
        beginFilterChange();
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

    void setRecommendationsEnabled(bool enabled)
    {
        if (recommendationsEnabled_ == enabled) return;
        recommendationsEnabled_ = enabled;
        setProperty("recommendationsEnabled", enabled);
        setProperty("recommendationsActive", recommendationsActive());
        invalidate();
        sort(sortColumn(), sortOrder());
    }

    void refreshRecommendationPriority()
    {
        std::array<TrackDataPtr, kNumDecks> next;
        QStringList signature;
        if (engine_) {
            for (int deck = 0; deck < kNumDecks; ++deck) {
                if (!engine_->deck(deck).playing.load()) continue;
                next[static_cast<std::size_t>(deck)] =
                    engine_->deck(deck).track();
                const TrackDataPtr& track =
                    next[static_cast<std::size_t>(deck)];
                if (!track) continue;
                signature.append(
                    QStringLiteral("%1|%2|%3|%4")
                        .arg(deck)
                        .arg(track->songId.isEmpty() ? track->filePath
                                                     : track->songId)
                        .arg(track->bpm, 0, 'g', 14)
                        .arg(track->camelotKey.toCaseFolded()));
            }
        }
        const QString joined = signature.join(QLatin1Char(';'));
        if (joined == recommendationSignature_) return;
        recommendationSignature_ = joined;
        recommendationTracks_ = std::move(next);
        setProperty("recommendationsActive", recommendationsActive());
        invalidate();
        sort(sortColumn(), sortOrder());
    }
    QString cratePath() const
    {
        return cratePrefix_.isEmpty() ? QString()
                                      : cratePrefix_.chopped(1);
    }

protected:
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (role == kRecommendationTierRole) {
            if (!recommendationsActive()) return -1;
            return recommendationTierForRow(mapToSource(index).row());
        }
        return QSortFilterProxyModel::data(index, role);
    }

    bool filterAcceptsRow(int row, const QModelIndex& parent) const override
    {
        // A smart view, not a real folder: include only direct children of the
        // scan root, even before analysis is ready. Never include descendants
        // or crowd-request files imported from outside this library.
        if (unfiledOnly_ && (lib_->rootDirectory().isEmpty() ||
            QFileInfo(lib_->pathAt(row)).absolutePath() != lib_->rootDirectory()))
            return false;
        if (undoneOnly_) {
            // Wait until analysis has produced a canonical song identity;
            // otherwise every in-flight row would briefly look unfinished.
            if (!lib_->trackAt(row) ||
                !lib_->transitionsForTrack(row).empty())
                return false;
        }
        if (!cratePrefix_.isEmpty() &&
            !lib_->pathAt(row).startsWith(cratePrefix_))
            return false;
        const QRegularExpression re = filterRegularExpression();
        if (re.pattern().isEmpty()) return true;
        for (int col : {0, 1}) {
            QModelIndex idx = sourceModel()->index(row, col, parent);
            if (sourceModel()->data(idx).toString().contains(re))
                return true;
        }
        return false;
    }

    bool lessThan(const QModelIndex& left,
                  const QModelIndex& right) const override
    {
        if (recommendationsActive()) {
            const int leftTier = recommendationTierForRow(left.row());
            const int rightTier = recommendationTierForRow(right.row());
            if (leftTier != rightTier) {
                // Preserve best-first tier order even when the user's
                // secondary column is sorted descending.
                return sortOrder() == Qt::AscendingOrder
                           ? leftTier < rightTier : leftTier > rightTier;
            }
        }
        return QSortFilterProxyModel::lessThan(left, right);
    }

private:
    bool recommendationsActive() const
    {
        return recommendationsEnabled_ &&
               std::any_of(recommendationTracks_.begin(),
                           recommendationTracks_.end(),
                           [](const TrackDataPtr& track) {
                               return static_cast<bool>(track);
                           });
    }

    int recommendationTierForRow(int sourceRow) const
    {
        const TrackDataPtr candidate = lib_->trackAt(sourceRow);
        if (!candidate)
            return static_cast<int>(TrackRecommendationTier::Normal);
        std::vector<const TrackData*> references;
        for (const TrackDataPtr& track : recommendationTracks_)
            if (track) references.push_back(track.get());
        return static_cast<int>(
            trackRecommendationTier(*candidate, references));
    }

    TrackLibrary* lib_;
    AudioEngine* engine_;
    QString cratePrefix_; // with trailing '/', or empty
    bool undoneOnly_ = false;
    bool unfiledOnly_ = false;
    bool recommendationsEnabled_ = true;
    std::array<TrackDataPtr, kNumDecks> recommendationTracks_ {};
    QString recommendationSignature_;
};

// Draws a quiet boundary between adjacent priority groups while leaving row
// content and selection painting to the normal application delegate.
class TierSeparatorDelegate final : public QStyledItemDelegate {
public:
    TierSeparatorDelegate(int tierRole, QObject* parent)
        : QStyledItemDelegate(parent), tierRole_(tierRole)
    {
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        const QVariant progress = index.data(TrackLibrary::AnalysisProgressRole);
        if (index.column() == 5 && progress.isValid()) {
            QStyleOptionViewItem background(option);
            initStyleOption(&background, index);
            background.text.clear();
            option.widget->style()->drawControl(QStyle::CE_ItemViewItem,
                                               &background, painter, option.widget);
            painter->save();
            const QRect bar = option.rect.adjusted(4, 4, -4, -4);
            const bool error = !index.data(TrackLibrary::AnalysisErrorRole).toString().isEmpty();
            const QColor accent = error ? QColor(210, 110, 85)
                : progress.toDouble() >= 1.0 ? QColor(90, 168, 126) : QColor(70, 164, 190);
            painter->setPen(QPen(accent.darker(160), 1));
            painter->setBrush(QColor(24, 32, 40));
            painter->drawRoundedRect(bar, 3, 3);
            const QRect fill = bar.adjusted(1, 1, -1, -1);
            painter->fillRect(QRect(fill.topLeft(), QSize(
                qRound(fill.width() * progress.toDouble()), fill.height())),
                QColor(accent.red(), accent.green(), accent.blue(), 90));
            painter->setPen(QColor(224, 232, 240));
            const QString text = index.data().toString();
            painter->drawText(bar.adjusted(3, 0, -3, 0), Qt::AlignCenter,
                option.fontMetrics.elidedText(text, Qt::ElideRight, bar.width() - 6));
            painter->restore();
        } else {
            QStyledItemDelegate::paint(painter, option, index);
        }
        if (index.row() <= 0) return;
        const QVariant current = index.data(tierRole_);
        const QVariant previous = index.sibling(index.row() - 1,
                                                index.column()).data(tierRole_);
        if (!current.isValid() || !previous.isValid() ||
            current.toInt() < 0 || previous.toInt() < 0 ||
            current.toInt() == previous.toInt())
            return;
        painter->save();
        painter->setPen(QPen(QColor(83, 92, 108), 1.0));
        painter->drawLine(option.rect.topLeft(), option.rect.topRight());
        painter->restore();
    }

private:
    int tierRole_;
};

// ------------------------------------------------------------- HistoryModel

// Read-only table over gvt::History entries (already newest-first).
// Columns: Time, Title, Artist, BPM, Key, Deck.
class HistoryModel : public QAbstractTableModel {
public:
    enum Col { ColTime, ColTitle, ColArtist, ColBpm, ColKey, ColDeck,
               ColCount };

    HistoryModel(History* history, QObject* parent)
        : QAbstractTableModel(parent), history_(history)
    {
        // History prepends the entry before emitting, so the row already
        // exists in the store; announce the insertion at index 0.
        connect(history_, &History::entryAdded, this, [this] {
            beginInsertRows(QModelIndex(), 0, 0);
            endInsertRows();
        });
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : (int)history_->entries().size();
    }
    int columnCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : ColCount;
    }

    QVariant data(const QModelIndex& idx, int role) const override
    {
        const auto& entries = history_->entries();
        if (!idx.isValid() || idx.row() >= (int)entries.size())
            return {};
        const History::Entry& e = entries[(size_t)idx.row()];
        if (role == Qt::TextAlignmentRole) {
            if (idx.column() == ColBpm || idx.column() == ColKey ||
                idx.column() == ColDeck)
                return (int)(Qt::AlignRight | Qt::AlignVCenter);
            return {};
        }
        if (role != Qt::DisplayRole) return {};
        switch (idx.column()) {
        case ColTime:
            return e.startedAt.toString(
                QStringLiteral("MMM d  hh:mm:ss"));
        case ColTitle:  return e.title;
        case ColArtist: return e.artist;
        case ColBpm:
            return e.bpm > 0.0 ? QString::asprintf("%.1f", e.bpm)
                               : QString();
        case ColKey:    return e.key;
        case ColDeck:
            return e.deck == 0 ? QStringLiteral("A") : QStringLiteral("B");
        }
        return {};
    }

    QVariant headerData(int section, Qt::Orientation o,
                        int role) const override
    {
        if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
        switch (section) {
        case ColTime:   return QObject::tr("Loaded");
        case ColTitle:  return QObject::tr("Title");
        case ColArtist: return QObject::tr("Artist");
        case ColBpm:    return QObject::tr("BPM");
        case ColKey:    return QObject::tr("Key");
        case ColDeck:   return QObject::tr("Deck");
        }
        return {};
    }

private:
    History* history_;
};

// ------------------------------------------------------ TransitionEdgeModel

constexpr int kTransitionFromPlayingRole = Qt::UserRole + 1;
constexpr int kTransitionFormatRole = Qt::UserRole + 2;
constexpr int kTransitionSearchRole = Qt::UserRole + 3;

// Read-only graph edge list over every saved transition. Each row is one
// directed From -> To edge, which makes possible set routes easy to scan and
// sort without first loading a pair onto the decks.
class TransitionEdgeModel : public QAbstractTableModel {
public:
    enum Col { ColFrom, ColArrow, ColTo, ColName, ColBpm, ColLength,
               ColCues, ColStatus, ColCount };

    TransitionEdgeModel(TransitionStore* store, AudioEngine* engine, TrackLibrary* library,
                        QObject* parent)
        : QAbstractTableModel(parent), store_(store), engine_(engine), library_(library)
    {
        matchTimer_.setInterval(16);
        connect(&matchTimer_, &QTimer::timeout, this, [this] {
            // A cold library may require many structural comparisons. Yield
            // between short batches instead of blocking a keystroke/paint.
            QElapsedTimer budget;
            budget.start();
            while (matches_.hasPending() && budget.nsecsElapsed() < 4000000) {
                matches_.processOne([this](int edge, bool outgoing, int track) {
                    const auto profile = library_->profileAt(track);
                    return profile && store_->matchesEndpoint(
                        store_->all()[edge], outgoing, *profile);
                });
            }
            if (!matches_.hasPending()) matchTimer_.stop();
            scheduleStatusRefresh();
        });
        statusTimer_.setSingleShot(true);
        statusTimer_.setInterval(100);
        connect(&statusTimer_, &QTimer::timeout, this,
                [this] { refreshStatuses(); });
        if (store_) {
            connect(store_, &TransitionStore::aboutToChange, this,
                    [this] {
                        matchTimer_.stop();
                        statusTimer_.stop();
                        beginResetModel();
                    });
            connect(store_, &TransitionStore::changed, this, [this] {
                resetMatches();
                endResetModel();
            });
        }
        connect(library_, &QAbstractItemModel::dataChanged, this,
                [this](const QModelIndex& first, const QModelIndex& last) {
                    for (int row = first.row(); row <= last.row(); ++row) {
                        if (first.column() < 5) matches_.invalidateTrack(row);
                        else matches_.progressChanged(row);
                    }
                    scheduleMatching();
                });
        connect(library_, &QAbstractItemModel::modelReset, this,
                [this] { resetMatches(); });
        connect(library_, &QAbstractItemModel::rowsInserted, this,
                [this](const QModelIndex&, int, int last) {
                    if (last + 1 == library_->trackCount()) {
                        matches_.appendTracks(library_->trackCount());
                        scheduleMatching();
                    } else {
                        resetMatches();
                    }
                });
        connect(library_, &QAbstractItemModel::rowsRemoved, this,
                [this] { resetMatches(); });
        connect(library_, &TrackLibrary::transitionGraphChanged, this,
                [this] {
                    // Graph rebuilding also happens on each trackReady. Only
                    // changed confirmed bindings require rematching all assets.
                    for (int edge = 0; edge < rowCount(); ++edge) {
                        for (int side = 0; side < 2; ++side) {
                            const auto binding = store_->endpointSongBinding(
                                store_->all()[edge], side == 0);
                            if (bindings_[edge][side] == binding) continue;
                            bindings_[edge][side] = binding;
                            ++bindingRevision_;
                            matches_.invalidateEndpoint(edge, side);
                        }
                    }
                    scheduleMatching();
                });
        resetMatches();
    }

    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() || !store_ ? 0 : (int)store_->all().size();
    }

    int columnCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : ColCount;
    }

    quint64 bindingRevision() const { return bindingRevision_; }

    QVariant data(const QModelIndex& idx, int role) const override
    {
        if (!store_ || !idx.isValid() ||
            idx.row() >= (int)store_->all().size())
            return {};
        const GvtFile& file = store_->all()[(size_t)idx.row()];
        if (role == kTransitionSearchRole) {
            return QStringList{file.from.title, file.from.artist, file.to.title,
                file.to.artist, file.name, QString::number(file.masterBpm, 'f', 1)}
                .join(QLatin1Char('\n'));
        }
        if (idx.column() == ColStatus && (role == Qt::DisplayRole || role == Qt::ToolTipRole || role == Qt::UserRole)) {
            return statuses_[idx.row()];
        }
        if (role == kTransitionFromPlayingRole) {
            if (!engine_) return false;
            for (int deck = 0; deck < kNumDecks; ++deck) {
                if (!engine_->deck(deck).playing.load()) continue;
                const TrackDataPtr track = engine_->deck(deck).track();
                if (track && store_->matchesEndpoint(file, true, *track)) {
                    return true;
                }
            }
            return false;
        }
        if (role == kTransitionFormatRole)
            return static_cast<int>(file.sourceFormat);
        double endBeat = file.endBeat.value_or(0.0);
        if (!file.endBeat.has_value())
            for (const GvtEvent& event : file.events)
                if (transitionEventIsExecutable(event))
                    endBeat = std::max(endBeat, event.beat);
        if (role == Qt::TextAlignmentRole) {
            if (idx.column() == ColArrow || idx.column() == ColBpm ||
                idx.column() == ColLength || idx.column() == ColCues)
                return (int)(Qt::AlignCenter | Qt::AlignVCenter);
            return {};
        }
        if (role == Qt::ToolTipRole) {
            const QString from = file.from.artist.isEmpty()
                                     ? file.from.title
                                     : QStringLiteral("%1 — %2")
                                           .arg(file.from.artist, file.from.title);
            const QString to = file.to.artist.isEmpty()
                                   ? file.to.title
                                   : QStringLiteral("%1 — %2")
                                         .arg(file.to.artist, file.to.title);
            return QObject::tr("%1\n%2 → %3")
                .arg(file.name, from, to);
        }
        // Keep table sorting natural: BPM, length and cue counts sort as
        // numbers, while the descriptive columns remain case-insensitive
        // strings through the proxy's sort role.
        if (role == Qt::UserRole) {
            switch (idx.column()) {
            case ColFrom:   return file.from.title;
            case ColArrow:  return QStringLiteral("→");
            case ColTo:     return file.to.title;
            case ColName:   return file.name;
            case ColBpm:    return file.masterBpm;
            case ColLength: return endBeat;
            case ColCues:   return (int)file.cues.size();
            }
        }
        if (role != Qt::DisplayRole) return {};
        switch (idx.column()) {
        case ColFrom:
            return file.from.title.isEmpty() ? QObject::tr("Unknown track")
                                             : file.from.title;
        case ColArrow: return QStringLiteral("→");
        case ColTo:
            return file.to.title.isEmpty() ? QObject::tr("Unknown track")
                                           : file.to.title;
        case ColName:
            return file.name.isEmpty() ? QObject::tr("Untitled transition")
                                       : file.name;
        case ColBpm:
            return file.masterBpm > 0.0
                       ? QString::number(file.masterBpm, 'f', 1)
                       : QString();
        case ColLength:
            return QObject::tr("%1 beats").arg(endBeat, 0, 'f', 1);
        case ColCues: return (int)file.cues.size();
        }
        return {};
    }

    QVariant headerData(int section, Qt::Orientation orientation,
                        int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        switch (section) {
        case ColFrom:   return QObject::tr("From track");
        case ColArrow:  return QStringLiteral("→");
        case ColTo:     return QObject::tr("To track");
        case ColName:   return QObject::tr("Transition");
        case ColBpm:    return QObject::tr("BPM");
        case ColLength: return QObject::tr("Length");
        case ColCues:   return QObject::tr("Cues");
        case ColStatus:return QObject::tr("Status");
        }
        return {};
    }

private:
    void scheduleStatusRefresh()
    {
        if (!statusTimer_.isActive()) statusTimer_.start();
    }

    void scheduleMatching()
    {
        if (matches_.hasPending() && !matchTimer_.isActive()) matchTimer_.start();
        scheduleStatusRefresh();
    }

    void resetMatches()
    {
        ++bindingRevision_;
        matches_.reset(rowCount(), library_->trackCount());
        statuses_.assign(rowCount(), tr("Checking songs…"));
        bindings_.resize(rowCount());
        for (int edge = 0; edge < rowCount(); ++edge)
            for (int side = 0; side < 2; ++side)
                bindings_[edge][side] = store_->endpointSongBinding(
                    store_->all()[edge], side == 0);
        scheduleMatching();
    }

    QString statusText(int edge) const
    {
        QStringList sides;
        int ready = 0;
        for (int side = 0; side < 2; ++side) {
            QString status = tr("Missing / unmatched");
            int best = 0;
            const auto& candidates = matches_.row(edge).endpoints[side];
            bool pending = false;
            for (int row = 0; row < static_cast<int>(candidates.size()); ++row) {
                if (candidates[row] == detail::TransitionStatusCache::Match::Pending)
                    pending = true;
                if (candidates[row] != detail::TransitionStatusCache::Match::Yes) continue;
                if (library_->trackAt(row)) {
                    status = tr("Ready");
                    ++ready;
                    best = 4;
                    break;
                }
                const auto cell = library_->index(row, 5);
                const auto error = cell.data(TrackLibrary::AnalysisErrorRole).toString();
                const int rank = !error.isEmpty() ? 1
                    : cell.data(TrackLibrary::AnalysisActiveRole).toBool() ? 3 : 2;
                if (rank <= best) continue;
                best = rank;
                status = error.isEmpty() ? cell.data().toString() : tr("Error: %1").arg(error);
            }
            if (!best && pending) status = tr("Checking songs…");
            sides << (side == 0 ? tr("OUT: %1") : tr("IN: %1")).arg(status);
        }
        return ready == 2 ? tr("Ready (2/2 songs)") : sides.join(QStringLiteral(" · "));
    }

    void refreshStatuses()
    {
        for (int edge = 0; edge < rowCount(); ++edge) {
            if (!matches_.takeDirty(edge)) continue;
            const auto text = statusText(edge);
            if (text == statuses_[edge]) continue;
            statuses_[edge] = text;
            // Explicit roles keep progress updates out of the search filter.
            emit dataChanged(index(edge, ColStatus), index(edge, ColStatus),
                             {Qt::DisplayRole, Qt::ToolTipRole, Qt::UserRole});
        }
    }

    TransitionStore* store_;
    AudioEngine* engine_;
    TrackLibrary* library_;
    detail::TransitionStatusCache matches_;
    std::vector<QString> statuses_;
    std::vector<std::array<QString, 2>> bindings_;
    quint64 bindingRevision_ = 0;
    QTimer matchTimer_, statusTimer_;
};

// The user's chosen column/order remains the secondary sort. The live
// currently-playing FROM group is always pinned first, including when the
// secondary column is descending.
class TransitionSortProxy : public QSortFilterProxyModel {
public:
    TransitionSortProxy(AudioEngine* engine, QObject* parent)
        : QSortFilterProxyModel(parent), engine_(engine)
    {
    }

    void refreshPlayingPriority()
    {
        const auto revision = sourceModel()
            ? static_cast<const TransitionEdgeModel*>(sourceModel())->bindingRevision() : 0;
        std::array<QString, kNumDecks> current;
        if (engine_) {
            for (int deck = 0; deck < kNumDecks; ++deck) {
                if (!engine_->deck(deck).playing.load()) continue;
                const TrackDataPtr track = engine_->deck(deck).track();
                if (!track) continue;
                current[static_cast<std::size_t>(deck)] =
                    track->filePath + '\n' + track->fingerprint + '\n' + track->songId;
            }
        }
        if (revision == bindingRevision_ && current == playingTrackKeys_)
            return;
        bindingRevision_ = revision;
        playingTrackKeys_ = std::move(current);
        invalidate();
        sort(sortColumn(), sortOrder());
    }

    void setFormatVisibility(bool showLegacy, bool showPortable)
    {
        if (showLegacy_ == showLegacy && showPortable_ == showPortable)
            return;
        beginFilterChange();
        showLegacy_ = showLegacy;
        showPortable_ = showPortable;
        endFilterChange(QSortFilterProxyModel::Direction::Rows);
    }

protected:
    bool filterAcceptsRow(int sourceRow,
                          const QModelIndex& sourceParent) const override
    {
        const QModelIndex index = sourceModel()->index(
            sourceRow, TransitionEdgeModel::ColFrom, sourceParent);
        const auto format = static_cast<TransitionSourceFormat>(
            index.data(kTransitionFormatRole).toInt());
        if (format == TransitionSourceFormat::LegacyGvt && !showLegacy_)
            return false;
        if (format == TransitionSourceFormat::PortableYaml && !showPortable_)
            return false;
        return QSortFilterProxyModel::filterAcceptsRow(sourceRow,
                                                       sourceParent);
    }

    bool lessThan(const QModelIndex& left,
                  const QModelIndex& right) const override
    {
        const bool leftPlaying =
            left.data(kTransitionFromPlayingRole).toBool();
        const bool rightPlaying =
            right.data(kTransitionFromPlayingRole).toBool();
        if (leftPlaying != rightPlaying) {
            // QSortFilterProxyModel reverses this comparator for descending
            // sorts, so reverse our group key too to keep playing rows first.
            return sortOrder() == Qt::AscendingOrder
                ? leftPlaying : !leftPlaying;
        }
        return QSortFilterProxyModel::lessThan(left, right);
    }

private:
    AudioEngine* engine_ = nullptr;
    std::array<QString, kNumDecks> playingTrackKeys_ {};
    quint64 bindingRevision_ = 0;
    bool showLegacy_ = true;
    bool showPortable_ = true;
};

// ------------------------------------------------------------ LibraryWidget

static const char* kTabStyleActive =
    "QPushButton { background:#35c8e8; color:black; font-weight:bold; "
    "border-radius:0px; padding: 2px 12px; }";
static const char* kTabStyleIdle =
    "QPushButton { background:#2a2e37; color:#8a909c; "
    "border-radius:0px; padding: 2px 12px; }";

LibraryWidget::LibraryWidget(TrackLibrary* library, AudioEngine* engine,
                             TransitionStore* transitions, History* history,
                             QWidget* parent)
    : QWidget(parent), library_(library), engine_(engine),
      transitions_(transitions), history_(history)
{
    setObjectName(QStringLiteral("libraryWidget"));
    setProperty("panel", true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(4);

    // Top chrome row: header, search, right-aligned segmented tabs
    // segmented tabs, load buttons.
    auto* topRow = new QHBoxLayout;
    auto* header = new QLabel(tr("LIBRARY"));
    header->setStyleSheet(QStringLiteral("color:%1; font-weight:bold; "
                                         "letter-spacing:2px;")
                              .arg(themeText().name()));
    topRow->addWidget(header);

    search_ = new QLineEdit;
    search_->setObjectName(QStringLiteral("librarySearchField"));
    search_->setProperty("deckHotkeySearch", true);
    search_->setPlaceholderText(tr("Search title / artist…"));
    search_->setToolTip(tr("Press Escape or click outside this search to use deck hotkeys. Your search stays in place."));
    search_->setClearButtonEnabled(true);
    topRow->addWidget(search_, 1);

    transitionGraphBtn_ = new FitPushButton(tr("Graph…"));
    transitionGraphBtn_->setObjectName(
        QStringLiteral("transitionGraphButton"));
    transitionGraphBtn_->setToolTip(
        tr("Open a song-and-transition graph for planning a full set"));
    newTransitionBtn_ = new FitPushButton(tr("New…"));
    setRenderBtn_ = new FitPushButton(tr("Live queue / Record set…"));
    setRenderBtn_->setObjectName(QStringLiteral("setRenderButton"));
    setRenderBtn_->setToolTip(tr("Choose transitions and export a full WAV offline"));
    setPlannerBtn_ = new FitPushButton(tr("Set planner…"));
    setPlannerBtn_->setObjectName(QStringLiteral("setPlannerButton"));
    setPlannerBtn_->setToolTip(tr("Build a saved branching graph and play its default route live"));
    newTransitionBtn_->setObjectName(QStringLiteral("newTransitionButton"));
    renameTransitionBtn_ = new FitPushButton(tr("Rename…"));
    deleteTransitionBtn_ = new FitPushButton(tr("Delete…"));
    for (QPushButton* button : {transitionGraphBtn_, setRenderBtn_, setPlannerBtn_, newTransitionBtn_,
                                renameTransitionBtn_, deleteTransitionBtn_}) {
        button->setFixedHeight(20);
        button->hide();
        topRow->addWidget(button);
    }

    // Serato-style segmented tab control (right side of the chrome row,
    // directly above the table).
    auto* tabs = new QHBoxLayout;
    tabs->setSpacing(0);
    libraryTabBtn_ = new FitPushButton(tr("Library"));
    historyTabBtn_ = new FitPushButton(tr("History"));
    transitionTabBtn_ = new FitPushButton(tr("Transitions"));
    transitionTabBtn_->setObjectName(QStringLiteral("transitionLibraryTab"));
    for (QPushButton* b : {libraryTabBtn_, historyTabBtn_, transitionTabBtn_}) {
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedHeight(20);
        tabs->addWidget(b);
    }
    libraryTabBtn_->setChecked(true);
    topRow->addLayout(tabs);
    topRow->addSpacing(6);

    loadABtn_ = new FitPushButton(tr("Load ▶ A"));
    loadBBtn_ = new FitPushButton(tr("Load ▶ B"));
    loadABtn_->setObjectName(QStringLiteral("libraryLoadA"));
    loadBBtn_->setObjectName(QStringLiteral("libraryLoadB"));
    const auto loadStyle = [](const QColor& accent) {
        return QStringLiteral(
            "QPushButton { color:%1; font-weight:bold; }"
            "QPushButton:disabled { color:#555b66; background:#252830; "
            "border-color:#30343c; }")
            .arg(accent.name());
    };
    loadABtn_->setStyleSheet(loadStyle(deckAccent(0)));
    loadBBtn_->setStyleSheet(loadStyle(deckAccent(1)));
    topRow->addWidget(loadABtn_);
    topRow->addWidget(loadBBtn_);
    root->addLayout(topRow);

    auto* memoryRow=new QHBoxLayout;
    auto* pauseLoading=new FitPushButton;
    pauseLoading->setObjectName("libraryPauseAutoLoading");
    pauseLoading->setCheckable(true);
    pauseLoading->setToolTip(tr("Auto loading starts paused every time Gravitino opens. Resume loads songs in the background for this session. Load A / B still works while paused."));
    const auto updatePauseLoading=[pauseLoading](bool paused) {
        pauseLoading->setChecked(paused);
        pauseLoading->setText(paused ? tr("Resume auto loading") : tr("Pause auto loading"));
    };
    updatePauseLoading(library_->autoLoadingPaused());
    connect(pauseLoading,&QPushButton::clicked,library_,&TrackLibrary::setAutoLoadingPaused);
    connect(library_,&TrackLibrary::autoLoadingPausedChanged,this,updatePauseLoading);
    memoryRow->addWidget(pauseLoading);
    auto* clearLong=new FitPushButton(tr("Clear long audio from RAM"));
    clearLong->setObjectName("libraryClearLongAudio");
    clearLong->setToolTip(tr("Release unused recordings longer than 10 minutes. Audio in use stays loaded. Files, beat grids, cues and loops stay saved."));
    memoryRow->addWidget(clearLong);
    auto* memoryStatus=new QLabel(tr("Audio over 10 min loads on demand."));
    memoryStatus->setObjectName("libraryMemoryStatus"); memoryStatus->setWordWrap(true);
    memoryStatus->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    memoryRow->addWidget(memoryStatus,1); root->addLayout(memoryRow);
    connect(clearLong,&QPushButton::clicked,this,[this,memoryStatus] {
        const auto result=library_->clearLongAudioFromRam();
        const auto amount=result.bytesFreed>=quint64(1024)*1024*1024
            ? tr("%1 GB").arg(double(result.bytesFreed)/(1024*1024*1024),0,'f',2)
            : tr("%1 MB").arg(double(result.bytesFreed)/(1024*1024),0,'f',1);
        const auto message=tr("Freed %1 · %2 long recordings cleared · %3 in use kept")
            .arg(amount).arg(result.cleared).arg(result.inUse);
        memoryStatus->setText(message); emit statusMessage(message,7000);
        updateLoadButtons();
    });

    proxy_ = new CrateFilterProxy(library_, engine_, this);
    proxy_->setSourceModel(library_);
    proxy_->setSortCaseSensitivity(Qt::CaseInsensitive);
    proxy_->setSortRole(Qt::UserRole);
    proxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);

    // Left crate sidebar (collapsible via the splitter handle).
    crateTree_ = new QTreeWidget;
    crateTree_->setObjectName(QStringLiteral("libraryCrateTree"));
    crateTree_->setHeaderHidden(true);
    crateTree_->setRootIsDecorated(true);
    crateTree_->setIndentation(12);
    crateTree_->setContextMenuPolicy(Qt::CustomContextMenu);
    crateTree_->setSelectionMode(QAbstractItemView::SingleSelection);
    crateTree_->setMinimumWidth(90);
    crateTree_->setStyleSheet(
        QStringLiteral("QTreeWidget { border: 1px solid #383d48; }"
                       "QTreeWidget::item { height: 20px; }"));
    crateSidebar_ = new QWidget;
    auto* foldersLayout = new QVBoxLayout(crateSidebar_);
    foldersLayout->setContentsMargins(0, 0, 0, 0);
    foldersLayout->setSpacing(2);
    foldersLayout->addWidget(crateTree_, 1);
    newFolderBtn_ = new FitPushButton(tr("+ New folder…"));
    newFolderBtn_->setObjectName("libraryNewFolderButton");
    newFolderBtn_->setToolTip(tr("Create a folder inside the selected folder. Select All Tracks to create one at the library root. Right-click folders to rename or move them."));
    foldersLayout->addWidget(newFolderBtn_);

    // Library table.
    table_ = new QTableView;
    table_->setObjectName(QStringLiteral("trackLibraryTable"));
    table_->setModel(proxy_);
    table_->setSortingEnabled(true);
    table_->sortByColumn(0, Qt::AscendingOrder);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setContextMenuPolicy(Qt::CustomContextMenu);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->setVisible(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table_->setColumnWidth(5, 160);
    table_->setAlternatingRowColors(true);
    table_->setItemDelegate(
        new TierSeparatorDelegate(kRecommendationTierRole, table_));

    stack_ = new QStackedWidget;
    auto* libraryPage = new QWidget;
    auto* libraryPageLayout = new QVBoxLayout(libraryPage);
    libraryPageLayout->setContentsMargins(0, 0, 0, 0);
    libraryPageLayout->setSpacing(2);
    libraryPageLayout->addWidget(table_, 1);
    auto* recommendationRow = new QHBoxLayout;
    recommendationRow->setContentsMargins(2, 0, 2, 0);
    recommendedFilter_ = new QCheckBox(tr("Recommended"));
    recommendedFilter_->setObjectName(
        QStringLiteral("recommendedLibraryFilter"));
    recommendedFilter_->setToolTip(
        tr("Group songs by BPM and Camelot-key similarity to playing decks"));
    recommendedFilter_->setChecked(true);
    recommendationRow->addWidget(recommendedFilter_);
    recommendationRow->addStretch(1);
    moveTracksBtn_ = new FitPushButton(tr("Move songs…"));
    moveTracksBtn_->setObjectName("libraryMoveSongsButton");
    moveTracksBtn_->setEnabled(false);
    moveTracksBtn_->setToolTip(tr("Select songs with Shift or Command, then move them to a folder. Saved grids, cues, loops and transition links follow the songs."));
    recommendationRow->addWidget(moveTracksBtn_);
    libraryPageLayout->addLayout(recommendationRow);
    stack_->addWidget(libraryPage);

    // History table (only when a History store was provided).
    if (history_) {
        historyModel_ = new HistoryModel(history_, this);
        historyTable_ = new QTableView;
        historyTable_->setModel(historyModel_);
        historyTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
        historyTable_->setSelectionMode(QAbstractItemView::SingleSelection);
        historyTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        historyTable_->verticalHeader()->setVisible(false);
        historyTable_->horizontalHeader()->setStretchLastSection(true);
        historyTable_->horizontalHeader()->setSectionResizeMode(
            HistoryModel::ColTitle, QHeaderView::Stretch);
        historyTable_->setAlternatingRowColors(true);
        historyPageIndex_ = stack_->addWidget(historyTable_);
    } else {
        historyTabBtn_->hide();
    }

    transitionModel_ = new TransitionEdgeModel(transitions_, engine_, library_, this);
    transitionProxy_ = new TransitionSortProxy(engine_, this);
    transitionProxy_->setSourceModel(transitionModel_);
    transitionProxy_->setFilterCaseSensitivity(Qt::CaseInsensitive);
    transitionProxy_->setFilterKeyColumn(TransitionEdgeModel::ColName);
    transitionProxy_->setFilterRole(kTransitionSearchRole);
    transitionProxy_->setSortCaseSensitivity(Qt::CaseInsensitive);
    transitionProxy_->setSortRole(Qt::UserRole);
    auto* transitionPage = new QWidget;
    auto* transitionPageLayout = new QVBoxLayout(transitionPage);
    transitionPageLayout->setContentsMargins(0, 0, 0, 0);
    transitionPageLayout->setSpacing(2);
    auto* formatRow = new QHBoxLayout;
    formatRow->setContentsMargins(2, 0, 2, 0);
    formatRow->setSpacing(10);
    auto* formatLabel = new QLabel(tr("SHOW"));
    formatLabel->setStyleSheet(
        QStringLiteral("color:#8a909c; font-weight:bold; letter-spacing:1px;"));
    formatRow->addWidget(formatLabel);
    legacyTransitionFilter_ = new QCheckBox(tr(".gvt"));
    legacyTransitionFilter_->setObjectName(
        QStringLiteral("legacyTransitionFilter"));
    legacyTransitionFilter_->setToolTip(
        tr("Show legacy .gvt transition files"));
    legacyTransitionFilter_->setChecked(false);
    portableTransitionFilter_ = new QCheckBox(tr(".transition"));
    portableTransitionFilter_->setObjectName(
        QStringLiteral("portableTransitionFilter"));
    portableTransitionFilter_->setToolTip(
        tr("Show portable .transition YAML files"));
    portableTransitionFilter_->setChecked(true);
    formatRow->addWidget(legacyTransitionFilter_);
    formatRow->addWidget(portableTransitionFilter_);
    formatRow->addStretch(1);
    transitionTable_ = new QTableView;
    transitionTable_->setObjectName(QStringLiteral("transitionLibraryTable"));
    transitionTable_->setModel(transitionProxy_);
    transitionTable_->setSortingEnabled(true);
    transitionTable_->sortByColumn(TransitionEdgeModel::ColFrom,
                                   Qt::AscendingOrder);
    transitionTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    transitionTable_->setSelectionMode(QAbstractItemView::SingleSelection);
    transitionTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    transitionTable_->setContextMenuPolicy(Qt::CustomContextMenu);
    transitionTable_->verticalHeader()->setVisible(false);
    transitionTable_->horizontalHeader()->setStretchLastSection(false);
    transitionTable_->horizontalHeader()->moveSection(TransitionEdgeModel::ColName, 0);
    transitionTable_->setTextElideMode(Qt::ElideMiddle);
    transitionTable_->setColumnWidth(TransitionEdgeModel::ColStatus, 240);
    transitionTable_->horizontalHeader()->setSectionResizeMode(
        TransitionEdgeModel::ColFrom, QHeaderView::Stretch);
    transitionTable_->horizontalHeader()->setSectionResizeMode(
        TransitionEdgeModel::ColArrow, QHeaderView::ResizeToContents);
    transitionTable_->horizontalHeader()->setSectionResizeMode(
        TransitionEdgeModel::ColTo, QHeaderView::Stretch);
    transitionTable_->horizontalHeader()->setSectionResizeMode(
        TransitionEdgeModel::ColName, QHeaderView::Stretch);
    for (int col : {TransitionEdgeModel::ColBpm,
                    TransitionEdgeModel::ColLength,
                    TransitionEdgeModel::ColCues})
        transitionTable_->horizontalHeader()->setSectionResizeMode(
            col, QHeaderView::ResizeToContents);
    transitionTable_->setAlternatingRowColors(true);
    transitionTable_->setItemDelegate(
        new TierSeparatorDelegate(kTransitionFromPlayingRole,
                                  transitionTable_));
    transitionPageLayout->addWidget(transitionTable_, 1);
    transitionPageLayout->addLayout(formatRow);
    transitionPageIndex_ = stack_->addWidget(transitionPage);

    splitter_ = new QSplitter(Qt::Horizontal);
    splitter_->addWidget(crateSidebar_);
    splitter_->addWidget(stack_);
    splitter_->setCollapsible(0, true);
    splitter_->setCollapsible(1, false);
    splitter_->setStretchFactor(0, 0);
    splitter_->setStretchFactor(1, 1);
    splitter_->setSizes({170, 800});
    root->addWidget(splitter_, 1);

    rebuildCrates();

    // -- wiring --
    connect(search_, &QLineEdit::textChanged, this, [this](const QString& t) {
        proxy_->setFilterFixedString(t);
        transitionProxy_->setFilterFixedString(t);
    });
    connect(recommendedFilter_, &QCheckBox::toggled, this,
            [this](bool checked) {
                proxy_->setRecommendationsEnabled(checked);
            });
    const auto updateTransitionFormatFilter = [this] {
        transitionProxy_->setFormatVisibility(
            legacyTransitionFilter_->isChecked(),
            portableTransitionFilter_->isChecked());
        updateTransitionButtons();
    };
    connect(legacyTransitionFilter_, &QCheckBox::toggled, this,
            updateTransitionFormatFilter);
    connect(portableTransitionFilter_, &QCheckBox::toggled, this,
            updateTransitionFormatFilter);
    updateTransitionFormatFilter();
    connect(loadABtn_, &QPushButton::clicked, this,
            [this] { loadSelectedTo(0); });
    connect(loadBBtn_, &QPushButton::clicked, this,
            [this] { loadSelectedTo(1); });
    connect(table_, &QTableView::doubleClicked, this,
            &LibraryWidget::onDoubleClicked);
    connect(transitionTable_, &QTableView::clicked, this,
            &LibraryWidget::onTransitionClicked);
    connect(transitionTable_->selectionModel(),
            &QItemSelectionModel::currentChanged, this,
            [this] { updateTransitionButtons(); });
    connect(transitionTable_, &QWidget::customContextMenuRequested, this,
            &LibraryWidget::showTransitionContextMenu);
    connect(renameTransitionBtn_, &QPushButton::clicked, this,
            &LibraryWidget::renameSelectedTransition);
    connect(newTransitionBtn_, &QPushButton::clicked, this,
            &LibraryWidget::newTransitionRequested);
    connect(setRenderBtn_, &QPushButton::clicked, this, &LibraryWidget::setRenderRequested);
    connect(setPlannerBtn_, &QPushButton::clicked, this, &LibraryWidget::setPlannerRequested);
    connect(transitionGraphBtn_, &QPushButton::clicked, this,
            &LibraryWidget::showTransitionGraph);
    connect(deleteTransitionBtn_, &QPushButton::clicked, this,
            &LibraryWidget::deleteSelectedTransition);
    connect(libraryTabBtn_, &QPushButton::toggled, this,
            [this](bool checked) { if (checked) showTab(0); });
    connect(historyTabBtn_, &QPushButton::toggled, this,
            [this](bool checked) { if (checked) showTab(1); });
    connect(transitionTabBtn_, &QPushButton::toggled, this,
            [this](bool checked) { if (checked) showTab(2); });
    connect(table_->selectionModel(), &QItemSelectionModel::currentChanged,
            this, [this] { updateLoadButtons(); });
    showTab(0); // initial tab styles
    connect(crateTree_, &QTreeWidget::itemSelectionChanged, this,
            &LibraryWidget::onCrateSelected);
    connect(newFolderBtn_, &QPushButton::clicked, this, &LibraryWidget::createLibraryFolder);
    connect(moveTracksBtn_, &QPushButton::clicked, this, &LibraryWidget::moveSelectedTracks);
    connect(crateTree_, &QWidget::customContextMenuRequested, this, &LibraryWidget::showFolderContextMenu);
    connect(table_, &QWidget::customContextMenuRequested, this, &LibraryWidget::showTrackContextMenu);
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        const auto count = table_->selectionModel()->selectedRows().size();
        moveTracksBtn_->setEnabled(count > 0);
        moveTracksBtn_->setText(count ? tr("Move %1 song(s)…").arg(count) : tr("Move songs…"));
    });
    connect(library_, &TrackLibrary::foldersChanged, this, &LibraryWidget::rebuildCrates);
    connect(library_, &TrackLibrary::pathsRelocated, this, [this](const QMap<QString, QString>& paths) {
        for (auto& pending : pendingLoads_)
            if (paths.contains(pending.path)) pending.path = paths.value(pending.path);
        const auto selected = proxy_->cratePath();
        for (auto it = paths.begin(); it != paths.end(); ++it) {
            if (selected == it.key() || selected.startsWith(it.key() + '/')) {
                proxy_->setCratePath(it.value() + selected.mid(it.key().size()));
                break;
            }
        }
    });
    // Crate list follows the model's rows (rescan or incremental changes).
    connect(library_, &QAbstractItemModel::modelReset, this,
            &LibraryWidget::rebuildCrates);
    connect(library_, &QAbstractItemModel::modelAboutToBeReset, this, [this] {
        for (auto& pending : pendingLoads_) pending = {};
        pendingTransition_.reset();
    });
    connect(transitions_, &TransitionStore::changed, this, [this] { pendingTransition_.reset(); });
    connect(library_, &TrackLibrary::trackReady, this, &LibraryWidget::finishPendingLoads);
    connect(library_, &QAbstractItemModel::rowsInserted, this,
            &LibraryWidget::rebuildCrates);
    connect(library_, &QAbstractItemModel::rowsRemoved, this,
            &LibraryWidget::rebuildCrates);
    connect(library_, &TrackLibrary::transitionGraphChanged, this, [this] {
        proxy_->refreshTransitionCoverage();
        // A newly confirmed alternate must be suggested even if the currently
        // playing file did not change while the alignment dialog was open.
        transitionProxy_->refreshPlayingPriority();
        rebuildCrates();
    });
    connect(library_, &TrackLibrary::scanProgress, this,
            [this](int analyzed, int total) {
                emit statusMessage(
                    tr("Library checked: %1 / %2").arg(analyzed).arg(total),
                    2000);
            });

    loadStateTimer_ = new QTimer(this);
    loadStateTimer_->setInterval(100);
    connect(loadStateTimer_, &QTimer::timeout, this, [this] {
        finishPendingTransition();
        updateLoadButtons();
        proxy_->refreshRecommendationPriority();
        transitionProxy_->refreshPlayingPriority();
    });
    loadStateTimer_->start();
    updateLoadButtons();
    proxy_->refreshRecommendationPriority();
    transitionProxy_->refreshPlayingPriority();
}

void LibraryWidget::showTab(int index)
{
    const bool lib = index == 0;
    const bool history = index == 1 && historyPageIndex_ >= 0;
    const bool transitions = index == 2 && transitionPageIndex_ >= 0;
    if (history)
        stack_->setCurrentIndex(historyPageIndex_);
    else if (transitions)
        stack_->setCurrentIndex(transitionPageIndex_);
    else
        stack_->setCurrentIndex(0);

    libraryTabBtn_->setChecked(lib);
    historyTabBtn_->setChecked(history);
    transitionTabBtn_->setChecked(transitions);
    libraryTabBtn_->setStyleSheet(
        QLatin1String(lib ? kTabStyleActive : kTabStyleIdle));
    historyTabBtn_->setStyleSheet(
        QLatin1String(history ? kTabStyleActive : kTabStyleIdle));
    transitionTabBtn_->setStyleSheet(
        QLatin1String(transitions ? kTabStyleActive : kTabStyleIdle));
    search_->setEnabled(lib || transitions);
    search_->setPlaceholderText(
        transitions ? tr("Search transition edges…")
                    : tr("Search title / artist…"));
    crateSidebar_->setVisible(lib);
    updateLoadButtons();
    renameTransitionBtn_->setVisible(transitions);
    deleteTransitionBtn_->setVisible(transitions);
    newTransitionBtn_->setVisible(transitions);
    transitionGraphBtn_->setVisible(transitions);
    setRenderBtn_->setVisible(transitions);
    setPlannerBtn_->setVisible(transitions);
    updateTransitionButtons();
}

void LibraryWidget::rebuildCrates()
{
    const QString selected =
        proxy_ ? proxy_->cratePath() : QString();
    const bool selectedUndone = proxy_ && proxy_->undoneOnly();
    const bool selectedUnfiled = proxy_ && proxy_->unfiledOnly();

    const QString rootDir = library_->rootDirectory();
    const int rows = library_->trackCount();
    QMap<QString, int> crateCounts;
    int unfiledCount = 0;
    for (const auto& folder : library_->folderPaths()) crateCounts.insert(folder, 0);
    for (int i = 0; i < rows; ++i) {
        QString folder = QFileInfo(library_->pathAt(i)).absolutePath();
        if (!rootDir.isEmpty() && folder == rootDir) ++unfiledCount;
        while (!rootDir.isEmpty() && folder.startsWith(rootDir + '/')) {
            if (crateCounts.contains(folder)) ++crateCounts[folder];
            folder = QFileInfo(folder).absolutePath();
        }
    }
    QSet<QString> expanded;
    for (QTreeWidgetItemIterator it(crateTree_); *it; ++it)
        if ((*it)->isExpanded()) expanded.insert((*it)->data(0, Qt::UserRole).toString());

    QSignalBlocker block(crateTree_); // reselect below without re-filtering
    crateTree_->clear();
    allTracksItem_ = new QTreeWidgetItem(
        crateTree_,
        {tr("All Tracks  (%1)").arg(rows)});
    allTracksItem_->setData(0, Qt::UserRole, QString());
    allTracksItem_->setToolTip(0, rootDir);
    QTreeWidgetItem* toSelect = allTracksItem_;
    int undoneCount = 0;
    for (int i = 0; i < rows; ++i)
        if (library_->trackAt(i) &&
            library_->transitionsForTrack(i).empty())
            ++undoneCount;
    auto* undoneItem = new QTreeWidgetItem(
        crateTree_, {tr("Undone  (%1)").arg(undoneCount)});
    undoneItem->setData(0, Qt::UserRole, QString());
    undoneItem->setData(0, Qt::UserRole + 1, true);
    undoneItem->setToolTip(
        0, tr("Songs with neither an incoming nor outgoing transition"));
    crateTree_->setProperty("undoneCount", undoneCount);
    if (selectedUndone) toSelect = undoneItem;
    auto* unfiledItem = new QTreeWidgetItem(
        crateTree_, {tr("Unfiled  (%1)").arg(unfiledCount)});
    unfiledItem->setData(0, Qt::UserRole, QString());
    unfiledItem->setData(0, Qt::UserRole + 2, true);
    unfiledItem->setToolTip(0, tr("Songs directly in %1, not inside any subfolder. This view updates automatically; it is not a folder on disk.").arg(rootDir));
    crateTree_->setProperty("unfiledCount", unfiledCount);
    if (selectedUnfiled) toSelect = unfiledItem;
    QMap<QString, QTreeWidgetItem*> folders;
    // Lexicographic path order puts every parent before its descendants.
    for (auto it = crateCounts.begin(); it != crateCounts.end(); ++it) {
        const auto dir = it.key();
        const auto parent = QFileInfo(dir).absolutePath();
        auto* item = new QTreeWidgetItem({QStringLiteral("%1  (%2)").arg(QFileInfo(dir).fileName()).arg(it.value())});
        if (folders.contains(parent)) folders.value(parent)->addChild(item);
        else crateTree_->addTopLevelItem(item);
        folders.insert(dir, item);
        item->setData(0, Qt::UserRole, dir);
        item->setToolTip(0, dir + tr("\nRight-click to create, rename or move a folder"));
        item->setExpanded(expanded.contains(dir));
        if (!selectedUndone && !selectedUnfiled && dir == selected) toSelect = item;
    }
    crateTree_->setCurrentItem(toSelect);
    for (auto* parent = toSelect->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
    newFolderBtn_->setEnabled(!rootDir.isEmpty());
    const bool newUndone =
        toSelect->data(0, Qt::UserRole + 1).toBool();
    const QString newPath = toSelect->data(0, Qt::UserRole).toString();
    if (newUndone)
        proxy_->setUndoneOnly(true);
    else if (toSelect->data(0, Qt::UserRole + 2).toBool())
        proxy_->setUnfiledOnly(true);
    else if (selectedUndone || selectedUnfiled || newPath != selected)
        proxy_->setCratePath(newPath); // previous smart/path crate disappeared
}

void LibraryWidget::onCrateSelected()
{
    const auto items = crateTree_->selectedItems();
    if (!items.isEmpty() &&
        items.first()->data(0, Qt::UserRole + 1).toBool()) {
        proxy_->setUndoneOnly(true);
    } else if (!items.isEmpty() &&
               items.first()->data(0, Qt::UserRole + 2).toBool()) {
        proxy_->setUnfiledOnly(true);
    } else {
        proxy_->setCratePath(
            items.isEmpty() ? QString()
                            : items.first()->data(0, Qt::UserRole).toString());
    }
}

void LibraryWidget::setFileOperationGuard(std::function<QString()> guard)
{
    fileOperationGuard_ = std::move(guard);
}

QString LibraryWidget::selectedFolder() const
{
    const auto* item = crateTree_->currentItem();
    const auto path = item ? item->data(0, Qt::UserRole).toString() : QString();
    return path.isEmpty() ? library_->rootDirectory() : path;
}

void LibraryWidget::selectFolder(const QString& path)
{
    for (QTreeWidgetItemIterator it(crateTree_); *it; ++it) {
        if ((*it)->data(0, Qt::UserRole).toString() != path) continue;
        crateTree_->setCurrentItem(*it);
        for (auto* parent = (*it)->parent(); parent; parent = parent->parent()) parent->setExpanded(true);
        crateTree_->scrollToItem(*it);
        return;
    }
}

void LibraryWidget::reportFileOperation(bool success, const QString& error, const QString& message)
{
    if (success) emit statusMessage(message, 6000);
    else QMessageBox::warning(this, tr("Library folders"), error);
}

bool LibraryWidget::allowFileMove()
{
    QString reason;
    if (engine_->exclusivePreviewActive() || engine_->liveProgramActive())
        reason = tr("Stop the preview or leave Live Queue mode before moving files.");
    else if (engine_->deck(0).playing.load() || engine_->deck(1).playing.load() ||
             engine_->deck(0).previewActive() || engine_->deck(1).previewActive())
        reason = tr("Pause both decks before moving files. Folder creation is still available while playing.");
    else if (!transitionEditingEnabled_)
        reason = tr("Finish or abort the current transition before moving files.");
    else if (fileOperationGuard_) reason = fileOperationGuard_();
    if (reason.isEmpty()) return true;
    QMessageBox::information(this, tr("Files are in use"), reason);
    return false;
}

void LibraryWidget::createLibraryFolder()
{
    const auto parent = selectedFolder();
    bool ok = false;
    const auto name = QInputDialog::getText(this, tr("New folder"),
        tr("Create inside %1:\nFolder name:").arg(parent), QLineEdit::Normal, {}, &ok);
    if (!ok) return;
    QString error;
    const bool success = library_->createFolder(parent, name, &error);
    reportFileOperation(success, error, tr("Folder created"));
    if (success) selectFolder(parent + '/' + name);
}

QString LibraryWidget::chooseDestination(const QString& title, const QString& excluded)
{
    library_->refreshFolders();
    const auto root = library_->rootDirectory();
    QStringList paths{root}, labels{tr("Library root (%1)").arg(root)};
    for (const auto& folder : library_->folderPaths()) {
        if (folder == excluded || (!excluded.isEmpty() && folder.startsWith(excluded + '/'))) continue;
        paths << folder;
        labels << QDir(root).relativeFilePath(folder);
    }
    bool ok = false;
    const auto chosen = QInputDialog::getItem(this, title,
        tr("Move the actual files to:\nSaved grids, cues, loops and transition links are preserved.\nExternal playlists and saved set plans are not rewritten."),
        labels, 0, false, &ok);
    return ok && labels.contains(chosen) ? paths[labels.indexOf(chosen)] : QString();
}

void LibraryWidget::moveSelectedTracks()
{
    QStringList paths;
    for (const auto& index : table_->selectionModel()->selectedRows())
        paths << library_->pathAt(sourceRowFor(index));
    if (paths.isEmpty() || !allowFileMove()) return;
    // Snapshot paths rather than indexes: model/filter changes while a dialog
    // is open must not move a different selection.
    const auto destination = chooseDestination(tr("Move %1 song(s)").arg(paths.size()));
    if (destination.isEmpty() || !allowFileMove()) return;
    QString error;
    const bool success = library_->moveTracks(paths, destination, &error);
    reportFileOperation(success, error, tr("Songs moved — saved setup and transition links preserved"));
    if (success) selectFolder(destination == library_->rootDirectory() ? QString() : destination);
}

void LibraryWidget::showTrackContextMenu(const QPoint& pos)
{
    const auto index = table_->indexAt(pos);
    if (!index.isValid()) return;
    if (!table_->selectionModel()->isRowSelected(index.row(), {})) table_->selectRow(index.row());
    const auto path = library_->pathAt(sourceRowFor(index));
    QMenu menu(this);
    auto* move = menu.addAction(tr("Move %1 song(s) to folder…").arg(table_->selectionModel()->selectedRows().size()));
    auto* reveal = menu.addAction(tr("Open containing folder"));
    auto* align = menu.addAction(tr("Align replacement audio…"));
    align->setEnabled(transitionEditingEnabled_);
    auto* chosen = menu.exec(table_->viewport()->mapToGlobal(pos));
    if (chosen == move) moveSelectedTracks();
    else if (chosen == reveal) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    else if (chosen == align) alignReplacementAudio(path);
}

QString LibraryWidget::alignmentGuardReason() const
{
    if (engine_->exclusivePreviewActive() || engine_->liveProgramActive())
        return tr("Stop previews and leave Live Queue mode before aligning audio.");
    for (int deck = 0; deck < kNumDecks; ++deck)
        if (engine_->deck(deck).playing.load() || engine_->deck(deck).previewActive())
            return tr("Pause both decks before aligning audio.");
    if (!transitionEditingEnabled_) return tr("Finish or abort the active transition before aligning audio.");
    return fileOperationGuard_ ? fileOperationGuard_().replace("moving files", "aligning audio") : QString();
}

void LibraryWidget::alignReplacementAudio(const QString& path, std::optional<double> transitionBeat)
{
    const auto reason = alignmentGuardReason();
    if (!reason.isEmpty()) { QMessageBox::information(this, tr("Audio is in use"), reason); return; }
    AudioAlignmentDialog dialog(library_,engine_,transitions_,path,transitionBeat,
        [this]{ return alignmentGuardReason(); },this);
    if (dialog.exec() == QDialog::Accepted)
        emit statusMessage(tr("Replacement aligned — select the new audio asset when loading the transition. Originals and transition files were not changed."),10000);
}

void LibraryWidget::alignTransitionEndpoint(const GvtFile& file, bool outgoing)
{
    if (file.sourceFormat != TransitionSourceFormat::PortableYaml) return;
    QStringList candidates;
    for (int row = 0; row < library_->trackCount(); ++row) {
        const auto track = library_->profileAt(row);
        if (track && transitions_->matchesEndpoint(file,outgoing,*track)) candidates << library_->pathAt(row);
    }
    if (candidates.isEmpty()) {
        QMessageBox::information(this,tr("Original audio needed"),tr("Load/analyze the original song for this transition first, then align its replacement.")); return;
    }
    QString path = candidates.first();
    if (candidates.size() > 1) {
        bool ok = false;
        path = QInputDialog::getItem(this,tr("Choose the reference recording"),
            tr("Which file currently plays this transition correctly?"),candidates,0,false,&ok);
        if (!ok) return;
    }
    alignReplacementAudio(path,outgoing?file.anchorFromBeat:file.anchorToBeat);
}

void LibraryWidget::showFolderContextMenu(const QPoint& pos)
{
    auto* item = crateTree_->itemAt(pos);
    if (item) crateTree_->setCurrentItem(item);
    const auto folder = selectedFolder();
    const bool realFolder = item && !item->data(0, Qt::UserRole).toString().isEmpty();
    QMenu menu(this);
    auto* create = menu.addAction(tr("New subfolder…"));
    auto* rename = menu.addAction(tr("Rename folder…"));
    auto* move = menu.addAction(tr("Move folder…"));
    rename->setEnabled(realFolder); move->setEnabled(realFolder);
    menu.addSeparator();
    auto* reveal = menu.addAction(tr("Open in Finder"));
    auto* refresh = menu.addAction(tr("Refresh folders"));
    auto* chosen = menu.exec(crateTree_->viewport()->mapToGlobal(pos));
    if (!chosen) return;
    if (chosen == create) { createLibraryFolder(); return; }
    if (chosen == reveal) { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); return; }
    if (chosen == refresh) { library_->refreshFolders(); return; }
    if (!allowFileMove()) return;
    QString destination;
    if (chosen == rename) {
        bool ok = false;
        const auto name = QInputDialog::getText(this, tr("Rename folder"),
            tr("New name (saved setup follows the songs; external playlists are not rewritten):"),
            QLineEdit::Normal, QFileInfo(folder).fileName(), &ok);
        if (!ok || name == QFileInfo(folder).fileName()) return;
        // Keep the name a single path component, including when pasted.
        if (name.contains('/') || name.contains('\\')) {
            reportFileOperation(false, tr("A folder name cannot contain slashes."), {}); return;
        }
        destination = QFileInfo(folder).absolutePath() + '/' + name;
    } else if (chosen == move) {
        const auto parent = chooseDestination(tr("Move folder"), folder);
        if (parent.isEmpty()) return;
        destination = parent + '/' + QFileInfo(folder).fileName();
        if (destination == folder) return;
    }
    if (destination.isEmpty() || !allowFileMove()) return;
    QString error;
    const bool success = library_->moveFolder(folder, destination, &error);
    reportFileOperation(success, error, tr("Folder updated — saved setup and transition links preserved"));
    if (success) selectFolder(destination);
}

int LibraryWidget::sourceRowFor(const QModelIndex& proxyIndex) const
{
    if (!proxyIndex.isValid()) return -1;
    return proxy_->mapToSource(proxyIndex).row();
}

void LibraryWidget::browseBy(int rows)
{
    if (rows == 0)
        return;

    // Hardware browsing always targets tracks, even if History or the
    // transition edge list was most recently open.
    showTab(0);
    const int count = proxy_->rowCount();
    if (count <= 0) {
        emit statusMessage(tr("The library has no tracks to select"), 3000);
        return;
    }

    int row = table_->currentIndex().row();
    // Treat no current row as just outside the relevant edge so one tick
    // lands on the first/last visible track. Accelerated ticks still skip the
    // corresponding number of rows.
    if (row < 0)
        row = rows > 0 ? -1 : count;
    row = std::clamp(row + rows, 0, count - 1);

    const QModelIndex index = proxy_->index(row, 0);
    table_->setCurrentIndex(index);
    table_->selectRow(row);
    table_->scrollTo(index, QAbstractItemView::EnsureVisible);
    table_->setFocus(Qt::OtherFocusReason);
    updateLoadButtons();
}

void LibraryWidget::confirmBrowseSelection()
{
    showTab(0);
    if (proxy_->rowCount() <= 0) {
        emit statusMessage(tr("The library has no tracks to select"), 3000);
        return;
    }
    if (!table_->currentIndex().isValid()) {
        browseBy(1);
        return;
    }

    const int row = table_->currentIndex().row();
    table_->selectRow(row);
    table_->scrollTo(proxy_->index(row, 0),
                     QAbstractItemView::EnsureVisible);
    table_->setFocus(Qt::OtherFocusReason);
    updateLoadButtons();
}

void LibraryWidget::loadSelectedTo(int deck)
{
    if (deck < 0 || deck >= kNumDecks)
        return;
    // A hardware LOAD should never act on a selection hidden behind History
    // or Transitions. Reveal the track library before resolving the row.
    showTab(0);
    if (engine_->deck(deck).playing.load()) {
        emit statusMessage(
            tr("⚠ Stop deck %1 before loading another track")
                .arg(deck == 0 ? QStringLiteral("A") : QStringLiteral("B")),
            4000);
        updateLoadButtons();
        return;
    }
    int row = sourceRowFor(table_->currentIndex());
    if (row < 0) {
        emit statusMessage(tr("Select a track first"), 3000);
        return;
    }
    loadRowTo(row, deck);
}

void LibraryWidget::onDoubleClicked(const QModelIndex& proxyIndex)
{
    int row = sourceRowFor(proxyIndex);
    if (row < 0) return;
    // Load to the first stopped deck; if both playing, refuse politely.
    int deck = -1;
    for (int i = 0; i < kNumDecks; ++i) {
        if (!engine_->deck(i).playing.load()) { deck = i; break; }
    }
    if (deck < 0) {
        emit statusMessage(tr("Both decks are playing — stop one first"), 4000);
        return;
    }
    loadRowTo(row, deck);
}

int LibraryWidget::trackRowFor(const GvtFile& transition,
                               bool outgoing) const
{
    const GvtTrackRef& ref = outgoing ? transition.from : transition.to;
    std::vector<std::pair<int, MatchQuality>> candidates;
    std::vector<int> metadataCandidates;
    for (int row = 0; row < library_->trackCount(); ++row) {
        const TrackDataPtr track = library_->profileAt(row);
        if (!track || !QFileInfo(track->filePath).isReadable()) continue;
        const MatchQuality quality = matchTrack(ref, *track);
        if (transitions_->matchesEndpoint(transition, outgoing, *track))
            candidates.push_back({row, quality});
        else if (transition.sourceFormat == TransitionSourceFormat::PortableYaml &&
                 quality == MatchQuality::TitleArtist)
            metadataCandidates.push_back(row);
    }
    if (candidates.empty() && !metadataCandidates.empty()) {
        const int row = metadataCandidates.front();
        const TrackDataPtr track = library_->profileAt(row);
        if (metadataCandidates.size() > 1) {
            emit const_cast<LibraryWidget*>(this)->statusMessage(
                tr("Several metadata-only candidates exist; load and verify the desired asset manually"),
                5500);
            return -1;
        }
        if (QMessageBox::warning(
                const_cast<LibraryWidget*>(this), tr("Confirm same arrangement"),
                tr("“%1” matches only by title and artist. Confirm only if it is "
                   "the same arrangement—not a radio, extended, clean, or remastered edit.\n\n"
                   "Bind this local asset to the transition?")
                    .arg(track->title),
                QMessageBox::Yes | QMessageBox::Cancel,
                QMessageBox::Cancel) != QMessageBox::Yes)
            return -1;
        QString error;
        if (!library_->songCatalog()->confirmEndpointBinding(
                transition.id, outgoing, track->songId, &error)) {
            emit const_cast<LibraryWidget*>(this)->statusMessage(
                tr("Could not save the confirmed binding: %1").arg(error), 6000);
            return -1;
        }
        library_->rebuildTransitionGraph(*transitions_);
        return row;
    }
    if (candidates.empty()) return -1;
    const QString preferred = transitions_->preferredAsset(transition, outgoing);
    for (const auto& [row, quality] : candidates) {
        Q_UNUSED(quality);
        if (!preferred.isEmpty() && library_->pathAt(row) == preferred && QFileInfo(preferred).isReadable())
            return row;
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& left, const auto& right) {
                         return left.second > right.second;
                     });
    if (candidates.size() == 1) return candidates.front().first;

    QStringList choices;
    for (const auto& [row, quality] : candidates) {
        const TrackDataPtr track = library_->profileAt(row);
        const QFileInfo info(track->filePath);
        const QString evidence = quality == MatchQuality::Fingerprint
                                     ? tr("exact asset")
                                 : quality == MatchQuality::Identifier
                                     ? tr("recording ID")
                                     : tr("same arrangement");
        choices.append(tr("%1 — %2 [%3, %4]")
                           .arg(track->title, info.fileName(),
                                info.suffix().toUpper(), evidence));
    }
    bool accepted = false;
    const QString selected = QInputDialog::getItem(
        const_cast<LibraryWidget*>(this), tr("Choose audio asset"),
        tr("Several local files can play “%1”. Choose the asset to load:")
            .arg(ref.title),
        choices, 0, false, &accepted);
    if (!accepted) return -1;
    return candidates[static_cast<std::size_t>(choices.indexOf(selected))].first;
}

void LibraryWidget::onTransitionClicked(const QModelIndex& proxyIndex)
{
    if (!transitions_ || !proxyIndex.isValid() || !isEnabled()) return;
    if (engine_->exclusivePreviewActive()) {
        emit statusMessage(tr("Stop editor preview before loading a transition"), 5000);
        return;
    }
    const QModelIndex source = transitionProxy_->mapToSource(proxyIndex);
    if (!source.isValid() || source.row() < 0 ||
        source.row() >= static_cast<int>(transitions_->all().size())) return;
    const GvtFile transition = transitions_->all()[size_t(source.row())];
    // Preparation priority is independent of whether it is currently safe to
    // replace a deck. Even a click refused because music is playing should
    // prepare the requested pair in the background.
    for (int row=0; row<library_->trackCount(); ++row) {
        const auto profile=library_->profileAt(row);
        if (!library_->trackAt(row) && profile &&
            (transitions_->matchesEndpoint(transition,true,*profile) ||
             transitions_->matchesEndpoint(transition,false,*profile)))
            library_->prioritizeAnalysis(row);
    }
    pendingTransition_.reset();
    for (auto& load : pendingLoads_) load = {};
    if (selectedTransitionPath_ == transition.filePath) {
        selectedTransitionPath_.clear();
        transitionTable_->clearSelection();
        transitionTable_->setCurrentIndex({});
        emit transitionSelected({});
        updateTransitionButtons();
        return;
    }
    selectedTransitionPath_ = transition.filePath;
    const bool aPlaying = engine_->deck(0).playing.load();
    const bool bPlaying = engine_->deck(1).playing.load();
    const auto a = engine_->deck(0).track(), b = engine_->deck(1).track();
    if (aPlaying && bPlaying) {
        if (a && b && ((transitions_->matchesEndpoint(transition, true, *a) &&
                       transitions_->matchesEndpoint(transition, false, *b)) ||
                      (transitions_->matchesEndpoint(transition, true, *b) &&
                       transitions_->matchesEndpoint(transition, false, *a))))
            emit transitionSelected(transition.filePath);
        else {
            selectedTransitionPath_.clear();
            emit transitionSelected({});
            emit statusMessage(tr("Both decks are playing — neither track can be replaced"), 5500);
        }
        return;
    }
    const int fromDeck = bPlaying ? 1 : 0;
    const auto playingTrack = engine_->deck(fromDeck).track();
    if ((aPlaying || bPlaying) &&
        (!playingTrack || !transitions_->matchesEndpoint(transition, true, *playingTrack))) {
        selectedTransitionPath_.clear();
        emit transitionSelected({});
        emit statusMessage(tr("Transition not loaded: the playing track does not match its FROM track"), 5500);
        return;
    }
    const int fromRow = (aPlaying || bPlaying) ? -1 : trackRowFor(transition, true);
    const int toRow = trackRowFor(transition, false);
    if ((fromRow < 0 && !aPlaying && !bPlaying) || toRow < 0) {
        selectedTransitionPath_.clear();
        emit transitionSelected({});
        emit statusMessage(tr("Transition audio is missing or needs an explicit arrangement match"), 5500);
        return;
    }
    pendingTransition_ = PendingTransition{transition, {fromRow, toRow}, fromDeck, {a, b}};
    for (int row : {fromRow, toRow})
        if (row >= 0 && !library_->trackAt(row)) library_->prioritizeAnalysis(row);
    if ((fromRow >= 0 && !library_->trackAt(fromRow)) || !library_->trackAt(toRow))
        emit statusMessage(tr("Prioritizing both transition songs — see Status; will load when both are ready"), 6000);
    finishPendingTransition();
}

void LibraryWidget::finishPendingTransition()
{
    if (!pendingTransition_) return;
    const auto pending = *pendingTransition_;
    const auto cancel = [this](const QString& message) {
        pendingTransition_.reset();
        selectedTransitionPath_.clear();
        emit transitionSelected({});
        emit statusMessage(message, 6000);
    };
    if (pending.file.filePath != selectedTransitionPath_ || !isEnabled() || engine_->exclusivePreviewActive()) {
        cancel(tr("Pending transition cancelled: workspace is now in use"));
        return;
    }
    for (int deck = 0; deck < 2; ++deck)
        if (engine_->deck(deck).track() != pending.previous[deck] ||
            (engine_->deck(deck).playing.load() &&
             !(deck == pending.fromDeck && pending.rows[0] < 0))) {
            cancel(tr("Pending transition cancelled: a deck changed or started playing"));
            return;
        }
    TrackDataPtr tracks[2];
    for (int side = 0; side < 2; ++side) {
        const int row = pending.rows[side];
        tracks[side] = row < 0 ? engine_->deck(pending.fromDeck).track() : library_->trackAt(row);
        if (!tracks[side]) {
            if (row >= 0 && !library_->index(row, 5).data(TrackLibrary::AnalysisErrorRole).toString().isEmpty())
                cancel(tr("Transition analysis failed — see Status; click again to retry"));
            return;
        }
        if (!transitions_->matchesEndpoint(pending.file, side == 0, *tracks[side])) {
            cancel(tr("Analyzed audio does not match this transition; no deck was replaced"));
            return;
        }
    }
    pendingTransition_.reset();
    if (pending.rows[0] >= 0) loadRowTo(pending.rows[0], pending.fromDeck);
    loadRowTo(pending.rows[1], 1 - pending.fromDeck);
    emit transitionSelected(pending.file.filePath);
    emit statusMessage(tr("Loaded transition “%1” — both songs ready").arg(pending.file.name), 5000);
    updateTransitionButtons();
}

int LibraryWidget::selectedTransitionSourceRow() const
{
    if (!transitionTable_ || !transitionProxy_) return -1;
    const QModelIndex current = transitionTable_->currentIndex();
    if (!current.isValid()) return -1;
    const QModelIndex source = transitionProxy_->mapToSource(current);
    if (!source.isValid() || source.row() < 0 || !transitions_ ||
        source.row() >= static_cast<int>(transitions_->all().size()))
        return -1;
    return source.row();
}

void LibraryWidget::setTransitionEditingEnabled(bool enabled)
{
    transitionEditingEnabled_ = enabled;
    updateTransitionButtons();
}

void LibraryWidget::showTransitionContextMenu(const QPoint& pos)
{
    if (!transitionTable_ || !transitionProxy_ || !transitions_) return;
    const QModelIndex proxyIndex = transitionTable_->indexAt(pos);
    if (!proxyIndex.isValid()) return;
    const QModelIndex source = transitionProxy_->mapToSource(proxyIndex);
    if (!source.isValid() || source.row() < 0 ||
        source.row() >= static_cast<int>(transitions_->all().size()))
        return;

    transitionTable_->selectionModel()->setCurrentIndex(
        proxyIndex, QItemSelectionModel::ClearAndSelect |
                        QItemSelectionModel::Rows);
    const GvtFile file =
        transitions_->all()[static_cast<std::size_t>(source.row())];
    selectedTransitionPath_ = file.filePath;
    updateTransitionButtons();

    QMenu menu(this);
    QAction* edit = menu.addAction(tr("Edit transition…"));
    QAction* rename = menu.addAction(tr("Rename transition…"));
    QAction* phone = menu.addAction(tr("Send to phone · QR…"));
    QAction* video = menu.addAction(tr("Export portrait video…"));
    QAction* defaults = menu.addAction(tr("Default audio…"));
    auto* alignment = menu.addMenu(tr("Align replacement audio…"));
    auto* alignOutgoing = alignment->addAction(tr("Outgoing song…"));
    auto* alignIncoming = alignment->addAction(tr("Incoming song…"));
    alignment->setEnabled(transitionEditingEnabled_ && file.sourceFormat == TransitionSourceFormat::PortableYaml);
    alignment->setToolTip(tr("Use a portable .transition copy to align a new encode. Legacy .gvt coordinates stay tied to the original audio."));
    menu.addSeparator();
    QAction* remove = menu.addAction(tr("Delete transition…"));
    for (QAction* action : {edit, rename, remove})
        action->setEnabled(transitionEditingEnabled_);

    QAction* chosen = menu.exec(transitionTable_->viewport()->mapToGlobal(pos));
    if (chosen == defaults) {
        chooseDefaultAudio(file);
    } else if (chosen == alignOutgoing || chosen == alignIncoming) {
        alignTransitionEndpoint(file, chosen == alignOutgoing);
    } else if (chosen == edit) {
        emit transitionEditRequested(file.filePath);
    } else if (chosen == rename) {
        renameSelectedTransition();
    } else if (chosen == remove) {
        deleteSelectedTransition();
    } else if (chosen == video) {
        showTransitionVideoExport(file, this);
    } else if (chosen == phone) {
        const int out=trackRowFor(file,true), in=trackRowFor(file,false);
        const auto a=out>=0?library_->trackAt(out):TrackDataPtr{};
        const auto b=in>=0?library_->trackAt(in):TrackDataPtr{};
        if(!a || !b) {
            if(out>=0) library_->prioritizeAnalysis(out);
            if(in>=0) library_->prioritizeAnalysis(in);
            QMessageBox::information(this,tr("Songs must be ready"),
                tr("Both matching songs must be ready before sharing. Available songs have been moved to the front of the analysis queue. Try again when their Status is Ready."));
            return;
        }
        showMobileShare(file,{a,b},engine_,this);
    }
}

void LibraryWidget::chooseDefaultAudio(const GvtFile& file)
{
    QDialog dialog(this);
    dialog.setObjectName("transitionDefaultAudioDialog");
    dialog.setWindowTitle(tr("Default audio — %1").arg(file.name));
    dialog.resize(660, 280);
    auto* layout = new QVBoxLayout(&dialog);
    auto* help = new QLabel(tr("Choose the default file for each end of this transition. "
        "These preferences stay on this computer; transition files, grids and cues are unchanged. "
        "A compatible outgoing song that is already playing is always kept."), &dialog);
    help->setWordWrap(true);
    layout->addWidget(help);
    QComboBox* choices[2];
    for (int side = 0; side < 2; ++side) {
        const bool outgoing = side == 0;
        layout->addWidget(new QLabel(outgoing ? tr("Outgoing song") : tr("Incoming song"), &dialog));
        auto* combo = new QComboBox(&dialog);
        choices[side] = combo;
        combo->setObjectName(outgoing ? "defaultOutgoingAudio" : "defaultIncomingAudio");
        combo->setMinimumContentsLength(30);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        combo->addItem(tr("Ask when multiple compatible files are available"), QString());
        for (int row = 0; row < library_->trackCount(); ++row) {
            const auto track = library_->profileAt(row);
            if (!track || !transitions_->matchesEndpoint(file, outgoing, *track) ||
                !QFileInfo(track->filePath).isReadable()) continue;
            // Include the directory: different encodes often have identical names.
            combo->addItem(QDir::home().relativeFilePath(track->filePath), track->filePath);
            combo->setItemData(combo->count() - 1, track->filePath, Qt::ToolTipRole);
        }
        const auto preferred = transitions_->preferredAsset(file, outgoing);
        if (!preferred.isEmpty() && combo->findData(preferred) < 0) {
            combo->addItem(tr("Unavailable / no longer compatible: %1").arg(preferred), preferred);
            combo->setItemData(combo->count() - 1, true, Qt::UserRole + 1);
        }
        combo->setCurrentIndex(std::max(0, combo->findData(preferred)));
        layout->addWidget(combo);
    }
    auto* status = new QLabel(&dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    buttons->button(QDialogButtonBox::Save)->setObjectName("saveDefaultAudio");
    layout->addWidget(buttons);
    const auto refresh = [=] {
        const bool unavailable = choices[0]->currentData(Qt::UserRole + 1).toBool() ||
                                 choices[1]->currentData(Qt::UserRole + 1).toBool();
        buttons->button(QDialogButtonBox::Save)->setEnabled(!unavailable);
        status->setText(unavailable ? tr("Choose an available file, or select Ask to clear the unavailable default.") : QString());
        for (auto* combo : choices) combo->setToolTip(combo->currentData().toString());
    };
    for (auto* combo : choices) connect(combo, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QString error;
        if (!transitions_->setPreferredAssets(file, choices[0]->currentData().toString(),
                                             choices[1]->currentData().toString(), &error)) {
            status->setText(error);
            return;
        }
        dialog.accept();
        emit statusMessage(tr("Default audio saved locally for “%1”").arg(file.name), 5000);
    });
    dialog.exec();
}

void LibraryWidget::chooseSelectedDefaultAudio()
{
    const int row = selectedTransitionSourceRow();
    if (row >= 0) {
        const auto file = transitions_->all()[static_cast<size_t>(row)];
        chooseDefaultAudio(file);
    }
}

void LibraryWidget::updateTransitionButtons()
{
    const bool transitionsPage =
        stack_ && stack_->currentIndex() == transitionPageIndex_;
    const bool selected = selectedTransitionSourceRow() >= 0;
    const bool enabled = transitionsPage && selected &&
                         transitionEditingEnabled_;
    renameTransitionBtn_->setEnabled(enabled);
    deleteTransitionBtn_->setEnabled(enabled);
    newTransitionBtn_->setEnabled(transitionsPage && transitionEditingEnabled_);
    transitionGraphBtn_->setEnabled(transitionsPage);
    const QString tip = !transitionEditingEnabled_
                            ? tr("Finish or abort the active transition first")
                        : !selected ? tr("Select a transition edge first")
                                    : QString();
    renameTransitionBtn_->setToolTip(tip);
    deleteTransitionBtn_->setToolTip(tip);
}

void LibraryWidget::showTransitionGraph()
{
    if (!transitionGraphWindow_)
        transitionGraphWindow_ = new TransitionGraphWindow(
            transitions_, engine_, this);
    transitionGraphWindow_->show();
    transitionGraphWindow_->refreshGraph();
    transitionGraphWindow_->raise();
    transitionGraphWindow_->activateWindow();
}

void LibraryWidget::renameSelectedTransition()
{
    const int row = selectedTransitionSourceRow();
    if (row < 0 || !transitionEditingEnabled_) return;
    const GvtFile file = transitions_->all()[static_cast<std::size_t>(row)];
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, tr("Rename transition"), tr("New transition name:"),
        QLineEdit::Normal, file.name, &ok).trimmed();
    if (!ok || name.isEmpty() || name == file.name) return;

    QString error;
    const QString path = transitions_->renameTransition(file, name, &error);
    if (path.isEmpty()) {
        emit statusMessage(tr("Rename failed: %1").arg(error), 6000);
        return;
    }
    selectedTransitionPath_ = path;
    emit transitionSelected(path);
    emit statusMessage(tr("Renamed transition to “%1”").arg(name), 4000);
}

void LibraryWidget::deleteSelectedTransition()
{
    const int row = selectedTransitionSourceRow();
    if (row < 0 || !transitionEditingEnabled_) return;
    const GvtFile file = transitions_->all()[static_cast<std::size_t>(row)];
    if (QMessageBox::question(
            this, tr("Delete transition"),
            tr("Delete “%1”? This removes its transition file.").arg(file.name),
            QMessageBox::Yes | QMessageBox::Cancel,
            QMessageBox::Cancel) != QMessageBox::Yes)
        return;

    QString error;
    if (!transitions_->deleteTransition(file, &error)) {
        emit statusMessage(tr("Delete failed: %1").arg(error), 6000);
        return;
    }
    selectedTransitionPath_.clear();
    emit transitionSelected(QString());
    emit statusMessage(tr("Deleted transition “%1”").arg(file.name), 4000);
}

void LibraryWidget::loadRowTo(int sourceRow, int deck)
{
    pendingTransition_.reset();
    if (deck < 0 || deck >= kNumDecks)
        return;
    if (engine_->exclusivePreviewActive()) {
        emit statusMessage(
            tr("Stop Transition Editor preview before changing a live deck"),
            5000);
        return;
    }
    if (engine_->deck(deck).playing.load()) {
        emit statusMessage(
            tr("⚠ Stop deck %1 before loading another track")
                .arg(deck == 0 ? QStringLiteral("A") : QStringLiteral("B")),
            4000);
        updateLoadButtons();
        return;
    }
    TrackDataPtr t = library_->trackAt(sourceRow);
    if (!t) {
        const QString path = library_->pathAt(sourceRow);
        if (path.isEmpty()) return;
        pendingLoads_[deck] = {path, engine_->deck(deck).track()};
        library_->prioritizeAnalysis(sourceRow);
        emit statusMessage(tr("Prioritizing “%1” — will load to deck %2 when ready")
            .arg(QFileInfo(path).completeBaseName(), deck == 0 ? "A" : "B"), 5000);
        updateLoadButtons();
        return;
    }
    pendingLoads_[deck] = {};
    engine_->deck(deck).loadTrack(t); // direct API per contract
    emit statusMessage(tr("Loaded \"%1\" to deck %2")
                           .arg(t->title.isEmpty() ? t->filePath : t->title)
                           .arg(deck == 0 ? QStringLiteral("A")
                                          : QStringLiteral("B")),
                       4000);
    emit trackLoaded(deck);
    updateLoadButtons();
}

void LibraryWidget::cancelUnsafePendingLoads()
{
    for (int deck = 0; deck < kNumDecks; ++deck) {
        auto& pending = pendingLoads_[deck];
        if (!pending.path.isEmpty() && (!isEnabled() || engine_->exclusivePreviewActive() ||
            engine_->deck(deck).playing.load() ||
            engine_->deck(deck).track() != pending.previousTrack)) {
            pending = {};
            emit statusMessage(tr("Pending load cancelled: deck %1 is now in use")
                .arg(deck == 0 ? "A" : "B"), 4000);
        }
    }
}

void LibraryWidget::finishPendingLoads(int sourceRow)
{
    finishPendingTransition();
    cancelUnsafePendingLoads();
    const QString path = library_->pathAt(sourceRow);
    for (int deck = 0; deck < kNumDecks; ++deck) {
        if (pendingLoads_[deck].path.isEmpty() || pendingLoads_[deck].path != path) continue;
        pendingLoads_[deck] = {};
        if (library_->trackAt(sourceRow)) loadRowTo(sourceRow, deck);
        else emit statusMessage(tr("Could not load “%1”: %2")
            .arg(QFileInfo(path).completeBaseName(),
                 library_->index(sourceRow, 5).data(TrackLibrary::AnalysisErrorRole).toString()), 7000);
    }
    updateLoadButtons();
}

void LibraryWidget::updateLoadButtons()
{
    cancelUnsafePendingLoads();
    if (!loadABtn_ || !loadBBtn_) return;
    const bool libraryPage = stack_ && stack_->currentIndex() == 0;
    const int sourceRow = sourceRowFor(table_->currentIndex());
    const bool selected = sourceRow >= 0;
    const bool ready = selected && library_->trackAt(sourceRow);

    const auto update = [&](QPushButton* button, int deck) {
        const bool playing = engine_->deck(deck).playing.load();
        button->setEnabled(libraryPage && selected && !playing && !engine_->exclusivePreviewActive());
        const QString deckName = deck == 0 ? QStringLiteral("A")
                                           : QStringLiteral("B");
        if (!libraryPage)
            button->setToolTip(tr("Open the Library tab to load a track"));
        else if (playing)
            button->setToolTip(
                tr("Stop deck %1 before loading another track").arg(deckName));
        else if (!selected)
            button->setToolTip(tr("Select a track first"));
        else if (!ready)
            button->setToolTip(tr("Prioritize analysis, then load onto deck %1 when ready")
                                  .arg(deckName));
        else
            button->setToolTip(tr("Load the selected track onto deck %1")
                                   .arg(deckName));
    };
    update(loadABtn_, 0);
    update(loadBBtn_, 1);
}

} // namespace gvt
