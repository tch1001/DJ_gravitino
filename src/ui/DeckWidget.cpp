#include "DeckWidget.h"
#include "DeckKeyboard.h"
#include "FitButton.h"
#include "Theme.h"
#include "../audio/TempoRange.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDial>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QSettings>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QSlider>
#include <QStyle>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>

namespace gvt {

// Tempo slider position stays -800..800 while its selected Serato-style
// range expands from ±8% to ±16% or ±50%.
static constexpr int kTempoSteps = 800;

static int ratioToSlider(double ratio, double range)
{
    return static_cast<int>(std::lround(
        tempoFaderPositionFromRatio(ratio, range) * kTempoSteps));
}
static double sliderToRatio(int value, double range)
{
    return tempoRatioFromFaderPosition(
        static_cast<double>(value) / kTempoSteps, range);
}

// Base style for the compact loop/beat-jump buttons; the "lit" highlight
// styles append a background to this so the compact metrics survive.
static constexpr const char* kLoopBtnBase =
    "QPushButton { padding: 1px 3px; font-size: 9px; }";

// Deck::scratch maps one tick to 10 ms. Projecting the pointer by 0.1 tick
// per pixel therefore makes the mouse platter a deliberately fine 1 ms/pixel
// control while leaving the hardware mapping untouched.
// One scratch tick is 10 ms in Deck. A projected mouse pixel therefore moves
// 0.2 ms: intentionally very fine for beat matching without a controller.
static constexpr double kMousePlatterTicksPerPixel = 0.02;

// FxBeats display: "1/4", "1/2", "1", "2", "4".
static QString formatFxBeats(double beats)
{
    if (beats < 0.99) {
        int denom = (int)std::lround(1.0 / beats);
        return QStringLiteral("1/%1").arg(denom);
    }
    return QString::number((int)std::lround(beats));
}

static QString formatTime(double sec)
{
    if (sec < 0) sec = 0;
    int total = (int)sec;
    return QString::asprintf("%d:%02d.%d", total / 60, total % 60,
                             (int)((sec - total) * 10));
}

class DragLatchButton final : public FitPushButton {
public:
    using FitPushButton::FitPushButton;
    std::function<void(const QPoint&)> dragMoved;
    std::function<void(const QPoint&)> dragReleased;

protected:
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (event->buttons().testFlag(Qt::LeftButton)) {
            if (dragMoved) dragMoved(event->globalPosition().toPoint());
            // Keep the pad logically held while its captured pointer crosses
            // other widgets. QAbstractButton would otherwise emit released as
            // soon as the cursor left its own rectangle.
            event->accept();
            return;
        }
        FitPushButton::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && dragReleased)
            dragReleased(event->globalPosition().toPoint());
        FitPushButton::mouseReleaseEvent(event);
    }
};

// Transient pad help must never participate in the deck's horizontal size
// hint. Long CUSTOM messages are elided in place and remain available in the
// tooltip instead of temporarily pushing the adjacent control rows away.
class ElidedFeedbackLabel final : public QLabel {
public:
    using QLabel::QLabel;

    void setFullText(const QString& text)
    {
        fullText_ = text;
        setToolTip(text);
        updateElidedText();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        updateElidedText();
    }

private:
    void updateElidedText()
    {
        QLabel::setText(fontMetrics().elidedText(
            fullText_, Qt::ElideRight, std::max(0, width())));
    }

    QString fullText_;
};

// ---------------------------------------------------------------- WaveformView

WaveformView::WaveformView(int deckIndex, Deck* deck, QWidget* parent)
    : QWidget(parent), deckIndex_(deckIndex), deck_(deck)
{
    setFixedHeight(44); // compact Serato-style overview strip
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
}

void WaveformView::setTransitionEntry(double sec)
{
    transitionEntrySec_ = sec;
    update();
}

void WaveformView::setTransitionCues(const QList<double>& seconds,
                                     const QStringList& labels)
{
    transitionCueSecs_ = seconds;
    transitionCueLabels_ = labels;
    update();
}

void WaveformView::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    const int w = width(), h = height();
    p.fillRect(rect(), themeBackground().darker(110));

    TrackDataPtr t = deck_->track();
    const QColor accent = deckAccent(deckIndex_);
    if (!t || t->overviewPeaks.empty() || t->durationSec <= 0.0) {
        p.setPen(themeDimText());
        p.drawText(rect(), Qt::AlignCenter, tr("no track loaded"));
        p.setPen(QPen(accent.darker(200), 1));
        p.drawRect(0, 0, w - 1, h - 1);
        return;
    }

    const auto& peaks = t->overviewPeaks;
    const int n = (int)peaks.size();
    const double posFrac =
        std::clamp(deck_->positionSec() / t->durationSec, 0.0, 1.0);
    const int playedX = (int)(posFrac * w);

    // Vertical peak bars: max of the bins covered by each pixel column.
    // Band-colored (low/mid/high, same palette as DetailWaveformView) when
    // the analysis filled overviewLow/Mid/High; gray/accent fallback else.
    // The unplayed part is drawn dimmed so progress stays readable.
    const auto& lowB = t->overviewLow;
    const auto& midB = t->overviewMid;
    const auto& highB = t->overviewHigh;
    const bool banded = !lowB.empty() && lowB.size() == midB.size() &&
                        lowB.size() == highB.size();
    const int nb = banded ? (int)lowB.size() : n;
    const int mid = h / 2;
    const QColor unplayed(0x6a, 0x70, 0x7d);
    const QColor lowC = waveLowColor(), midC = waveMidColor(),
                 highC = waveHighColor();
    const QColor lowD = lowC.darker(190), midD = midC.darker(190),
                 highD = highC.darker(190);
    for (int x = 0; x < w; ++x) {
        int i0 = (int)((int64_t)x * nb / w);
        int i1 = (int)((int64_t)(x + 1) * nb / w);
        i1 = std::max(i1, i0 + 1);
        const bool played = x <= playedX;
        if (banded) {
            float l = 0, m = 0, hi = 0;
            for (int i = i0; i < i1 && i < nb; ++i) {
                l = std::max(l, lowB[i]);
                m = std::max(m, midB[i]);
                hi = std::max(hi, highB[i]);
            }
            const int lh = (int)(l * (h / 2 - 3));
            const int mh = (int)(m * (h / 2 - 3));
            const int hh = (int)(hi * (h / 2 - 3));
            if (lh > 0) { // low tallest in back, high in front
                p.setPen(played ? lowC : lowD);
                p.drawLine(x, mid - lh, x, mid + lh);
            }
            if (mh > 0) {
                p.setPen(played ? midC : midD);
                p.drawLine(x, mid - mh, x, mid + mh);
            }
            if (hh > 0) {
                p.setPen(played ? highC : highD);
                p.drawLine(x, mid - hh, x, mid + hh);
            }
        } else {
            float peak = 0.0f;
            for (int i = i0; i < i1 && i < nb; ++i)
                peak = std::max(peak, peaks[i]);
            int half = std::max(1, (int)(peak * (h / 2 - 3)));
            p.setPen(played ? accent : unplayed);
            p.drawLine(x, mid - half, x, mid + half);
        }
    }

    // Loop display.  Before OUT is set, the highlighted range grows from the
    // armed IN marker to the live playhead.  Once complete, the fixed loop
    // range remains shaded and the playhead visibly wraps through it.
    {
        const double ls = deck_->loopStartSec.load();
        const double le = deck_->loopEndSec.load();
        const bool active = deck_->loopActive.load();
        const bool complete = ls >= 0.0 && le > ls;
        const double visibleEnd = complete ? le : std::max(ls, deck_->positionSec());
        if (ls >= 0.0 && visibleEnd > ls && ls < t->durationSec) {
            const int x0 = (int)(ls / t->durationSec * w);
            const int x1 = (int)(std::min(visibleEnd, t->durationSec) /
                                 t->durationSec * w);
            QColor fill = accent;
            fill.setAlpha(active ? 64 : (complete ? 28 : 46));
            p.fillRect(QRect(x0, 0, std::max(1, x1 - x0), h), fill);
        }

        if (ls >= 0.0 && ls <= t->durationSec) {
            const int x = (int)(ls / t->durationSec * w);
            QColor edge = accent.lighter(140);
            edge.setAlpha(active || !complete ? 240 : 130);
            QPen inPen(edge, complete ? 1 : 2);
            if (!complete) inPen.setStyle(Qt::DashLine);
            p.setPen(inPen);
            p.drawLine(x, 0, x, h);

            p.setFont(QFont(font().family(), 7, QFont::Bold));
            QRect tag(std::clamp(x + 1, 0, std::max(0, w - 17)), 1, 17, 10);
            p.fillRect(tag, edge);
            p.setPen(Qt::black);
            p.drawText(tag, Qt::AlignCenter, QStringLiteral("IN"));
        }

        if (complete && le <= t->durationSec) {
            const int x = (int)(le / t->durationSec * w);
            QColor edge = accent.lighter(140);
            edge.setAlpha(active ? 230 : 110);
            p.setPen(QPen(edge, 1));
            p.drawLine(x, 0, x, h);
        }
    }

    // Cue point marker (Deck::cuePointSec) — small accent notch.
    {
        const double cue = deck_->cuePointSec.load();
        if (cue >= 0.0 && cue <= t->durationSec) {
            int x = (int)(cue / t->durationSec * w);
            p.setPen(QPen(accent.lighter(140), 1));
            p.drawLine(x, 0, x, h);
            QPolygon tri;
            tri << QPoint(x - 3, 0) << QPoint(x + 3, 0) << QPoint(x, 5);
            p.setBrush(accent.lighter(140));
            p.setPen(Qt::NoPen);
            p.drawPolygon(tri);
            p.setBrush(Qt::NoBrush);
        }
    }

    // Hotcue flags in slot colors.
    p.setFont(QFont(font().family(), 7, QFont::Bold));
    for (int i = 0; i < 8; ++i) {
        if (t->hotCues[i] < 0) continue;
        int x = (int)(t->hotCues[i] / t->durationSec * w);
        QColor flag = hotCueColor(i);
        p.setPen(flag);
        p.drawLine(x, 0, x, h);
        QRect flagRect(x + 1, 1, 10, 10);
        p.fillRect(flagRect, flag);
        p.setPen(Qt::black);
        p.drawText(flagRect, Qt::AlignCenter, QString::number(i + 1));
    }

    // Transition entry marker: orange line + "T" tag.
    if (transitionEntrySec_ >= 0.0 && transitionEntrySec_ <= t->durationSec) {
        int x = (int)(transitionEntrySec_ / t->durationSec * w);
        const QColor c = transitionEntryColor();
        p.setPen(QPen(c, 2));
        p.drawLine(x, 0, x, h);
        QRect tag(x + 2, h - 11, 10, 10);
        p.fillRect(tag, c);
        p.setPen(Qt::black);
        p.drawText(tag, Qt::AlignCenter, QStringLiteral("T"));
    }


    // Selected transition's labeled cue points.  The overview stays compact;
    // full labels are rendered in the center detail waveform.
    const QColor cueColor(0xf1, 0xc7, 0x5b);
    p.setFont(QFont(font().family(), 7, QFont::Bold));
    for (qsizetype i = 0; i < transitionCueSecs_.size(); ++i) {
        const double sec = transitionCueSecs_.at(i);
        if (sec < 0.0 || sec > t->durationSec) continue;
        const int x = (int)(sec / t->durationSec * w);
        p.setPen(QPen(cueColor, 1));
        p.drawLine(x, 0, x, h);
        QRect tag(x + 1, h - 9, 8, 8);
        p.fillRect(tag, cueColor);
        p.setPen(Qt::black);
        p.drawText(tag, Qt::AlignCenter, QStringLiteral("C"));
    }

    // Playhead.
    p.setPen(QPen(Qt::white, 2));
    p.drawLine(playedX, 0, playedX, h);

    p.setPen(QPen(accent.darker(160), 1));
    p.drawRect(0, 0, w - 1, h - 1);
}

void WaveformView::mousePressEvent(QMouseEvent* ev)
{
    TrackDataPtr t = deck_->track();
    if (!t || t->durationSec <= 0.0 || width() <= 0) return;
    double frac = std::clamp(ev->position().x() / width(), 0.0, 1.0);
    deck_->seekSec(frac * t->durationSec); // direct API per contract
    update();
}

// --------------------------------------------------------------- JogWheelWidget

JogWheelWidget::JogWheelWidget(int deckIndex, ControlBus* bus,
                               QWidget* parent)
    : QWidget(parent), deckIndex_(deckIndex), bus_(bus)
{
    setObjectName(QStringLiteral("deck%1JogWheel").arg(deckIndex_));
    setFixedSize(72, 72);
    setCursor(Qt::SizeFDiagCursor);
    setToolTip(tr("Fine-adjust platter — drag toward bottom-left to move "
                  "forward or top-right to move backward (0.2 ms per pixel). "
                  "Scroll down/right to move forward, up/left to move backward "
                  "(10 ms per wheel notch; trackpad: 0.2 ms per pixel). "
                  "During playback the adjustment is smoothed without pausing."));
}

void JogWheelWidget::setPositionSec(double positionSec, bool trackAvailable)
{
    const bool availabilityChanged = trackAvailable_ != trackAvailable;
    trackAvailable_ = trackAvailable;
    const double next = trackAvailable && std::isfinite(positionSec)
                            ? std::fmod(positionSec * 200.0, 360.0)
                            : 0.0;
    if (availabilityChanged || std::fabs(next - rotationDegrees_) > 0.05) {
        rotationDegrees_ = next;
        setProperty("rotationDegrees", rotationDegrees_);
        update();
    }
}

void JogWheelWidget::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor accent = deckAccent(deckIndex_);
    const QRectF platter = QRectF(rect()).adjusted(3.0, 3.0, -3.0, -3.0);

    painter.setPen(QPen(dragging_ ? accent.lighter(145)
                                  : QColor(0x69, 0x70, 0x7d),
                        dragging_ ? 2.0 : 1.0));
    painter.setBrush(QColor(0x10, 0x12, 0x16));
    painter.drawEllipse(platter);

    painter.setBrush(Qt::NoBrush);
    for (int inset = 7; inset <= 24; inset += 4) {
        QColor groove = themeDimText();
        groove.setAlpha(55 + inset);
        painter.setPen(QPen(groove, 0.7));
        painter.drawEllipse(platter.adjusted(inset, inset, -inset, -inset));
    }

    const QPointF center = platter.center();
    painter.save();
    painter.translate(center);
    painter.rotate(rotationDegrees_);
    painter.setPen(QPen(trackAvailable_ ? accent : themeDimText(), 2.0,
                        Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(0.0, -11.0), QPointF(0.0, -27.0));
    painter.setBrush(trackAvailable_ ? accent : themeDimText());
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QPointF(0.0, -27.0), 2.5, 2.5);
    painter.restore();

    painter.setBrush(QColor(0x24, 0x28, 0x30));
    painter.setPen(QPen(accent.darker(170), 1.0));
    painter.drawEllipse(center, 10.0, 10.0);
    painter.setBrush(accent);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(center, 2.4, 2.4);

    if (!trackAvailable_) {
        painter.setPen(themeDimText());
        painter.setFont(QFont(font().family(), 7, QFont::Bold));
        painter.drawText(platter, Qt::AlignCenter, tr("JOG"));
    }

    if (dragging_) {
        QColor guide = accent;
        guide.setAlpha(150);
        painter.setPen(QPen(guide, 1.2, Qt::DashLine));
        const QPointF topRight = platter.topRight() + QPointF(-10.0, 10.0);
        const QPointF bottomLeft = platter.bottomLeft() + QPointF(10.0, -10.0);
        painter.drawLine(topRight, bottomLeft);
        painter.setPen(accent.lighter(140));
        painter.setFont(QFont(font().family(), 8, QFont::Bold));
        painter.drawText(QRectF(platter.right() - 18.0, platter.top() + 3.0,
                                14.0, 14.0),
                         Qt::AlignCenter, QStringLiteral("−"));
        painter.drawText(QRectF(platter.left() + 4.0, platter.bottom() - 17.0,
                                14.0, 14.0),
                         Qt::AlignCenter, QStringLiteral("+"));
    }
}

