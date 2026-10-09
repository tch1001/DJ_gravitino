// Shared physical geometry for the interactive tutor and offline video.
#pragma once
#include "Flx4TutorialMap.h"
#include <QRectF>
#include <algorithm>
namespace gvt::flx4Surface {
inline QRectF padRect(int deck, int pad)
{
    const qreal startX = deck == 0 ? 158.0 : 758.0;
    return QRectF(startX + (pad % 4) * 49.0,
                  465.0 + (pad / 4) * 42.0, 44.0, 34.0);
}

inline QRectF padModeRect(int deck, int mode)
{
    const qreal startX = deck == 0 ? 158.0 : 758.0;
    return QRectF(startX + mode * 49.0, 431.0, 44.0, 24.0);
}

inline QRectF deckButtonRect(int deck, int slot)
{
    const qreal offset = deck == 0 ? 0.0 : 600.0;
    if (slot == 0)
        return QRectF(offset + 24.0, 44.0, 55.0, 27.0);
    // Match the FLX4 transport stack: CUE is directly above the larger
    // PLAY/PAUSE button, rather than beside it.
    if (slot == 1)
        return QRectF(offset + 102.0, 470.0, 44.0, 44.0);
    return QRectF(offset + 97.0, 520.0, 54.0, 54.0);
}

inline QRectF shiftButtonRect(int deck)
{
    const qreal offset = deck == 0 ? 0.0 : 600.0;
    return QRectF(offset + 110.0, 440.0, 28.0, 24.0);
}

inline QRectF loopButtonRect(int deck, int slot)
{
    const qreal start = deck == 0 ? 88.0 : 688.0;
    return QRectF(start + slot * 52.0, 44.0, 47.0, 27.0);
}

inline qreal channelX(int deck) { return deck == 0 ? 414.0 : 536.0; }

inline QRectF targetRect(const Flx4TutorialMapping& mapping, int deck) {
    const qreal chX = channelX(std::clamp(deck, 0, 1));
    switch (mapping.surface) {
    case Flx4SurfaceControl::PlayPause:     return deckButtonRect(deck, 2);
    case Flx4SurfaceControl::Cue:           return deckButtonRect(deck, 1);
    case Flx4SurfaceControl::Sync:          return deckButtonRect(deck, 0);
    case Flx4SurfaceControl::Load:
        return QRectF(deck == 0 ? 378.0 : 536.0, 31.0, 54.0, 24.0);
    case Flx4SurfaceControl::PerformancePad:return padRect(deck, mapping.pad);
    case Flx4SurfaceControl::LoopIn:
    case Flx4SurfaceControl::LoopHalve:     return loopButtonRect(deck, 0);
    case Flx4SurfaceControl::LoopOut:
    case Flx4SurfaceControl::LoopDouble:    return loopButtonRect(deck, 1);
    case Flx4SurfaceControl::FourBeatExit:  return loopButtonRect(deck, 2);
    case Flx4SurfaceControl::TempoFader:
        return QRectF(deck == 0 ? 24.0 : 956.0, 143.0, 25.0, 246.0);
    case Flx4SurfaceControl::JogWheel:
        return QRectF(deck == 0 ? 82.0 : 682.0, 145.0, 220.0, 220.0);
    case Flx4SurfaceControl::ChannelFader:
        return QRectF(chX - 13.0, 429.0, 26.0, 112.0);
    case Flx4SurfaceControl::Trim:          return QRectF(chX - 16.0, 148.0, 32.0, 32.0);
    case Flx4SurfaceControl::EqHigh:        return QRectF(chX - 16.0, 198.0, 32.0, 32.0);
    case Flx4SurfaceControl::EqMid:         return QRectF(chX - 16.0, 248.0, 32.0, 32.0);
    case Flx4SurfaceControl::EqLow:         return QRectF(chX - 16.0, 298.0, 32.0, 32.0);
    case Flx4SurfaceControl::Filter:        return QRectF(chX - 17.0, 348.0, 34.0, 34.0);
    case Flx4SurfaceControl::Crossfader:    return QRectF(405.0, 556.0, 140.0, 27.0);
    case Flx4SurfaceControl::ChannelCue:    return QRectF(chX - 23.0, 397.0, 46.0, 22.0);
    case Flx4SurfaceControl::MasterCue:     return QRectF(462.0, 124.0, 56.0, 22.0);
    case Flx4SurfaceControl::HeadphoneMix:  return QRectF(474.0, 160.0, 36.0, 36.0);
    case Flx4SurfaceControl::BeatFxSelect:  return QRectF(570.0, 160.0, 62.0, 23.0);
    case Flx4SurfaceControl::BeatFxOn:      return QRectF(570.0, 301.0, 62.0, 24.0);
    case Flx4SurfaceControl::BeatFxWet:     return QRectF(583.0, 339.0, 36.0, 36.0);
    case Flx4SurfaceControl::BeatFxBeats:   return QRectF(570.0, 195.0, 62.0, 24.0);
    }
    return {};
}
}
