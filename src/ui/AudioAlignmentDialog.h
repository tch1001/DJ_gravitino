// A local, auditionable landmark alignment; saving never edits a transition.
#pragma once
#include <QDialog>
#include <functional>
#include <memory>
#include <optional>

namespace gvt {
class TrackLibrary;
class TransitionStore;
class AudioEngine;
class AudioAlignmentDialog final : public QDialog {
public:
    AudioAlignmentDialog(TrackLibrary* library, AudioEngine* engine, TransitionStore* store,
                         const QString& referencePath, std::optional<double> transitionBeat,
                         std::function<QString()> guard, QWidget* parent = nullptr);
    ~AudioAlignmentDialog() override;
    // Also used by file pickers/tests; import only, no alignment is committed.
    bool setReplacementFile(const QString& path, QString* error);
    void done(int result) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace gvt
