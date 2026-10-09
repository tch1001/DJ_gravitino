#pragma once
#include <QColor>
#include <QList>
#include <QStringList>
#include <QWidget>
#include <array>
#include <optional>
#include <vector>
#include "../audio/AudioEngine.h"
#include "../control/ControlBus.h"
#include "../library/TrackLibrary.h"
#include "../midi/Flx4TutorialMap.h"
#include "../midi/SoftTakeover.h"
#include "../transitions/Transition.h"
#include "../transitions/TransitionEngine.h"
#include "../transitions/TransitionEventSummary.h"
#include "../transitions/TransitionTolerance.h"

class QCheckBox;
class QLabel;
class QListWidget;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTimer;

namespace gvt {

class Flx4TutorialWidget;

// Transition record/perform controls and event-sequence preview. The canonical
// .gvt picker lives in Library > Transitions; an internal list retains the
// loaded-deck match and direction used by replay.
class TransitionPanel : public QWidget {
    Q_OBJECT
public:
    TransitionPanel(ControlBus* bus, AudioEngine* engine,
                    TransitionStore* store, TransitionRecorder* recorder,
                    TransitionPlayer* player, QWidget* parent = nullptr);
    // MainWindow supplies the dedicated large Tutor region. The tutorial
    // surface remains owned by this panel but is laid out over that region.
    void setTutorialOverlayAnchor(QWidget* anchor);
    bool tutorialViewOpen() const noexcept { return tutorialViewOpen_; }
    struct WaveformCues { QList<double> seconds; QStringList labels; };
    // Shared preparation/live projection of human actions and authored cues.
    static std::array<WaveformCues, 2> waveformCues(
        const GvtFile& file, const std::array<TrackDataPtr, 2>& tracks, int fromDeck);

signals:
    void statusMessage(const QString& msg, int timeoutMs);
    // Recorded entry point of the selected transition, for waveform markers:
    // deck = physical deck holding the [from] track, sec = position of the
    // anchor beat in that track (< 0 clears the marker).
    void entryMarkerChanged(int deck, double sec);
    // Labeled cue markers for the selected transition, already converted to
    // seconds for each physical deck's beatgrid.
    void cueMarkersChanged(int deck, const QList<double>& seconds,
                           const QStringList& labels);
    void temporaryCueBankChanged(int deck, const QList<double>& startSeconds,
                                 const QList<double>& endSeconds,
                                 const QStringList& labels,
                                 const QStringList& colors);
    void hardwareTakeoverTrackingStarted();
    void hardwareTakeoverTrackingFinished();
    // Drop a provisional tracking session without creating a pickup gate.
    // Used when Prime/Perform never armed or was explicitly aborted.
    void hardwareTakeoverTrackingCancelled();
    void tutorialPerformancePadRequested(int deck, int mode, int pad,
                                         bool pressed);
    void tutorialViewChanged(bool open);
    void transitionEditingEnabled(bool enabled);
    // MainWindow owns the full-size editor and routes both panel and library
    // edit requests through this single path.
    void transitionEditRequested(const QString& filePath);
    // MainWindow owns StemSeparator; the panel identifies the physical decks
    // required by the selected transition and asks the normal deck stem path
    // to prepare them.
    void stemPreparationRequested(int deck);
    // Exact visible controls currently outside the selected transition's
    // accepted pre-state tolerance. Empty clears all highlights.
    void setupMismatchControlsChanged(
        const QList<gvt::ControlEvent>& controls);
    // Derived, physical-deck targets for the advisory green overlays on the
    // main controls. Never serialized and never applied to audio.
    void tutorialTargetsChanged(const QList<gvt::ControlEvent>& controls);

public slots:
    void refreshMatches();  // call on trackLoaded / store changed
    // Select the canonical edge chosen in Library > Transitions after its
    // tracks have been loaded onto the physical decks.
    void selectTransitionFile(const QString& filePath);
    // Ask MainWindow to open any managed transition in the full visual editor.
    // Library and Event Sequence share this route; loaded decks are optional.
    void editTransitionFile(const QString& filePath);
    void observeTutorialHardwareControl(const gvt::ControlEvent& event);
    void observePerformancePadState(int deck, int mode,
                                    unsigned int enabledMask,
                                    unsigned int pressedMask);
    void setHardwareInputFrozen(bool frozen);

public:
    void setHardwareTakeovers(
        const std::vector<gvt::SoftTakeoverState>& states);

private slots:
    void onRec();
    void onStopSave();
    void onPerform();
    void onPrime();
    void onTutorialViewToggled(bool open);
    void startReplay(gvt::PlayerMode mode, bool prime);
    void onAbort();
    void onRename();
    void onDelete();
    void onEdit();
    void onLabelCue();
    void onApplySetup();
    void onEditSetupTolerance();
    void onProgress(double beatsIn, double beatsTotal);
    void onFinished(bool completed);
    void onEventCaptured(int count);
    void onTutorialPrompt(const gvt::GvtEvent& e, double beatsAhead);
    void onTutorialScored(const gvt::GvtEvent& e, double beatError,
                          double valueError);

private:
    enum class SequenceViewMode {
        Human,
        Raw,
    };
    struct Match {
        std::shared_ptr<const GvtFile> file;
        int fromDeck = 0;          // physical deck holding the [from] track
        MatchQuality quality = MatchQuality::None;
    };
    enum class ReplayLifecycle {
        None,
        Armed,
        Running,
        Done,
        Blocked,
    };
    bool deferredStoreRefresh_ = false;
    void showBanner(const QString& text, const QColor& color, int timeoutMs);
    int selectedMatch() const;     // index into matches_, -1 if none
    bool replayLifecycleMatches(const Match& match) const;
    QString replayDirectionText(const Match& match) const;
    void clearReplayLifecycle();
    void setReplayBlocked(const Match& match, const QString& reason);
    void announceEntryMarker();    // emit entryMarkerChanged for selection
    void announceSelectedEventMarker();
    void announceAllHumanCueMarkers(const Match& match);
    void updatePreview();
    void configurePreviewColumns();
    void addSequenceStartRow(const GvtFile& file);
    void updateRawPreview(const GvtFile& file);
    void updateHumanPreview(const GvtFile& file);
    void updateSequenceProgressOverlay();
    void clearSequenceProgress();
    static QString humanActionText(const GvtFile& file,
                                   const HumanTransitionAction& action);
    QString humanBeatText(double anchor,
                          const HumanTransitionAction& action) const;
    int summaryRowForEvent(const GvtEvent& event) const;
    void setTutorialPreviewEvent(const GvtEvent* event);
    void editTransition(const GvtFile& file);
    void updateControls();
    void updateSetupStatus();
    void applyInitialSetup(const Match& match, bool announce,
                           bool prepareFromTransport = false,
                           bool prepareToTransport = false,
                           bool applyFromTempo = true,
                           bool applyHardwareFacingState = true);
    bool setupMatches(const Match& match, QStringList* differences = nullptr,
                      bool honorCloseEnough = true,
                      QList<ControlEvent>* mismatchControls = nullptr) const;
    QStringList primeReadinessIssues(const Match& match) const;
    QList<int> missingStemDecks(const Match& match) const;
    double expectedTempoRatio(const Match& match, bool fromRole) const;
    QString automaticCueLabel(const GvtEvent& event) const;
    QString cueLabelAt(const GvtFile& file, double beat) const;
    QStringList tutorialWarnings(const Match& match) const;
    QString tutorialWarningForEvent(const Match& match,
                                    const GvtEvent& event) const;
    bool tutorialEventCanActivate(const Match& match,
                                  const GvtEvent& event) const;
    std::optional<Flx4TutorialMapping> tutorialMappingForEvent(
        const GvtEvent& event) const;
    ControlEvent tutorialPhysicalEvent(const GvtEvent& event) const;
    QString tutorialInstruction(const GvtEvent& event,
                                const ControlEvent& physical) const;
    QString tutorialDetail(const GvtEvent& event) const;
    void ensureTutorialOverlay();
    void layoutTutorialOverlay();
    void refreshTutorialView();
    void finishTutorialRun();
    void showNextTutorialPrompt();
    void closeTutorialOverlay();
    void refreshTutorialLiveState();
    void refreshTutorialGuideLabel();
    QList<ControlEvent> tutorialControlTargets() const;