void JogWheelWidget::dispatch(ControlId id, double value)
{
    if (bus_) bus_->dispatch({deckIndex_, id, value}, Origin::Ui);
}

void JogWheelWidget::mousePressEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !trackAvailable_) {
        QWidget::mousePressEvent(event);
        return;
    }
    dragging_ = true;
    lastPointerX_ = event->position().x();
    lastPointerY_ = event->position().y();
    update();
    event->accept();
}

void JogWheelWidget::applyDrag(const QPointF& position)
{
    const double dx = position.x() - lastPointerX_;
    const double dy = position.y() - lastPointerY_;
    lastPointerX_ = position.x();
    lastPointerY_ = position.y();

    // Unit projection onto bottom-left (-x,+y). Positive moves the playhead
    // forward, top-right moves it backward, and the perpendicular diagonal is
    // ignored. PlatterTouch is deliberately omitted so PLAY never pauses.
    const double forwardPixels = (dy - dx) / std::numbers::sqrt2;
    if (std::fabs(forwardPixels) < 0.05) return;
    dispatch(ControlId::PlatterScratch,
             forwardPixels * kMousePlatterTicksPerPixel);
    update();
}

void JogWheelWidget::mouseMoveEvent(QMouseEvent* event)
{
    if (!dragging_ || !event->buttons().testFlag(Qt::LeftButton)) {
        QWidget::mouseMoveEvent(event);
        return;
    }
    applyDrag(event->position());
    event->accept();
}

void JogWheelWidget::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton || !dragging_) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    applyDrag(event->position());
    dragging_ = false;
    update();
    event->accept();
}

void JogWheelWidget::wheelEvent(QWheelEvent* event)
{
    if (!trackAvailable_ || !isEnabled()) {
        event->ignore();
        return;
    }
    const bool pixels = !event->pixelDelta().isNull();
    const QPoint delta = pixels ? event->pixelDelta() : event->angleDelta();
    // Follow the dominant axis so diagonal trackpad gestures cannot cancel
    // themselves. Fractional/high-resolution wheel input is not rounded away.
    const double forward = std::abs(delta.y()) >= std::abs(delta.x())
        ? -double(delta.y()) : double(delta.x());
    if (forward == 0) { event->ignore(); return; }
    dispatch(ControlId::PlatterScratch,
        forward * (pixels ? kMousePlatterTicksPerPixel : 1.0 / 120.0));
    event->accept();
}

// ------------------------------------------------------------------ DeckWidget

