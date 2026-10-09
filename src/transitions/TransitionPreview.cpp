// A dedicated producer owns the complete private engine/player lifetime.
// Musical time advances only with rendered frames, not GUI timer deadlines.
#include "TransitionPreview.h"
#include "TransitionEngine.h"
#include "TransitionPlayerExt.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#ifdef __APPLE__
#include <pthread.h>
#endif

namespace gvt {
namespace {
constexpr std::size_t capacity = 8192;
constexpr int blockFrames = 256;
constexpr std::uint64_t targetFrames = 3072; // 64 ms, independent of GUI stalls
}
struct TransitionPreview::Impl {
    std::array<float, capacity * 2> ring {};
    std::array<double, capacity> beats {};
    std::atomic<std::uint64_t> read {0}, written {0}, underruns {0};
    std::atomic<bool> quit {false}, finished {false};
    std::thread worker;
    mutable std::mutex mutex; // commands/errors only; NEVER used by read()
    std::condition_variable wake;
    std::vector<ControlEvent> commands;
    QString error;
};

TransitionPreview::TransitionPreview() : impl_(std::make_unique<Impl>()) {}
TransitionPreview::~TransitionPreview() { stop(); }
void TransitionPreview::stop()
{
    active.store(false, std::memory_order_release);
    impl_->quit.store(true, std::memory_order_release);
    impl_->wake.notify_one();
    if (impl_->worker.joinable()) impl_->worker.join();
}

bool TransitionPreview::prepare(const GvtFile& file, TrackDataPtr outgoing,
    TrackDataPtr incoming, StemSetPtr outgoingStems, StemSetPtr incomingStems,
    TransitionPlaybackContext context, double startBeat, QString* error)
{
    stop();
    impl_->read = 0; impl_->written = 0; impl_->underruns = 0;
    impl_->quit = false; impl_->finished = false;
    { std::lock_guard lock(impl_->mutex); impl_->commands.clear(); impl_->error.clear(); }
    double last = 0;
    for (const auto& event : file.events) last = std::max(last, event.beat);
    if (file.tonePlay && file.tonePlay->enabled) last = std::max(last, tonePlayEndBeat(*file.tonePlay));
    endBeat = file.endBeat.value_or(last + 1);
    startBeat = std::clamp(startBeat, 0.0, endBeat);
    audibleBeat = startBeat; renderedBeat = startBeat;
    std::promise<QString> ready;
    auto result = ready.get_future();
    impl_->worker = std::thread([this, file, outgoing = std::move(outgoing),
        incoming = std::move(incoming), outgoingStems = std::move(outgoingStems),
        incomingStems = std::move(incomingStems), context = std::move(context),
        startBeat, ready = std::move(ready)]() mutable {
#ifdef __APPLE__
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        bool signalled = false;
        try {
            ControlBus bus;
            AudioEngine engine(&bus);
            TransitionPlayer player(&bus, &engine);
            transitionPlayerUseExternalClock(&player, true);
            engine.deck(0).loadTrack(outgoing);
            engine.deck(1).loadTrack(incoming);
            if (outgoingStems) engine.deck(0).attachStems(outgoingStems);
            if (incomingStems) engine.deck(1).attachStems(incomingStems);
            applyTransitionPlaybackContext(context, bus, engine);
            prepareTransitionSetup(bus, engine, file, 0);
            positionTransitionPerform(engine, file, 0);
            QString armError;
            if (!player.arm(file, 0, true, &armError))
                throw std::runtime_error(armError.toStdString());
            bus.dispatch({0, ControlId::Play, 1.0}, Origin::Replay);
            double beat = 0;
            std::array<float, blockFrames * 2> pcm {};
            // Clip blocks at authored actions and the requested end. This
            // uses the very same player as Perform, not an editor interpreter.
            auto render = [&](double limit, bool enqueue) {
                transitionPlayerAdvanceToBeat(&player, beat);
                const double bpm = engine.deck(0).effectiveBpm() > 0
                    ? engine.deck(0).effectiveBpm() : file.masterBpm;
                if (!std::isfinite(bpm) || bpm <= 0)
                    throw std::runtime_error("Invalid preview beat clock");
                const int frames = transitionRenderFrames(file, beat, bpm, limit, blockFrames);
                engine.renderOffline(pcm.data(), frames);
                const double begin = beat;
                beat += double(frames) / kSampleRate * bpm / 60;
                if (!enqueue) return;
                const auto write = impl_->written.load(std::memory_order_relaxed);
                for (int frame = 0; frame < frames; ++frame) {
                    const auto slot = (write + frame) % capacity;
                    impl_->ring[slot * 2] = pcm[frame * 2];
                    impl_->ring[slot * 2 + 1] = pcm[frame * 2 + 1];
                    impl_->beats[slot] = begin + (beat - begin) * (frame + 1) / frames;
                }
                renderedBeat.store(beat, std::memory_order_release);
                impl_->written.store(write + frames, std::memory_order_release);
            };
            while (beat + 1e-9 < startBeat && !impl_->quit.load()) render(startBeat, false);
            for (;;) {
                std::vector<ControlEvent> commands;
                { std::lock_guard lock(impl_->mutex); commands.swap(impl_->commands); }
                for (const auto& event : commands) bus.dispatch(event, Origin::Ui);
                while (!impl_->quit.load(std::memory_order_acquire) && beat < endBeat &&
                       impl_->written.load(std::memory_order_relaxed) -
                           impl_->read.load(std::memory_order_acquire) < targetFrames)
                    render(endBeat, true);
                if (beat >= endBeat) impl_->finished.store(true, std::memory_order_release);
                if (!signalled) {
                    active.store(impl_->written.load() > 0, std::memory_order_release);
                    ready.set_value({}); signalled = true;
                }
                if (impl_->quit.load() || beat >= endBeat) break;
                std::unique_lock lock(impl_->mutex);
                impl_->wake.wait_for(lock, std::chrono::milliseconds(1), [this] {
                    return impl_->quit.load() || !impl_->commands.empty();
                });
            }
            player.abort();
        } catch (const std::exception& exception) {
            const QString message = QString::fromUtf8(exception.what());
            { std::lock_guard lock(impl_->mutex); impl_->error = message; }
            active.store(false, std::memory_order_release);
            if (!signalled) ready.set_value(message);
        }
    });
    const QString message = result.get();
    if (!message.isEmpty()) { if (error) *error = message; stop(); return false; }
    return true;
}

void TransitionPreview::dispatch(Role role, ControlId control, double value)
{
    if (control == ControlId::Crossfader || !std::isfinite(value)) return;
    { std::lock_guard lock(impl_->mutex);
      impl_->commands.push_back({role == Role::FromDeck ? 0 : 1, control, value}); }
    impl_->wake.notify_one();
}
void TransitionPreview::read(float* output, int frames) noexcept
{
    if (!output || frames <= 0) return;
    std::fill_n(output, std::size_t(frames) * 2, 0.0f);
    if (!active.load(std::memory_order_acquire)) return;
    const auto read = impl_->read.load(std::memory_order_relaxed);
    const auto write = impl_->written.load(std::memory_order_acquire);
    const int count = int(std::min<std::uint64_t>(write - read, frames));
    for (int frame = 0; frame < count; ++frame) {
        const auto slot = (read + frame) % capacity;
        output[frame * 2] = impl_->ring[slot * 2];
        output[frame * 2 + 1] = impl_->ring[slot * 2 + 1];
    }
    if (count) audibleBeat.store(impl_->beats[(read + count - 1) % capacity], std::memory_order_release);
    impl_->read.store(read + count, std::memory_order_release);
    const bool finished = impl_->finished.load(std::memory_order_acquire);
    if (count < frames && !finished) impl_->underruns.fetch_add(1, std::memory_order_relaxed);
    if (finished && read + count == impl_->written.load(std::memory_order_acquire))
        active.store(false, std::memory_order_release);
}
std::uint64_t TransitionPreview::underruns() const { return impl_->underruns.load(); }
QString TransitionPreview::failure() const { std::lock_guard lock(impl_->mutex); return impl_->error; }
} // namespace gvt
