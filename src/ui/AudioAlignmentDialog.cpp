// Keep both recordings under a shared landmark, with private A/B audition.
// Only Apply commits the replacement grid and canonical catalog binding.
#include "AudioAlignmentDialog.h"
#include "Theme.h"
#include "../library/AudioAlignment.h"
#include "../library/TrackLibrary.h"
#include "../audio/AudioEngine.h"
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <atomic>

namespace gvt {
namespace {
class AlignmentWaveform final : public QWidget {
public:
    using QWidget::QWidget;
    TrackDataPtr track;
    double point = 0, window = 6;
    std::optional<AudioAlignment> proposedGrid;
    std::function<void(double)> movePoint;
    std::function<void(double)> zoom;
protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#14161c"));
        if (!track || track->durationSec <= 0) {
            p.setPen(QColor("#999eaa")); p.drawText(rect(), Qt::AlignCenter, tr("Waiting for audio analysis…")); return;
        }
        const double left = point - window / 2;
        const int bottom = height() - 25, middle = bottom / 2;
        const auto& peaks = track->overviewPeaks;
        const std::vector<float>* bands[] = {&track->overviewLow, &track->overviewMid, &track->overviewHigh};
        const QColor colors[] = {waveLowColor(), waveMidColor(), waveHighColor()};
        const bool banded = !bands[0]->empty() && bands[0]->size() == bands[1]->size() && bands[1]->size() == bands[2]->size();
        for (int x = 0; x < width(); ++x) {
            const double sec = left + x * window / std::max(1, width());
            if (sec < 0 || sec >= track->durationSec) continue;
            // At fine zoom use real PCM, not stretched 10-ms overview bins.
            if (window < .8 && !track->pcm.empty()) {
                const auto start = std::clamp<int64_t>(sec * kSampleRate, 0, track->frameCount() - 1);
                const auto end = std::clamp<int64_t>((sec + window / width()) * kSampleRate, start + 1, track->frameCount());
                float magnitude = 0;
                for (auto i = start; i < end; ++i)
                    magnitude = std::max({magnitude, std::abs(track->pcm[2*i]), std::abs(track->pcm[2*i+1])});
                p.setPen(colors[2]); p.drawLine(x, middle - int(magnitude * (middle - 5)), x, middle + int(magnitude * (middle - 5)));
            } else {
                for (int band = 0; band < (banded ? 3 : 1); ++band) {
                    const auto& data = banded ? *bands[band] : peaks;
                    if (data.empty()) continue;
                    const auto a = std::clamp(int(sec * data.size() / track->durationSec), 0, int(data.size()) - 1);
                    const auto b = std::clamp(int((sec + window / width()) * data.size() / track->durationSec), a + 1, int(data.size()));
                    const auto magnitude = *std::max_element(data.begin() + a, data.begin() + b);
                    p.setPen(colors[banded ? band : 2]);
                    p.drawLine(x, middle - int(magnitude * (middle - 5)), x, middle + int(magnitude * (middle - 5)));
                }
            }
        }
        const double bpm = proposedGrid ? proposedGrid->bpm : track->bpm;
        const double firstBeat = proposedGrid ? proposedGrid->firstBeatSeconds : track->firstBeatSec;
        const double offset = proposedGrid ? proposedGrid->canonicalBeatOffset : track->canonicalBeatOffset;
        if (BeatGridEditor::isValidBpm(bpm)) {
            const int first = int(std::ceil((left-firstBeat)*bpm/60));
            const int last = int(std::floor((left+window-firstBeat)*bpm/60));
            for (int beat = first; beat <= last; ++beat) {
                const int x = int((firstBeat+beat*60/bpm-left) * width()/window);
                p.setPen(QColor(255,255,255, beat % 4 == 0 ? 90 : 35)); p.drawLine(x,0,x,bottom);
                if (width() * 60.0 / bpm / window > 45) {
                    p.setPen(QColor("#b0b5bf")); p.drawText(x + 3, 14, QString::number(beat+offset,'f',offset==0?0:2));
                }
            }
        }
        p.setPen(QPen(QColor("#ffcd60"), 2)); p.drawLine(width()/2,0,width()/2,bottom);
        p.setPen(QColor("#ffcd60")); p.drawText(width()/2 + 5, bottom - 5, tr("MATCH POINT"));
        p.fillRect(0, bottom, width(), 25, QColor("#252a35"));
        for (int x = 0; x < width() && !peaks.empty(); ++x) {
            const auto a = std::min(int(peaks.size()) - 1, int(x * peaks.size() / width()));
            const auto b = std::clamp(int((x + 1) * peaks.size() / width()), a + 1, int(peaks.size()));
            const auto h = int(10 * *std::max_element(peaks.begin() + a, peaks.begin() + b));
            p.setPen(QColor("#778ba0")); p.drawLine(x,bottom+12-h,x,bottom+12+h);
        }
        p.setPen(QPen(QColor("#ffcd60"),2));
        const int x = int(point / track->durationSec * width()); p.drawLine(x,bottom,x,height());
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (!track || e->button() != Qt::LeftButton) return;
        overview_ = e->position().y() >= height() - 25;
        previousX_ = e->position().x();
        pressX_ = previousX_; dragged_ = false;
        if (overview_) seekOverview(previousX_);
        setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!track || !(e->buttons() & Qt::LeftButton)) return;
        const auto x = e->position().x();
        if (overview_) seekOverview(x);
        else if (dragged_ || std::abs(x - pressX_) >= 3) {
            dragged_ = true;
            if (movePoint) movePoint(point - (x - previousX_) * window / std::max(1, width()));
        }
        previousX_ = x;
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (track && e->button() == Qt::LeftButton && !overview_ && !dragged_ && movePoint)
            movePoint(point + (e->position().x() - width()/2.0) * window / std::max(1,width()));
        setCursor(Qt::OpenHandCursor);
    }
    void wheelEvent(QWheelEvent* e) override
    {
        if (!track) return;
        const auto delta = e->pixelDelta().isNull() ? e->angleDelta() / 3 : e->pixelDelta();
        const double movement = delta.x() != 0 ? delta.x() : delta.y();
        if (e->modifiers().testFlag(Qt::ControlModifier) || e->modifiers().testFlag(Qt::MetaModifier)) {
            if (zoom) zoom(window * std::exp(-movement * .005));
        } else if (movePoint) movePoint(point - movement * window / std::max(1,width()));
        e->accept();
    }
private:
    bool overview_ = false, dragged_ = false;
    double pressX_ = 0, previousX_ = 0;
    void seekOverview(double x) { if (movePoint) movePoint(x / std::max(1,width()) * track->durationSec); }
};