DeckWidget::DeckWidget(int deckIndex, ControlBus* bus, AudioEngine* engine,
                       QWidget* parent)
    : QWidget(parent), deckIndex_(deckIndex), bus_(bus), engine_(engine)
{
    const QColor accent = deckAccent(deckIndex_);
    setObjectName(QStringLiteral("deckWidget%1").arg(deckIndex_));
    setProperty("panel", true);
    loadPerformancePadSettings();
    engine_->deck(deckIndex_).quantizeHotCues.store(
        QSettings().value(
            QStringLiteral("decks/%1/quantizeHotCues").arg(deckIndex_), true)
            .toBool(),
        std::memory_order_release);
    engine_->deck(deckIndex_).preservePitch.store(
        QSettings().value(
            QStringLiteral("decks/%1/preservePitch").arg(deckIndex_), false)
            .toBool(),
        std::memory_order_release);
    engine_->deck(deckIndex_).tempoRange.store(
        closestSeratoTempoRange(QSettings().value(
            QStringLiteral("decks/%1/tempoRange").arg(deckIndex_), 0.08)
                                    .toDouble()),
        std::memory_order_release);

    // The main column (waveform/info/transport/pads) sits next to a narrow
    // vertical tempo slider on the OUTER edge: left for deck A, right for
    // deck B (mirrored like Serato).
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(6, 4, 6, 4);
    outer->setSpacing(4);

    auto* mainCol = new QVBoxLayout;
    mainCol->setSpacing(3);

    auto* header = new QLabel(deckIndex_ == 0 ? tr("DECK A") : tr("DECK B"));
    header->setStyleSheet(QStringLiteral("color:%1; font-weight:bold; "
                                         "letter-spacing:2px;")
                              .arg(accent.name()));
    mainCol->addWidget(header);

    waveform_ = new WaveformView(deckIndex_, &engine_->deck(deckIndex_), this);
    mainCol->addWidget(waveform_);

    titleLabel_ = new QLabel(tr("—"));
    titleLabel_->setStyleSheet("font-size:12px; font-weight:bold;");
    artistLabel_ = new QLabel(QString());
    artistLabel_->setStyleSheet(
        QStringLiteral("color:%1;").arg(themeDimText().name()));
    bpmLabel_ = new QLabel(tr("BPM"));
    bpmLabel_->setObjectName(QStringLiteral("deck%1OriginalBpm").arg(deckIndex_));
    bpmEdit_ = new QLineEdit(this);
    bpmEdit_->setObjectName(QStringLiteral("deck%1BpmEdit").arg(deckIndex_));
    bpmEdit_->setAccessibleName(tr("Deck %1 playback BPM")
                                   .arg(deckIndex_ == 0 ? "A" : "B"));
    bpmEdit_->setPlaceholderText(QStringLiteral("—"));
    bpmEdit_->setAlignment(Qt::AlignRight);
    bpmEdit_->setFixedWidth(104);
    bpmEdit_->setMaxLength(24);
    bpmEdit_->setStyleSheet(QStringLiteral("QLineEdit { padding:2px 5px; font-weight:bold; }"));
    bpmEdit_->installEventFilter(this);
    connect(bpmEdit_, &QLineEdit::editingFinished, this, &DeckWidget::applyTypedBpm);
    auto* bpmRow = new QHBoxLayout;
    bpmRow->setSpacing(4);
    bpmRow->addWidget(bpmLabel_);
    bpmRow->addWidget(bpmEdit_);
    timeLabel_ = new QLabel(tr("0:00.0 / -0:00.0"));
    timeLabel_->setStyleSheet("font-family:monospace;");

    auto* info = new QGridLayout;
    info->setContentsMargins(0, 0, 0, 0);
    info->addWidget(titleLabel_, 0, 0);
    info->addLayout(bpmRow, 0, 1, Qt::AlignRight);
    info->addWidget(artistLabel_, 1, 0);
    info->addWidget(timeLabel_, 1, 1, Qt::AlignRight);
    mainCol->addLayout(info);

    // Transport row: PLAY, CUE, one-shot BEAT SYNC, per-deck QUANTIZE.
    auto* transport = new QHBoxLayout;
    playBtn_ = new FitPushButton(tr("PLAY"));
    playBtn_->setObjectName(
        QStringLiteral("deck%1PlayButton").arg(deckIndex_));
    playBtn_->setCheckable(true);
    playBtn_->setToolTip(tr("Play/pause: %1. Jump back/forward 8 beats: %2 / %3. "
                           "Press Play while holding a cue key to keep playing.")
        .arg(QChar(kDeckPlayKeys[deckIndex_])).arg(QChar(kDeckJumpBackKeys[deckIndex_]))
        .arg(QChar(kDeckJumpForwardKeys[deckIndex_])));
    cueBtn_ = new FitPushButton(tr("CUE")); // hold-to-preview: NOT checkable
    syncBtn_ = new FitPushButton(tr("BEAT SYNC"));
    syncBtn_->setObjectName(QStringLiteral("deck%1BeatSyncButton").arg(deckIndex_));
    syncBtn_->setToolTip(
        tr("Match this deck to the other deck's current BPM and align the beats once. Also triggered by BEAT SYNC on the FLX4."));
    quantizeBtn_ = new FitPushButton(tr("QUANT"));
    preservePitchCheck_ = new QCheckBox(tr("KEY LOCK"));
    preservePitchCheck_->setChecked(
        engine_->deck(deckIndex_).preservePitch.load());
    preservePitchCheck_->setToolTip(
        tr("Preserve the song's musical pitch when the BPM changes"));
    gridBtn_ = new FitToolButton(this);
    gridBtn_->setText(tr("GRID ▾"));
    gridBtn_->setPopupMode(QToolButton::InstantPopup);
    gridBtn_->setToolTip(tr("Correct this track's beat grid"));
    auto* gridMenu = new QMenu(gridBtn_);
    QAction* setDownbeat = gridMenu->addAction(tr("Set downbeat here"));
    connect(setDownbeat, &QAction::triggered, this, [this] {
        emit beatGridEditRequested(
            deckIndex_, BeatGridCommand::SetDownbeat,
            engine_->deck(deckIndex_).positionSec());
    });
    gridMenu->addSeparator();
    QAction* gridEarlier = gridMenu->addAction(tr("Shift grid earlier 10 ms"));
    connect(gridEarlier, &QAction::triggered, this, [this] {
        emit beatGridEditRequested(
            deckIndex_, BeatGridCommand::Nudge, -0.010);
    });
    QAction* gridLater = gridMenu->addAction(tr("Shift grid later 10 ms"));
    connect(gridLater, &QAction::triggered, this, [this] {
        emit beatGridEditRequested(
            deckIndex_, BeatGridCommand::Nudge, 0.010);
    });
    gridMenu->addSeparator();
    QAction* halfBpm = gridMenu->addAction(tr("BPM ÷ 2"));
    connect(halfBpm, &QAction::triggered, this, [this] {
        emit beatGridEditRequested(
            deckIndex_, BeatGridCommand::HalveBpm, 0.0);
    });
    QAction* doubleBpm = gridMenu->addAction(tr("BPM × 2"));
    connect(doubleBpm, &QAction::triggered, this, [this] {
        emit beatGridEditRequested(
            deckIndex_, BeatGridCommand::DoubleBpm, 0.0);
    });
    QAction* editBpm = gridMenu->addAction(tr("Edit BPM…"));
    connect(editBpm, &QAction::triggered, this, [this] {
        TrackDataPtr track = engine_->deck(deckIndex_).track();
        if (!track) {
            showPadFeedback(tr("Load a track before editing its beat grid"));
            return;
        }
        bool ok = false;
        const double bpm = QInputDialog::getDouble(
            this, tr("Edit beat-grid BPM"), tr("BPM:"), track->bpm,
            20.0, 400.0, 3, &ok, Qt::WindowFlags(), 0.001);
        if (ok) {
            emit beatGridEditRequested(
                deckIndex_, BeatGridCommand::SetBpm, bpm);
        }
    });
    gridBtn_->setMenu(gridMenu);
    quantizeBtn_->setCheckable(true);
    quantizeBtn_->setChecked(
        engine_->deck(deckIndex_).quantizeHotCues.load());
    quantizeBtn_->setToolTip(
        tr("Quantize hot cues and manual loop IN/OUT to whole beats"));
    cueBtn_->setToolTip(
        tr("Hold to preview from cue; press PLAY while held to continue playing"));
    for (QPushButton* b : {playBtn_, cueBtn_, syncBtn_, quantizeBtn_})
        b->setMinimumHeight(26);
    playBtn_->setFixedWidth(48);
    cueBtn_->setFixedWidth(44);
    syncBtn_->setFixedWidth(76);
    quantizeBtn_->setFixedWidth(52);
    gridBtn_->setMinimumHeight(26);
    gridBtn_->setFixedWidth(54);
    playBtn_->setStyleSheet(
        QStringLiteral("QPushButton:checked { background:%1; color:black; "
                       "font-weight:bold; } "
                       "QPushButton[hotCueDropTarget=\"true\"] { "
                       "border:2px solid %1; background:%2; color:white; "
                       "font-weight:bold; }")
            .arg(accent.name(), accent.darker(260).name()));
    quantizeBtn_->setStyleSheet(
        QStringLiteral("QPushButton:checked { background:%1; color:black; "
                       "font-weight:bold; }")
            .arg(accent.name()));
    transport->addWidget(playBtn_);
    transport->addWidget(cueBtn_);
    transport->addWidget(syncBtn_);
    transport->addWidget(quantizeBtn_);
    transport->addWidget(gridBtn_);
    transport->addWidget(preservePitchCheck_);
    mainCol->addLayout(transport);

    // Eight FLX4-style performance pads. The normal mode keys remain visible
    // next to the pads; shifted modes are in the SHIFT MODES popup. HOT CUE
    // preserves hold-preview and PLAY-latch semantics from the deck engine.
    auto* performanceArea = new QHBoxLayout;
    performanceArea->setSpacing(5);
    auto* auxiliaryControls = new QVBoxLayout;
    auxiliaryControls->setSpacing(2);
    auto* padsSection = new QVBoxLayout;
    padsSection->setSpacing(2);
    auto* padsAndModes = new QHBoxLayout;
    padsAndModes->setSpacing(6);
    auto* cues = new QGridLayout;
    cues->setSpacing(3);
    for (int i = 0; i < 8; ++i) {
        auto* b = new DragLatchButton(QString::number(i + 1));
        b->setObjectName(QStringLiteral("deck%1PerformancePad%2")
                             .arg(deckIndex_)
                             .arg(i + 1));
        b->setFixedSize(36, 26);
        b->setFocusPolicy(Qt::NoFocus);
        b->setContextMenuPolicy(Qt::CustomContextMenu);
        hotcueBtns_[i] = b;
        cues->addWidget(b, i / 4, i % 4, Qt::AlignLeft);
        connect(b, &QPushButton::pressed, this,
                [this, i] { handlePerformancePad(i, true); });
        connect(b, &QPushButton::released, this,
                [this, i] { handlePerformancePad(i, false); });
        b->dragMoved = [this, i](const QPoint& globalPosition) {
            updateHotCuePlayDropTarget(i, globalPosition);
        };
        b->dragReleased = [this, i](const QPoint& globalPosition) {
            finishHotCuePlayDrag(i, globalPosition);
            // QAbstractButton does not emit released when the pointer leaves
            // its hit area. Complete the held pad explicitly; the normal
            // released connection is harmlessly idempotent for in-pad drops.
            handlePerformancePad(i, false);
        };
        connect(b, &QPushButton::customContextMenuRequested, this,
                [this, b, i](const QPoint& pos) {
            configurePerformancePad(i, b->mapToGlobal(pos));
        });
    }
    auto* padBankColumn = new QVBoxLayout;
    padBankColumn->setSpacing(3);
    customBankCombo_ = new QComboBox(this);
    customBankCombo_->setObjectName(
        QStringLiteral("deck%1CustomBank").arg(deckIndex_));
    customBankCombo_->addItems({tr("CUSTOM: NORMAL"), tr("CUSTOM: TRANSITION")});
    customBankCombo_->setFixedSize(153, 19);
    customBankCombo_->setFocusPolicy(Qt::NoFocus);
    customBankCombo_->setStyleSheet(QStringLiteral("font-size:9px;"));
    QSizePolicy bankPolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    bankPolicy.setRetainSizeWhenHidden(true);
    customBankCombo_->setSizePolicy(bankPolicy);
    connect(customBankCombo_, &QComboBox::currentIndexChanged, this,
            [this](int index) {
                setCustomPadBank(index == 1 ? CustomPadBank::Transition
                                            : CustomPadBank::Normal);
            });
    padBankColumn->addWidget(customBankCombo_);
    padBankColumn->addLayout(cues);
    padsAndModes->addLayout(padBankColumn);

    auto* modes = new QGridLayout;
    modes->setSpacing(2);
    static constexpr PerformancePadMode kNormalModes[4] = {
        PerformancePadMode::HotCue, PerformancePadMode::PadFx1,
        PerformancePadMode::BeatJump, PerformancePadMode::Sampler};
    for (int i = 0; i < 4; ++i) {
        auto* b = new FitPushButton(
            QLatin1String(performancePadModeLabel(kNormalModes[i])), this);
        b->setObjectName(
            QStringLiteral("deck%1PerformanceMode%2")
                .arg(deckIndex_)
                .arg(QLatin1String(performancePadModeKey(kNormalModes[i]))));
        b->setFixedHeight(19);
        b->setFixedWidth(48);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tr("Select %1 performance pads")
                          .arg(QLatin1String(
                              performancePadModeLabel(kNormalModes[i]))));
        const PerformancePadMode mode = kNormalModes[i];
        connect(b, &QPushButton::clicked, this,
                [this, mode] { setPerformancePadMode(mode); });
        normalModeBtns_[i] = b;
        modes->addWidget(b, i, 0);
    }

    shiftedModesBtn_ = new FitToolButton(this);
    shiftedModesBtn_->setText(tr("SHIFT MODES ▾"));
    shiftedModesBtn_->setPopupMode(QToolButton::InstantPopup);
    shiftedModesBtn_->setToolTip(
        tr("Show KEYBOARD, PAD FX2, BEAT LOOP, and KEY SHIFT"));
    shiftedModesBtn_->setFocusPolicy(Qt::NoFocus);
    shiftedModesBtn_->setFixedHeight(19);
    shiftedModesBtn_->setFixedWidth(48);
    auto* shiftedMenu = new QMenu(shiftedModesBtn_);
    static constexpr PerformancePadMode kShiftModes[4] = {
        PerformancePadMode::Keyboard, PerformancePadMode::PadFx2,
        PerformancePadMode::BeatLoop, PerformancePadMode::KeyShift};
    for (const PerformancePadMode mode : kShiftModes) {
        QAction* action = shiftedMenu->addAction(
            QLatin1String(performancePadModeLabel(mode)));
        connect(action, &QAction::triggered, this,
                [this, mode] { setPerformancePadMode(mode); });
    }
    shiftedModesBtn_->setMenu(shiftedMenu);
    modes->addWidget(shiftedModesBtn_, 4, 0);
    padsAndModes->addLayout(modes);
    padsAndModes->addStretch(1);
    padsSection->addLayout(padsAndModes);

    padStatusLabel_ = new ElidedFeedbackLabel(this);
    padStatusLabel_->setObjectName(
        QStringLiteral("deck%1PadFeedback").arg(deckIndex_));
    padStatusLabel_->setFixedHeight(13);
    padStatusLabel_->setMinimumWidth(0);
    padStatusLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    padStatusLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-size:9px;").arg(themeDimText().name()));
    padsSection->addWidget(padStatusLabel_);

    jogWheel_ = new JogWheelWidget(deckIndex_, bus_, this);
    beatLabel_ = new QLabel(tr("BEAT —"), this);
    beatLabel_->setObjectName(
        QStringLiteral("deck%1BeatCounter").arg(deckIndex_));
    beatLabel_->setFixedSize(72, 14);
    beatLabel_->setAlignment(Qt::AlignCenter);
    beatLabel_->setStyleSheet(
        QStringLiteral("font-family:monospace; font-size:9px; color:%1;")
            .arg(themeDimText().name()));
    beatLabel_->setToolTip(
        tr("Canonical track beat used by portable transition files"));
    auto* platterColumn = new QVBoxLayout;
    platterColumn->setContentsMargins(0, 0, 0, 0);
    platterColumn->setSpacing(1);
    platterColumn->addWidget(jogWheel_, 0, Qt::AlignHCenter);
    platterColumn->addWidget(beatLabel_, 0, Qt::AlignHCenter);
    performanceArea->addLayout(platterColumn);
    performanceArea->addLayout(padsSection);
    syncPerformancePadUi();

    // Loop / beat-jump section: one compact row below the hot cues.
    // [1/2][1][2][4][8] auto-loop · [IN][OUT][EXIT] manual · [<½][2×>]
    // resize · [◀8][◀4][◀1][1▶][4▶][8▶] beat jump. All fire on press via
    // the bus; active loop length + IN/OUT state highlighted from refresh().
    auto* loopRow = new QHBoxLayout;
    loopRow->setSpacing(2);
    auto mkLoopBtn = [&](QHBoxLayout* row, const QString& text,
                         const QString& tip) {
        auto* b = new FitPushButton(text, this);
        b->setFixedHeight(18);
        b->setMinimumWidth(20);
        b->setStyleSheet(QString::fromLatin1(kLoopBtnBase));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        row->addWidget(b);
        return b;
    };
    auto mkGroupLabel = [&](QHBoxLayout* row, const QString& text) {
        auto* l = new QLabel(text, this);
        l->setStyleSheet(QStringLiteral("color:%1; font-size:8px;")
                             .arg(themeDimText().name()));
        row->addWidget(l);
    };
    mkGroupLabel(loopRow, tr("LOOP"));
    static const char* kAutoTexts[5] = {"1/2", "1", "2", "4", "8"};
    for (int i = 0; i < 5; ++i) {
        const double beats = kAutoLoopBeats[i];
        autoLoopBtns_[i] = mkLoopBtn(
            loopRow,
            QLatin1String(kAutoTexts[i]),
            tr("Auto loop %1 beat(s)").arg(beats));
        connect(autoLoopBtns_[i], &QPushButton::pressed, this,
                [this, beats] { dispatch(ControlId::LoopAuto, beats); });
    }
    loopRow->addSpacing(5);
    loopInBtn_ = mkLoopBtn(loopRow, tr("IN"), tr("Set loop in point"));
    loopInBtn_->setObjectName(
        QStringLiteral("deck%1LoopInButton").arg(deckIndex_));
    loopOutBtn_ = mkLoopBtn(loopRow, tr("OUT"), tr("Set loop out point + activate"));
    loopExitBtn_ = mkLoopBtn(loopRow, tr("EXIT"), tr("Exit the active loop"));
    connect(loopInBtn_, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::LoopIn); });
    connect(loopOutBtn_, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::LoopOut); });
    connect(loopExitBtn_, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::LoopExit); });
    loopRow->addSpacing(5);
    auto* halveBtn = mkLoopBtn(loopRow, QStringLiteral("<½"), tr("Halve loop length"));
    auto* doubleBtn = mkLoopBtn(loopRow, QStringLiteral("2×>"),
                                tr("Double loop length"));
    connect(halveBtn, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::LoopHalve); });
    connect(doubleBtn, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::LoopDouble); });
    loopRow->addStretch(1);
    auxiliaryControls->addLayout(loopRow);

    auto* jumpRow = new QHBoxLayout;
    jumpRow->setSpacing(2);
    mkGroupLabel(jumpRow, tr("JUMP"));
    static const struct { const char* text; double beats; } kJumps[6] = {
        {"◀8", -8}, {"◀4", -4}, {"◀1", -1},
        {"1▶", 1},  {"4▶", 4},  {"8▶", 8},
    };
    for (const auto& j : kJumps) {
        auto* b = mkLoopBtn(jumpRow, QString::fromUtf8(j.text),
                            tr("Beat jump %1 beats").arg(j.beats));
        const double beats = j.beats;
        if (std::abs(beats)==8)
            b->setToolTip(b->toolTip()+tr(" · Keyboard in the main deck view: %1")
                .arg(QChar(beats < 0 ? kDeckJumpBackKeys[deckIndex_] : kDeckJumpForwardKeys[deckIndex_])));
        connect(b, &QPushButton::pressed, this,
                [this, beats] { dispatch(ControlId::BeatJump, beats); });
    }
    jumpRow->addStretch(1);
    auxiliaryControls->addLayout(jumpRow);

    // FX strip: one compact ~20 px row below the loop/jump row.
    // FX [ECHO|REVERB|FLANGER] [ON] WET(dial) BEATS [<][1/2][>]
    // All dispatch through the bus (Origin::Ui); state mirrors the deck's
    // fx* atomics on the 30 Hz refresh under QSignalBlocker.
    auto* fxRow = new QHBoxLayout;
    fxRow->setSpacing(2);
    auto mkFxLabel = [&](const QString& text) {
        auto* l = new QLabel(text, this);
        l->setStyleSheet(QStringLiteral("color:%1; font-size:8px;")
                             .arg(themeDimText().name()));
        fxRow->addWidget(l);
        return l;
    };
    mkFxLabel(tr("FX"));
    fxTypeCombo_ = new QComboBox(this);
    fxTypeCombo_->addItems({tr("ECHO"), tr("REVERB"), tr("FLANGER")});
    fxTypeCombo_->setFixedHeight(18);
    fxTypeCombo_->setStyleSheet(
        QStringLiteral("QComboBox { font-size: 9px; padding: 0px 4px; }"));
    fxTypeCombo_->setFocusPolicy(Qt::NoFocus);
    fxTypeCombo_->setToolTip(tr("FX type"));
    fxRow->addWidget(fxTypeCombo_);
    connect(fxTypeCombo_, &QComboBox::activated, this,
            [this](int index) { dispatch(ControlId::FxType, index); });

    fxOnBtn_ = new FitPushButton(tr("ON"), this);
    fxOnBtn_->setCheckable(true);
    fxOnBtn_->setFixedHeight(18);
    fxOnBtn_->setMinimumWidth(26);
    fxOnBtn_->setStyleSheet(QString::fromLatin1(kLoopBtnBase));
    fxOnBtn_->setFocusPolicy(Qt::NoFocus);
    fxOnBtn_->setToolTip(tr("Engage / disengage the deck FX"));
    fxRow->addWidget(fxOnBtn_);
    connect(fxOnBtn_, &QPushButton::toggled, this, [this](bool checked) {
        if (!fxOnBtn_->signalsBlocked())
            dispatch(ControlId::FxOn, checked ? 1.0 : 0.0);
    });

    fxRow->addSpacing(4);
    mkFxLabel(tr("WET"));
    fxWetDial_ = new QDial(this);
    fxWetDial_->setRange(0, 100);
    fxWetDial_->setValue(50);
    fxWetDial_->setWrapping(false);
    fxWetDial_->setNotchesVisible(false);
    fxWetDial_->setFixedSize(20, 20);
    fxWetDial_->setFocusPolicy(Qt::NoFocus);
    fxWetDial_->setToolTip(tr("FX dry/wet"));
    fxRow->addWidget(fxWetDial_);
    connect(fxWetDial_, &QDial::valueChanged, this, [this](int v) {
        if (!fxWetDial_->signalsBlocked())
            dispatch(ControlId::FxWet, v / 100.0);
    });

    fxRow->addSpacing(4);
    mkFxLabel(tr("BEATS"));
    auto mkBeatsBtn = [&](const QString& text, const QString& tip) {
        auto* b = new FitPushButton(text, this);
        b->setFixedHeight(18);
        b->setFixedWidth(18);
        b->setStyleSheet(QString::fromLatin1(kLoopBtnBase));
        b->setToolTip(tip);
        b->setFocusPolicy(Qt::NoFocus);
        fxRow->addWidget(b);
        return b;
    };
    auto* beatsDn = mkBeatsBtn(QStringLiteral("<"), tr("Halve FX beats"));
    fxBeatsLabel_ = new QLabel(QStringLiteral("1/2"), this);
    fxBeatsLabel_->setAlignment(Qt::AlignCenter);
    fxBeatsLabel_->setMinimumWidth(22);
    fxBeatsLabel_->setStyleSheet(
        QStringLiteral("font-family:monospace; font-size:9px;"));
    fxRow->addWidget(fxBeatsLabel_);
    auto* beatsUp = mkBeatsBtn(QStringLiteral(">"), tr("Double FX beats"));
    auto dispatchBeats = [this](double factor) {
        const double cur = engine_->deck(deckIndex_).fxBeats.load();
        const double next = std::clamp(cur * factor, 0.25, 4.0);
        dispatch(ControlId::FxBeats, next);
        fxBeatsLabel_->setText(formatFxBeats(next)); // instant; refresh mirrors
    };
    connect(beatsDn, &QPushButton::pressed, this,
            [dispatchBeats] { dispatchBeats(0.5); });
    connect(beatsUp, &QPushButton::pressed, this,
            [dispatchBeats] { dispatchBeats(2.0); });
    fxRow->addStretch(1);
    auxiliaryControls->addLayout(fxRow);

    // STEMS row: [STEMS] request button + four checkable pads
    // [VOCAL][MELODY][BASS][DRUMS] + stage/status label. States are driven
    // by MainWindow (setStemsIdle/InProgress/Ready) from StemSeparator
    // signals; pad toggles dispatch stem levels via the bus, and refresh()
    // mirrors the deck's stem* atomics back under QSignalBlocker.
    auto* stemsRow = new QHBoxLayout;
    stemsRow->setSpacing(2);
    {
        auto* l = new QLabel(tr("STEMS"), this);
        l->setStyleSheet(QStringLiteral("color:%1; font-size:8px;")
                             .arg(themeDimText().name()));
        stemsRow->addWidget(l);
    }
    stemsBtn_ = new FitPushButton(tr("STEMS"), this);
    stemsBtn_->setFixedHeight(18);
    stemsBtn_->setStyleSheet(QString::fromLatin1(kLoopBtnBase));
    stemsBtn_->setFocusPolicy(Qt::NoFocus);
    stemsBtn_->setToolTip(tr("Separate this track into stems (demucs — "
                             "takes a few minutes; cached afterwards)"));
    stemsRow->addWidget(stemsBtn_);
    connect(stemsBtn_, &QPushButton::clicked, this, [this] {
        if (stemsState_ == StemsState::Idle)
            emit stemsRequested(deckIndex_);
    });
    stemsRow->addSpacing(4);
    static const struct {
        const char* text;
        const char* color; // Serato stem pad colors
        ControlId id;
    } kStemPads[4] = {
        {"VOCAL", "#38c9b8", ControlId::StemVocals},
        {"MELODY", "#e8a13a", ControlId::StemMelody},
        {"BASS", "#7a5ae8", ControlId::StemBass},
        {"DRUMS", "#e05a8a", ControlId::StemDrums},
    };
    for (int i = 0; i < 4; ++i) {
        auto* b = new FitPushButton(QLatin1String(kStemPads[i].text), this);
        b->setCheckable(true);
        b->setChecked(true);   // all stems audible by default
        b->setEnabled(false);  // until separation finishes
        b->setFixedHeight(18);
        b->setMinimumWidth(38);
        b->setFocusPolicy(Qt::NoFocus);
        b->setStyleSheet(QString::fromLatin1(kLoopBtnBase) +
                         QStringLiteral("QPushButton:checked { background:%1; "
                                        "color:black; font-weight:bold; }")
                             .arg(QLatin1String(kStemPads[i].color)));
        const ControlId id = kStemPads[i].id;
        connect(b, &QPushButton::toggled, this, [this, b, id](bool checked) {
            if (!b->signalsBlocked())
                dispatch(id, checked ? 1.0 : 0.0);
        });
        stemPads_[i] = b;
        stemsRow->addWidget(b);
    }
    stemsStatusLabel_ = new QLabel(this);
    stemsStatusLabel_->setStyleSheet(
        QStringLiteral("color:%1; font-size:9px;").arg(themeDimText().name()));
    stemsRow->addSpacing(4);
    stemsRow->addWidget(stemsStatusLabel_);
    stemsRow->addStretch(1);
    auxiliaryControls->addLayout(stemsRow);
    setStemsIdle();
    auxiliaryControls->addStretch(1);
    performanceArea->addLayout(auxiliaryControls, 1);
    mainCol->addLayout(performanceArea);
    mainCol->addStretch(1);

    // Narrow vertical tempo slider column.
    auto* tempoCol = new QVBoxLayout;
    tempoLabel_ = new QLabel(tr("+0.0%"));
    tempoLabel_->setAlignment(Qt::AlignHCenter);
    tempoLabel_->setStyleSheet("font-family:monospace; font-size:11px;");
    tempoSlider_ = new QSlider(Qt::Vertical);
    tempoSlider_->setRange(-kTempoSteps, kTempoSteps);
    tempoSlider_->setValue(0);
    tempoSlider_->setTickPosition(QSlider::TicksBothSides);
    tempoSlider_->setTickInterval(kTempoSteps / 4);
    tempoCol->addWidget(tempoLabel_);
    tempoCol->addWidget(tempoSlider_, 1, Qt::AlignHCenter);
    auto* tempoCaption = new QLabel(tr("TEMPO"));
    tempoCaption->setAlignment(Qt::AlignHCenter);
    tempoCaption->setStyleSheet(
        QStringLiteral("color:%1; font-size:10px;").arg(themeDimText().name()));
    tempoCol->addWidget(tempoCaption);
    tempoRangeBtn_ = new FitToolButton(this);
    tempoRangeBtn_->setObjectName(
        QStringLiteral("deck%1TempoRange").arg(deckIndex_));
    tempoRangeBtn_->setPopupMode(QToolButton::InstantPopup);
    tempoRangeBtn_->setFixedWidth(54);
    tempoRangeBtn_->setToolTip(
        tr("Choose the tempo-fader range; SHIFT + SYNC cycles it on the FLX4"));
    auto* tempoRangeMenu = new QMenu(tempoRangeBtn_);
    for (const double range : kSeratoTempoRanges) {
        QAction* action = tempoRangeMenu->addAction(
            tr("±%1%").arg(range * 100.0, 0, 'f', 0));
        action->setCheckable(true);
        action->setData(range);
        connect(action, &QAction::triggered, this, [this, range] {
            dispatch(ControlId::TempoRange, range);
        });
    }
    tempoRangeBtn_->setMenu(tempoRangeMenu);
    tempoCol->addWidget(tempoRangeBtn_, 0, Qt::AlignHCenter);
    updateTempoRangeUi();

    // Mirror: tempo on the outer edge.
    if (deckIndex_ == 0) {
        outer->addLayout(tempoCol);
        outer->addLayout(mainCol, 1);
    } else {
        outer->addLayout(mainCol, 1);
        outer->addLayout(tempoCol);
    }

    // --- wiring: user actions -> bus (Origin::Ui) ---
    // toggled (not clicked): fires for mouse, keyboard, and accessibility
    // toggles alike; refresh() blocks signals when mirroring engine state.
    connect(playBtn_, &QPushButton::toggled, this, [this](bool checked) {
        Deck& deck = engine_->deck(deckIndex_);
        if (deck.previewActive()) {
            // The preview already made the transport look checked. A user's
            // PLAY click is a takeover gesture, not a request to stop.
            if (!checked) {
                QSignalBlocker block(playBtn_);
                playBtn_->setChecked(true);
            }
            dispatch(ControlId::Play);
            return;
        }
        dispatch(checked ? ControlId::Play : ControlId::Stop);
    });
    // CUE: press 1.0 / release 0.0 — hold-to-preview lives in the engine.
    connect(cueBtn_, &QPushButton::pressed, this,
            [this] { dispatch(ControlId::Cue, 1.0); });
    connect(cueBtn_, &QPushButton::released, this,
            [this] { dispatch(ControlId::Cue, 0.0); });
    connect(syncBtn_, &QPushButton::clicked, this,
            [this] { dispatch(ControlId::BeatSync); });
    connect(quantizeBtn_, &QPushButton::toggled, this, [this](bool enabled) {
        dispatch(ControlId::Quantize, enabled ? 1.0 : 0.0);
    });
    connect(preservePitchCheck_, &QCheckBox::toggled, this,
            [this](bool enabled) {
        engine_->deck(deckIndex_).preservePitch.store(
            enabled, std::memory_order_release);
        QSettings().setValue(
            QStringLiteral("decks/%1/preservePitch").arg(deckIndex_),
            enabled);
    });
    connect(tempoSlider_, &QSlider::valueChanged, this,
            &DeckWidget::onTempoSlider);
    connect(tempoSlider_, &QSlider::sliderReleased, this, [this] {
        // Soft center detent: snap when close to 0.
        if (std::abs(tempoSlider_->value()) <= kTempoSteps / 50)
            tempoSlider_->setValue(0);
    });

    // Mirror events from MIDI/Replay (and other widgets) into our controls.
    connect(bus_, &ControlBus::eventDispatched, this, &DeckWidget::onBusEvent);

    timer_ = new QTimer(this);
    timer_->setInterval(33); // ~30 Hz
    connect(timer_, &QTimer::timeout, this, &DeckWidget::refresh);
    timer_->start();

    trackChanged();
}

