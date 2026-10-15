// PINNED INTERFACE — see docs/ARCHITECTURE.md before changing.
#pragma once
#include <QList>
#include <QObject>
#include <array>
#include <atomic>
#include <memory>
#include "../analysis/TrackData.h"
#include "../control/ControlBus.h"

namespace gvt {
struct TonePlayPattern;
namespace detail { struct AudioDeviceTestAccess; }

constexpr int kNumDecks = 2;

struct AudioOutputDevice {
    QString name;
    bool isDefault = false;
};

// Realtime-safe stereo source used by editor audition and the protected queue.
// The audio callback calls read() only while the corresponding lease is held. The
// implementation must not allocate, lock, or block and must always fill the
// requested frames (silence is acceptable on underrun).
class AudioPreviewSource {
public:
    virtual ~AudioPreviewSource() = default;
    virtual void read(float* interleavedStereo, int frames) noexcept = 0;
};

// Per-deck realtime state. Parameters are atomics written from the GUI thread,
// read by the audio thread. Implementation details live in Deck.cpp.
class Deck {
public:
    Deck();
    ~Deck();

    // GUI thread
    void loadTrack(TrackDataPtr t);          // stops, rewinds, swaps track
    TrackDataPtr track() const;              // may be null
    void play(); void stop();
    bool previewActive() const;              // CUE/hot-cue held without PLAY latch
    void handleCue(bool pressed);           // press/hold-preview/release semantics
    void handleHotCue(int i, bool pressed); // hold: play; release: stop + return
    void setTransitionCues(const std::array<double, 8>& seconds);
    void setTransitionPerformanceSlots(
        const std::array<double, 8>& startSeconds,
        const std::array<double, 8>& endSeconds);
    void clearTransitionCues();
    void handleTransitionCue(int i, bool pressed);
    void handleSavedLoop(int i, bool pressed); // same hold/PLAY-latch contract
    void cueJump();                         // jump to the stored deck cue point
    void setHotCue(int i);                   // store current pos
    void jumpHotCue(int i);                  // jump if set
    void nudge(double ticks);                // transient tempo bend from jog
    void beginScratch();                     // suspend transport while top held
    void scratch(double ticks);              // signed audible platter motion
    void endScratch();                       // restore pre-touch play state
    void updateBeatGrid(double bpm, double firstBeatSec); // live regrid

    // Per-deck Quantize. When enabled, hot cues and manual loop IN/OUT resolve
    // to playable whole beats on the track grid.
    std::atomic<bool> quantizeHotCues { true };

    // Loops (all GUI thread; manual IN/OUT use whole-beat snapping only while
    // Quantize is enabled; audio wraps [loopStartSec, loopEndSec)).
    void loopAuto(double beats);             // start N-beat loop at current beat
    void loopIn();                           // set/replace loop start (pending)
    void loopOut();                          // set end + activate (after loopIn)
    void loopExit();                         // deactivate, keep stored bounds
    void loopHalve(); void loopDouble();     // resize active loop (min 1/8 beat)
    bool armSavedLoop(double startSec, double endSec); // no seek; loop on arrival
    bool activateSavedLoop(double startSec, double endSec);
    bool retriggerSavedLoop(double startSec, double endSec); // jump to IN + play
    void beatJump(double beats);             // signed, beat-aligned jump
    std::atomic<double> loopStartSec { -1.0 };
    std::atomic<double> loopEndSec   { -1.0 };
    std::atomic<bool>   loopActive   { false };

    // DJ filter knob: 0.5 = off, <0.5 sweeps a low-pass down,
    // >0.5 sweeps a high-pass up. Processed after EQ in render.
    std::atomic<float> filter { 0.5f };

    // Per-deck FX insert (post-filter, pre-fader). See ControlId::Fx*.
    std::atomic<int>    fxType  { 0 };     // 0 echo, 1 reverb, 2 flanger
    std::atomic<bool>   fxOn    { false };
    std::atomic<float>  fxWet   { 0.5f };
    std::atomic<double> fxBeats { 0.5 };   // echo delay / flanger period

    // Stems: attach/detach separated stems for the CURRENT track (GUI thread;
    // same safe-swap discipline as loadTrack; loadTrack detaches). While
    // attached and any level < ~0.99, render mixes the four stem buffers
    // (int16 -> float) instead of TrackData::pcm.
    void attachStems(StemSetPtr stems);
    bool stemsAttached() const;
    StemSetPtr preparedStems() const; // GUI thread only; retains immutable source for sampler preparation
    std::atomic<float> stemVocals { 1.0f }, stemMelody { 1.0f },
                       stemBass   { 1.0f }, stemDrums  { 1.0f };

    std::atomic<double> tempoRatio { 1.0 };  // 1.0 = native
    std::atomic<double> tempoRange { 0.08 }; // Serato-style ±8/16/50%
    // Key lock: time-stretch at tempoRatio while retaining the source pitch.
    // Scratching remains direct/vinyl-like regardless of this preference.
    std::atomic<bool>   preservePitch { false };
    std::atomic<float>  fader      { 1.0f };
    std::atomic<float>  trim       { 0.5f };
    std::atomic<float>  eqLow      { 0.5f }, eqMid { 0.5f }, eqHigh { 0.5f };
    // Post-EQ/filter/FX, pre-channel-fader peak envelope for the FLX4's
    // five-segment channel level meter.
    std::atomic<float>  channelLevel { 0.0f };
    std::atomic<bool>   playing    { false };
    std::atomic<double> cuePointSec { -1.0 };

