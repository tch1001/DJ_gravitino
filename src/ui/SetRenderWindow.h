// A separate, non-destructive set queue and background WAV export surface.
#pragma once
#include "../transitions/SetRenderer.h"
#include <QFutureWatcher>
#include <QMainWindow>
#include <atomic>
class QCheckBox;
class QAction;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
namespace gvt {
class TrackLibrary;
class TransitionStore;
class StemSeparator;
class LiveSetSession;
class SetRenderWindow final : public QMainWindow {
    Q_OBJECT
public:
    SetRenderWindow(TrackLibrary* library, TransitionStore* store,
                    StemSeparator* stems=nullptr, QWidget* parent=nullptr);
    ~SetRenderWindow() override;
    void setRequest(const SetRenderRequest& request);
    bool openSet(const QString& path);
    void exportTo(const QString& path);
    void showRecording(const QString& path);
    void enableLiveQueue(LiveSetSession* session);
    void playSelected(bool transition=false);
    bool exportRunning() const { return watcher_.isRunning(); }
    SetRenderRequest snapshot() const;
    bool applyRequest(const SetRenderRequest&, QString* error);
    bool saveSetTo(const QString& path, QString* error, bool overwrite=false) const;
signals:
    void liveViewRequested();
    void exportFinished(const QString& path, bool success);
protected:
    void closeEvent(QCloseEvent* event) override;
private:
    bool commitEdit(const SetRenderRequest& previous);
    void playRow(int row, bool transition, bool incoming=false);
    void refreshAvailable();
    void refreshQueue();
    void filterQueue();
    void refreshFadeBoundaries();
    void addTransition(int availableRow, int insertionRow);
    void moveTransition(int sourceRow, int insertionRow);
    QList<int> selectedQueueRows() const;
    void selectQueueRows(const QList<int>& rows);
    bool canRemoveRows(const QList<int>& rows) const;
    void copyQueueSelection(bool cut);
    void pasteQueueSelection();
    void removeQueueSelection();
    void refreshClipboardActions();
    void refreshRepeatedSongs(const std::vector<bool>& restartBefore);
    void fromSongList();
    void chooseAssets();
    void prepareStems();
    void saveSet();
    TrackLibrary* library_;
    TransitionStore* store_;
    StemSeparator* stems_;
    SetRenderRequest request_;
    SetRenderRequest clipboard_;
    QString clipboardToken_;
    std::vector<GvtFile> available_;
    QWidget* editing_;
    QLineEdit* title_;
    QLineEdit* search_;
    QLineEdit* queueSearch_;
    QLabel* queueSearchCount_;
    QCheckBox* legacy_;
    QCheckBox* keyLock_;
    QTableWidget* availableTable_;
    QTableWidget* queue_;
    QLabel* status_;
    QLabel* suggestions_;
    QLabel* repeatedSongs_;
    QAction* cutAction_;
    QAction* copyAction_;
    QAction* pasteAction_;
    QProgressBar* progress_;
    QPushButton* export_;
    QPushButton* cancel_;
    QPushButton* open_;
    QPushButton* prepare_;
    QFutureWatcher<SetRenderResult> watcher_;
    std::shared_ptr<std::atomic<bool>> cancelled_;
    QString completedPath_;
    bool queueReady_=false;
    LiveSetSession* live_=nullptr;
    QLabel* liveStatus_=nullptr;
    QPushButton* liveStart_=nullptr;
    QPushButton* liveAppend_=nullptr;
    QPushButton* livePause_=nullptr;
    QPushButton* liveStop_=nullptr;
    QPushButton* liveLeave_=nullptr;
};
}