void DeckWidget::setTransitionEntry(double sec)
{
    waveform_->setTransitionEntry(sec);
}

void DeckWidget::setTransitionCues(const QList<double>& seconds,
                                   const QStringList& labels)
{
    waveform_->setTransitionCues(seconds, labels);
}

void DeckWidget::setTemporaryTransitionCues(
    const std::array<double, 8>& startSeconds,
    const std::array<double, 8>& endSeconds,
    const QStringList& labels, const QStringList& colors)
{
    const bool available = std::any_of(
        startSeconds.begin(), startSeconds.end(), [](double sec) {
            return std::isfinite(sec) && sec >= 0.0;
        });
    const bool newlyAvailable = available && !temporaryTransitionCuesAvailable_;
    // Release through the old bank before replacing it, so a held preview
    // cannot get stranded or send its release to a different kind of pad.
    if (newlyAvailable || (usesTransitionCustomBank() &&
        (startSeconds != temporaryTransitionCueSecs_ ||
         endSeconds != temporaryTransitionLoopEndSecs_)))
        releaseCustomPads();
    temporaryTransitionCueSecs_ = startSeconds;
    temporaryTransitionLoopEndSecs_ = endSeconds;
    temporaryTransitionCueLabels_ = labels;
    temporaryTransitionCueColors_ = colors;
    temporaryTransitionCuesAvailable_ = available;
    if (newlyAvailable) customPadBank_ = CustomPadBank::Transition;
    if (!available) customPadBank_ = CustomPadBank::Normal;
    engine_->deck(deckIndex_).setTransitionPerformanceSlots(
        startSeconds, endSeconds);
    syncPerformancePadUi();
}

void DeckWidget::clearTemporaryTransitionCues()
{
    if (usesTransitionCustomBank()) releaseCustomPads();
    temporaryTransitionCuesAvailable_ = false;
    customPadBank_ = CustomPadBank::Normal;
    temporaryTransitionCueSecs_.fill(-1.0);
    temporaryTransitionLoopEndSecs_.fill(-1.0);
    temporaryTransitionCueLabels_.clear();
    temporaryTransitionCueColors_.clear();
    engine_->deck(deckIndex_).clearTransitionCues();
    syncPerformancePadUi();
}

bool DeckWidget::usesTransitionCustomBank() const
{
    return temporaryTransitionCuesAvailable_ &&
           customPadBank_ == CustomPadBank::Transition;
}

void DeckWidget::releaseCustomPads()
{
    setPlayDropTargetVisible(false);
    for (int pad = 0; pad < kPerformancePadCount; ++pad)
        if (padIsPressed_[pad] &&
            pressedPadModes_[pad] == PerformancePadMode::Sampler)
            handlePerformancePad(pad, false);
}

void DeckWidget::setCustomPadBank(CustomPadBank bank)
{
    if (bank == CustomPadBank::Transition && !temporaryTransitionCuesAvailable_)
        bank = CustomPadBank::Normal;
    if (bank != customPadBank_) {
        releaseCustomPads();
        customPadBank_ = bank;
    }
    syncPerformancePadUi();
    showPadFeedback(usesTransitionCustomBank()
        ? tr("CUSTOM: TRANSITION · temporary cues/loops; edit in the transition editor")
        : tr("CUSTOM: NORMAL · saved loops, audio or stem echo; right-click a pad to edit"));
}

QWidget* DeckWidget::controlWidget(ControlId control) const
{
    switch (control) {
    case ControlId::Tempo:       return tempoSlider_;
    case ControlId::Quantize:    return quantizeBtn_;
    case ControlId::FxType:      return fxTypeCombo_;
    case ControlId::FxOn:        return fxOnBtn_;
    case ControlId::FxWet:       return fxWetDial_;
    case ControlId::StemVocals:  return stemPads_[0];
    case ControlId::StemMelody:  return stemPads_[1];
    case ControlId::StemBass:    return stemPads_[2];
    case ControlId::StemDrums:   return stemPads_[3];
    default:                     return nullptr;
    }
}

double DeckWidget::controlDisplayFraction(ControlId control, double value) const
{
    if (control == ControlId::Tempo) {
        const double range = engine_->deck(deckIndex_).tempoRange.load(
            std::memory_order_acquire);
        const int position = ratioToSlider(value, range);
        return std::clamp(
            static_cast<double>(position - tempoSlider_->minimum()) /
                std::max(1, tempoSlider_->maximum() - tempoSlider_->minimum()),
            0.0, 1.0);
    }
    return std::clamp(value, 0.0, 1.0);
}

void DeckWidget::loadPerformancePadSettings()
{
    QSettings settings;
    for (int modeIndex = 0; modeIndex < kPerformanceModeCount; ++modeIndex) {
        const auto mode = static_cast<PerformancePadMode>(modeIndex);
        for (int pad = 0; pad < kPerformancePadCount; ++pad) {
            PerformancePadAssignment assignment =
                defaultPerformancePadAssignment(mode, pad);
            const QString base = QStringLiteral("performancePads/deck%1/%2/pad%3/")
                .arg(deckIndex_)
                .arg(QLatin1String(performancePadModeKey(mode)))
                .arg(pad + 1);
            const int action = settings.value(base + QStringLiteral("action"),
                static_cast<int>(assignment.action)).toInt();
            if (action >= 0 && action <= static_cast<int>(PerformancePadAction::InstrumentalEcho))
                assignment.action = static_cast<PerformancePadAction>(action);
            assignment.value = settings.value(base + QStringLiteral("value"),
                                                assignment.value).toDouble();
            assignment.fxType = settings.value(base + QStringLiteral("fxType"),
                                                 assignment.fxType).toInt();
            assignment.fxWet = settings.value(base + QStringLiteral("fxWet"),
                                                assignment.fxWet).toDouble();
            assignment.fxBeats = settings.value(base + QStringLiteral("fxBeats"),
                                                  assignment.fxBeats).toDouble();
            assignment.label = settings.value(
                base + QStringLiteral("label"),
                QString::fromStdString(assignment.label)).toString().toStdString();
            assignment.resource = settings.value(
                base + QStringLiteral("resource"),
                QString::fromStdString(assignment.resource)).toString().toStdString();
            padAssignments_[modeIndex][pad] =
                sanitizePerformancePadAssignment(mode, pad, assignment);
        }
    }

    const int storedMode = settings.value(
        QStringLiteral("performancePads/deck%1/selectedMode").arg(deckIndex_),
        static_cast<int>(PerformancePadMode::HotCue)).toInt();
    if (storedMode >= 0 && storedMode < kPerformanceModeCount) {
        padMode_ = static_cast<PerformancePadMode>(storedMode);
        // The former host-only SAVED LOOP bank now shares the FLX4's real
        // SAMPLER bank. Preserve the user's selected function across upgrade.
        if (padMode_ == PerformancePadMode::SavedLoop)
            padMode_ = PerformancePadMode::Sampler;
    }
}

void DeckWidget::savePerformancePadAssignment(PerformancePadMode mode, int pad)
{
    if (pad < 0 || pad >= kPerformancePadCount) return;
    const int modeIndex = static_cast<int>(mode);
    if (modeIndex < 0 || modeIndex >= kPerformanceModeCount) return;

    const auto& assignment = padAssignments_[modeIndex][pad];
    const QString base = QStringLiteral("performancePads/deck%1/%2/pad%3/")
        .arg(deckIndex_)
        .arg(QLatin1String(performancePadModeKey(mode)))
        .arg(pad + 1);
    QSettings settings;
    settings.setValue(base + QStringLiteral("action"), static_cast<int>(assignment.action));
    settings.setValue(base + QStringLiteral("value"), assignment.value);
    settings.setValue(base + QStringLiteral("fxType"), assignment.fxType);
    settings.setValue(base + QStringLiteral("fxWet"), assignment.fxWet);
    settings.setValue(base + QStringLiteral("fxBeats"), assignment.fxBeats);
    settings.setValue(base + QStringLiteral("label"),
                      QString::fromStdString(assignment.label));
    settings.setValue(base + QStringLiteral("resource"),
                      QString::fromStdString(assignment.resource));
}

void DeckWidget::savePerformancePadMode()
{
    QSettings().setValue(
        QStringLiteral("performancePads/deck%1/selectedMode").arg(deckIndex_),
        static_cast<int>(padMode_));
}

void DeckWidget::setPerformancePadMode(PerformancePadMode mode)
{
    if (mode == PerformancePadMode::SavedLoop)
        mode = PerformancePadMode::Sampler;
    const int modeIndex = static_cast<int>(mode);
    if (modeIndex < 0 || modeIndex >= kPerformanceModeCount)
        return;

    if (mode == padMode_) {
        syncPerformancePadUi();
        return;
    }

    // A mode change must never strand a held hot-cue preview or a temporary
    // FX insert. Release each pressed pad using the mode it started in.
    for (int pad = 0; pad < kPerformancePadCount; ++pad) {
        if (padIsPressed_[pad]) handlePerformancePad(pad, false);
    }

    padMode_ = mode;
    savePerformancePadMode();
    syncPerformancePadUi();

    const QString modeLabel =
        QLatin1String(performancePadModeLabel(padMode_));
    if (padMode_ == PerformancePadMode::Sampler) {
        showPadFeedback(
            usesTransitionCustomBank()
                ? tr("CUSTOM: TRANSITION · temporary cues/loops; switch to NORMAL to edit your own pads")
                : tr("CUSTOM: NORMAL · empty pad captures the active loop; right-click "
                     "to edit or assign Vocal / Instrumental Echo"));
    } else if (padMode_ == PerformancePadMode::Keyboard ||
               padMode_ == PerformancePadMode::KeyShift) {
        showPadFeedback(tr("%1 is programmable; pitch-shift audio is not available yet")
                            .arg(modeLabel));
    } else {
        showPadFeedback(tr("%1 · right-click a pad to program it").arg(modeLabel));
    }
}

void DeckWidget::triggerPerformancePad(
    PerformancePadMode mode, int pad, bool pressed)
{
    if (pad < 0 || pad >= kPerformancePadCount)
        return;
    // A late release belongs to the layer in which the pad was pressed; it
    // must not switch the UI back after the user selected another layer.
    if (pressed && mode != padMode_)
        setPerformancePadMode(mode);
    handlePerformancePad(pad, pressed);
}