class AlignmentAudition final : public AudioPreviewSource {
public:
    // All non-atomic fields are set only while no audio lease is held.
    TrackDataPtr track;
    int64_t position = 0, start = 0, end = 0;
    std::atomic<bool> finished{true};
    void read(float* output, int frames) noexcept override {
        std::fill(output, output + frames * 2, 0.f);
        if (!track) return;
        constexpr double fadeFrames = .005 * kSampleRate;
        for (int i = 0; i < frames && position < end; ++i, ++position) {
            const float gain = float(std::clamp(std::min(position - start, end - position) / fadeFrames, 0.0, 1.0));
            output[2*i] = gain * track->pcm[2*position];
            output[2*i+1] = gain * track->pcm[2*position+1];
        }
        if (position >= end) finished.store(true, std::memory_order_release);
    }
};
} // namespace

struct AudioAlignmentDialog::Impl {
    AudioAlignmentDialog* dialog;
    TrackLibrary* library;
    AudioEngine* engine;
    TransitionStore* store;
    QString paths[2];
    TrackDataPtr tracks[2];
    std::optional<double> transitionBeat;
    std::function<QString()> guard;
    AlignmentWaveform* wave[2];
    QDoubleSpinBox* seconds[2];
    QDoubleSpinBox* beat;
    QLabel* files[2];
    QLabel* status;
    QPushButton* listen[2];
    QPushButton* apply;
    QCheckBox* confirm;
    QSlider* zoomSlider;
    AlignmentAudition audition;
    bool lease = false;
    double window = 6;
    std::optional<AudioAlignmentCoverage> coverage;
    QString coverageKey;

