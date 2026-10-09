// Keeps expensive endpoint matching out of table painting/searching. The GUI
// drains this deduplicated work queue in short, yielding batches; progress-only
// changes reuse existing matches and never enqueue identity work.
#pragma once

#include <array>
#include <deque>
#include <vector>

namespace gvt::detail {

class TransitionStatusCache {
public:
    enum class Match { Pending, No, Yes };
    struct Row {
        std::array<std::vector<Match>, 2> endpoints;
        bool dirty = true;
    };

    void reset(int transitions, int tracks)
    {
        pending_.clear();
        rows_.assign(transitions, {});
        tracks_ = tracks;
        for (int edge = 0; edge < transitions; ++edge) {
            for (int side = 0; side < 2; ++side) {
                rows_[edge].endpoints[side].assign(tracks, Match::Pending);
                for (int track = 0; track < tracks; ++track)
                    pending_.push_back({edge, side, track});
            }
        }
    }

    void appendTracks(int count)
    {
        if (count <= tracks_) return;
        for (int edge = 0; edge < static_cast<int>(rows_.size()); ++edge) {
            rows_[edge].dirty = true;
            for (int side = 0; side < 2; ++side) {
                rows_[edge].endpoints[side].resize(count, Match::Pending);
                for (int track = tracks_; track < count; ++track)
                    pending_.push_back({edge, side, track});
            }
        }
        tracks_ = count;
    }

    void invalidateTrack(int track)
    {
        for (int edge = 0; edge < static_cast<int>(rows_.size()); ++edge)
            for (int side = 0; side < 2; ++side)
                invalidate(edge, side, track);
    }

    void invalidateEndpoint(int edge, int side)
    {
        for (int track = 0; track < tracks_; ++track)
            invalidate(edge, side, track);
    }

    void progressChanged(int track)
    {
        for (auto& row : rows_)
            for (const auto& side : row.endpoints)
                if (side[track] == Match::Yes) row.dirty = true;
    }

    bool hasPending() const { return !pending_.empty(); }
    const Row& row(int edge) const { return rows_[edge]; }

    // Return one dirty row at a time so the caller can compare its cached text
    // before notifying the view. Reading the model never invokes the matcher.
    bool takeDirty(int edge)
    {
        const bool dirty = rows_[edge].dirty;
        rows_[edge].dirty = false;
        return dirty;
    }

    template<class Matcher> void processOne(Matcher&& matches)
    {
        if (pending_.empty()) return;
        const auto job = pending_.front();
        pending_.pop_front();
        rows_[job.edge].endpoints[job.side][job.track] =
            matches(job.edge, job.side == 0, job.track) ? Match::Yes : Match::No;
        rows_[job.edge].dirty = true;
    }

private:
    void invalidate(int edge, int side, int track)
    {
        auto& match = rows_[edge].endpoints[side][track];
        if (match == Match::Pending) return;
        match = Match::Pending;
        rows_[edge].dirty = true;
        pending_.push_back({edge, side, track});
    }

    struct Job { int edge, side, track; };
    int tracks_ = 0;
    std::vector<Row> rows_;
    std::deque<Job> pending_;
};

} // namespace gvt::detail