void DeckWidget::clearHotCue(int pad)
{
    if (pad < 0 || pad >= kPerformancePadCount)
        return;
    if (TrackDataPtr track = engine_->deck(deckIndex_).track()) {
        track->hotCues[pad] = -1.0;
        emit trackPerformanceMetadataChanged(deckIndex_);
        syncPerformancePadUi();
        waveform_->update();
        showPadFeedback(tr("Removed hot cue %1").arg(pad + 1));
    }
}

void DeckWidget::requestHotCueClear(int pad)
{
    if (pad < 0 || pad >= kPerformancePadCount)
        return;
    emit hotCueRemovalRequested(deckIndex_, pad);
}

void DeckWidget::dispatchPerformancePadGesture(PerformancePadMode mode, int pad)
{
    if (pad < 0 || pad >= kPerformancePadCount)
        return;
    const auto control = static_cast<ControlId>(
        static_cast<int>(ControlId::PerformancePad1) + pad);
    // The value carries the selected layer. AudioEngine ignores these host-only
    // controls; TransitionRecorder consumes the event as a physical-gesture
    // hint for the immediately following audible state change.
    dispatch(control, static_cast<double>(static_cast<int>(mode)));
}

unsigned int DeckWidget::performancePadLedMask(
    PerformancePadMode mode) const
{
    const int modeIndex = static_cast<int>(mode);
    if (modeIndex < 0 || modeIndex >= kPerformanceModeCount)
        return 0;

    const TrackDataPtr track = engine_->deck(deckIndex_).track();
    unsigned int mask = 0;
    for (int pad = 0; pad < kPerformancePadCount; ++pad) {
        if (mode == PerformancePadMode::Sampler &&
            usesTransitionCustomBank()) {
            if (std::isfinite(temporaryTransitionCueSecs_[pad]) &&
                temporaryTransitionCueSecs_[pad] >= 0.0)
                mask |= 1U << static_cast<unsigned int>(pad);
            continue;
        }
        const auto& assignment = padAssignments_[modeIndex][pad];
        bool enabled = false;
        switch (assignment.action) {
        case PerformancePadAction::HotCue:
            enabled = track && track->hotCues[pad] >= 0.0;
            break;
        case PerformancePadAction::SamplerSlot:
            enabled = !assignment.resource.empty() ||
                      (track && track->savedLoops[pad].isSet());
            break;
        case PerformancePadAction::SavedLoop:
            enabled = track && track->savedLoops[pad].isSet();
            break;
        case PerformancePadAction::VocalEcho:
        case PerformancePadAction::InstrumentalEcho:
            enabled = track && engine_->deck(deckIndex_).stemsAttached();
            break;
        case PerformancePadAction::FxHold:
        case PerformancePadAction::BeatJump:
        case PerformancePadAction::BeatLoop:
        case PerformancePadAction::KeyboardNote:
        case PerformancePadAction::KeyShift:
            enabled = track != nullptr;
            break;
        }
        if (enabled)
            mask |= 1U << static_cast<unsigned int>(pad);
    }
    return mask;
}

unsigned int DeckWidget::performancePadPressedMask() const
{
    unsigned int mask = 0;
    for (int pad = 0; pad < kPerformancePadCount; ++pad) {
        if (padIsPressed_[pad])
            mask |= 1U << static_cast<unsigned int>(pad);
    }
    return mask;
}

void DeckWidget::beatGridChanged()
{
    syncLoopButtons();
    waveform_->update();
    refresh();
}

void DeckWidget::performanceMetadataChanged()
{
    syncPerformancePadUi();
    waveform_->update();
}

void DeckWidget::syncPerformancePadUi()
{
    if (customBankCombo_) {
        QSignalBlocker block(customBankCombo_);
        customBankCombo_->setCurrentIndex(usesTransitionCustomBank() ? 1 : 0);
        customBankCombo_->setVisible(padMode_ == PerformancePadMode::Sampler);
        customBankCombo_->setEnabled(temporaryTransitionCuesAvailable_);
        customBankCombo_->setToolTip(temporaryTransitionCuesAvailable_
            ? tr("NORMAL: your editable saved loops, custom audio and stem-echo pads. "
                 "TRANSITION: protected temporary cues/loops from the selected transition. "
                 "Switching banks does not change either bank or transition playback.")
            : tr("NORMAL: your editable saved loops, custom audio and stem-echo pads. "
                 "Select a transition with cues/loops to enable the TRANSITION bank."));
    }
    const QColor accent = deckAccent(deckIndex_);
    const QString modeBase = QStringLiteral(
        "QPushButton { padding:1px 4px; font-size:8px; }");
    const QString modeLit = modeBase + QStringLiteral(
        "QPushButton { background:%1; color:black; font-weight:bold; }")
        .arg(accent.name());
    static constexpr PerformancePadMode kNormalModes[4] = {
        PerformancePadMode::HotCue, PerformancePadMode::PadFx1,
        PerformancePadMode::BeatJump, PerformancePadMode::Sampler};
    for (int i = 0; i < 4; ++i) {
        if (normalModeBtns_[i])
            normalModeBtns_[i]->setStyleSheet(
                padMode_ == kNormalModes[i] ? modeLit : modeBase);
    }

    if (shiftedModesBtn_) {
        const bool shifted = performancePadModeIsShifted(padMode_);
        shiftedModesBtn_->setText(
            shifted
                ? tr("SHIFT: %1 ▾").arg(
                      QLatin1String(performancePadModeLabel(padMode_)))
                : tr("SHIFT MODES ▾"));
        shiftedModesBtn_->setStyleSheet(
            shifted
                ? QStringLiteral("QToolButton { background:%1; color:black; "
                                 "font-size:8px; font-weight:bold; }")
                      .arg(accent.name())
                : QStringLiteral("QToolButton { font-size:8px; }"));
    }

    const int modeIndex = static_cast<int>(padMode_);
    TrackDataPtr track = engine_->deck(deckIndex_).track();
    const bool hasTrack = track != nullptr;
    for (int pad = 0; pad < kPerformancePadCount; ++pad) {
        QPushButton* button = hotcueBtns_[pad];
        if (!button) continue;
        const auto& assignment = padAssignments_[modeIndex][pad];
        button->setText(QString::fromStdString(assignment.label).left(8));
        // Keep right-click programming available without a loaded track.
        // Left-click execution performs its own track guard with feedback.
        button->setEnabled(true);

        QString color;
        QString tooltip;
        const auto keyboardHint = tr("\nKeyboard: %1 (hold/release; follows the selected pad bank)")
            .arg(QChar(kDeckPadKeys[deckIndex_][pad]));
        if (padMode_ == PerformancePadMode::Sampler &&
            usesTransitionCustomBank()) {
            const bool set = std::isfinite(temporaryTransitionCueSecs_[pad]) &&
                             temporaryTransitionCueSecs_[pad] >= 0.0;
            const QString label = temporaryTransitionCueLabels_.value(pad);
            const bool savedLoop = set &&
                std::isfinite(temporaryTransitionLoopEndSecs_[pad]) &&
                temporaryTransitionLoopEndSecs_[pad] >
                    temporaryTransitionCueSecs_[pad];
            button->setText(label.isEmpty() ? tr("T%1").arg(pad + 1)
                                            : label.left(8));
            color = temporaryTransitionCueColors_.value(pad);
            if (color.isEmpty() && set) color = hotCueColor(pad).name();
            tooltip = set
                ? (savedLoop
                    ? tr("Temporary transition loop %1 — while playing, arm ahead or jump back if already past Loop OUT; while stopped, hold to preview and drag to PLAY to continue. Permanent track loops are unchanged")
                          .arg(pad + 1)
                    : tr("Temporary transition cue %1 — hold to preview; drag to PLAY to continue. Permanent track cues are unchanged")
                          .arg(pad + 1))
                : tr("Unused temporary transition cue slot %1").arg(pad + 1);
            button->setToolTip(tooltip + keyboardHint);
            if (color.isEmpty()) {
                button->setStyleSheet(QStringLiteral(
                    "QPushButton { font-size:9px; font-weight:bold; }"));
            } else {
                button->setStyleSheet(QStringLiteral(
                    "QPushButton { border:1px solid %1; color:%1; font-size:9px; "
                    "font-weight:bold; background:%2; } "
                    "QPushButton:pressed { background:%1; color:black; }")
                    .arg(color, QColor(color).darker(330).name()));
            }
            continue;
        }
        switch (assignment.action) {
        case PerformancePadAction::HotCue: {
            const bool set = track && track->hotCues[pad] >= 0.0;
            if (set) color = hotCueColor(pad).name();
            tooltip = tr("Hot cue %1 — hold to preview; drag and release over "
                         "PLAY to continue; SHIFT-click, right-click or Shift+%2: remove")
                          .arg(pad + 1).arg(QChar(kDeckPadKeys[deckIndex_][pad]));
            break;
        }
        case PerformancePadAction::VocalEcho:
        case PerformancePadAction::InstrumentalEcho:
            color = QStringLiteral("#38c9b8");
            tooltip = tr("Hold %1 at %2% wet, %3 beat(s); release restores the previous FX and stems. "
                         "Requires prepared stems. Right-click to assign or adjust.")
                .arg(assignment.action == PerformancePadAction::VocalEcho
                    ? tr("Vocal Echo (vocals only)") : tr("Instrumental Echo (melody, bass and drums)"))
                .arg(qRound(assignment.fxWet * 100.0)).arg(assignment.fxBeats);
            break;
        case PerformancePadAction::FxHold: {
            static constexpr const char* names[3] = {"ECHO", "REVERB", "FLANGER"};
            static constexpr const char* colors[3] = {"#38c9b8", "#a873e8", "#e8a13a"};
            color = QLatin1String(colors[std::clamp(assignment.fxType, 0, 2)]);
            tooltip = tr("Hold %1 at %2% wet, %3 beat(s); release restores the prior FX. "
                         "Right-click to program")
                .arg(QLatin1String(names[std::clamp(assignment.fxType, 0, 2)]))
                .arg(qRound(assignment.fxWet * 100.0))
                .arg(assignment.fxBeats);
            break;
        }
        case PerformancePadAction::BeatJump:
            color = QStringLiteral("#3977e8");
            tooltip = tr("Jump %1 beat(s), beat-aligned. Right-click to program")
                          .arg(assignment.value);
            break;
        case PerformancePadAction::BeatLoop:
            color = QStringLiteral("#e8a13a");
            tooltip = tr("Start a %1-beat loop. Right-click to program")
                          .arg(assignment.value);
            break;
        case PerformancePadAction::SavedLoop: {
            const SavedLoopSlot* slot = track ? &track->savedLoops[pad] : nullptr;
            const bool set = slot && slot->isSet();
            if (set) {
                color = QStringLiteral("#e8a13a");
                button->setText(slot->label.isEmpty()
                    ? tr("L%1").arg(pad + 1) : slot->label.left(8));
                tooltip = tr("Hold captured loop %1 (%2–%3 s) to preview; "
                             "press PLAY while held to continue. While playing, arm ahead or jump back if already past Loop OUT. Use LOOP EXIT to leave it. "
                             "Right-click to rename, replace, or clear")
                              .arg(pad + 1)
                              .arg(slot->startSec, 0, 'f', 2)
                              .arg(slot->endSec, 0, 'f', 2);
            } else {
                tooltip = tr("Empty CUSTOM slot %1; activate a loop, then press to capture it")
                              .arg(pad + 1);
            }
            break;
        }
        case PerformancePadAction::SamplerSlot: {
            const SavedLoopSlot* slot = track ? &track->savedLoops[pad] : nullptr;
            if (slot && slot->isSet()) {
                color = QStringLiteral("#e8a13a");
                button->setText(slot->label.isEmpty()
                    ? tr("L%1").arg(pad + 1) : slot->label.left(8));
                tooltip = tr("Hold captured loop %1 (%2–%3 s) to preview; press PLAY "
                             "while held to continue. While playing, arm ahead or jump back if already past Loop OUT. Use LOOP EXIT to leave it. "
                             "Right-click to edit the CUSTOM assignment")
                              .arg(pad + 1)
                              .arg(slot->startSec, 0, 'f', 2)
                              .arg(slot->endSec, 0, 'f', 2);
            } else {
                color = QStringLiteral("#d15a96");
                tooltip = assignment.resource.empty()
                    ? tr("Empty CUSTOM slot; activate a loop and press to capture it, "
                         "or right-click to assign audio")
                    : tr("Custom audio assigned: %1 (sample playback is not available yet); "
                         "an active loop can still be saved here")
                          .arg(QString::fromStdString(assignment.resource));
            }
            break;
        }
        case PerformancePadAction::KeyboardNote:
            color = QStringLiteral("#7a5ae8");
            tooltip = tr("Programmed note %1 (pitch-play engine unavailable); right-click to change")
                          .arg(assignment.value);
            break;
        case PerformancePadAction::KeyShift:
            color = QStringLiteral("#65b4df");
            tooltip = tr("Programmed key shift %1 semitone(s) (pitch engine unavailable); "
                         "right-click to change")
                          .arg(assignment.value);
            break;
        }
        button->setToolTip(tooltip + keyboardHint);

        if (color.isEmpty()) {
            button->setStyleSheet(QStringLiteral(
                "QPushButton { font-size:9px; font-weight:bold; }"));
        } else {
            button->setStyleSheet(QStringLiteral(
                "QPushButton { border:1px solid %1; color:%1; font-size:9px; "
                "font-weight:bold; background:%2; } "
                "QPushButton:pressed { background:%1; color:black; }")
                .arg(color, QColor(color).darker(330).name()));
        }
    }

    emit performancePadStateChanged(
        deckIndex_, static_cast<int>(padMode_),
        performancePadLedMask(padMode_), performancePadPressedMask());
}

