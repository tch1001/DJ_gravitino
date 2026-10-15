// A replacement may have a different intro/outro length; protect the audio
// actually used by each bound transition instead of comparing whole songs.
#include "AudioAlignment.h"
#include "TrackLibrary.h"
#include "../transitions/TransitionTransportTrace.h"
#include <limits>

namespace gvt {
AudioAlignmentCoverage transitionAudioCoverage(const GvtFile& file, bool outgoing,
                                               const TrackData& reference)
{
    AudioAlignmentCoverage coverage;
    const auto fail = [&](const QString& reason) {
        coverage.error = QStringLiteral("Cannot check \"%1\": %2").arg(file.name, reason);
        return coverage;
    };
    double last = 0;
    for (const auto& event : file.events)
        if (transitionEventIsExecutable(event)) last = std::max(last, event.beat);
    if (file.tonePlay && file.tonePlay->enabled)
        last = std::max(last, tonePlayEndBeat(*file.tonePlay));
    const double end = file.endBeat.value_or(last + 1.0);
    // Bound derived UI work, including the trace's per-step tempo lookup.
    if (!std::isfinite(end) || end < 0 || end > 16384 ||
        end * 64 * std::max(size_t(1), file.events.size()) > 100000000)
        return fail(QStringLiteral("timeline is too large to verify safely during alignment."));
    if (!file.unsupportedRequirements.isEmpty())
        return fail(QStringLiteral("unsupported required transition capabilities."));

    // The trace only needs metadata; never copy/decode the original's PCM.
    auto from = std::make_shared<TrackData>();
    auto to = std::make_shared<TrackData>();
    from->bpm = outgoing ? reference.bpm : file.from.bpm;
    to->bpm = outgoing ? file.to.bpm : reference.bpm;
    std::vector<GvtEvent> resolved;
    QString error;
    if (!resolveTransitionPlaybackEvents(file, from, to, resolved, &error))
        return fail(error);
    const auto trace = buildTransitionTransportTrace(file, from, to, end);
    const auto role = outgoing ? Role::FromDeck : Role::ToDeck;
    AudioAlignmentUse use{file.name, outgoing,
        std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    const auto include = [&](double firstBeat, double lastBeat) {
        double first = reference.secAtCanonicalBeat(std::min(firstBeat, lastBeat));
        double last = reference.secAtCanonicalBeat(std::max(firstBeat, lastBeat));
        if (!std::isfinite(first) || !std::isfinite(last)) return false;
        // Existing EOF silence is not missing audio. Require all audio that
        // the ORIGINAL could supply, but don't invent audio past its bounds.
        first = std::max(0.0, first);
        last = std::min(reference.durationSec, last);
        if (last >= first) {
            use.firstSeconds = std::min(use.firstSeconds, first);
            use.lastSeconds = std::max(use.lastSeconds, last);
        }
        return true;
    };
    for (const auto& span : trace.spans(role)) {
        if (!span.audible) continue; // paused setup/unused pad definitions aren't audio
        if (!include(span.sourceStartBeat, span.sourceEndBeat))
            return fail(QStringLiteral("non-finite source position."));
    }
    // A sampler reads outside the deck's current transport position too.
    if (outgoing && file.tonePlay && file.tonePlay->enabled)
        if (!include(file.tonePlay->sourceStartBeat, file.tonePlay->sourceEndBeat))
            return fail(QStringLiteral("non-finite tone-play slice."));
    if (std::isfinite(use.firstSeconds)) coverage.uses.push_back(use);
    return coverage;
}

AudioAlignmentCoverage audioAlignmentCoverage(const TrackData& reference,
                                              const TransitionStore& transitions)
{
    AudioAlignmentCoverage result;
    for (const auto& file : transitions.all()) {
        if (file.sourceFormat != TransitionSourceFormat::PortableYaml) continue;
        for (bool outgoing : {true, false}) {
            if (!transitions.matchesEndpoint(file, outgoing, reference)) continue;
            auto next = transitionAudioCoverage(file, outgoing, reference);
            if (!next.error.isEmpty()) { result.error = next.error; return result; }
            result.uses.insert(result.uses.end(), next.uses.begin(), next.uses.end());
        }
    }
    return result;
}

bool validateAudioAlignmentCoverage(const AudioAlignmentCoverage& coverage,
                                    const AudioAlignment& alignment,
                                    double duration, QString* error)
{
    const auto fail = [error](const QString& message) {
        if (error) *error = message;
        return false;
    };
    if (error) error->clear();
    if (!coverage.error.isEmpty()) return fail(coverage.error);
    const double offset = alignment.replacementSeconds - alignment.referenceSeconds;
    if (!std::isfinite(offset) || !std::isfinite(duration) || duration <= 0)
        return fail(QStringLiteral("Invalid replacement audio range."));
    // UI landmarks round to six decimals; allow at most one decoded frame.
    constexpr double tolerance = 1.0 / kSampleRate;
    for (const auto& use : coverage.uses) {
        const double first = use.firstSeconds + offset, last = use.lastSeconds + offset;
        if (!std::isfinite(first) || !std::isfinite(last) ||
            first < -tolerance || last > duration + tolerance)
            return fail(QStringLiteral("\"%1\" (%2) needs replacement audio from %3 to %4 s, "
                "but this file covers 0 to %5 s. Adjust the alignment or choose a file containing that section. "
                "No alignment has been saved.")
                .arg(use.transitionName, use.outgoing ? QStringLiteral("outgoing") : QStringLiteral("incoming"))
                .arg(first, 0, 'f', 3).arg(last, 0, 'f', 3).arg(duration, 0, 'f', 3));
    }
    return true;
}
} // namespace gvt