    int rowFor(const QString& path) const {
        for (int i = 0; i < library->trackCount(); ++i) if (library->pathAt(i) == path) return i;
        return -1;
    }
    void stop() {
        if (lease) engine->releaseExclusivePreview(&audition);
        lease = false; audition.track.reset();
        listen[0]->setText(dialog->tr("Listen original"));
        listen[1]->setText(dialog->tr("Listen replacement"));
    }
    void setWindow(double value) {
        window = std::clamp(value, .05, 30.0);
        const QSignalBlocker block(zoomSlider);
        zoomSlider->setValue(int(100 * std::log(30 / window) / std::log(600)));
        for (auto* w : wave) { w->window = window; w->update(); }
    }
    void setPoint(int side, double value) {
        if (!tracks[side]) return;
        stop();
        value = std::clamp(value, 0.0, std::max(0.0, tracks[side]->durationSec - 1.0/kSampleRate));
        { const QSignalBlocker block(seconds[side]); seconds[side]->setValue(value); }
        wave[side]->point = value; wave[side]->update();
        if (side == 0) {
            const QSignalBlocker block(beat); beat->setValue(tracks[0]->canonicalBeatAtSec(value));
        }
        refreshStatus();
    }
    void refreshStatus() {
        AudioAlignment alignment; QString error;
        const bool valid = tracks[0] && tracks[1] &&
            calculateAudioAlignment(*tracks[0], *tracks[1], seconds[0]->value(), seconds[1]->value(), &alignment, &error);
        bool covered = false;
        if (valid) {
            const auto& t = *tracks[0];
            const QString key = t.filePath + '|' + QString::number(t.bpm,'g',17) + '|' +
                QString::number(t.firstBeatSec,'g',17) + '|' + QString::number(t.canonicalBeatOffset,'g',17) + '|' +
                QString::number(t.durationSec,'g',17) + '|' + t.songId;
            if (!coverage || key != coverageKey) {
                coverage = audioAlignmentCoverage(t, *store);
                coverageKey = key;
            }
            covered = validateAudioAlignmentCoverage(*coverage, alignment, tracks[1]->durationSec, &error);
        }
        const bool canSave = valid && covered && paths[0] != paths[1];
        apply->setEnabled(canSave && confirm->isChecked());
        wave[1]->proposedGrid = valid ? std::optional<AudioAlignment>(alignment) : std::nullopt;
        wave[1]->update();
        QString message;
        if (canSave) message = dialog->tr("Canonical beat %1 → replacement %2 s  ·  time offset %3 s\n"
            "Replacement BPM: %4 → %5. %6 transition audio ranges fit. Different intro/outro lengths are allowed. All portable transitions for this song share this alignment.")
            .arg(alignment.canonicalBeat,0,'f',6).arg(alignment.replacementSeconds,0,'f',6)
            .arg(alignment.replacementSeconds-alignment.referenceSeconds,0,'f',6).arg(tracks[1]->bpm,0,'f',6).arg(alignment.bpm,0,'f',6)
            .arg(coverage->uses.size());
        else message = error.isEmpty() ? dialog->tr("Choose a replacement and wait for both files to be ready.") : error;
        if (canSave && !confirm->isChecked())
            message += dialog->tr("\nTick the confirmation below to enable Save alignment.");
        status->setText(message);
        apply->setToolTip(message);
    }
    void poll() {
        if (lease && audition.finished.load(std::memory_order_acquire)) stop();
        for (int side = 0; side < 2; ++side) {
            const int row = rowFor(paths[side]);
            const auto ready = row >= 0 ? library->trackAt(row) : TrackDataPtr{};
            if (ready != tracks[side]) {
                stop(); tracks[side] = ready; wave[side]->track = ready;
                seconds[side]->setEnabled(bool(ready)); listen[side]->setEnabled(bool(ready));
                if (side == 0) beat->setEnabled(bool(ready));
                if (ready) {
                    seconds[side]->setRange(0, std::max(0.0, ready->durationSec - 1.0/kSampleRate));
                    const double initial = side == 0 ? ready->secAtCanonicalBeat(transitionBeat.value_or(0)) :
                        (tracks[0] ? seconds[0]->value() + ready->firstBeatSec - tracks[0]->firstBeatSec : 0);
                    setPoint(side, initial);
                }
                wave[side]->update();
            }
            QString text = paths[side].isEmpty() ? dialog->tr("No replacement selected") : QFileInfo(paths[side]).fileName();
            if (row >= 0) text += "  ·  " + library->data(library->index(row,5), Qt::DisplayRole).toString();
            if (ready) text += dialog->tr("  ·  %1 BPM").arg(ready->bpm,0,'f',6);
            files[side]->setText(text); files[side]->setToolTip(paths[side]);
        }
        refreshStatus();
    }
    void play(int side) {
        const bool same = lease && audition.track == tracks[side];
        stop(); if (same || !tracks[side]) return;
        const auto reason = guard ? guard() : QString();
        if (!reason.isEmpty()) { QMessageBox::information(dialog, dialog->tr("Audio is in use"), reason); return; }
        audition.track = tracks[side];
        const double point = seconds[side]->value();
        audition.start = audition.position = int64_t(std::max(0.0, point - 1.0) * kSampleRate);
        audition.end = std::min(audition.track->frameCount(), int64_t((point + 3.0) * kSampleRate));
        audition.finished.store(false, std::memory_order_release);
        QString error;
        if (!engine->acquireExclusivePreview(&audition, &error)) {
            audition.track.reset(); QMessageBox::warning(dialog, dialog->tr("Cannot audition"), error); return;
        }
        lease = true; listen[side]->setText(dialog->tr("Stop audition"));
    }
    void save() {
        stop();
        const auto reason = guard ? guard() : QString();
        if (!reason.isEmpty()) { QMessageBox::information(dialog, dialog->tr("Audio is in use"), reason); return; }
        if (!confirm->isChecked()) return;
        QString error;
        if (!library->alignReplacement(paths[0],paths[1],seconds[0]->value(),seconds[1]->value(),*store,&error)) {
            QMessageBox::warning(dialog,dialog->tr("Alignment not saved"),error); return;
        }
        for (int deck = 0; deck < kNumDecks; ++deck) {
            const auto track = engine->deck(deck).track();
            if (track && track->filePath == paths[1]) {
                track->canonicalBeatOffset = tracks[1]->canonicalBeatOffset;
                track->songId = tracks[1]->songId; track->isAlignedReplacement = true;
                engine->deck(deck).updateBeatGrid(tracks[1]->bpm, tracks[1]->firstBeatSec);
            }
        }
        dialog->accept();
    }
};

