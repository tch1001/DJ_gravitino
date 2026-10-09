// Portable portrait renderer. Audio is rendered once through TransitionPlayer;
// the encoder receives drawings of actual deck snapshots, never wall-clock UI.
#include "TransitionVideo.h"
#include "analysis/AnalysisInternal.h"
#include "audio/RecordingWav.h"
#include "mobile/MobilePackage.h"
#include "transitions/TransitionEventSummary.h"
#include "transitions/TransitionGraph.h"
#include "transitions/TransitionPlayback.h"
#include "transitions/TransitionPlayerExt.h"
#include "midi/Flx4SurfaceLayout.h"
#include "performance/PerformancePads.h"
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace gvt {
namespace {
const QColor pink(255, 92, 150), cyan(69, 227, 230), ink(241, 243, 251), dim(148, 153, 175);
constexpr double pi = 3.14159265358979323846;
QString number(double v, int digits = 1) { return QString::number(v, 'f', digits); }
void text(QPainter& p, QRectF rect, const QString& s, int size, QColor color = ink,
          bool bold = false, int flags = Qt::AlignLeft | Qt::AlignVCenter)
{
    QFont f(QStringLiteral("Helvetica Neue"));
    f.setPixelSize(size); f.setWeight(bold ? QFont::Bold : QFont::Normal);
    p.setFont(f); p.setPen(color);
    if (!(flags & Qt::TextWordWrap))
        p.drawText(rect, flags, QFontMetricsF(f).elidedText(s, Qt::ElideRight, rect.width()));
    else p.drawText(rect, flags, s);
}
void card(QPainter& p, QRectF rect, QColor fill = QColor(25, 28, 44))
{
    p.setPen(QColor(255, 255, 255, 17)); p.setBrush(fill); p.drawRoundedRect(rect, 22, 22);
}
QString controlLabel(ControlId c)
{
    switch (c) {
    case ControlId::Fader: return "Channel fader";
    case ControlId::EqLow: return "Low EQ";
    case ControlId::EqMid: return "Mid EQ";
    case ControlId::EqHigh: return "High EQ";
    case ControlId::StemVocals: return "Vocals";
    case ControlId::StemMelody: return "Melody";
    case ControlId::StemBass: return "Bass";
    case ControlId::StemDrums: return "Drums";
    case ControlId::FxWet: return "FX wet";
    case ControlId::FxOn: return "FX";
    case ControlId::FxBeats: return "FX length";
    case ControlId::Tempo: return "Tempo";
    case ControlId::Trim: return "Trim";
    case ControlId::Filter: return "Filter";
    case ControlId::Jog: return "Jog";
    case ControlId::PlatterScratch: return "Scratch";
    default: return QString::fromUtf8(controlName(c)).replace('_', ' ');
    }
}
QString valueLabel(ControlId c, double v)
{
    if (transitionSummaryIsEq(c)) return std::abs(v - .5) < .0001 ? "neutral" : number(v, 2);
    if (c == ControlId::Tempo) return QString::fromUtf8("×") + number(v, 3);
    if (c == ControlId::FxBeats || c == ControlId::BeatJump || c == ControlId::LoopAuto)
        return number(v, 2) + " beats";
    if (c == ControlId::FxOn || c == ControlId::Quantize) return v >= .5 ? "on" : "off";
    if (c == ControlId::FxType) return QStringList{"Echo", "Reverb", "Flanger"}.value(qRound(v));
    return number(v * 100, 0) + '%';
}
using Action = TransitionVideoAction;
std::optional<Flx4TutorialMapping> hardwareMapping(const GvtEvent& e)
{
    if (e.gestureControl >= ControlId::PerformancePad1 && e.gestureControl <= ControlId::PerformancePad8) {
        constexpr Flx4PadMode modes[]{Flx4PadMode::HotCue, Flx4PadMode::PadFx1,
            Flx4PadMode::BeatJump, Flx4PadMode::Custom, Flx4PadMode::Keyboard,
            Flx4PadMode::PadFx2, Flx4PadMode::BeatLoop, Flx4PadMode::KeyShift, Flx4PadMode::Custom};
        if(e.gesturePadMode<0 || e.gesturePadMode>=int(std::size(modes))) return std::nullopt;
        return Flx4TutorialMapping{Flx4SurfaceControl::PerformancePad,
            int(e.gestureControl)-int(ControlId::PerformancePad1),modes[e.gesturePadMode],false};
    }
    return flx4TutorialMapping(e.control,e.value);
}
std::vector<Action> actions(const GvtFile& file)
{
    std::vector<Action> result;
    std::set<int> launches;
    for (const auto& a : humanTransitionActions(file)) {
        if (a.kind != HumanActionKind::HotCueStart) continue;
        result.push_back({a.role, a.startBeat, a.endBeat,
            QString("Hold cue %1 → play").arg(a.hotCuePad),
            hardwareMapping(file.events[size_t(a.eventIndices.front())]),false,a.eventIndices.front()});
        const int launch=a.eventIndices[1]; const auto& e=file.events[size_t(launch)];
        result.push_back({e.role,e.beat,e.beat,"Latch playback",hardwareMapping(e),false,launch});
        launches.insert(a.eventIndices.begin(), a.eventIndices.end());
    }
    std::map<std::pair<Role, ControlId>, std::pair<double, double>> previous;
    for (int i = 0; i < int(file.events.size()); ++i) {
        const auto& e = file.events[size_t(i)];
        if (!transitionEventIsExecutable(e) || launches.count(i) || e.role == Role::Mixer) continue;
        const bool impulse=e.control==ControlId::BeatJump || e.control==ControlId::LoopAuto ||
            e.control==ControlId::Jog || e.control==ControlId::PlatterScratch;
        if (!controlIsTrigger(e.control) && !impulse) {
            auto [it, inserted] = previous.emplace(std::make_pair(e.role, e.control),
                std::make_pair(0.0, humanTransitionInitialValue(file, e.role, e.control, e.value)));
            const auto [begin, from] = it->second;
            it->second = {e.beat, e.value};
            if (std::abs(from - e.value) < .00001) continue;
            const bool ramp = e.curve != Curve::Step;
            result.push_back({e.role, ramp ? begin : e.beat, e.beat,
                controlLabel(e.control) + (ramp ? "  " + valueLabel(e.control, from) + " → " : " → ") +
                    valueLabel(e.control, e.value), hardwareMapping(e),false,i});
            continue;
        }
        if (!impulse && e.value < .5 && e.control != ControlId::Cue &&
            !humanTransitionIsLaunchCue(e)) continue;
        QString label = controlLabel(e.control);
        if (!e.loopId.isEmpty()) {
            for (const auto& loop : file.transitionLoops) if (loop.id == e.loopId)
                label = "Loop " + number(loop.endTrackBeat - loop.startTrackBeat, 0) + " beats";
        } else if (!e.cueId.isEmpty()) label = e.value >= .5 ? "Press cue" : "Release cue";
        else if (e.control == ControlId::Play) label = "Start track";
        else if (e.control == ControlId::Stop) label = "Stop track";
        else if (e.control == ControlId::LoopExit) label = "Exit loop";
        else if (e.control == ControlId::LoopAuto) label = "Loop " + valueLabel(e.control, e.value);
        else if (e.control == ControlId::BeatJump) label = "Jump " + valueLabel(e.control, e.value);
        result.push_back({e.role, e.beat, e.beat, label,hardwareMapping(e),false,i});
    }
    if(file.tonePlay && file.tonePlay->enabled) {
        for(const auto& n:file.tonePlay->notes)
            result.push_back({Role::FromDeck,n.beat,n.beat+n.duration,
                "Play " + tonePlayPitchName(n.pitch),{},true});
        if(file.tonePlay->sustain && file.tonePlay->sustain->enabled) {
            const auto& h=*file.tonePlay->sustain;
            result.push_back({Role::FromDeck,h.beat,h.beat+h.duration,
                h.pitchGlide ? "Hold vocal + pitch rise" : "Hold vocal",{},true});
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    return result;
}
void waveform(QPainter& p, QRectF rect, const TrackDataPtr& track,
              const TransitionVideoDeck& deck, QColor accent, const GvtFile& file, Role role)
{
    card(p, rect);
    if (!track || track->bpm <= 0) return;
    p.save(); p.setClipRect(rect.adjusted(2, 2, -2, -2));
    const double window = 16 * 60 / track->bpm;
    const double start = deck.seconds - window * .28;
    const auto xAt = [&](double sec) { return rect.left() + (sec - start) / window * rect.width(); };
    const double first = track->canonicalBeatAtSec(start);
    if (deck.looping) {
        const double a = xAt(deck.loopStart), b = xAt(deck.loopEnd);
        p.fillRect(QRectF(a, rect.top(), b - a, rect.height()), QColor(240, 180, 70, 22));
        p.setPen(QPen(QColor(240, 180, 70, 150), 2, Qt::DashLine));
        p.drawLine(QPointF(a, rect.top()), QPointF(a, rect.bottom()));
        p.drawLine(QPointF(b, rect.top()), QPointF(b, rect.bottom()));
    }
    for (int beat = int(std::floor(first)); beat <= int(std::ceil(first + 16)); ++beat) {
        const double x = xAt(track->secAtCanonicalBeat(beat));
        p.setPen(QColor(255, 255, 255, beat % 4 == 0 ? 53 : 17));
        p.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        if (beat % 4 == 0) text(p, {x + 5, rect.top() + 5, 65, 24}, QString::number(beat), 17, dim);
    }
    const std::vector<float>* bands[] = {&track->overviewLow, &track->overviewMid, &track->overviewHigh};
    const QColor colors[] = {accent, QColor(168, 124, 240), QColor(235, 239, 251)};
    for (int x = 0; x < int(rect.width()); x += 3) {
        const double sec = start + x / rect.width() * window;
        if (sec < 0 || sec >= track->durationSec) continue;
        const size_t index = size_t(sec * kSampleRate / 512);
        for (int b = 0; b < 3; ++b) {
            if (index >= bands[b]->size()) continue;
            const double height = std::max(1.0, double((*bands[b])[index]) * (rect.height() - 25));
            auto color = colors[b]; color.setAlpha(deck.playing ? 205 : 75);
            p.fillRect(QRectF(rect.left() + x, rect.center().y() - height / 2, 2, height), color);
        }
    }
    for (const auto& cue : file.transitionCues) if (cue.role == role) {
        const double x = xAt(track->secAtCanonicalBeat(cue.trackBeat));
        p.setPen(QPen(accent, 2)); p.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        text(p, {x + 5, rect.bottom() - 30, 160, 26}, cue.label, 17, accent, true);
    }
    const double playX = rect.left() + rect.width() * .28;
    p.setPen(QPen(ink, 2)); p.drawLine(QPointF(playX, rect.top()), QPointF(playX, rect.bottom()));
    p.restore();
}
const QColor violet(180,139,255), gold(255,199,105);
QColor alpha(QColor c,int a) { c.setAlpha(a); return c; }
void pill(QPainter& p,QRectF r,const QString& label,QColor c,int size=22)
{
    p.setPen(QPen(alpha(c,90),1)); p.setBrush(alpha(c,22)); p.drawRoundedRect(r,10,10);
    text(p,r,label,size,c,true,Qt::AlignCenter);
}
QString padModeLabel(Flx4PadMode m)
{
    switch(m) {
    case Flx4PadMode::HotCue:return "HOT CUE";
    case Flx4PadMode::PadFx1:return "PAD FX1";
    case Flx4PadMode::BeatJump:return "BEAT JUMP";
    case Flx4PadMode::Custom:return "CUSTOM";
    case Flx4PadMode::Keyboard:return "SHIFT · KEYBOARD";
    case Flx4PadMode::PadFx2:return "SHIFT · PAD FX2";
    case Flx4PadMode::BeatLoop:return "SHIFT · BEAT LOOP";
    case Flx4PadMode::KeyShift:return "SHIFT · KEY SHIFT";
    default:return {};
    }
}
QString countdown(const Action& a,double beat)
{
    return beat<a.start-1e-9 ? QString::number(int(std::ceil(a.start-beat-1e-9))) : "NOW";
}
void controller(QPainter& p,QRectF rect,const TransitionVideoFrame& frame,const std::vector<Action>& all)
{
    using namespace flx4Surface;
    card(p,rect);
    p.save(); p.translate(rect.topLeft()); p.scale(rect.width()/1000,rect.height()/620);
    QLinearGradient metal(0,0,0,620); metal.setColorAt(0,QColor(43,47,60)); metal.setColorAt(1,QColor(16,19,28));
    p.setBrush(metal); p.setPen(QPen(QColor(83,89,108),2)); p.drawRoundedRect(QRectF(5,5,990,610),22,22);
    p.setPen(QColor(255,255,255,12)); p.setBrush(QColor(11,14,23)); p.drawRoundedRect(QRectF(357,14,286,584),12,12);
    for(const auto point:{QPointF(17,17),QPointF(983,17),QPointF(17,603),QPointF(983,603)}) {
        p.setBrush(QColor(90,96,111)); p.setPen(Qt::NoPen); p.drawEllipse(point,3,3);
    }
    const auto button=[&](QRectF r,const QString& name,QColor c,bool lit=false,bool round=false) {
        p.setPen(QPen(lit ? alpha(c,190) : QColor(85,91,109),1.5));
        p.setBrush(lit ? alpha(c,35) : QColor(24,27,37));
        if(round) p.drawEllipse(r); else p.drawRoundedRect(r,5,5);
        text(p,r.adjusted(1,0,-1,0),name,8,lit ? c : dim,true,Qt::AlignCenter|Qt::TextWordWrap);
    };
    const auto knob=[&](QPointF c,double v,const QString& label,QColor accent) {
        p.setPen(QPen(QColor(84,90,107),2)); p.setBrush(QColor(28,31,43)); p.drawEllipse(c,15,15);
        const double angle=(135+std::clamp(v,0.0,1.0)*270)*pi/180;
        p.setPen(QPen(accent,3,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(c,c+QPointF(std::cos(angle),std::sin(angle))*11);
        text(p,{c.x()-33,c.y()+18,66,15},label,10,dim,true,Qt::AlignCenter);
    };
    for(int d=0;d<2;++d) {
        const auto& state=frame.decks[size_t(d)]; const QColor accent=d ? cyan:pink;
        const double offset=d ? 600:0, jogX=offset+192;
        text(p,{offset+24,14,95,22},d ? "B / IN" : "A / OUT",16,accent,true);
        button(deckButtonRect(d,0),"BEAT SYNC",accent);
        button({offset+24,76,55,23},"MASTER",accent);
        for(int i=0;i<5;++i) button(loopButtonRect(d,i),QStringList{"IN / ½","OUT / 2×","4 BEAT","CALL ‹","CALL ›"}[i],gold,state.looping && i<3);
        QRadialGradient jog(QPointF(jogX,255),108); jog.setColorAt(0,QColor(52,57,74)); jog.setColorAt(.72,QColor(17,20,29)); jog.setColorAt(1,QColor(66,72,87));
        p.setBrush(jog); p.setPen(QPen(QColor(99,107,129),2)); p.drawEllipse(QPointF(jogX,255),104,104);
        p.setBrush(Qt::NoBrush); p.setPen(QPen(alpha(accent,85),3)); p.drawEllipse(QPointF(jogX,255),94,94);
        for(int r:{42,52,64,76}) {p.setPen(QColor(255,255,255,12)); p.drawEllipse(QPointF(jogX,255),r,r);}
        const double theta=state.seconds*3.49-pi/2;
        p.setPen(QPen(accent,5,Qt::SolidLine,Qt::RoundCap));
        p.drawLine(QPointF(jogX,255)+QPointF(std::cos(theta),std::sin(theta))*79,QPointF(jogX,255)+QPointF(std::cos(theta),std::sin(theta))*94);
        p.setPen(QPen(alpha(accent,160),1.5)); p.setBrush(QColor(16,19,29)); p.drawEllipse(QPointF(jogX,255),37,37);
        text(p,{jogX-35,239,70,30},state.playing ? "▶" : "Ⅱ",25,accent,true,Qt::AlignCenter);
        text(p,{jogX-75,371,150,26},number(state.bpm,1)+" BPM",19,accent,true,Qt::AlignCenter);
        const double tx=d ? 968:36;
        const double tv=std::clamp((state.tempoRatio-.5),0.0,1.0);
        p.setPen(QPen(QColor(75,82,100),5)); p.drawLine(QPointF(tx,153),QPointF(tx,379));
        p.setBrush(QColor(202,207,221)); p.setPen(Qt::NoPen); p.drawRoundedRect(QRectF(tx-9,153+tv*226-9,18,18),3,3);
        text(p,{tx-24,123,48,20},"TEMPO",10,dim,true,Qt::AlignCenter);
        text(p,{tx-24,386,48,16},"±50%",9,dim,false,Qt::AlignCenter);
        Flx4PadMode mode=Flx4PadMode::HotCue;
        for(const auto& a:all) if(a.hardware && a.hardware->padMode!=Flx4PadMode::None &&
            int(a.role==Role::ToDeck)==d && transitionVideoActionVisible(a,frame.beat)) {mode=a.hardware->padMode;break;}
        for(int i=0;i<4;++i) button(padModeRect(d,i),QStringList{"HOT CUE","PAD FX1","JUMP","CUSTOM"}[i],accent,
            i==(mode==Flx4PadMode::HotCue ? 0:mode==Flx4PadMode::PadFx1 ? 1:mode==Flx4PadMode::BeatJump ? 2:3));
        for(int i=0;i<8;++i) button(padRect(d,i),QString::number(i+1),accent);
        button(shiftButtonRect(d),"SHIFT",dim);
        button(deckButtonRect(d,1),"CUE",gold,false,true);
        button(deckButtonRect(d,2),state.playing ? "▶ Ⅱ" : "▶",accent,state.playing,true);
        text(p,{offset+158,557,195,24},padModeLabel(mode),13,accent,true,Qt::AlignCenter);
        const double x=channelX(d);
        knob({x,164},state.trim,"TRIM",accent);
        knob({x,214},state.eq[2],"HIGH",accent); knob({x,264},state.eq[1],"MID",accent);
        knob({x,314},state.eq[0],"LOW",accent); knob({x,365},state.filter,"FILTER",accent);
        button({x-23,397,46,22},"CUE",accent);
        p.setPen(QPen(QColor(79,85,104),5)); p.drawLine(QPointF(x,435),QPointF(x,537));
        const double fy=537-std::clamp(state.fader,0.0,1.0)*102;
        p.setPen(QPen(alpha(accent,110),7)); p.drawLine(QPointF(x,fy),QPointF(x,537));
        p.setBrush(ink); p.setPen(QPen(accent,1)); p.drawRoundedRect(QRectF(x-14,fy-6,28,12),3,3);
        for(int meter=0;meter<8;++meter) {
            const double db=20*std::log10(std::max(.00001,state.level));
            p.fillRect(QRectF(x+(d ? -25:21),529-meter*12,5,8),
                db> -48+meter*6 ? (meter>5 ? gold:cyan) : QColor(41,46,59));
        }
    }
    button({378,31,54,24},"LOAD A",pink); button({536,31,54,24},"LOAD B",cyan);
    knob({484,43},.5,"BROWSE",dim); knob({484,91},.5,"MASTER",dim);
    button({462,124,56,22},"MST CUE",dim); knob({492,178},.5,"CUE / MIX",dim);
    knob({492,225},.5,"PHONES",dim); knob({492,273},.5,"MIC",dim);
    button({459,306,66,22},"SMART CFX",dim); button({459,338,66,22},"SMART FADER",dim);
    p.setPen(QPen(QColor(79,85,104),5)); p.drawLine(QPointF(414,570),QPointF(536,570));
    p.setBrush(ink); p.setPen(Qt::NoPen); p.drawRoundedRect(QRectF(464,562,22,16),3,3);
    text(p,{405,588,140,15},"CROSSFADER",10,dim,true,Qt::AlignCenter);
    int fxDeck=0;
    for(const auto& a:all) if(a.hardware && a.hardware->needsFxAssignment && transitionVideoActionVisible(a,frame.beat)) {fxDeck=a.role==Role::ToDeck ? 1:0;break;}
    const auto& fx=frame.decks[size_t(fxDeck)]; const auto fxColor=fxDeck ? cyan:pink;
    text(p,{562,128,77,26},"BEAT FX",13,dim,true,Qt::AlignCenter);
    button({570,160,62,23},QStringList{"ECHO","REVERB","FLANGER"}.value(fx.fxType),fxColor);
    button({570,195,29,24},"BEAT ‹",dim); button({603,195,29,24},"BEAT ›",dim);
    button({570,231,62,23},"FX CHANNEL",dim);
    button({571,270,28,20},"A",pink,fxDeck==0); button({603,270,28,20},"B",cyan,fxDeck==1);
    button({570,301,62,24},"ON / OFF",fxColor,fx.fxOn); knob({601,355},fx.wet,"DEPTH",fxColor);
    text(p,{567,401,68,35},"DDJ",19,dim,true,Qt::AlignCenter);
    text(p,{567,434,68,35},"FLX4",22,ink,true,Qt::AlignCenter);
    // Physical targets and their countdowns use the tutor's exact geometry.
    std::vector<const Action*> cues;
    for(const auto& a:all) if(a.hardware && transitionVideoActionVisible(a,frame.beat)) cues.push_back(&a);
    std::stable_sort(cues.begin(),cues.end(),[&](auto* a,auto* b){
        const bool aa=frame.beat>=a->start,bb=frame.beat>=b->start;
        if(aa!=bb) return aa; return a->start<b->start;
    });
    std::set<std::tuple<int,int,int>> seen; std::vector<QRectF> badges;
    for(auto* a:cues) {
        const int deck=a->role==Role::ToDeck ? 1:0; const auto& mapping=*a->hardware;
        if(!seen.emplace(deck,int(mapping.surface),mapping.pad).second) continue;
        const auto target=targetRect(mapping,deck); if(target.isEmpty()) continue;
        const auto c=deck ? cyan:pink; const bool now=frame.beat>=a->start;
        const double pulse=.5+.5*std::cos(frame.beat*2*pi);
        p.setBrush(Qt::NoBrush);
        for(int glow=3;glow>0;--glow) {p.setPen(QPen(alpha(c,int((now ? 34:19)+pulse*13)),glow*9));p.drawRoundedRect(target.adjusted(-4,-4,4,4),9,9);}
        p.setPen(QPen(c,now ? 3.5:2)); p.setBrush(alpha(c,now ? 35:12)); p.drawRoundedRect(target.adjusted(-4,-4,4,4),9,9);
        QRectF badge(target.center().x()-28,target.top()-39,56,32);
        badge.moveLeft(std::clamp(badge.left(),10.0,934.0)); badge.moveTop(std::max(8.0,badge.top()));
        for(int tries=0;tries<12;++tries) {
            bool overlap=false;for(const auto& b:badges) if(b.adjusted(-3,-3,3,3).intersects(badge)) {overlap=true;break;}
            if(!overlap) break; badge.translate(badge.center().x()<500 ? -62:62,0);
            if(badge.left()<10 || badge.right()>990) {badge.moveLeft(std::clamp(target.center().x()-28,10.0,934.0));badge.translate(0,-38);}
        }
        badges.push_back(badge);
        p.setPen(QPen(alpha(c,170),1.5));p.drawLine(badge.center(),target.center());
        p.setBrush(now ? c:QColor(17,22,34));p.setPen(QPen(c,1.5));p.drawRoundedRect(badge,8,8);
        text(p,badge,countdown(*a,frame.beat),now ? 18:25,now ? QColor(10,16,24):c,true,Qt::AlignCenter);
    }
    p.restore();
}
void piano(QPainter& p,QRectF rect,const GvtFile& file,double beat)
{
    card(p,rect); if(!file.tonePlay) return; const auto& tone=*file.tonePlay;
    text(p,{rect.x()+24,rect.y()+12,rect.width()-230,32},"TONE PLAY",24,violet,true);
    pill(p,{rect.right()-191,rect.y()+13,167,29},"PIANO / APP",violet,16);
    int low=tone.rootNote-5, high=tone.rootNote+7;
    for(const auto& n:tone.notes) {low=std::min(low,n.pitch-1);high=std::max(high,n.pitch+1);}
    if(tone.sustain) {low=std::min(low,tone.sustain->pitch-1);high=std::max(high,tone.sustain->pitch+1);
        if(tone.sustain->pitchGlide) {low=std::min(low,tone.sustain->pitchGlide->toPitch-1); high=std::max(high,tone.sustain->pitchGlide->toPitch+1);}}
    const auto black=[](int k){const int n=(k%12+12)%12;return n==1 || n==3 || n==6 || n==8 || n==10;};
    while(black(low)) --low; while(black(high)) ++high;
    int whites=0;for(int k=low;k<=high;++k) if(!black(k)) ++whites;
    const double kw=(rect.width()-48)/whites, keyY=rect.bottom()-76, rollY=rect.top()+54, rollH=keyY-rollY;
    const auto xKey=[&](int k){int w=0;for(int n=low;n<k;++n) if(!black(n)) ++w;return rect.left()+24+w*kw-(black(k) ? kw*.30:0);};
    const auto yAt=[&](double b){return keyY-(b-beat)/8*rollH;};
    p.save();p.setClipRect(rect.adjusted(23,53,-23,-76));
    for(int k=low;k<=high;++k) if(!black(k)) {
        p.setPen(QColor(255,255,255,10));p.drawLine(QPointF(xKey(k),rollY),QPointF(xKey(k),keyY));
    }
    for(int b=int(std::floor(beat));b<=int(std::ceil(beat+8));++b) {
        p.setPen(QColor(255,255,255,b%4==0 ? 42:16));p.drawLine(QPointF(rect.x()+24,yAt(b)),QPointF(rect.right()-24,yAt(b)));
    }
    if(tone.sustain && tone.sustain->enabled) {
        const auto& h=*tone.sustain; QPainterPath path;
        for(int i=0;i<=100;++i) {
            const double time=h.beat+h.duration*i/100.0, pitch=tonePlaySustainPitch(h,time-h.beat);
            const int a=int(std::floor(pitch));
            const double x1=xKey(a)+(black(a) ? .3:.5)*kw,x2=xKey(a+1)+(black(a+1) ? .3:.5)*kw;
            const QPointF pt(x1+(x2-x1)*(pitch-a),yAt(time));if(i==0) path.moveTo(pt);else path.lineTo(pt);
        }
        p.setBrush(Qt::NoBrush);p.setPen(QPen(alpha(pink,170),10,Qt::SolidLine,Qt::RoundCap));p.drawPath(path);
    }
    for(const auto& n:tone.notes) {
        const bool on=beat>=n.beat && beat<n.beat+n.duration;
        p.setPen(Qt::NoPen);p.setBrush(on ? ink:alpha(violet,210));
        p.drawRoundedRect(QRectF(xKey(n.pitch)+3,yAt(n.beat+n.duration),kw*(black(n.pitch) ? .60:1)-6,
            std::max(5.0,n.duration/8*rollH)),5,5);
    }
    p.restore();
    double first=std::numeric_limits<double>::infinity(),last=-first;
    for(const auto& n:tone.notes) {first=std::min(first,n.beat);last=std::max(last,n.beat+n.duration);}
    if(tone.sustain && tone.sustain->enabled) {first=std::min(first,tone.sustain->beat);last=std::max(last,tone.sustain->beat+tone.sustain->duration);}
    if(std::isfinite(first) && (beat<first-8 || beat>last+.5)) {
        const bool done=beat>last;
        text(p,{rect.x()+30,rollY+20,rect.width()-60,45},done ? "MELODY COMPLETE" : "VOCAL → MELODY",30,violet,true,Qt::AlignCenter);
        text(p,{rect.x()+30,rollY+70,rect.width()-60,32},done ? "Back to the decks" :
            QString("Tone play in %1 beats").arg(int(std::ceil(first-beat))),22,dim,false,Qt::AlignCenter);
    }
    const auto active=[&](int k){
        for(const auto& n:tone.notes) if(n.pitch==k && beat>=n.beat && beat<n.beat+n.duration) return true;
        if(tone.sustain && tone.sustain->enabled) {const auto& h=*tone.sustain;
            if(beat>=h.beat && beat<h.beat+h.duration && qRound(tonePlaySustainPitch(h,beat-h.beat))==k) return true;}
        return false;
    };
    for(int layer=0;layer<2;++layer) for(int k=low;k<=high;++k) if(int(black(k))==layer) {
        const double w=kw*(layer ? .60:1)-2,h=layer ? 42:62;
        QRectF key(xKey(k)+1,keyY,w,h);
        p.setPen(QPen(QColor(15,18,30),1));p.setBrush(active(k) ? violet:layer ? QColor(24,28,42):QColor(223,228,243));p.drawRoundedRect(key,4,4);
        if(!layer || active(k)) text(p,key.adjusted(0,h-20,0,0),tonePlayPitchName(k),13,active(k) ? QColor(19,20,32):layer ? dim:QColor(70,76,95),true,Qt::AlignCenter);
    }
    p.setPen(QPen(violet,2));p.drawLine(QPointF(rect.left()+24,keyY),QPointF(rect.right()-24,keyY));
}
QString actionDetail(const Action& a)
{
    QString s=a.tone ? "PIANO" : a.hardware ? "FLX4" : "APP";
    if(!a.tone) s+=(a.role==Role::ToDeck ? " · DECK B" : " · DECK A");
    if(a.hardware && a.hardware->padMode!=Flx4PadMode::None) s+=" · "+padModeLabel(a.hardware->padMode);
    if(a.hardware && a.hardware->needsFxAssignment) s+=" · FX CH "+QString(a.role==Role::ToDeck ? "B":"A");
    return s;
}
void sequence(QPainter& p,QRectF rect,const std::vector<Action>& all,double beat)
{
    card(p,rect);
    std::vector<const Action*> rows;
    // Active moves first, then future steps. Completed taps disappear instead
    // of holding an old command onscreen throughout a long quiet passage.
    for(const auto& a:all) if(beat>=a.start && beat<=std::max(a.end,a.start+.5)) rows.push_back(&a);
    for(const auto& a:all) if(a.start>beat) rows.push_back(&a);
    const double rowHeight=rect.height()<350 ? 72:83;
    const int capacity=int((rect.height()-65)/rowHeight);
    const bool completed=rows.empty() && !all.empty();
    if(completed) for(size_t i=all.size()>size_t(capacity) ? all.size()-size_t(capacity):0;i<all.size();++i) rows.push_back(&all[i]);
    text(p,{rect.x()+24,rect.y()+14,rect.width()-48,33},completed ? "MOVES COMPLETED" : "ACTION SEQUENCE",22,dim,true);
    const int count=std::min(int(rows.size()),capacity);
    if(count==0) {text(p,rect.adjusted(24,59,-24,-20),"Let the track breathe",30,ink,true);return;}
    for(int i=0;i<count;++i) {
        const auto& a=*rows[size_t(i)];const bool now=!completed && beat>=a.start;
        const auto c=a.tone ? violet:a.hardware ? (a.role==Role::ToDeck ? cyan:pink):gold;
        const double y=rect.top()+57+i*rowHeight;
        if(now) {p.setPen(Qt::NoPen);p.setBrush(alpha(c,14));p.drawRoundedRect(QRectF(rect.x()+12,y-2,rect.width()-24,rowHeight-6),10,10);}
        p.setPen(QPen(alpha(c,70),2));p.drawLine(QPointF(rect.x()+35,y+12),QPointF(rect.x()+35,y+rowHeight-12));
        p.setPen(Qt::NoPen);p.setBrush(c);p.drawEllipse(QPointF(rect.x()+35,y+13),5,5);
        text(p,{rect.x()+56,y,rect.width()-220,35},a.label,27,completed ? dim:ink,true);
        text(p,{rect.x()+56,y+36,rect.width()-220,24},actionDetail(a),16,c,true);
        const int remaining=int(std::ceil(a.start-beat));
        pill(p,{rect.right()-137,y+9,110,49},completed ? "DONE" : now ? "NOW" :
            QString::number(remaining)+(remaining==1 ? " beat":" beats"),completed ? dim:c,21);
    }
}

void verifySavedGrid(const TrackData& t)
{
    const auto root = qEnvironmentVariable("GRAVITINO_CACHE_DIR", QDir::homePath() + "/.gravitino/cache");
    const auto key = QCryptographicHash::hash(t.filePath.toUtf8(), QCryptographicHash::Sha1).toHex();
    QFile cache(root + '/' + key + ".json");
    if (!cache.exists()) return; // synthetic/explicit profiles may not have a library cache
    if (!cache.open(QIODevice::ReadOnly) || cache.size() > 32 * 1024 * 1024)
        throw std::runtime_error("Cannot verify the saved audio grid");
    const auto o = QJsonDocument::fromJson(cache.readAll()).object();
    if (o["path"].toString() != t.filePath ||
        o["assetSha256"].toString() != t.assetSha256 ||
        std::abs(o["bpm"].toDouble() - t.bpm) > 1e-9 ||
        std::abs(o["firstBeatSec"].toDouble() - t.firstBeatSec) > 1e-9)
        throw std::runtime_error(("Saved grid/catalog disagreement for " + t.title + ". Nothing was changed.").toStdString());
}
TransitionVideoDeck snapshot(Deck& d)
{
    TransitionVideoDeck s;
    s.seconds = d.positionSec(); s.bpm = d.effectiveBpm();
    s.tempoRatio=d.tempoRatio.load(); s.trim=d.trim.load();
    s.beat = d.track()->canonicalBeatAtSec(s.seconds);
    s.playing = d.playing.load() || d.previewActive(); s.fader = d.fader.load();
    s.eq = {d.eqLow.load(), d.eqMid.load(), d.eqHigh.load()};
    s.stems = {d.stemVocals.load(), d.stemMelody.load(), d.stemBass.load(), d.stemDrums.load()};
    s.filter = d.filter.load(); s.wet = d.fxWet.load(); s.fxBeats = d.fxBeats.load();
    s.fxType = d.fxType.load(); s.fxOn = d.fxOn.load(); s.level = d.channelLevel.load();
    s.looping = d.loopActive.load(); s.loopStart = d.loopStartSec.load(); s.loopEnd = d.loopEndSec.load();
    s.loopBeats = (s.loopEnd - s.loopStart) * d.track()->bpm / 60;
    return s;
}
}

std::vector<TransitionVideoAction> transitionVideoActions(const GvtFile& file) { return actions(file); }
bool transitionVideoActionVisible(const TransitionVideoAction& action,double beat) {
    return beat >= action.start-8-1e-9 && beat <= std::max(action.end,action.start+.5)+1e-9;
}

QString transitionVideoEncoder()
{
    auto path = QStandardPaths::findExecutable("ffmpeg");
    if (!path.isEmpty()) return path;
    for (const auto& p : {QString("/opt/homebrew/bin/ffmpeg"), QString("/usr/local/bin/ffmpeg")})
        if (QFileInfo(p).isExecutable()) return p;
    return {};
}

QImage drawTransitionVideoFrame(const GvtFile& file, const std::array<TrackDataPtr, 2>& tracks,
    const TransitionVideoFrame& frame, const TransitionVideoOptions& options)
{
    const int height=options.width*16/9;
    QImage image(options.width,height,QImage::Format_RGB888); image.fill(QColor(8,12,23));
    QPainter p(&image);p.setRenderHint(QPainter::Antialiasing);p.scale(options.width/1080.0,height/1920.0);
    QLinearGradient gradient(0,0,1080,1920);gradient.setColorAt(0,QColor(28,19,43));gradient.setColorAt(.5,QColor(10,16,28));gradient.setColorAt(1,QColor(16,12,32));
    p.fillRect(QRectF(0,0,1080,1920),gradient);
    constexpr double left=32,width=1016;
    const double end=transitionGraphEffectiveEndBeat(file);
    const auto all=actions(file);
    const bool tones=options.showTonePlay && file.tonePlay && file.tonePlay->enabled;
    for(int i=0;i<2;++i) {
        const double y=30+i*190;const auto c=i ? cyan:pink;
        const auto& d=frame.decks[size_t(i)];const auto role=i ? Role::ToDeck:Role::FromDeck;
        QString song=tracks[size_t(i)] ? tracks[size_t(i)]->title:(i ? file.to.title:file.from.title);
        song.remove(QRegularExpression("\\s*\\((?:official[^)]*|audio|lyrics[^)]*|orange version)\\)",QRegularExpression::CaseInsensitiveOption));
        pill(p,{left,y,61,34},i ? "B":"A",c,23);
        text(p,{left+77,y-2,width-270,40},song,29,ink,true);
        text(p,{left+width-188,y,width*.18,34},number(d.bpm,1)+" BPM",23,c,true,Qt::AlignRight|Qt::AlignVCenter);
        waveform(p,{left,y+47,width,127},tracks[size_t(i)],d,c,file,role);
    }
    const double progress=std::clamp(frame.beat/std::max(.01,end),0.0,1.0);
    p.fillRect(QRectF(left,418,width,4),QColor(255,255,255,22));p.fillRect(QRectF(left,418,width*progress,4),cyan);
    text(p,{left,443,480,42},"FOLLOW THE CONTROLS",26,ink,true);
    for(int b=0;b<8;++b) {
        const bool on=b==((int(std::floor(frame.beat))%8+8)%8);
        p.setPen(Qt::NoPen);p.setBrush(on ? ink:QColor(255,255,255,35));p.drawEllipse(QPointF(left+541+b*25,464),on ? 6:4,on ? 6:4);
    }
    text(p,{left+750,443,width-750,42},frame.beat<0 ? QString("IN %1 BEATS").arg(int(std::ceil(-frame.beat))) :
        "BEAT "+QString::number(int(std::floor(frame.beat))+1),24,dim,true,Qt::AlignRight|Qt::AlignVCenter);
    controller(p,{left,508,width,630},frame,all);
    card(p,{left,1156,width,116});
    const Action* focus=nullptr;
    // Prefer current physical actions; show an upcoming physical cue over
    // unrelated app automation, while all steps remain visible in sequence.
    for(const auto& a:all) if(a.hardware && transitionVideoActionVisible(a,frame.beat) && frame.beat>=a.start) {focus=&a;break;}
    if(!focus) for(const auto& a:all) if(a.hardware && transitionVideoActionVisible(a,frame.beat)) {focus=&a;break;}
    if(!focus) for(const auto& a:all) if(a.tone && transitionVideoActionVisible(a,frame.beat) && frame.beat>=a.start) {focus=&a;break;}
    const auto accent=focus ? (focus->tone ? violet:focus->role==Role::ToDeck ? cyan:pink):cyan;
    const bool movesDone=!all.empty() && std::all_of(all.begin(),all.end(),[&](const auto& a){return frame.beat>std::max(a.end,a.start+.5);});
    const QString cue=focus ? countdown(*focus,frame.beat):"♪";
    pill(p,{left+18,1174,80,80},cue,accent,focus && cue=="NOW" ? 21:42);
    text(p,{left+120,1170,width-150,44},focus ? focus->label:movesDone ?
        (frame.decks[1].playing ? "Handoff complete" : "Moves complete") : frame.beat<0 ? "Get ready to play" : "Ride the groove",35,ink,true);
    text(p,{left+122,1219,width-154,30},focus ? actionDetail(*focus):movesDone ?
        (frame.decks[1].playing ? "DECK B · "+number(frame.decks[1].bpm,1)+" BPM · Let it play" : "Let the track breathe") :
        "Watch for the 8-beat countdown",20,accent,true);
    if(tones) {
        piano(p,{left,1288,width,286},file,frame.beat);
        sequence(p,{left,1590,width,292},all,frame.beat);
    } else sequence(p,{left,1290,width,592},all,frame.beat);
    return image;
}

TransitionVideoResult renderTransitionVideo(const SetRenderRequest& source,
    const TransitionVideoOptions& options, const QString& output,
    SetRenderProgress progress, SetRenderCancel cancelled)
{
    TransitionVideoResult result; result.outputPath = output;
    QProcess encoder;
    const auto check = [&] { if (cancelled && cancelled()) throw std::runtime_error("Export cancelled"); };
    const auto fail = [](const QString& error) { throw std::runtime_error(error.toStdString()); };
    const auto report = [&](double value, const QString& label) { check(); if (progress) progress(value, label); };
    try {
        if (source.transitions.size() != 1) fail("Choose exactly one transition for a portrait video.");
        if ((options.width != 360 && options.width != 720 && options.width != 1080) ||
            (options.fps != 24 && options.fps != 30 && options.fps != 60) ||
            !std::isfinite(options.leadInBeats) || options.leadInBeats < 0 || options.leadInBeats > 32 ||
            !std::isfinite(options.tailBeats) || options.tailBeats < 0 || options.tailBeats > 32)
            fail("Invalid portrait video settings.");
        if (QFileInfo::exists(output)) fail("That output already exists. Choose a new MP4 filename.");
        if (QFileInfo(output).suffix().compare("mp4", Qt::CaseInsensitive) != 0) fail("Choose an .mp4 output file.");
        const auto executable = transitionVideoEncoder();
        if (executable.isEmpty()) fail("FFmpeg is required for video export. Install ffmpeg, then try again.");
        const auto& file = source.transitions.front();
        GvtFile validated; QString error;
        if (!transitionParse(transitionSerialize(file), validated, &error)) fail(error);
        if (!validated.unsupportedRequirements.isEmpty()) fail("Unsupported transition capabilities: " + validated.unsupportedRequirements.join(", "));
        if (!file.filePath.isEmpty()) {
            GvtFile disk;
            if (!loadTransitionFile(file.filePath, disk, &error) || transitionSerialize(disk) != transitionSerialize(file))
                fail("Transition changed on disk. Close this export window and reopen it.");
        }
        SetRenderRequest request = source;
        if (request.assets.empty()) request.assets = readSetCatalog(request.catalogPath, &error);
        if (request.assets.empty()) fail(error.isEmpty() ? "No analyzed local audio assets found." : error);
        std::array<TrackDataPtr, 2> tracks;
        std::array<StemSetPtr, 2> stems;
        for (int i = 0; i < 2; ++i) {
            auto candidates = setAssetCandidates(request, size_t(i));
            if (i < request.assetPaths.size() && !request.assetPaths[i].isEmpty())
                std::erase_if(candidates, [&](const auto& t) { return QFileInfo(t->filePath).absoluteFilePath() != QFileInfo(request.assetPaths[i]).absoluteFilePath(); });
            if (candidates.size() != 1) fail(QString("%1: %2").arg(i == 0 ? file.from.title : file.to.title,
                candidates.empty() ? "no compatible analyzed audio file" : "multiple matching assets; select explicit files"));
            verifySavedGrid(*candidates.front());
            report(.03 + .06 * i, "Decoding " + candidates.front()->title + " (saved grid unchanged)");
            tracks[size_t(i)] = decodeSetAsset(*candidates.front(), &error);
            if (!tracks[size_t(i)]) fail(error);
            auto& t = tracks[size_t(i)];
            if (!std::isfinite(t->bpm) || t->bpm <= 0 || !std::isfinite(t->firstBeatSec) || !std::isfinite(t->canonicalBeatOffset))
                fail("Invalid saved beat grid: " + t->title);
            detail::computeBandOverviews(t->pcm, t->overviewLow, t->overviewMid, t->overviewHigh);
            if (mobileNeedsStems(file, i == 0 ? Role::FromDeck : Role::ToDeck)) {
                report(.06 + .06 * i, "Loading prepared stems for " + t->title);
                stems[size_t(i)] = decodeSetStems(request.stemsRoot, *t, &error);
                if (!stems[size_t(i)]) fail("Prepare stems before exporting: " + t->title + "\n" + error);
            }
        }
        QTemporaryDir temporary(QFileInfo(output).absolutePath() + "/.gravitino-video-XXXXXX");
        if (!temporary.isValid()) fail("Cannot create an export working directory beside the output.");
        const QString wavPath = temporary.filePath("audio.wav"), mp4Path = temporary.filePath("video.mp4");
        RecordingWav wav;
        if (!wav.open(wavPath, &error)) fail(error);
        std::vector<TransitionVideoFrame> frames;
        const double end = transitionGraphEffectiveEndBeat(file);
        if (!std::isfinite(end) || end <= 0 || end > 16384) fail("Invalid transition duration.");
        double actualLead = 0, actualTail = 0;
        {
            ControlBus bus; AudioEngine engine(&bus); TransitionPlayer player(&bus, &engine);
            transitionPlayerUseExternalClock(&player, true);
            for (int i = 0; i < 2; ++i) {
                engine.deck(i).loadTrack(tracks[size_t(i)]);
                if (stems[size_t(i)]) engine.deck(i).attachStems(stems[size_t(i)]);
                engine.deck(i).preservePitch.store(request.keyLock);
            }
            prepareTransitionSetup(bus, engine, file, 0);
            positionTransitionPerform(engine, file, 0);
            const double anchor = transitionSecAtBeat(file, *tracks[0], file.anchorFromBeat);
            if (anchor < 0 || anchor >= tracks[0]->durationSec) fail("Outgoing entry is outside the source audio.");
            const double initialBpm = engine.deck(0).effectiveBpm();
            if (!std::isfinite(initialBpm) || initialBpm <= 0) fail("Invalid transition tempo.");
            // An already-active loop cannot have a linear pre-roll. Keep that
            // authored entry intact instead of inventing an earlier loop pass.
            const double leadBeats = file.initialFrom.loopActive ? 0 : std::min(options.leadInBeats, anchor * tracks[0]->bpm / 60);
            const qint64 leadFrames = std::llround(leadBeats * 60 / initialBpm * kSampleRate);
            actualLead = double(leadFrames) / kSampleRate;
            engine.deck(0).seekSec(anchor - actualLead * engine.deck(0).tempoRatio.load());
            bus.dispatch({0, ControlId::Play, 1}, Origin::Replay);
            const int samplesPerFrame = kSampleRate / options.fps;
            std::array<float, 512> pcm {};
            double beat = -actualLead * initialBpm / 60;
            bool armed = false, completed = false;
            qint64 total = 0, endFrame = -1, stopFrame = -1;
            for (;;) {
                check();
                if (!armed && total >= leadFrames) {
                    positionTransitionPerform(engine, file, 0);
                    if (!player.arm(file, 0, true, &error)) fail(error);
                    bus.dispatch({0, ControlId::Play, 1}, Origin::Replay);
                    beat = 0; armed = true;
                }
                if (armed && !completed) transitionPlayerAdvanceToBeat(&player, std::min(beat, end));
                if (armed && !completed && beat + 1e-9 >= end) {
                    completed = true; endFrame = total;
                    const double bpm = std::max(1.0, engine.deck(1).effectiveBpm());
                    stopFrame = total + std::llround(options.tailBeats * 60 / bpm * kSampleRate);
                    // End on an exact video boundary: padding is < one frame,
                    // with real continuing audio rather than duplicated time.
                    stopFrame = ((stopFrame + samplesPerFrame - 1) / samplesPerFrame) * samplesPerFrame;
                }
                if (completed && total >= stopFrame) break;
                if (total >= qint64(kSampleRate) * 600) fail("Video exceeds the 10-minute export limit.");
                if (total % samplesPerFrame == 0) {
                    frames.push_back({double(total) / kSampleRate, beat, {snapshot(engine.deck(0)), snapshot(engine.deck(1))}});
                    if (frames.size() % 30 == 1)
                        report(.16 + .24 * std::clamp((beat + leadBeats) / (end + leadBeats + options.tailBeats), 0.0, 1.0), "Rendering sample-clocked audio");
                }
                int count = std::min(256, samplesPerFrame - int(total % samplesPerFrame));
                const double bpm = completed ? engine.deck(1).effectiveBpm() : engine.deck(0).effectiveBpm();
                if (!std::isfinite(bpm) || bpm <= 0) fail("Invalid playback clock during export.");
                if (!armed) count = int(std::min<qint64>(count, leadFrames - total));
                else if (!completed) count = transitionRenderFrames(file, beat, bpm, end, count);
                else count = int(std::min<qint64>(count, stopFrame - total));
                engine.renderOffline(pcm.data(), count);
                if (!wav.write(pcm.data(), count, &error)) fail(error);
                total += count; beat += double(count) / kSampleRate * bpm / 60;
            }
            actualTail = double(total - endFrame) / kSampleRate;
            player.abort();
        }
        const QJsonObject manifest{{"format", "gravitino.transition-video"}, {"version", 1},
            {"visual_layout", "flx4-guidance-v1"}, {"lookahead_beats", 8},
            {"transition_id", file.id}, {"title", file.name}, {"fps", options.fps},
            {"width", options.width}, {"height", options.width * 16 / 9},
            {"frames", int(frames.size())}, {"audio_frames", wav.frames()},
            {"duration_seconds", double(wav.frames()) / kSampleRate},
            {"lead_in_seconds", actualLead}, {"tail_seconds", actualTail},
            {"key_lock", request.keyLock}, {"transition_yaml", transitionSerialize(file)}};
        if (!wav.finish(manifest, &error)) fail(error);
        result.manifest = manifest;
        stems = {}; // encoder/drawing no longer need separated PCM
        for (auto& track : tracks) { std::vector<float>().swap(track->pcm); }
        const int height = options.width * 16 / 9;
        encoder.setProcessChannelMode(QProcess::SeparateChannels);
        encoder.start(executable, {"-hide_banner", "-loglevel", "error", "-nostdin", "-n",
            "-f", "rawvideo", "-pixel_format", "rgb24", "-video_size", QString("%1x%2").arg(options.width).arg(height),
            "-framerate", QString::number(options.fps), "-i", "pipe:0", "-i", wavPath,
            "-map", "0:v:0", "-map", "1:a:0", "-c:v", "libx264", "-preset", "fast", "-crf", "19",
            "-threads", "2", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "256k", "-movflags", "+faststart",
            "-metadata", "title=" + file.name, "-metadata", "comment=Gravitino transition " + file.id,
            mp4Path});
        if (!encoder.waitForStarted(5000)) fail("Could not start FFmpeg: " + encoder.errorString());
        for (size_t i = 0; i < frames.size(); ++i) {
            check();
            auto image = drawTransitionVideoFrame(file, tracks, frames[i], options);
            if (i == std::min(frames.size() - 1, size_t((actualLead + 2) * options.fps))) result.poster = image;
            const qint64 bytes = qint64(image.width()) * image.height() * 3;
            if (encoder.write(reinterpret_cast<const char*>(image.constBits()), bytes) != bytes)
                fail("FFmpeg rejected a video frame: " + QString::fromUtf8(encoder.readAllStandardError()));
            QElapsedTimer wait; wait.start();
            while (encoder.bytesToWrite() > 0) {
                check(); encoder.waitForBytesWritten(100);
                if (encoder.state() == QProcess::NotRunning || wait.elapsed() > 30000)
                    fail("Video encoder stopped responding: " + QString::fromUtf8(encoder.readAllStandardError()));
            }
            if (i % 15 == 0) report(.4 + .58 * double(i) / frames.size(), "Encoding portrait video");
        }
        encoder.closeWriteChannel();
        QElapsedTimer finishing; finishing.start();
        while (!encoder.waitForFinished(100)) {
            check(); if (finishing.elapsed() > 60000) fail("Video encoder did not finish in time.");
        }
        if (encoder.exitStatus() != QProcess::NormalExit || encoder.exitCode() != 0)
            fail("FFmpeg failed: " + QString::fromUtf8(encoder.readAllStandardError()));
        check();
        if (!QFile::rename(mp4Path, output)) fail("Cannot commit video (destination exists or is not writable). Nothing was replaced.");
        result.completed = true;
        if (progress) progress(1, "Portrait MP4 ready");
    } catch (const std::exception& e) {
        result.cancelled = cancelled && cancelled();
        result.error = QString::fromUtf8(e.what());
        if (encoder.state() != QProcess::NotRunning) { encoder.kill(); encoder.waitForFinished(3000); }
    }
    return result;
}
}
