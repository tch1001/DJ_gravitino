// Isolated editor audio producer. Widgets only observe atomics or enqueue
// commands; the device callback drains PCM and never waits on either thread.
#pragma once
#include "TransitionPlayback.h"
#include <atomic>
#include <memory>

namespace gvt {
class TransitionPreview : public AudioPreviewSource {
public:
    TransitionPreview();
    ~TransitionPreview() override;
    // Caller must release/drain the output lease before prepare/stop/destruction.
    bool prepare(const GvtFile& file, TrackDataPtr outgoing, TrackDataPtr incoming,
                 StemSetPtr outgoingStems, StemSetPtr incomingStems,
                 TransitionPlaybackContext context, double startBeat, QString* error);
    void stop();
    void dispatch(Role role, ControlId control, double value);
    void read(float* output, int frames) noexcept override;
    std::uint64_t underruns() const;
    QString failure() const;

    std::atomic<bool> active {false};
    std::atomic<double> audibleBeat {0}, renderedBeat {0};
    double endBeat = 0; // assigned before prepare returns; GUI-owned thereafter
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace gvt
