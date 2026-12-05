// Independent live decks and automatic queue scheduler.
#pragma once
#include "SetRenderer.h"
#include "TransitionEngine.h"
#include "../audio/AudioEngine.h"
#include <QFutureWatcher>
#include <QTimer>
#include <QThreadPool>

namespace gvt {
// Live playback also supports one explicitly chosen song without a transition.
SetRenderPlan planLiveSet(const SetRenderRequest&);
class LiveSetSession final : public QObject, public AudioPreviewSource {
    Q_OBJECT
public:
    explicit LiveSetSession(AudioEngine* output, QObject* parent=nullptr);
    ~LiveSetSession() override;
    bool start(const SetRenderRequest&, QString* error, double fadeInSeconds=0, bool silent=false);
    bool startAt(const SetRenderRequest&, int row, bool transition, QString* error, bool incoming=false, double fadeInSeconds=0, bool silent=false);
    void fadeOut(double seconds=3); // fade the live output to silence, then stop
    // Track replacement also cancels any pending decode/entry; mixer and
    // transport takeover can retain the queued transition for a fresh crossing.
    void takeControl(bool keepQueuedTransition=true);
    bool automatic() const { return phase_.load()!=Phase::Manual; }
    int currentRow() const { return int(edge_); }
    int currentDeck() const { return outgoing_; }
    bool append(const SetRenderRequest&, QString* error);
    bool updateUpcoming(const SetRenderRequest&, QString* error, bool requireSeamless=false);
    int lockedTransitions() const;
    // Distinguish changes by another planning surface from decoder revisions.
    quint64 scheduleRevision() const { return scheduleRevision_; }
    bool decodePending() const { return decoderActive_; }
    bool fadesBefore(int row) const;
    ControlBus* liveBus() { return &liveBus_; }
    AudioEngine* liveEngine() { return &liveEngine_; }
    void pause(bool paused);
    void stop(); // stays in protected preparation routing (silent MASTER)
    bool leave(QString* error); // explicit return, requires stopped prep
    bool protectedRouting() const;
    AudioEngine* outputEngine() const { return output_; }
    bool running() const { return running_; }
    int acceptedTransitions() const { return acceptedTransitions_; }
    bool paused() const { return paused_.load(); }
    double elapsedSeconds() const;
    double bufferedSeconds() const;
    QString status() const;
    QString transitionStatus() const;
    QJsonObject diagnosticState() const;
    const GvtFile* currentTransition() const;
    TrackDataPtr transitionTrack(int deck) const;
    void read(float*, int) noexcept override;
signals:
    void changed();
    void tracksChanged(int deck);
    void transitionMarkersChanged();
    void routingChanged(bool active);
    void appendFinished(bool accepted, const QString& message);
    void diagnosticEvent(const QString& event);
private:
    enum class Phase { Loading, Solo, Transition, FadeTail, Final, Manual, Stopped };
    struct Decoded {
        TrackDataPtr tracks[2];
        StemSetPtr stems[2];
        size_t indices[2]{};
        int decks[2]{};
        QString error;
        int count=0;
        quint64 revision=0;
    };
    void tick();
    void requestLoad(bool restart);
    void finishTransition();
    void beginSolo();
    void armEntry(bool enabled);
    void startTransition();
    void fail(const QString& error);
    bool validateRecipes(const SetRenderRequest&, QString* error) const;
    AudioEngine* output_;
    ControlBus liveBus_;
    AudioEngine liveEngine_;
    TransitionPlayer livePlayer_;
    SetRenderRequest request_, pendingRequest_;
    bool pendingStart_=false, pendingTransition_=false, pendingIncoming_=false;
    int pendingRow_=0;
    double pendingFadeInSeconds_=0;
    bool pendingSilent_=false, silentStart_=false;
    SetRenderPlan plan_;
    std::vector<bool> performedFades_;
    size_t edge_=0, initialTrackIndex_=0;
    int outgoing_=0;
    int acceptedTransitions_=0;
    bool running_=false, restartLoading_=false, decoderActive_=false;
    bool nextReady_=false, startTransition_=false;
    quint64 revision_=0;
    quint64 scheduleRevision_=0;
    QString resultMessage_;
    QString fadeReason_;
    std::atomic<bool> paused_{true}, buffering_{false};
    std::atomic<Phase> phase_{Phase::Stopped};
    std::atomic<uint64_t> playedFrames_{0}, fadeInFrames_{0};
    std::atomic<uint64_t> fadeInTotalFrames_{3*kSampleRate}, fadeOutFrames_{0}, fadeOutTotalFrames_{0};
    std::atomic<bool> fadeOutComplete_{false};
    double startingFadeInSeconds_=0;
    std::atomic<double> transitionBeat_{0}, sourceEndSeconds_{0}, soloGateSeconds_{-1};
    // Only a forward audio render crossing the entry sets this latch. Seeking
    // beyond it is not a level-trigger, and rewinding allows another crossing.
    std::atomic<bool> entryEnabled_{false}, entryCrossed_{false};
    std::atomic<int> audioOutgoing_{0};
    double soloStartSeconds_=0, soloStartBpm_=120, soloDuration_=0;
    SetEqValues soloStartEq_{.5,.5,.5};
    QFutureWatcher<Decoded> decoder_;
    QThreadPool decodePool_;
    QTimer timer_;
};
}