AudioAlignmentDialog::AudioAlignmentDialog(TrackLibrary* library, AudioEngine* engine, TransitionStore* store,
    const QString& referencePath, std::optional<double> transitionBeat,
    std::function<QString()> guard, QWidget* parent)
    : QDialog(parent), impl_(std::make_unique<Impl>())
{
    auto& d = *impl_; d.dialog=this; d.library=library; d.engine=engine; d.store=store;
    d.paths[0]=referencePath; d.transitionBeat=transitionBeat; d.guard=std::move(guard);
    setWindowTitle(tr("Align replacement audio")); setObjectName("audioAlignmentDialog");
    resize(980,690); setMinimumSize(760,650);
    auto* layout=new QVBoxLayout(this);
    auto* intro=new QLabel(tr("Match the same musical moment in both recordings at the gold line. Drag a waveform, click its overview, or type an exact time.\n"
        "Scroll to move; Command/Ctrl + scroll or the zoom slider to inspect attacks. Audition includes 1 second before the point."),this);
    intro->setWordWrap(true); layout->addWidget(intro);
    auto* toolbar=new QHBoxLayout;
    auto* choose=new QPushButton(tr("Choose replacement audio…"),this); choose->setObjectName("chooseReplacementAudio"); toolbar->addWidget(choose);
    toolbar->addStretch(); toolbar->addWidget(new QLabel(tr("Zoom"),this));
    d.zoomSlider=new QSlider(Qt::Horizontal,this); d.zoomSlider->setObjectName("alignmentZoom"); d.zoomSlider->setRange(0,100);
    d.zoomSlider->setFixedWidth(210); toolbar->addWidget(d.zoomSlider); layout->addLayout(toolbar);
    for (int side=0;side<2;++side) {
        auto* row=new QHBoxLayout;
        row->addWidget(new QLabel(side==0?tr("ORIGINAL"):tr("REPLACEMENT"),this));
        d.files[side]=new QLabel(this); d.files[side]->setMinimumWidth(0); d.files[side]->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        row->addWidget(d.files[side],1); layout->addLayout(row);
        d.wave[side]=new AlignmentWaveform(this); d.wave[side]->setMinimumHeight(120);
        d.wave[side]->setObjectName(side==0?"alignmentOriginalWave":"alignmentReplacementWave");
        d.wave[side]->setCursor(Qt::OpenHandCursor); layout->addWidget(d.wave[side],1);
        auto* position=new QHBoxLayout; position->addWidget(new QLabel(tr("Match point (seconds)"),this));
        d.seconds[side]=new QDoubleSpinBox(this); d.seconds[side]->setObjectName(side==0?"alignmentOriginalSeconds":"alignmentReplacementSeconds");
        d.seconds[side]->setDecimals(6); d.seconds[side]->setSingleStep(.001); d.seconds[side]->setEnabled(false); position->addWidget(d.seconds[side]);
        if (side==0) {
            position->addWidget(new QLabel(tr("Canonical beat"),this)); d.beat=new QDoubleSpinBox(this);
            d.beat->setObjectName("alignmentOriginalBeat"); d.beat->setRange(-1e7,1e7); d.beat->setDecimals(6); d.beat->setEnabled(false);
            position->addWidget(d.beat);
            if (transitionBeat) {
                auto* anchor=new QPushButton(tr("Use transition start"),this); position->addWidget(anchor);
                connect(anchor,&QPushButton::clicked,this,[this] { auto& v=*impl_; if(v.tracks[0]) v.setPoint(0,v.tracks[0]->secAtCanonicalBeat(*v.transitionBeat)); });
            }
        }
        position->addStretch(); d.listen[side]=new QPushButton(side==0?tr("Listen original"):tr("Listen replacement"),this);
        d.listen[side]->setEnabled(false); d.listen[side]->setObjectName(side==0?"alignmentListenOriginal":"alignmentListenReplacement");
        position->addWidget(d.listen[side]); layout->addLayout(position);
        d.wave[side]->movePoint=[this,side](double value){impl_->setPoint(side,value);};
        d.wave[side]->zoom=[this](double value){impl_->setWindow(value);};
        connect(d.seconds[side],&QDoubleSpinBox::valueChanged,this,[this,side](double value){impl_->setPoint(side,value);});
        connect(d.listen[side],&QPushButton::clicked,this,[this,side]{impl_->play(side);});
    }
    d.status=new QLabel(this); d.status->setObjectName("alignmentStatus"); d.status->setWordWrap(true); d.status->setMinimumHeight(48); layout->addWidget(d.status);
    d.confirm=new QCheckBox(tr("I checked the same musical moment and that the music stays aligned throughout the transition sections."),this);
    d.confirm->setObjectName("alignmentConfirm"); layout->addWidget(d.confirm);
    auto* note=new QLabel(tr("Save changes only the replacement's beat grid and local song binding. Original audio, grids, hot cues and transition files stay unchanged.\n"
        "Use .transition files for the replacement; legacy .gvt keeps using the original. Prepare stems separately for the new audio if needed."),this);
    note->setWordWrap(true); layout->addWidget(note);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Cancel,this);
    d.apply=buttons->addButton(tr("Save alignment"),QDialogButtonBox::AcceptRole); d.apply->setObjectName("saveAudioAlignment"); d.apply->setEnabled(false);
    layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::rejected,this,&QDialog::reject);
    connect(d.apply,&QPushButton::clicked,this,[this]{impl_->save();});
    connect(d.confirm,&QCheckBox::toggled,this,[this]{impl_->refreshStatus();});
    connect(store,&TransitionStore::changed,this,[this]{impl_->coverage.reset();impl_->refreshStatus();});
    connect(d.beat,&QDoubleSpinBox::valueChanged,this,[this](double value){if(impl_->tracks[0]) impl_->setPoint(0,impl_->tracks[0]->secAtCanonicalBeat(value));});
    connect(d.zoomSlider,&QSlider::valueChanged,this,[this](int value){impl_->setWindow(30*std::pow(1.0/600,value/100.0));});
    connect(choose,&QPushButton::clicked,this,[this] {
        impl_->stop();
        const auto path=QFileDialog::getOpenFileName(this,tr("Choose the higher-quality file (keep the original)"),
            QFileInfo(impl_->paths[0]).absolutePath(),tr("Audio (*.mp3 *.flac *.wav *.aif *.aiff)"));
        if(path.isEmpty()) return;
        QString error;
        if (!setReplacementFile(path,&error)) QMessageBox::warning(this,tr("Cannot import replacement"),error);
    });
    auto* timer=new QTimer(this); timer->setInterval(150); connect(timer,&QTimer::timeout,this,[this]{impl_->poll();}); timer->start();
    library->prioritizeAnalysis(d.rowFor(referencePath)); d.setWindow(6); d.poll();
}
AudioAlignmentDialog::~AudioAlignmentDialog() { impl_->stop(); }
bool AudioAlignmentDialog::setReplacementFile(const QString& path, QString* error)
{
    impl_->stop();
    if (error) error->clear();
    if (QFileInfo(path).canonicalFilePath() == QFileInfo(impl_->paths[0]).canonicalFilePath()) {
        if (error) *error = tr("Keep the new encode under a different filename, so the original remains safe."); return false;
    }
    QStringList errors; impl_->library->addAudioFiles({path},&errors);
    if (!errors.isEmpty()) { if (error) *error = errors.join('\n'); return false; }
    impl_->paths[1]=QFileInfo(path).absoluteFilePath();
    impl_->confirm->setChecked(false);
    impl_->library->prioritizeAnalysis(impl_->rowFor(impl_->paths[1])); impl_->poll();
    return true;
}
void AudioAlignmentDialog::done(int result) { impl_->stop(); QDialog::done(result); }
} // namespace gvt