    // Audio thread: render `frames` of post-fader stereo into out (add nothing,
    // overwrite). Advances position.
    void render(float* out, int frames, float* preFaderOut = nullptr);

    // Position introspection (any thread).
    double positionSec() const;
    // Cumulative source time wrapped by committed forward audio renders.
    // Seeks/scratches do not advance it. Read before positionSec() to detect
    // a loop crossing that occurred entirely between scheduler polls.
    double loopWrappedSeconds() const;
    void   seekSec(double sec);
    double beatPosition() const;             // beats via track beatgrid; 0 if no track
    double effectiveBpm() const;             // track bpm * tempoRatio; 0 if no track

private:
    void startPlayback(bool latchPreview);
    struct Impl; std::unique_ptr<Impl> impl_;
};

// Owns the miniaudio device and the two decks; applies ControlBus events.
class AudioEngine : public QObject {
    Q_OBJECT
public:
    explicit AudioEngine(ControlBus* bus, QObject* parent = nullptr);
    ~AudioEngine();

    // Start realtime output. An empty preference means the macOS system
    // default. Selecting the FLX4 by name enables its four-channel routing.
    bool start(QString* error);
    bool start(const QString& preferredOutputName, QString* error);
    // Live device switch. Deck transport is preserved while CoreAudio is
    // briefly stopped and reopened. On failure the previous output is restored
    // when possible.
    bool switchOutputDevice(const QString& preferredOutputName, QString* error);
    // GUI-thread hot-plug check; also called by an internal one-second timer.
    // Explicit missing outputs wait for reconnection, never switch to speakers.
    void refreshOutputDevices();
    void stopDevice();

    Deck& deck(int i);
    std::atomic<float> crossfader { 0.5f };  // startup center; 0 = A, 1 = B
    std::atomic<bool> crossfaderEnabled { false }; // bypass = fixed centered gains
    std::atomic<bool> headphoneCue[kNumDecks] {}; // channel PFL selection
    std::atomic<bool> masterCue { false };        // master in headphone bus
    std::atomic<float> headphoneMix { 0.0f };     // 0 = CUE, 1 = MASTER

    bool headphoneOutputAvailable() const;
    // Preparation/cue: empty = automatic FLX4, "__muted__" = mute,
    // "__master__" = share the current main output. A matching named device
    // also shares that stream. Shared audition is audible with the live queue.
    // With no channel CUE selected, this output carries the full preparation
    // mix independently of the live-program lease. Ordinary MASTER playback
    // and recording remain unchanged when no live program owns MASTER.
    bool switchPreparationOutput(const QString& preferredName, QString* error = nullptr);
    QString preparationOutputPreference() const;
    QString preparationOutputName() const;
    bool preparationSharesMaster() const;
    float headphoneSignalLevel() const;
    // Diagnostic routed to the selected preparation output, including main
    // when explicitly shared. Excluded from transition/master recordings.
    void startHeadphoneTest(int milliseconds = 2000);
    QString outputDeviceName() const;
    QString outputDevicePreference() const;
    QList<AudioOutputDevice> availableOutputDevices(QString* error = nullptr);

    // Offline mode for --selftest: instead of a live device, render `frames`
    // through the exact same mix path into an interleaved stereo buffer.
    void renderOffline(float* out, int frames);
    // GUI-only immutable sampler preparation. Arm/stop through ControlBus.
    bool prepareTonePlay(const TonePlayPattern&, int outgoingDeck,
                         double sourceStartSec, double sourceEndSec,
                         double anchorSec, QString* error);
    void clearTonePlay();
    double tonePlayBeat() const;
    // Test/diagnostic path: interleaved MASTER L/R, PHONES L/R.
    void renderOfflineFourChannel(float* out, int frames);

    // Temporarily route a private editor graph to the preparation output and,
    // unless a live program owns MASTER, to MASTER as well. Neither route
    // advances/mutates the prep decks.
    // Only one editor source may hold this lease. release()
    // waits for an in-flight callback before the source may be destroyed.
    bool acquireExclusivePreview(AudioPreviewSource* source,
                                 QString* error = nullptr);
    void releaseExclusivePreview(AudioPreviewSource* source);
    bool exclusivePreviewActive() const;

    // Queue audio owns the recorded program bus. Preparation/editor audition
    // uses its chosen output; explicitly shared mode sums it into the physical
    // main output after the recording tap. Losing a separate cue device mutes
    // preparation and never implicitly switches to shared output.
    bool acquireLiveProgram(AudioPreviewSource* source, QString* error = nullptr);
    bool releaseLiveProgram(AudioPreviewSource* source, QString* error = nullptr);
    bool liveProgramActive() const;
    // Owner shutdown only: stop device/recovery, detach and drain regardless
    // of prep transport. Never use this as the user-facing return-to-MASTER.
    void shutdownLiveProgram(AudioPreviewSource* source);

    // Master-output tap (set/cleared from the GUI thread; the audio thread
    // calls tap->feed(interleavedStereo, frames) after the limiter when set).
    // MasterRecorder::feed is RT-safe (lock-free ring). See MasterRecorder.h.
    std::atomic<class MasterRecorder*> masterTap { nullptr };

    // Called by ControlBus subscription (wired in constructor): applies any
    // ControlEvent to engine state. Replay/MIDI/UI all land here.
    void applyEvent(const ControlEvent& e, Origin origin);

signals:
    void outputDeviceChanged(const QString& name, bool headphoneOutputAvailable);

private:
    friend struct detail::AudioDeviceTestAccess;
    struct Impl; std::unique_ptr<Impl> impl_;
};

} // namespace gvt
