// A portable, non-destructive sampler phrase. Source coordinates are canonical
// song beats; piano-roll coordinates are beats on the transition timeline.
#pragma once
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <optional>
#include <vector>

namespace gvt {
struct TonePlayNote {
    double beat = 0.0, duration = 0.5;
    int pitch = 60;
    double velocity = 0.8;
    QJsonObject extraYaml;
};
// Continuous motion in semitone space, independent of foreground note gates.
struct TonePlayPitchGlide {
    int toPitch = 60;
    double duration = 4;
    QJsonObject extraYaml;
    double delay = 0; // transition beats at the original held pitch before rising/falling
    bool smooth = false; // eased arrival/departure; omitted for legacy linear glides
};
// A single continuous background voice, independent of the foreground notes.
// Only the steady vowel region repeats; deck transport and the slice are untouched.
struct TonePlaySustain {
    bool enabled = true;
    double beat = 0, duration = 8;
    double loopStartBeat = 0, loopEndBeat = .25;
    int pitch = 60;
    double gain = .3;
    double crossfadeMs = 15, attackMs = 50, releaseMs = 150;
    QJsonObject extraYaml;
    std::optional<TonePlayPitchGlide> pitchGlide;
    // Continue the isolated vocal at this canonical source frame before wrapping
    // the vowel. No consonant restart; the initial pitch must be native (root).
    std::optional<double> continueVocalFromBeat;
};
// Parallel, foreground-only sends preserve the dry attacks and the held vowel.
struct TonePlayEffects {
    bool enabled = true;
    double echo = .06, reverb = .10, echoBeats = .25, tailBeats = 4;
    double sustainDucking = 0;
    QJsonObject extraYaml;
};
// A separate sampler-bus insert: includes held voice, short notes and their tails.
// Times are transition beats; cutoff moves logarithmically, then stays at toHz.
struct TonePlayFilter {
    bool enabled = true, highPass = true;
    double beat = 0, duration = 4, fromHz = 20, toHz = 6000;
    QJsonObject extraYaml;
};
struct TonePlayPattern {
    bool enabled = true;
    double sourceStartBeat = 0.0, sourceEndBeat = 0.5;
    int rootNote = 60;
    double gain = 0.7;
    bool replaceOutgoing = false;
    std::vector<TonePlayNote> notes;
    QJsonObject extraYaml;
    std::optional<TonePlaySustain> sustain;
    std::optional<TonePlayEffects> effects;
    bool vocalsOnly = false; // source_stem: vocals; absent/full_mix retains original sampler sound
    std::optional<TonePlayFilter> filter;
};
bool validateTonePlay(const TonePlayPattern &, QString *error);
bool parseTonePlay(const QJsonValue &, std::optional<TonePlayPattern> &, QString *error);
QJsonObject serializeTonePlay(const TonePlayPattern &);
double tonePlayEndBeat(const TonePlayPattern &);
QString tonePlayPitchName(int pitch);
double tonePlaySustainPitch(const TonePlaySustain &, double elapsedBeats);
bool tonePlayNeedsVocalStems(const std::optional<TonePlayPattern> &);
double tonePlayFilterHz(const TonePlayFilter &, double transitionBeat);
} // namespace gvt