void DeckWidget::handlePerformancePad(int pad, bool pressed)
{
    if (pad < 0 || pad >= kPerformancePadCount) return;

    if (!pressed) {
        if (!padIsPressed_[pad]) return;
        const PerformancePadMode pressedMode = pressedPadModes_[pad];
        if (pressedMode == PerformancePadMode::Sampler &&
            usesTransitionCustomBank()) {
            dispatchPerformancePadGesture(pressedMode, pad);
            const auto id = static_cast<ControlId>(
                static_cast<int>(ControlId::TransitionCue1) + pad);
            dispatch(id, 0.0);
            padReleasePending_[pad] = false;
            padIsPressed_[pad] = false;
            syncPerformancePadUi();
            return;
        }
        const auto& assignment =
            padAssignments_[static_cast<int>(pressedMode)][pad];
        if (assignment.action == PerformancePadAction::HotCue) {
            dispatchPerformancePadGesture(pressedMode, pad);
            const auto id = static_cast<ControlId>(
                static_cast<int>(ControlId::HotCue1) + pad);
            dispatch(id, 0.0);
        } else if (assignment.action == PerformancePadAction::FxHold ||
                   performancePadActionIsStemEcho(assignment.action)) {
            dispatchPerformancePadGesture(pressedMode, pad);
            endPadFx(pad);
        } else if (assignment.action == PerformancePadAction::SavedLoop ||
                   assignment.action == PerformancePadAction::SamplerSlot) {
            if (padReleasePending_[pad]) {
                dispatchPerformancePadGesture(pressedMode, pad);
                const auto id = static_cast<ControlId>(
                    static_cast<int>(ControlId::SavedLoop1) + pad);
                dispatch(id, 0.0);
            }
        }
        padReleasePending_[pad] = false;
        padIsPressed_[pad] = false;
        syncPerformancePadUi();
        return;
    }

    if (padIsPressed_[pad]) return;
    const auto& assignment =
        padAssignments_[static_cast<int>(padMode_)][pad];
    TrackDataPtr track = engine_->deck(deckIndex_).track();
    if (padMode_ == PerformancePadMode::Sampler &&
        usesTransitionCustomBank()) {
        if (!track || !std::isfinite(temporaryTransitionCueSecs_[pad]) ||
            temporaryTransitionCueSecs_[pad] < 0.0) {
            showPadFeedback(tr("That transition cue slot is empty"));
            return;
        }
        padIsPressed_[pad] = true;
        padReleasePending_[pad] = false;
        pressedPadModes_[pad] = padMode_;
        dispatchPerformancePadGesture(padMode_, pad);
        const auto id = static_cast<ControlId>(
            static_cast<int>(ControlId::TransitionCue1) + pad);
        const Deck& deck = engine_->deck(deckIndex_);
        const double loopEnd = temporaryTransitionLoopEndSecs_[pad];
        const bool jumpBack = deck.playing.load() && !deck.previewActive() &&
            std::isfinite(loopEnd) && loopEnd > temporaryTransitionCueSecs_[pad] &&
            deck.positionSec() >= loopEnd;
        // Use the editor's explicit Stop/pad/Play launch gesture so the
        // recorder and replay preserve the jump without changing old recipes.
        if (jumpBack) dispatch(ControlId::Stop);
        dispatch(id, 1.0);
        if (jumpBack) {
            dispatch(ControlId::Play);
            showPadFeedback(tr("Jumped to Loop IN — looping continues"));
        }
        syncPerformancePadUi();
        return;
    }
    if (!track && performancePadActionIsSupported(assignment.action)) {
        showPadFeedback(tr("Load a track before using performance pads"));
        return;
    }
    if (assignment.action == PerformancePadAction::HotCue &&
        QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)) {
        requestHotCueClear(pad);
        return;
    }
    if (performancePadActionIsStemEcho(assignment.action) &&
        !engine_->deck(deckIndex_).stemsAttached()) {
        showPadFeedback(tr("Prepare stems with the STEMS button before using Vocal / Instrumental Echo. Nothing was changed."));
        return;
    }

    padIsPressed_[pad] = true;
    padReleasePending_[pad] = false;
    pressedPadModes_[pad] = padMode_;
    switch (assignment.action) {
    case PerformancePadAction::HotCue: {
        dispatchPerformancePadGesture(padMode_, pad);
        const bool wasSet = track->hotCues[pad] >= 0.0;
        const auto id = static_cast<ControlId>(
            static_cast<int>(ControlId::HotCue1) + pad);
        dispatch(id, 1.0);
        if (!wasSet && track->hotCues[pad] >= 0.0)
            emit trackPerformanceMetadataChanged(deckIndex_);
        waveform_->update();
        break;
    }
    case PerformancePadAction::VocalEcho:
    case PerformancePadAction::InstrumentalEcho:
    case PerformancePadAction::FxHold:
        dispatchPerformancePadGesture(padMode_, pad);
        beginPadFx(pad, assignment);
        break;
    case PerformancePadAction::BeatJump:
        dispatchPerformancePadGesture(padMode_, pad);
        dispatch(ControlId::BeatJump, assignment.value);
        break;
    case PerformancePadAction::BeatLoop:
        dispatchPerformancePadGesture(padMode_, pad);
        dispatch(ControlId::LoopAuto, assignment.value);
        waveform_->update();
        break;
    case PerformancePadAction::SavedLoop:
    case PerformancePadAction::SamplerSlot: {
        Deck& deck = engine_->deck(deckIndex_);
        SavedLoopSlot& slot = track->savedLoops[pad];
        if (!slot.isSet()) {
            const double start = deck.loopStartSec.load();
            const double end = deck.loopEndSec.load();
            if (!deck.loopActive.load() || !std::isfinite(start) ||
                !std::isfinite(end) || !(end > start)) {
                showPadFeedback(
                    assignment.resource.empty()
                        ? tr("Activate a loop to capture it here, or right-click to "
                             "assign a custom audio file")
                        : tr("Custom audio assignment saved, but sample playback is not "
                             "available yet"));
                break;
            }
            slot.startSec = start;
            slot.endSec = end;
            slot.label = tr("L%1").arg(pad + 1);
            emit trackPerformanceMetadataChanged(deckIndex_);
            showPadFeedback(tr("Saved active loop to %1").arg(slot.label));
        } else {
            const bool wasPlaying = deck.playing.load() &&
                                    !deck.previewActive();
            const double positionBefore = deck.positionSec();
            const bool jumpBack = wasPlaying && positionBefore >= slot.endSec;
            dispatchPerformancePadGesture(padMode_, pad);
            const auto id = static_cast<ControlId>(
                static_cast<int>(ControlId::SavedLoop1) + pad);
            if (jumpBack) dispatch(ControlId::Stop);
            dispatch(id, 1.0);
            if (jumpBack) dispatch(ControlId::Play);
            const QString loopName = slot.label.isEmpty()
                ? tr("captured loop %1").arg(pad + 1) : slot.label;
            if (wasPlaying) {
                // This press is a one-shot arm/jump. Releasing the physical
                // pad must not cancel it or emit a misleading replay event.
                padReleasePending_[pad] = false;
                if (jumpBack && deck.loopActive.load())
                    showPadFeedback(tr("Jumped to %1 — looping continues").arg(loopName));
                else if (deck.loopActive.load())
                    showPadFeedback(tr("Armed %1 — it will loop when playback reaches it")
                                        .arg(loopName));
                else
                    showPadFeedback(tr("Could not activate %1").arg(loopName));
            } else {
                // Paused decks retain the hot-cue-style hold preview; PLAY
                // takes ownership and release then leaves transport running.
                padReleasePending_[pad] = true;
                showPadFeedback(tr("Hold %1 to preview · press PLAY to continue")
                                    .arg(loopName));
            }
        }
        waveform_->update();
        break;
    }
    case PerformancePadAction::KeyboardNote:
        showPadFeedback(tr("Note %1 is programmed; pitch-play audio is not available yet")
                            .arg(QString::fromStdString(assignment.label)));
        break;
    case PerformancePadAction::KeyShift:
        showPadFeedback(tr("Key shift %1 is programmed; pitch-shift audio is not available yet")
                            .arg(QString::fromStdString(assignment.label)));
        break;
    }

    // Trigger-only pads do not need a later release. HOT CUE, saved-loop
    // previews, and momentary FX do.
    if (assignment.action != PerformancePadAction::HotCue &&
        assignment.action != PerformancePadAction::FxHold &&
        !performancePadActionIsStemEcho(assignment.action) &&
        assignment.action != PerformancePadAction::SavedLoop &&
        assignment.action != PerformancePadAction::SamplerSlot)
        padIsPressed_[pad] = false;
    syncPerformancePadUi();
}

void DeckWidget::beginPadFx(
    int pad, const PerformancePadAssignment& assignment)
{
    if (padFxSnapshot_.valid) {
        const int previousPad = padFxSnapshot_.pad;
        endPadFx(previousPad);
        if (previousPad >= 0 && previousPad < kPerformancePadCount)
            padIsPressed_[previousPad] = false;
    }

    Deck& deck = engine_->deck(deckIndex_);
    padFxSnapshot_.valid = true;
    padFxSnapshot_.pad = pad;
    padFxSnapshot_.type = deck.fxType.load();
    padFxSnapshot_.on = deck.fxOn.load();
    padFxSnapshot_.wet = deck.fxWet.load();
    padFxSnapshot_.beats = deck.fxBeats.load();
    padFxSnapshot_.track = deck.track();
    padFxSnapshot_.mode = padMode_;
    padFxSnapshot_.restoreStems = performancePadActionIsStemEcho(assignment.action);
    padFxSnapshot_.stems = {deck.stemVocals.load(), deck.stemMelody.load(),
                            deck.stemBass.load(), deck.stemDrums.load()};
    const auto action = [this, pad](ControlId id, double value) {
        dispatchPerformancePadGesture(padMode_, pad);
        dispatch(id, value);
    };

    if (padFxSnapshot_.restoreStems) {
        const bool vocals = assignment.action == PerformancePadAction::VocalEcho;
        action(ControlId::StemVocals, vocals ? 1.0 : 0.0);
        action(ControlId::StemMelody, vocals ? 0.0 : 1.0);
        action(ControlId::StemBass, vocals ? 0.0 : 1.0);
        action(ControlId::StemDrums, vocals ? 0.0 : 1.0);
    }

    action(ControlId::FxType, assignment.fxType);
    action(ControlId::FxWet, assignment.fxWet);
    action(ControlId::FxBeats, assignment.fxBeats);
    action(ControlId::FxOn, 1.0);
}

void DeckWidget::endPadFx(int pad)
{
    if (!padFxSnapshot_.valid || padFxSnapshot_.pad != pad) return;
    const PadFxSnapshot snapshot = padFxSnapshot_;
    padFxSnapshot_.valid = false;
    padFxSnapshot_.pad = -1;
    padFxSnapshot_.track.reset();
    // Loading another song resets that deck's stems. A late release must not
    // apply the old song's FX/stem snapshot to the replacement.
    if (snapshot.track != engine_->deck(deckIndex_).track()) return;
    const auto action = [this, pad, &snapshot](ControlId id, double value) {
        dispatchPerformancePadGesture(snapshot.mode, pad);
        dispatch(id, value);
    };

    // Fully disengage the momentary effect before restoring the previous slot.
    // All changes still travel through ControlBus and remain recordable.
    action(ControlId::FxOn, 0.0);
    action(ControlId::FxType, snapshot.type);
    action(ControlId::FxWet, snapshot.wet);
    action(ControlId::FxBeats, snapshot.beats);
    if (snapshot.on) action(ControlId::FxOn, 1.0);
    if (snapshot.restoreStems) {
        action(ControlId::StemVocals, snapshot.stems[0]);
        action(ControlId::StemMelody, snapshot.stems[1]);
        action(ControlId::StemBass, snapshot.stems[2]);
        action(ControlId::StemDrums, snapshot.stems[3]);
    }
}

void DeckWidget::showPadFeedback(const QString& text)
{
    if (!padStatusLabel_) return;
    const int serial = ++padFeedbackSerial_;
    padStatusLabel_->setFullText(text);
    QTimer::singleShot(3500, this, [this, serial] {
        if (serial == padFeedbackSerial_)
            padStatusLabel_->setFullText(QString());
    });
}

bool DeckWidget::canDragHotCueToPlay(int pad) const
{
    if (pad < 0 || pad >= kPerformancePadCount || !padIsPressed_[pad])
        return false;
    const PerformancePadMode pressedMode = pressedPadModes_[pad];
    if (pressedMode == PerformancePadMode::Sampler &&
        usesTransitionCustomBank())
        return std::isfinite(temporaryTransitionCueSecs_[pad]) &&
               temporaryTransitionCueSecs_[pad] >= 0.0;
    const auto& assignment =
        padAssignments_[static_cast<int>(pressedMode)][pad];
    const TrackDataPtr track = engine_->deck(deckIndex_).track();
    return assignment.action == PerformancePadAction::HotCue && track &&
           std::isfinite(track->hotCues[pad]) && track->hotCues[pad] >= 0.0;
}

void DeckWidget::setPlayDropTargetVisible(bool visible)
{
    if (!playBtn_ || playDropTargetVisible_ == visible) return;
    playDropTargetVisible_ = visible;
    playBtn_->setProperty("hotCueDropTarget", visible);
    playBtn_->style()->unpolish(playBtn_);
    playBtn_->style()->polish(playBtn_);
    playBtn_->update();
}

void DeckWidget::updateHotCuePlayDropTarget(
    int pad, const QPoint& globalPosition)
{
    const bool overPlay = canDragHotCueToPlay(pad) && playBtn_ &&
        playBtn_->rect().contains(playBtn_->mapFromGlobal(globalPosition));
    if (overPlay && !playDropTargetVisible_) {
        const bool transitionLoop =
            pressedPadModes_[pad] == PerformancePadMode::Sampler &&
            usesTransitionCustomBank() &&
            std::isfinite(temporaryTransitionLoopEndSecs_[pad]) &&
            temporaryTransitionLoopEndSecs_[pad] >
                temporaryTransitionCueSecs_[pad];
        showPadFeedback(transitionLoop
            ? tr("Release over PLAY to keep this transition loop playing")
            : tr("Release over PLAY to keep this hot cue playing"));
    }
    setPlayDropTargetVisible(overPlay);
}

void DeckWidget::finishHotCuePlayDrag(
    int pad, const QPoint& globalPosition)
{
    const bool latch = canDragHotCueToPlay(pad) && playBtn_ &&
        playBtn_->rect().contains(playBtn_->mapFromGlobal(globalPosition));
    setPlayDropTargetVisible(false);
    if (!latch) return;

    // This executes before the pad button emits released. PLAY therefore
    // takes ownership of the held cue/loop preview, and the subsequent pad
    // release is intentionally a no-op in the deck preview handler.
    dispatch(ControlId::Play);
    const bool transitionLoop =
        pressedPadModes_[pad] == PerformancePadMode::Sampler &&
        usesTransitionCustomBank() &&
        std::isfinite(temporaryTransitionLoopEndSecs_[pad]) &&
        temporaryTransitionLoopEndSecs_[pad] >
            temporaryTransitionCueSecs_[pad];
    showPadFeedback(transitionLoop
        ? tr("Transition loop latched — playback continues")
        : tr("Hot cue latched — playback continues"));
}

