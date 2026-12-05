#pragma once
#include <QList>
#include <QHash>
#include <QPointer>
#include <QMainWindow>
#include <QStringList>
#include "../audio/AudioEngine.h"
#include "../control/ControlBus.h"
#include "../library/TrackLibrary.h"
#include "../midi/MidiEngine.h"
#include "../transitions/TransitionEngine.h"

class QStackedWidget;
class QComboBox;
class QLabel;
class QCheckBox;
class QActionGroup;
class QMenu;
class QPushButton;
class QSplitter;
class QTimer;

namespace gvt {

class History;
class MasterRecorder;
class StemSeparator;
class DeckWidget;
class DetailWaveformView;
class MixerWidget;
class LibraryWidget;
class TransitionPanel;
class TransitionEditorWindow;
class SetRenderWindow;
class SetPlannerWindow;
class AppControl;
class LiveSetSession;
class PickupFuzzOverlay;
class SetupMismatchOverlay;
class HardwareGhostOverlay;
class TutorialTargetOverlay;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    // `rec` may be null (e.g. tests / older callers): the master-record
    // button is then hidden entirely. Wiring rec into the engine's master
    // tap is main.cpp's (the orchestrator's) job.
    MainWindow(ControlBus* bus, AudioEngine* engine, TrackLibrary* library,
               TransitionStore* store, TransitionRecorder* recorder,
               TransitionPlayer* player, MidiEngine* midi,
               MasterRecorder* rec = nullptr, StemSeparator* stems = nullptr,
               QWidget* parent = nullptr);
    // Dev hook (--autoload): a track was loaded onto `deck` outside the
    // library widget; refresh deck display + transition matches.
    ~MainWindow() override;
    void notifyTrackLoaded(int deck);
    bool startLocalControl(const QString& path,QString* error);

public slots:
    // Relays the transition entry point (sec < 0 = none) to the deck
    // overview waveform and the center detail waveforms. Called by the
    // orchestrator's transition entry-point logic.
    void setTransitionEntryMarker(int deck, double sec);
    void setTransitionCueMarkers(int deck, const QList<double>& seconds,
                                 const QStringList& labels);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
    void openMusicFolder();
    void openTransitionsFolder();
    void about();
    void onMidiConnection(bool connected, const QString& name);
    void onRecClicked();
    void onRecordingChanged(bool active, const QString& path);
    void onStemsRequested(int deck);
    void rebuildAudioOutputMenu();
    void selectAudioOutput(const QString& preferredName);
    void refreshSoftTakeoverUi();
    void refreshSetupMismatchUi(
        const QList<gvt::ControlEvent>& controls);
    void refreshHardwareStateUi();
    void refreshTutorialTargetUi(
        const QList<gvt::ControlEvent>& controls);

private:
    friend class AppControl;
    AppControl* localControl_=nullptr;
    SetRenderWindow* ensureSetPlanner();
    SetPlannerWindow* ensureGraphPlanner();
    ControlBus* bus_;
    AudioEngine* engine_;
    TrackLibrary* library_;
    TransitionStore* store_;
    TransitionRecorder* transitionRecorder_;
    TransitionPlayer* transitionPlayer_;
    MidiEngine* midi_;
    History* history_ = nullptr; // owned (QObject child); load log + panel

    DeckWidget* deckA_ = nullptr;
    DeckWidget* deckB_ = nullptr;
    QWidget* tutorialRegion_ = nullptr;
    DetailWaveformView* detailWave_ = nullptr;
    MixerWidget* mixer_ = nullptr;
    LibraryWidget* libraryWidget_ = nullptr;
    TransitionPanel* transitionPanel_ = nullptr;
    TransitionEditorWindow* transitionEditor_ = nullptr;
    SetRenderWindow* setRenderWindow_ = nullptr;
    SetPlannerWindow* graphPlanner_ = nullptr;
    LiveSetSession* liveSet_ = nullptr;
    QStackedWidget* deckWorkspaces_ = nullptr;
    QComboBox* deckWorkspace_ = nullptr;
    DeckWidget* liveDecks_[2]{};
    LibraryWidget* liveLibrary_ = nullptr;
    DetailWaveformView* liveWave_ = nullptr;
    DeckWidget* visibleDeck(int i) const;
    struct HeldKeyboardPad {
        QPointer<DeckWidget> widget;
        int pad;
        quint32 scanCode, virtualKey;
    };
    QHash<int, HeldKeyboardPad> heldKeyboardPads_;
    void releaseKeyboardPads();
    MixerWidget* liveMixer_ = nullptr;
    void selectWorkspace(bool live);
    void refreshLiveTransitionMarkers();
    QSplitter* lowerWorkspaceSplitter_ = nullptr;
    QSplitter* lowerSplitter_ = nullptr;
    QPushButton* libraryToggleBtn_ = nullptr;
    QLabel* midiLabel_ = nullptr;
    QLabel* rateLabel_ = nullptr;
    QLabel* pickupLabel_ = nullptr;
    QLabel* hardwareSyncLabel_ = nullptr;
    QCheckBox* showHardwareCheck_ = nullptr;
    QPushButton* getHardwareStateBtn_ = nullptr;
    QCheckBox* freezeHardwareCheck_ = nullptr;
    QLabel* liveHardwareSyncLabel_ = nullptr;
    QCheckBox* liveShowHardwareCheck_ = nullptr;
    QPushButton* liveGetHardwareStateBtn_ = nullptr;
    QCheckBox* liveFreezeHardwareCheck_ = nullptr;
    QMenu* audioOutputMenu_ = nullptr;
    QActionGroup* audioOutputGroup_ = nullptr;

    // Master recording (null rec_ = feature hidden).
    MasterRecorder* rec_ = nullptr;
    QPushButton* recBtn_ = nullptr;
    QTimer* recTimer_ = nullptr; // 1 s elapsed-time updates while recording
    QTimer* pickupTimer_ = nullptr;
    QList<PickupFuzzOverlay*> pickupOverlays_;
    bool pickupPulse_ = false;
    QTimer* setupMismatchTimer_ = nullptr;
    QList<SetupMismatchOverlay*> setupMismatchOverlays_;
    QList<ControlEvent> setupMismatchControls_;
    QList<double> setupMismatchFractions_;
    bool setupMismatchPulse_ = false;
    QList<HardwareGhostOverlay*> hardwareGhostOverlays_;
    QList<TutorialTargetOverlay*> tutorialTargetOverlays_;
    bool hardwareControlsAvailable_ = false;

    // Stem separation (null stems_ = STEMS button stays inert).
    // Results are matched to decks by track fingerprint: a deck whose track
    // swapped while demucs ran simply doesn't match and the result is
    // dropped (the WAV cache keeps it for the next load).
    StemSeparator* stems_ = nullptr;
    DeckWidget* deckWidget(int i) { return i == 0 ? deckA_ : deckB_; }
    QWidget* controlTargetWidget(const ControlEvent& event, bool preparation=false) const;
    double controlDisplayFraction(const ControlEvent& event, bool preparation=false) const;
    double softwareControlValue(const ControlEvent& event) const;
    QString controlValueText(ControlId control, double value) const;
    void updateAudioOutputLabel();
};

} // namespace gvt
