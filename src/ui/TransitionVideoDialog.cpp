// Export settings remain on the GUI thread. A dedicated, single worker renders
// the private mix and portrait frames without waiting behind library analysis.
#include "TransitionVideoDialog.h"
#include "video/TransitionVideo.h"
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <atomic>

namespace gvt {
namespace {
class VideoDialog final : public QDialog {
public:
    VideoDialog(GvtFile file, QWidget* parent) : QDialog(parent), file_(std::move(file))
    {
        setObjectName("transitionVideoExportDialog");
        setWindowTitle(tr("Export portrait transition video"));
        setAttribute(Qt::WA_DeleteOnClose); resize(680, 540);
        pool_.setMaxThreadCount(1);
        auto* root = new QVBoxLayout(this);
        auto* title = new QLabel(file_.name, this);
        title->setStyleSheet("font-size:20px;font-weight:600"); title->setWordWrap(true); root->addWidget(title);
        auto* explanation = new QLabel(tr("A 9:16 MP4 with the actual mixed audio, scrolling waveforms, "
            "an FLX4 controller with eight-beat countdowns, an action sequence and tone-play piano. Uses your saved grids and prepared stems. "
            "Your transition and song setup are never changed."), this);
        explanation->setWordWrap(true); root->addWidget(explanation);
        settings_ = new QWidget(this); auto* form = new QFormLayout(settings_);
        width_ = new QComboBox(settings_);
        width_->addItem(tr("1080 × 1920 · 30 fps"), 1080); width_->addItem(tr("720 × 1280 · 30 fps"), 720);
        width_->setObjectName("transitionVideoResolution"); form->addRow(tr("Portrait size"), width_);
        lead_ = new QDoubleSpinBox(settings_); lead_->setRange(0, 32); lead_->setValue(8); lead_->setSuffix(tr(" beats"));
        lead_->setObjectName("transitionVideoLeadIn");
        lead_->setToolTip(tr("Clipped at the start of the audio. Omitted if the outgoing setup already has an active loop."));
        tail_ = new QDoubleSpinBox(settings_); tail_->setRange(0, 32); tail_->setValue(8); tail_->setSuffix(tr(" beats"));
        tail_->setObjectName("transitionVideoTail");
        form->addRow(tr("Before transition"), lead_); form->addRow(tr("After transition"), tail_);
        keyLock_ = new QCheckBox(tr("Key lock · preserve song pitch"), settings_); keyLock_->setChecked(true);
        form->addRow(keyLock_);
        tones_ = new QCheckBox(tr("Show piano for tone-play transitions"), settings_); tones_->setChecked(true);
        tones_->setEnabled(file_.tonePlay && file_.tonePlay->enabled); form->addRow(tones_);
        auto* outputRow = new QHBoxLayout;
        output_ = new QLineEdit(this); output_->setObjectName("transitionVideoOutput");
        QString basename = file_.name.toLower(); basename.replace(QRegularExpression("[^\\p{L}\\p{N}]+"), "-");
        const auto directory = QStandardPaths::writableLocation(QStandardPaths::MusicLocation) + "/Gravitino/Recordings";
        output_->setText(directory + '/' + basename.left(100) + "-portrait-" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".mp4");
        auto* browse = new QPushButton(tr("Choose…"), settings_);
        outputRow->addWidget(output_, 1); outputRow->addWidget(browse); form->addRow(tr("Save video"), outputRow);
        connect(browse, &QPushButton::clicked, this, [this] {
            auto path = QFileDialog::getSaveFileName(this, tr("New portrait video"), output_->text(), tr("MP4 video (*.mp4)"), nullptr, QFileDialog::DontConfirmOverwrite);
            if (!path.isEmpty()) { if (!path.endsWith(".mp4", Qt::CaseInsensitive)) path += ".mp4"; output_->setText(path); }
        });
        root->addWidget(settings_);
        status_ = new QLabel(tr("Exports in the background without changing live playback."), this);
        status_->setObjectName("transitionVideoStatus"); status_->setWordWrap(true); root->addWidget(status_);
        progress_ = new QProgressBar(this); progress_->setRange(0, 1000); progress_->setValue(0); root->addWidget(progress_);
        auto* buttons = new QHBoxLayout;
        open_ = new QPushButton(tr("Play video"), this); open_->setEnabled(false); buttons->addWidget(open_);
        buttons->addStretch();
        start_ = new QPushButton(tr("Export MP4"), this); start_->setObjectName("transitionVideoStart"); buttons->addWidget(start_);
        cancel_ = new QPushButton(tr("Close"), this); buttons->addWidget(cancel_); root->addLayout(buttons);
        connect(open_, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(finishedPath_)); });
        connect(cancel_, &QPushButton::clicked, this, [this] {
            if (busy_) { cancelled_ = true; cancel_->setEnabled(false); status_->setText(tr("Cancelling safely…")); }
            else close();
        });
        connect(start_, &QPushButton::clicked, this, [this] { start(); });
        connect(&watcher_, &QFutureWatcher<TransitionVideoResult>::finished, this, [this] {
            const auto result = watcher_.result(); busy_ = false;
            settings_->setEnabled(true); start_->setEnabled(true); cancel_->setEnabled(true); cancel_->setText(tr("Close"));
            status_->setText(result.completed ? tr("Video ready: %1").arg(result.outputPath) : result.error);
            if (result.completed) { finishedPath_ = result.outputPath; open_->setEnabled(true); progress_->setValue(1000); }
            if (closeWhenFinished_) close();
        });
        if (transitionVideoEncoder().isEmpty()) {
            start_->setEnabled(false); status_->setText(tr("FFmpeg is required. Install ffmpeg and reopen this window."));
        }
    }
    ~VideoDialog() override { cancelled_ = true; pool_.waitForDone(); }
protected:
    void closeEvent(QCloseEvent* e) override
    {
        if (!busy_) { e->accept(); return; }
        cancelled_ = true; closeWhenFinished_ = true; status_->setText(tr("Cancelling safely…")); e->ignore();
    }
    void reject() override { close(); }
private:
    void start()
    {
        const QString output = output_->text().trimmed();
        if (output.isEmpty() || QFileInfo::exists(output)) {
            status_->setText(tr("Choose a new filename. Existing files are never overwritten.")); return;
        }
        if (!QDir().mkpath(QFileInfo(output).absolutePath())) {
            status_->setText(tr("Cannot create the output directory.")); return;
        }
        SetRenderRequest request; request.transitions = {file_}; request.keyLock = keyLock_->isChecked();
        TransitionVideoOptions options;
        options.width = width_->currentData().toInt(); options.leadInBeats = lead_->value();
        options.tailBeats = tail_->value(); options.showTonePlay = tones_->isChecked();
        cancelled_ = false; busy_ = true; closeWhenFinished_ = false;
        settings_->setEnabled(false); start_->setEnabled(false); open_->setEnabled(false);
        cancel_->setText(tr("Cancel export")); progress_->setValue(0);
        watcher_.setFuture(QtConcurrent::run(&pool_, [this, request, options, output] {
            return renderTransitionVideo(request, options, output, [this](double fraction, const QString& label) {
                QMetaObject::invokeMethod(this, [this, fraction, label] {
                    progress_->setValue(qRound(fraction * 1000)); status_->setText(label);
                }, Qt::QueuedConnection);
            }, [this] { return cancelled_.load(); });
        }));
    }
    GvtFile file_;
    QThreadPool pool_;
    QFutureWatcher<TransitionVideoResult> watcher_;
    std::atomic<bool> cancelled_ {false};
    bool busy_ = false, closeWhenFinished_ = false;
    QString finishedPath_;
    QWidget* settings_;
    QComboBox* width_;
    QDoubleSpinBox *lead_, *tail_;
    QCheckBox *keyLock_, *tones_;
    QLineEdit* output_;
    QLabel* status_;
    QProgressBar* progress_;
    QPushButton *start_, *cancel_, *open_;
};
}
void showTransitionVideoExport(const GvtFile& file, QWidget* parent)
{
    auto* dialog = new VideoDialog(file, parent);
    dialog->show(); dialog->raise(); dialog->activateWindow();
}
}