void DeckWidget::configurePerformancePad(int pad, const QPoint& position)
{
    if (pad < 0 || pad >= kPerformancePadCount) return;
    if (padMode_ == PerformancePadMode::Sampler &&
        usesTransitionCustomBank()) {
        showPadFeedback(
            tr("CUSTOM: TRANSITION is protected. Edit in the transition editor, "
               "or switch to CUSTOM: NORMAL above the pads to edit your own loops."));
        return;
    }
    TrackDataPtr track = engine_->deck(deckIndex_).track();
    if (padMode_ == PerformancePadMode::HotCue) {
        if (track) {
            requestHotCueClear(pad);
        }
        return;
    }

    if (padMode_ == PerformancePadMode::Sampler ||
        padMode_ == PerformancePadMode::SavedLoop) {
        if (!track) {
            showPadFeedback(tr("Load a track before editing CUSTOM pads"));
            return;
        }
        SavedLoopSlot& slot = track->savedLoops[pad];
        auto& sampler = padAssignments_[
            static_cast<int>(PerformancePadMode::Sampler)][pad];
        Deck& deck = engine_->deck(deckIndex_);
        const double activeStart = deck.loopStartSec.load();
        const double activeEnd = deck.loopEndSec.load();
        const bool canCapture = deck.loopActive.load() &&
            std::isfinite(activeStart) && std::isfinite(activeEnd) &&
            activeEnd > activeStart;

        QMenu menu(this);
        QAction* heading = menu.addAction(
            tr("CUSTOM: NORMAL · PAD %1").arg(pad + 1));
        heading->setEnabled(false);
        menu.addSeparator();
        auto persistCustom = [this, pad] {
            auto& changed = padAssignments_[static_cast<int>(PerformancePadMode::Sampler)][pad];
            changed = sanitizePerformancePadAssignment(PerformancePadMode::Sampler, pad, changed);
            savePerformancePadAssignment(PerformancePadMode::Sampler, pad);
            syncPerformancePadUi();
        };
        QMenu* actionMenu = menu.addMenu(tr("Pad action"));
        for (auto kind : {PerformancePadAction::SamplerSlot, PerformancePadAction::VocalEcho,
                          PerformancePadAction::InstrumentalEcho}) {
            const QString label = kind == PerformancePadAction::VocalEcho ? tr("Vocal Echo")
                : kind == PerformancePadAction::InstrumentalEcho ? tr("Instrumental Echo")
                : tr("Saved loop / custom audio");
            QAction* choose = actionMenu->addAction(label);
            choose->setCheckable(true);
            choose->setChecked(sampler.action == kind);
            connect(choose, &QAction::triggered, this, [this, pad, kind, persistCustom] {
                releaseCustomPads();
                auto& changed = padAssignments_[static_cast<int>(PerformancePadMode::Sampler)][pad];
                changed.action = kind;
                changed.label = kind == PerformancePadAction::VocalEcho ? "VOC ECHO"
                    : kind == PerformancePadAction::InstrumentalEcho ? "INS ECHO"
                    : changed.resource.empty() ? "S" + std::to_string(pad + 1)
                    : QFileInfo(QString::fromStdString(changed.resource)).completeBaseName().left(8).toStdString();
                persistCustom();
                showPadFeedback(performancePadActionIsStemEcho(kind)
                    ? tr("Hold the pad for stem echo; release restores FX and stems. Saved loops are kept; switch Pad action to use them.")
                    : tr("CUSTOM pad restored to saved-loop / audio mode"));
            });
        }
        if (performancePadActionIsStemEcho(sampler.action)) {
            QMenu* wetMenu = menu.addMenu(tr("Echo wet level"));
            for (double wet : {0.25, 0.5, 0.75, 1.0}) {
                QAction* change = wetMenu->addAction(tr("%1%").arg(qRound(wet * 100)));
                change->setCheckable(true);
                change->setChecked(std::abs(sampler.fxWet - wet) < 1e-9);
                connect(change, &QAction::triggered, this, [this, pad, wet, persistCustom] {
                    releaseCustomPads();
                    padAssignments_[static_cast<int>(PerformancePadMode::Sampler)][pad].fxWet = wet;
                    persistCustom();
                });
            }
            QMenu* beatsMenu = menu.addMenu(tr("Echo beats"));
            for (double beats : {0.25, 0.5, 1.0, 2.0, 4.0}) {
                QAction* change = beatsMenu->addAction(formatFxBeats(beats));
                change->setCheckable(true);
                change->setChecked(std::abs(sampler.fxBeats - beats) < 1e-9);
                connect(change, &QAction::triggered, this, [this, pad, beats, persistCustom] {
                    releaseCustomPads();
                    padAssignments_[static_cast<int>(PerformancePadMode::Sampler)][pad].fxBeats = beats;
                    persistCustom();
                });
            }
        }
        menu.addSeparator();
        QAction* capture = menu.addAction(
            slot.isSet() ? tr("Replace with active loop") : tr("Save active loop"));
        capture->setEnabled(canCapture);
        connect(capture, &QAction::triggered, this, [this, track, pad,
                                                     activeStart, activeEnd] {
            SavedLoopSlot& changed = track->savedLoops[pad];
            changed.startSec = activeStart;
            changed.endSec = activeEnd;
            if (changed.label.isEmpty()) changed.label = tr("L%1").arg(pad + 1);
            releaseCustomPads();
            padAssignments_[static_cast<int>(PerformancePadMode::Sampler)][pad].action =
                PerformancePadAction::SamplerSlot;
            savePerformancePadAssignment(PerformancePadMode::Sampler, pad);
            emit trackPerformanceMetadataChanged(deckIndex_);
            syncPerformancePadUi();
            showPadFeedback(tr("Saved active loop to %1").arg(changed.label));
        });
        QAction* rename = menu.addAction(tr("Rename captured loop…"));
        rename->setEnabled(slot.isSet());
        connect(rename, &QAction::triggered, this, [this, track, pad] {
            SavedLoopSlot& changed = track->savedLoops[pad];
            bool ok = false;
            const QString label = QInputDialog::getText(
                this, tr("Rename captured loop"), tr("Short label:"),
                QLineEdit::Normal,
                changed.label.isEmpty() ? tr("L%1").arg(pad + 1)
                                        : changed.label,
                &ok).trimmed();
            if (!ok || label.isEmpty()) return;
            changed.label = label.left(8);
            emit trackPerformanceMetadataChanged(deckIndex_);
            syncPerformancePadUi();
            showPadFeedback(tr("Renamed captured loop to %1").arg(changed.label));
        });
        QAction* clear = menu.addAction(tr("Clear captured loop"));
        clear->setEnabled(slot.isSet());
        connect(clear, &QAction::triggered, this, [this, track, pad] {
            track->savedLoops[pad] = SavedLoopSlot {};
            emit trackPerformanceMetadataChanged(deckIndex_);
            syncPerformancePadUi();
            showPadFeedback(tr("Cleared captured loop %1").arg(pad + 1));
        });

        menu.addSeparator();
        QAction* chooseSample = menu.addAction(tr("Assign custom audio file…"));
        connect(chooseSample, &QAction::triggered, this, [this, pad] {
            auto& changed = padAssignments_[
                static_cast<int>(PerformancePadMode::Sampler)][pad];
            const QString existing = QString::fromStdString(changed.resource);
            const QString path = QFileDialog::getOpenFileName(
                this, tr("Assign custom slot"), existing,
                tr("Audio files (*.wav *.aif *.aiff *.flac *.mp3 *.m4a);;All files (*)"));
            if (path.isEmpty()) return;
            releaseCustomPads();
            changed.action = PerformancePadAction::SamplerSlot;
            changed.resource = path.toStdString();
            // A saved loop has its own per-track label and takes visual
            // priority; this label is retained for the sampler fallback.
            changed.label = QFileInfo(path).completeBaseName().left(8)
                                .toStdString();
            savePerformancePadAssignment(PerformancePadMode::Sampler, pad);
            syncPerformancePadUi();
            showPadFeedback(tr("Saved custom assignment for pad %1")
                                .arg(pad + 1));
        });
        QAction* clearSample = menu.addAction(tr("Clear custom audio assignment"));
        clearSample->setEnabled(!sampler.resource.empty());
        connect(clearSample, &QAction::triggered, this, [this, pad] {
            auto& changed = padAssignments_[
                static_cast<int>(PerformancePadMode::Sampler)][pad];
            if (performancePadActionIsStemEcho(changed.action))
                changed.resource.clear();
            else
                changed = defaultPerformancePadAssignment(
                    PerformancePadMode::Sampler, pad);
            savePerformancePadAssignment(PerformancePadMode::Sampler, pad);
            syncPerformancePadUi();
            showPadFeedback(tr("Cleared custom assignment for pad %1")
                                .arg(pad + 1));
        });
        menu.exec(position);
        return;
    }

    const PerformancePadMode mode = padMode_;
    const int modeIndex = static_cast<int>(mode);
    auto& assignment = padAssignments_[modeIndex][pad];
    auto persistAndRefresh = [this, mode, pad] {
        auto& changed = padAssignments_[static_cast<int>(mode)][pad];
        changed = sanitizePerformancePadAssignment(mode, pad, changed);
        savePerformancePadAssignment(mode, pad);
        syncPerformancePadUi();
        showPadFeedback(tr("Saved %1 pad %2")
                            .arg(QLatin1String(performancePadModeLabel(mode)))
                            .arg(pad + 1));
    };

    QMenu menu(this);
    QAction* heading = menu.addAction(
        tr("%1 · PAD %2")
            .arg(QLatin1String(performancePadModeLabel(mode)))
            .arg(pad + 1));
    heading->setEnabled(false);
    menu.addSeparator();

    if (assignment.action == PerformancePadAction::BeatJump) {
        QMenu* beatsMenu = menu.addMenu(tr("Jump beats"));
        static constexpr double choices[] = {
            -64, -32, -16, -8, -4, -2, -1, 1, 2, 4, 8, 16, 32, 64};
        for (const double beats : choices) {
            const QString label = beats > 0
                ? QStringLiteral("+%1").arg(beats)
                : QString::number(beats);
            QAction* action = beatsMenu->addAction(label);
            action->setCheckable(true);
            action->setChecked(std::abs(assignment.value - beats) < 1e-9);
            connect(action, &QAction::triggered, this,
                    [&, beats, label] {
                assignment.value = beats;
                assignment.label = label.toStdString();
                persistAndRefresh();
            });
        }
    } else if (assignment.action == PerformancePadAction::BeatLoop) {
        QMenu* beatsMenu = menu.addMenu(tr("Loop length"));
        static constexpr double choices[] = {
            0.125, 0.25, 0.5, 1, 2, 4, 8, 16, 32, 64};
        for (const double beats : choices) {
            const QString label = formatFxBeats(beats);
            QAction* action = beatsMenu->addAction(
                tr("%1 beat(s)").arg(label));
            action->setCheckable(true);
            action->setChecked(std::abs(assignment.value - beats) < 1e-9);
            connect(action, &QAction::triggered, this,
                    [&, beats, label] {
                assignment.value = beats;
                assignment.label = label.toStdString();
                persistAndRefresh();
            });
        }
    } else if (assignment.action == PerformancePadAction::FxHold) {
        auto refreshFxLabel = [&assignment] {
            static constexpr const char* prefixes[3] = {"E", "R", "F"};
            assignment.label =
                (QLatin1String(prefixes[std::clamp(assignment.fxType, 0, 2)]) +
                 formatFxBeats(assignment.fxBeats)).toStdString();
        };

        QMenu* effectMenu = menu.addMenu(tr("Effect"));
        static constexpr const char* names[3] = {"ECHO", "REVERB", "FLANGER"};
        for (int type = 0; type < 3; ++type) {
            QAction* action = effectMenu->addAction(QLatin1String(names[type]));
            action->setCheckable(true);
            action->setChecked(assignment.fxType == type);
            connect(action, &QAction::triggered, this,
                    [&, type] {
                assignment.fxType = type;
                refreshFxLabel();
                persistAndRefresh();
            });
        }

        QMenu* wetMenu = menu.addMenu(tr("Wet level"));
        static constexpr double wetChoices[] = {0.25, 0.5, 0.75, 1.0};
        for (const double wet : wetChoices) {
            QAction* action = wetMenu->addAction(
                tr("%1%").arg(qRound(wet * 100.0)));
            action->setCheckable(true);
            action->setChecked(std::abs(assignment.fxWet - wet) < 1e-9);
            connect(action, &QAction::triggered, this,
                    [&, wet] {
                assignment.fxWet = wet;
                persistAndRefresh();
            });
        }

        QMenu* beatsMenu = menu.addMenu(tr("Effect beats"));
        static constexpr double fxBeatChoices[] = {0.25, 0.5, 1, 2, 4};
        for (const double beats : fxBeatChoices) {
            QAction* action = beatsMenu->addAction(formatFxBeats(beats));
            action->setCheckable(true);
            action->setChecked(std::abs(assignment.fxBeats - beats) < 1e-9);
            connect(action, &QAction::triggered, this,
                    [&, beats] {
                assignment.fxBeats = beats;
                refreshFxLabel();
                persistAndRefresh();
            });
        }
    } else if (assignment.action == PerformancePadAction::SamplerSlot) {
        QAction* choose = menu.addAction(tr("Assign audio file…"));
        connect(choose, &QAction::triggered, this, [&] {
            const QString existing =
                QString::fromStdString(assignment.resource);
            const QString path = QFileDialog::getOpenFileName(
                this, tr("Assign custom slot"), existing,
                tr("Audio files (*.wav *.aif *.aiff *.flac *.mp3 *.m4a);;All files (*)"));
            if (path.isEmpty()) return;
            assignment.resource = path.toStdString();
            assignment.label = QFileInfo(path).completeBaseName().left(8)
                                   .toStdString();
            persistAndRefresh();
        });
        QAction* clear = menu.addAction(tr("Clear audio assignment"));
        clear->setEnabled(!assignment.resource.empty());
        connect(clear, &QAction::triggered, this, [&] {
            assignment = defaultPerformancePadAssignment(mode, pad);
            persistAndRefresh();
        });
    } else if (assignment.action == PerformancePadAction::KeyboardNote) {
        QMenu* noteMenu = menu.addMenu(tr("Keyboard note"));
        static constexpr const char* names[13] = {
            "C4", "C#4", "D4", "D#4", "E4", "F4", "F#4",
            "G4", "G#4", "A4", "A#4", "B4", "C5"};
        for (int note = 0; note < 13; ++note) {
            const int midiNote = 60 + note;
            QAction* action = noteMenu->addAction(QLatin1String(names[note]));
            action->setCheckable(true);
            action->setChecked(qRound(assignment.value) == midiNote);
            connect(action, &QAction::triggered, this,
                    [&, midiNote, note] {
                assignment.value = midiNote;
                assignment.label = names[note];
                persistAndRefresh();
            });
        }
    } else if (assignment.action == PerformancePadAction::KeyShift) {
        QMenu* shiftMenu = menu.addMenu(tr("Semitones"));
        static constexpr int choices[] = {
            -12, -7, -4, -2, -1, 0, 1, 2, 4, 7, 12};
        for (const int semitones : choices) {
            const QString label = QStringLiteral("%1%2")
                .arg(semitones >= 0 ? QStringLiteral("+") : QString())
                .arg(semitones);
            QAction* action = shiftMenu->addAction(label);
            action->setCheckable(true);
            action->setChecked(qRound(assignment.value) == semitones);
            connect(action, &QAction::triggered, this,
                    [&, semitones, label] {
                assignment.value = semitones;
                assignment.label = label.toStdString();
                persistAndRefresh();
            });
        }
    }

    menu.addSeparator();
    QAction* rename = menu.addAction(tr("Custom pad label…"));
    connect(rename, &QAction::triggered, this, [&] {
        bool ok = false;
        const QString current = QString::fromStdString(assignment.label);
        const QString label = QInputDialog::getText(
            this, tr("Performance pad label"), tr("Short label:"),
            QLineEdit::Normal, current, &ok).trimmed();
        if (!ok || label.isEmpty()) return;
        assignment.label = label.left(8).toStdString();
        persistAndRefresh();
    });
    QAction* reset = menu.addAction(tr("Reset this pad"));
    connect(reset, &QAction::triggered, this, [&] {
        assignment = defaultPerformancePadAssignment(mode, pad);
        persistAndRefresh();
    });

    menu.exec(position);
}

void DeckWidget::dispatch(ControlId id, double value)
{
    bus_->dispatch(ControlEvent{deckIndex_, id, value}, Origin::Ui);
}

void DeckWidget::onTempoSlider(int value)
{
    const double range = engine_->deck(deckIndex_).tempoRange.load(
        std::memory_order_acquire);
    const double ratio = sliderToRatio(value, range);
    tempoLabel_->setText(
        QString::asprintf("%+.1f%%", (ratio - 1.0) * 100.0));
    if (!tempoSlider_->signalsBlocked())
        dispatch(ControlId::Tempo, ratio);
    // Effective BPM label refreshes on the timer tick.
}

