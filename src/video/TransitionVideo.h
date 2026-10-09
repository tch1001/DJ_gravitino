// Offline portrait performances: frames and sound follow the same private
// engine clock. Export never owns a live device or changes source user data.
#pragma once
#include "transitions/SetRenderer.h"
#include "midi/Flx4TutorialMap.h"
#include <QImage>

namespace gvt {
struct TransitionVideoOptions {
    int width = 1080;
    int fps = 30;
    double leadInBeats = 8;
    double tailBeats = 8;
    bool showTonePlay = true;
};
struct TransitionVideoDeck {
    double seconds = 0, beat = 0, bpm = 0, fader = 1;
    double tempoRatio = 1, trim = .5;
    std::array<double, 3> eq {0.5, 0.5, 0.5};
    std::array<double, 4> stems {1, 1, 1, 1};
    double filter = .5, wet = .5, fxBeats = .5, level = 0;
    double loopStart = 0, loopEnd = 0, loopBeats = 0;
    int fxType = 0;
    bool playing = false, looping = false, fxOn = false;
};
struct TransitionVideoFrame {
    double seconds = 0, beat = 0;
    std::array<TransitionVideoDeck, 2> decks;
};
// Shared by the action sequence and physical-control countdowns. Unsupported
// actions deliberately have no hardware target; tone notes use the piano.
struct TransitionVideoAction {
    Role role = Role::FromDeck;
    double start = 0, end = 0;
    QString label;
    std::optional<Flx4TutorialMapping> hardware;
    bool tone = false;
    int eventIndex = -1;
};
std::vector<TransitionVideoAction> transitionVideoActions(const GvtFile& file);
// Upcoming cues begin exactly eight beats before the action; continuous moves
// stay highlighted through their end. Instant presses linger for half a beat.
bool transitionVideoActionVisible(const TransitionVideoAction& action, double beat);
struct TransitionVideoResult {
    bool completed = false, cancelled = false;
    QString error, outputPath;
    QJsonObject manifest;
    QImage poster;
};
QString transitionVideoEncoder();
// Deterministic, offscreen vector drawing. No widget or live-deck reads.
QImage drawTransitionVideoFrame(const GvtFile& file,
    const std::array<TrackDataPtr, 2>& tracks, const TransitionVideoFrame& frame,
    const TransitionVideoOptions& options);
// One recipe only. Catalog matching, identity and stems use set-export rules;
// the full-song set layout is NOT used. Existing output files are refused.
TransitionVideoResult renderTransitionVideo(const SetRenderRequest& source,
    const TransitionVideoOptions& options, const QString& output,
    SetRenderProgress progress = {}, SetRenderCancel cancelled = {});
}