    ControlBus* bus_;
    AudioEngine* engine_;
    TransitionStore* store_;
    TransitionRecorder* recorder_;
    TransitionPlayer* player_;

    std::vector<Match> matches_;
    QListWidget* list_ = nullptr;
    QTableWidget* preview_ = nullptr;
    QPushButton* recBtn_ = nullptr;
    QPushButton* stopSaveBtn_ = nullptr;
    QPushButton* performBtn_ = nullptr;
    QPushButton* primeBtn_ = nullptr;
    QPushButton* tutorialBtn_ = nullptr;
    QPushButton* abortBtn_ = nullptr;
    QPushButton* renameBtn_ = nullptr;
    QPushButton* deleteBtn_ = nullptr;
    QPushButton* editBtn_ = nullptr;
    QPushButton* labelCueBtn_ = nullptr;
    QPushButton* humanModeBtn_ = nullptr;
    QPushButton* rawModeBtn_ = nullptr;
    QCheckBox* showImportantCuesCheck_ = nullptr;
    QPushButton* applySetupBtn_ = nullptr;
    QPushButton* prepareStemsBtn_ = nullptr;
    QCheckBox* closeEnoughCheck_ = nullptr;
    QPushButton* toleranceBtn_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* recIndicator_ = nullptr;
    QLabel* setupLabel_ = nullptr;
    QLabel* tutorialGuideLabel_ = nullptr;
    QLabel* banner_ = nullptr;     // translucent overlay on the main window
    QTimer* bannerTimer_ = nullptr;
    QTimer* stateTimer_ = nullptr;
    int capturedCount_ = 0;
    QString selectedPath_;
    Flx4TutorialWidget* tutorialOverlay_ = nullptr;
    QWidget* tutorialOverlayAnchor_ = nullptr;
    QWidget* tutorialLeftPane_ = nullptr;
    QWidget* tutorialPreviewPane_ = nullptr;
    std::vector<GvtEvent> tutorialPrompts_;
    int tutorialFromDeck_ = 0;
    double tutorialBeatsIn_ = 0.0;
    bool tutorialActive_ = false;
    bool tutorialViewOpen_ = false;
    bool hardwareInputFrozen_ = false;
    bool setupGuidanceSuppressed_ = false;
    bool takeoverTrackingActive_ = false;
    bool refreshingMatches_ = false;
    bool transitionEditingEnabled_ = false;
    int tutorialPreviewRow_ = -1;
    SequenceViewMode sequenceViewMode_ = SequenceViewMode::Human;
    std::vector<HumanTransitionRow> humanPreviewRows_;
    std::vector<double> previewRowBeats_;
    double sequenceBeatsIn_ = 0.0;
    double sequenceBeatsTotal_ = 0.0;
    bool sequenceProgressActive_ = false;
    int sequenceProgressRow_ = -1;
    ReplayLifecycle replayLifecycle_ = ReplayLifecycle::None;
    QString replayPath_;
    int replayFromDeck_ = -1;
    QString replayLifecycleDetail_;
    std::array<int, 2> tutorialPadMode_ {};
    std::array<unsigned int, 2> tutorialPadEnabledMask_ {};
    std::array<unsigned int, 2> tutorialPadPressedMask_ {};
    std::vector<SoftTakeoverState> tutorialTakeovers_;
    QString tutorialGuideInstruction_;
    QString tutorialGuideDetail_;
    QString tutorialGuideWarning_;
    QString tutorialGuideFeedback_;
    QColor tutorialGuideFeedbackColor_;
    TransitionSetupTolerances setupTolerances_;
};

} // namespace gvt
