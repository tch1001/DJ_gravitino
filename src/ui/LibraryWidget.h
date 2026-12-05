#pragma once
#include <QWidget>
#include <optional>
#include <functional>
#include "../audio/AudioEngine.h"
#include "../library/History.h"
#include "../library/TrackLibrary.h"

class QLineEdit;
class QPoint;
class QPushButton;
class QCheckBox;
class QSplitter;
class QStackedWidget;
class QTableView;
class QTreeWidget;
class QTreeWidgetItem;
class QTimer;

namespace gvt {

class CrateFilterProxy;   // path-prefix + title/artist search proxy
class HistoryModel;       // table model over gvt::History (newest first)
class TransitionEdgeModel; // all saved transitions as from -> to rows
class TransitionSortProxy; // pins currently-playing FROM tracks above the rest
class TransitionGraphWindow;

// Serato-style library chrome: a collapsible, editable nested-folder sidebar
// rooted at the scanned directory, a right-aligned [Library]
// [History] [Transitions] segmented tab control, and sortable track/history/
// transition-edge tables underneath. Load-to-deck buttons never replace a
// playing deck.
class LibraryWidget : public QWidget {
    Q_OBJECT
public:
    LibraryWidget(TrackLibrary* library, AudioEngine* engine,
                  TransitionStore* transitions, History* history = nullptr,
                  QWidget* parent = nullptr);
    // Called again after modal dialogs, immediately before a filesystem move.
    void setFileOperationGuard(std::function<QString()> guard);

signals:
    void trackLoaded(int deck);          // a track was loaded onto deck 0/1
    void statusMessage(const QString& msg, int timeoutMs);
    void transitionSelected(const QString& filePath);
    void transitionEditRequested(const QString& filePath);
    void newTransitionRequested();
    void setRenderRequested();
    void setPlannerRequested();

public slots:
    void browseBy(int rows);             // physical browser encoder
    void confirmBrowseSelection();       // physical browser encoder press
    void loadSelectedTo(int deck);       // physical or on-screen LOAD
    void setTransitionEditingEnabled(bool enabled);

private slots:
    void onDoubleClicked(const QModelIndex& proxyIndex);
    void onTransitionClicked(const QModelIndex& proxyIndex);
    void rebuildCrates();                // model rows changed
    void onCrateSelected();
    void showTab(int index);             // 0 Library, 1 History, 2 Transitions
    void updateLoadButtons();
    void updateTransitionButtons();
    void showTransitionContextMenu(const QPoint& pos);
    void chooseSelectedDefaultAudio();
    void renameSelectedTransition();
    void deleteSelectedTransition();
    void showTransitionGraph();
    void createLibraryFolder();
    void showFolderContextMenu(const QPoint& pos);
    void showTrackContextMenu(const QPoint& pos);
    void moveSelectedTracks();

private:
    int sourceRowFor(const QModelIndex& proxyIndex) const;
    int trackRowFor(const GvtFile& transition, bool outgoing) const;
    void loadRowTo(int sourceRow, int deck);
    void finishPendingLoads(int sourceRow);
    void cancelUnsafePendingLoads();
    void finishPendingTransition();
    int selectedTransitionSourceRow() const;
    QString selectedFolder() const;
    void selectFolder(const QString& path);
    QString chooseDestination(const QString& title, const QString& excluded = {});
    bool allowFileMove();
    QString alignmentGuardReason() const;
    void alignReplacementAudio(const QString& path, std::optional<double> transitionBeat = {});
    void alignTransitionEndpoint(const GvtFile& file, bool outgoing);
    void chooseDefaultAudio(const GvtFile& file);
    void reportFileOperation(bool success, const QString& error, const QString& message);

    TrackLibrary* library_;
    AudioEngine* engine_;
    TransitionStore* transitions_;
    History* history_;
    CrateFilterProxy* proxy_ = nullptr;
    HistoryModel* historyModel_ = nullptr;
    TransitionEdgeModel* transitionModel_ = nullptr;
    TransitionSortProxy* transitionProxy_ = nullptr;

    QSplitter* splitter_ = nullptr;
    QTreeWidget* crateTree_ = nullptr;
    QWidget* crateSidebar_ = nullptr;
    QPushButton* newFolderBtn_ = nullptr;
    QPushButton* moveTracksBtn_ = nullptr;
    std::function<QString()> fileOperationGuard_;
    QTreeWidgetItem* allTracksItem_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QTableView* table_ = nullptr;        // library page
    QTableView* historyTable_ = nullptr; // history page
    QTableView* transitionTable_ = nullptr; // all transition edges
    int historyPageIndex_ = -1;
    int transitionPageIndex_ = -1;
    QLineEdit* search_ = nullptr;
    QCheckBox* legacyTransitionFilter_ = nullptr;
    QCheckBox* portableTransitionFilter_ = nullptr;
    QCheckBox* recommendedFilter_ = nullptr;
    QPushButton* libraryTabBtn_ = nullptr;
    QPushButton* historyTabBtn_ = nullptr;
    QPushButton* transitionTabBtn_ = nullptr;
    QPushButton* renameTransitionBtn_ = nullptr;
    QPushButton* deleteTransitionBtn_ = nullptr;
    QPushButton* transitionGraphBtn_ = nullptr;
    QPushButton* setRenderBtn_ = nullptr;
    QPushButton* setPlannerBtn_ = nullptr;
    QPushButton* newTransitionBtn_ = nullptr;
    QPushButton* loadABtn_ = nullptr;
    QPushButton* loadBBtn_ = nullptr;
    QTimer* loadStateTimer_ = nullptr;
    struct PendingLoad {
        QString path;
        TrackDataPtr previousTrack;
    };
    PendingLoad pendingLoads_[kNumDecks];
    struct PendingTransition {
        GvtFile file;
        int rows[2]; // outgoing, incoming
        int fromDeck;
        TrackDataPtr previous[2]; // physical deck snapshots
    };
    std::optional<PendingTransition> pendingTransition_;
    bool transitionEditingEnabled_ = true;
    QString selectedTransitionPath_;
    TransitionGraphWindow* transitionGraphWindow_ = nullptr;
};

} // namespace gvt