bool DeckWidget::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == bpmEdit_) {
        if (event->type() == QEvent::KeyPress &&
            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            syncBpmUi(true);
            return true;
        }
        if (event->type() == QEvent::MouseButtonPress && !bpmEdit_->hasFocus() &&
            static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
            bpmEdit_->setFocus(Qt::MouseFocusReason);
            bpmEdit_->selectAll();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void DeckWidget::applyTypedBpm()
{
    if (!bpmEdit_->isModified()) return;
    const auto track = engine_->deck(deckIndex_).track();
    // A pending edit belongs to the song/grid that was visible when typed.
    if (!track || track != bpmTrack_ || track->bpm != bpmGrid_ ||
        !std::isfinite(track->bpm) || track->bpm <= 0.0) {
        syncBpmUi(true);
        return;
    }
    bool ok = false;
    const double bpm = bpmEdit_->text().trimmed().toDouble(&ok);
    const double ratio = bpm / track->bpm;
    if (!ok || !std::isfinite(ratio) || ratio < 0.01 || ratio > 4.0) {
        syncBpmUi(true);
        QToolTip::showText(bpmEdit_->mapToGlobal(QPoint(0, bpmEdit_->height())),
            tr("Enter a BPM between %1 and %2.")
                .arg(track->bpm * 0.01, 0, 'g', 12)
                .arg(track->bpm * 4.0, 0, 'g', 12), bpmEdit_);
        return;
    }
    dispatch(ControlId::Tempo, ratio);
    syncBpmUi(true);
}

void DeckWidget::syncBpmUi(bool force)
{
    const auto track = engine_->deck(deckIndex_).track();
    const double grid = track ? track->bpm : 0.0;
    if (track != bpmTrack_ || grid != bpmGrid_) force = true;
    bpmTrack_ = track;
    bpmGrid_ = grid;
    const bool valid = track && std::isfinite(grid) && grid > 0.0;
    bpmEdit_->setEnabled(valid);
    const QString key = track && !track->camelotKey.isEmpty()
        ? track->camelotKey + QStringLiteral(" · ") : QString();
    bpmLabel_->setText(key + (valid ? tr("BPM %1 →").arg(grid,0,'g',8) : tr("BPM — →")));
    const QString tip = valid
        ? tr("Type the playback BPM and press Enter or click away to apply. Esc cancels.\n"
             "Original: %1 BPM. The saved beat grid stays unchanged.")
              .arg(grid, 0, 'g', 12)
        : tr("Load a song with a beat grid to type its playback BPM.");
    bpmEdit_->setToolTip(tip);
    bpmLabel_->setToolTip(tip);
    if (force || !bpmEdit_->isModified()) {
        const QString text = valid
            ? QString::number(engine_->deck(deckIndex_).effectiveBpm(), 'g', 12)
            : QString();
        // Do not disturb selection/cursor on every 30 Hz refresh, or round a
        // precise engine ratio merely because the user focused the field.
        if (bpmEdit_->text() != text) bpmEdit_->setText(text);
        bpmEdit_->setModified(false);
    }
}

void DeckWidget::updateTempoRangeUi()
{
    if (!tempoRangeBtn_ || !tempoSlider_) return;
    const Deck& deck = engine_->deck(deckIndex_);
    const double range = closestSeratoTempoRange(
        deck.tempoRange.load(std::memory_order_acquire));
    tempoRangeBtn_->setText(
        tr("±%1%").arg(range * 100.0, 0, 'f', 0));
    tempoSlider_->setToolTip(
        tr("Tempo ±%1%").arg(range * 100.0, 0, 'f', 0));
    if (tempoRangeBtn_->menu()) {
        for (QAction* action : tempoRangeBtn_->menu()->actions())
            action->setChecked(
                std::fabs(action->data().toDouble() - range) < 1.0e-9);
    }
    const double ratio = deck.tempoRatio.load(std::memory_order_acquire);
    QSignalBlocker block(tempoSlider_);
    tempoSlider_->setValue(ratioToSlider(ratio, range));
    tempoLabel_->setText(
        QString::asprintf("%+.1f%%", (ratio - 1.0) * 100.0));
}

void DeckWidget::syncHotCueButtons()
{
    syncPerformancePadUi();
}

void DeckWidget::syncLoopButtons()
{
    Deck& deck = engine_->deck(deckIndex_);
    TrackDataPtr t = deck.track();
    const bool active = deck.loopActive.load();
    const double start = deck.loopStartSec.load();
    const double end = deck.loopEndSec.load();
    const bool inSet = start >= 0.0;

    // Active loop length in beats ≈ (end-start)*bpm/60, matched to the
    // nearest standard auto-loop size (±20% tolerance).
    int lenIdx = -2;
    if (active && t && t->bpm > 0.0 && end > start) {
        const double beats = (end - start) * t->bpm / 60.0;
        lenIdx = -1;
        for (int i = 0; i < 5; ++i) {
            if (std::abs(beats / kAutoLoopBeats[i] - 1.0) < 0.2) {
                lenIdx = i;
                break;
            }
        }
    }
    if (lenIdx == shownLoopLenIdx_ && inSet == shownLoopIn_ &&
        active == shownLoopActive_)
        return;
    shownLoopLenIdx_ = lenIdx;
    shownLoopIn_ = inSet;
    shownLoopActive_ = active;

    const QString base = QString::fromLatin1(kLoopBtnBase);
    const QString lit =
        base + QStringLiteral("QPushButton { background:%1; color:black; "
                              "font-weight:bold; }")
                   .arg(deckAccent(deckIndex_).name());
    for (int i = 0; i < 5; ++i)
        autoLoopBtns_[i]->setStyleSheet(i == lenIdx ? lit : base);
    loopInBtn_->setStyleSheet(inSet ? lit : base);
    loopOutBtn_->setStyleSheet(active ? lit : base);
    waveform_->update(); // loop region may have (dis)appeared while paused
}

void DeckWidget::syncFxControls()
{
    Deck& deck = engine_->deck(deckIndex_);

    const int type = std::clamp(deck.fxType.load(), 0, 2);
    if (fxTypeCombo_->currentIndex() != type) {
        QSignalBlocker block(fxTypeCombo_);
        fxTypeCombo_->setCurrentIndex(type);
    }

    const bool on = deck.fxOn.load();
    if (fxOnBtn_->isChecked() != on) {
        QSignalBlocker block(fxOnBtn_);
        fxOnBtn_->setChecked(on);
    }
    if (shownFxOn_ != (on ? 1 : 0)) {
        shownFxOn_ = on ? 1 : 0;
        const QString base = QString::fromLatin1(kLoopBtnBase);
        fxOnBtn_->setStyleSheet(
            on ? base + QStringLiteral(
                            "QPushButton { background:%1; color:black; "
                            "font-weight:bold; }")
                            .arg(deckAccent(deckIndex_).name())
               : base);
    }

    if (!fxWetDial_->isSliderDown()) {
        const int wet = (int)std::lround(
            std::clamp((double)deck.fxWet.load(), 0.0, 1.0) * 100.0);
        if (fxWetDial_->value() != wet) {
            QSignalBlocker block(fxWetDial_);
            fxWetDial_->setValue(wet);
        }
    }

    const QString beatsText = formatFxBeats(
        std::clamp(deck.fxBeats.load(), 0.25, 4.0));
    if (fxBeatsLabel_->text() != beatsText)
        fxBeatsLabel_->setText(beatsText);
}

void DeckWidget::setStemsIdle()
{
    stemsState_ = StemsState::Idle;
    const bool hasTrack = engine_->deck(deckIndex_).track() != nullptr;
    stemsBtn_->setEnabled(hasTrack);
    stemsStatusLabel_->clear();
    for (QPushButton* b : stemPads_) {
        QSignalBlocker block(b);
        b->setChecked(true);
        b->setEnabled(false);
        b->setToolTip(tr("separating stems…"));
    }
}

void DeckWidget::setStemsInProgress(const QString& stage)
{
    stemsState_ = StemsState::InProgress;
    stemsBtn_->setEnabled(false);
    stemsStatusLabel_->setText(stage);
    for (QPushButton* b : stemPads_) {
        b->setEnabled(false);
        b->setToolTip(tr("separating stems…"));
    }
}

void DeckWidget::setStemsReady()
{
    stemsState_ = StemsState::Ready;
    stemsBtn_->setEnabled(false);
    stemsStatusLabel_->setText(tr("ready"));
    static const char* kTips[4] = {
        QT_TR_NOOP("Toggle the vocal stem"),
        QT_TR_NOOP("Toggle the melody stem"),
        QT_TR_NOOP("Toggle the bass stem"),
        QT_TR_NOOP("Toggle the drums stem"),
    };
    for (int i = 0; i < 4; ++i) {
        stemPads_[i]->setEnabled(true);
        stemPads_[i]->setToolTip(tr(kTips[i]));
    }
    syncStemPads();
    syncPerformancePadUi();
}

void DeckWidget::syncStemPads()
{
    if (stemsState_ != StemsState::Ready) return;
    Deck& deck = engine_->deck(deckIndex_);
    const float levels[4] = {deck.stemVocals.load(), deck.stemMelody.load(),
                             deck.stemBass.load(), deck.stemDrums.load()};
    for (int i = 0; i < 4; ++i) {
        const bool on = levels[i] >= 0.5f;
        if (stemPads_[i]->isChecked() != on) {
            QSignalBlocker block(stemPads_[i]);
            stemPads_[i]->setChecked(on);
        }
    }
}

void DeckWidget::trackChanged()
{
    // Loading resets stems and FX in the engine, including a reload of the
    // same TrackData. Forget held effects rather than restoring stale setup.
    padFxSnapshot_ = PadFxSnapshot {};
    padIsPressed_.fill(false);
    padReleasePending_.fill(false);
    TrackDataPtr t = engine_->deck(deckIndex_).track();
    lastWaveformPos_ = -1.0;
    if (gridBtn_)
        gridBtn_->setEnabled(t != nullptr);
    if (t) {
        titleLabel_->setText(t->title.isEmpty() ? t->filePath : t->title);
        artistLabel_->setText(t->artist);
    } else {
        titleLabel_->setText(tr("—"));
        artistLabel_->clear();
    }
    syncBpmUi(true);
    if (jogWheel_)
        jogWheel_->setPositionSec(t ? engine_->deck(deckIndex_).positionSec()
                                    : 0.0,
                                  t != nullptr);
    syncHotCueButtons();
    // New track (or unload): back to the request state. MainWindow
    // auto-requests the cheap cached-decode path right after when
    // StemSeparator::hasCached() hits.
    setStemsIdle();
    waveform_->update();
    refresh();
}

void DeckWidget::onBusEvent(const ControlEvent& e, Origin origin)
{
    Q_UNUSED(origin);
    if (e.deck != deckIndex_) return;
    switch (e.id) {
    case ControlId::BeatSync:
    case ControlId::Tempo: {
        const double ratio = engine_->deck(deckIndex_).tempoRatio.load();
        QSignalBlocker block(tempoSlider_);
        tempoSlider_->setValue(ratioToSlider(
            ratio, engine_->deck(deckIndex_).tempoRange.load(
                         std::memory_order_acquire)));
        tempoLabel_->setText(
            QString::asprintf("%+.1f%%", (ratio - 1.0) * 100.0));
        break;
    }
    case ControlId::TempoRange:
        QSettings().setValue(
            QStringLiteral("decks/%1/tempoRange").arg(deckIndex_),
            engine_->deck(deckIndex_).tempoRange.load(
                std::memory_order_acquire));
        updateTempoRangeUi();
        break;
    case ControlId::HotCue1: case ControlId::HotCue2:
    case ControlId::HotCue3: case ControlId::HotCue4:
    case ControlId::HotCue5: case ControlId::HotCue6:
    case ControlId::HotCue7: case ControlId::HotCue8:
        syncHotCueButtons();
        waveform_->update();
        break;
    case ControlId::LoopIn: case ControlId::LoopOut:
    case ControlId::LoopExit: case ControlId::LoopHalve:
    case ControlId::LoopDouble: case ControlId::LoopAuto:
        // ControlBus dispatch is synchronous: by the time this mirror runs,
        // the deck atomics contain the new loop state.  Repaint immediately
        // so MIDI and on-screen loop controls feel equally responsive.
        syncLoopButtons();
        waveform_->update();
        break;
    case ControlId::BeatJump:
        // Beat Jump can move a paused deck. Reflect it in the compact
        // whole-track cursor immediately instead of waiting for playback.
        waveform_->update();
        break;
    case ControlId::Quantize: {
        const bool enabled = engine_->deck(deckIndex_).quantizeHotCues.load(
            std::memory_order_acquire);
        QSettings().setValue(
            QStringLiteral("decks/%1/quantizeHotCues").arg(deckIndex_),
            enabled);
        if (quantizeBtn_->isChecked() != enabled) {
            QSignalBlocker block(quantizeBtn_);
            quantizeBtn_->setChecked(enabled);
        }
        break;
    }
    default:
        break; // Play/Stop/etc. are mirrored from engine state on the timer
    }
}

void DeckWidget::refresh()
{
    Deck& deck = engine_->deck(deckIndex_);
    TrackDataPtr t = deck.track();

    const bool playing = deck.playing.load();
    if (playBtn_->isChecked() != playing) {
        QSignalBlocker block(playBtn_);
        playBtn_->setChecked(playing);
    }

    const bool quantize = deck.quantizeHotCues.load(std::memory_order_acquire);
    if (quantizeBtn_->isChecked() != quantize) {
        QSignalBlocker block(quantizeBtn_);
        quantizeBtn_->setChecked(quantize);
    }

    const bool preservePitch =
        deck.preservePitch.load(std::memory_order_acquire);
    if (preservePitchCheck_->isChecked() != preservePitch) {
        QSignalBlocker block(preservePitchCheck_);
        preservePitchCheck_->setChecked(preservePitch);
    }

    if (t && t->durationSec > 0.0) {
        double pos = deck.positionSec();
        if (jogWheel_) jogWheel_->setPositionSec(pos, true);
        const bool hasGrid = std::isfinite(t->bpm) && t->bpm > 0.0 &&
                             std::isfinite(t->firstBeatSec) &&
                             std::isfinite(t->canonicalBeatOffset);
        if (beatLabel_) {
            if (hasGrid) {
                double beat = t->canonicalBeatAtSec(pos);
                if (std::fabs(beat) < 0.005) beat = 0.0;
                beatLabel_->setText(
                    tr("BEAT %1").arg(QString::number(beat, 'f', 2)));
            } else {
                beatLabel_->setText(tr("BEAT —"));
            }
        }
        timeLabel_->setText(formatTime(pos) + " / -" +
                            formatTime(t->durationSec - pos));
        syncBpmUi();
        // Mirror the engine's tempo ratio when we're not dragging.
        if (!tempoSlider_->isSliderDown()) {
            const int sv = ratioToSlider(
                deck.tempoRatio.load(), deck.tempoRange.load(
                    std::memory_order_acquire));
            if (sv != tempoSlider_->value()) {
                QSignalBlocker block(tempoSlider_);
                tempoSlider_->setValue(sv);
                tempoLabel_->setText(QString::asprintf(
                    "%+.1f%%", (deck.tempoRatio.load() - 1.0) * 100.0));
            }
        }
        // Position can change while paused through Beat Jump, an overview
        // seek, or dragging/scratching the detailed waveform. Keep the summary
        // cursor following all of those paths at the same ~30 Hz UI cadence.
        if (playing || pos != lastWaveformPos_) {
            lastWaveformPos_ = pos;
            waveform_->update();
        }
    } else {
        lastWaveformPos_ = -1.0;
        syncBpmUi();
        timeLabel_->setText(tr("0:00.0 / -0:00.0"));
        if (jogWheel_) jogWheel_->setPositionSec(0.0, false);
        if (beatLabel_) beatLabel_->setText(tr("BEAT —"));
    }
    syncLoopButtons();
    syncFxControls();
    syncStemPads();
}

} // namespace gvt
