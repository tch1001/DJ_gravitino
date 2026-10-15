// Queue transition snapshots, validate their chain, and export without taking
// MASTER or touching live transport. All worker Qt/audio objects are private.
#include "SetRenderWindow.h"
#include "../analysis/StemSeparator.h"
#include "../audio/RecordingWav.h"
#include "../library/TrackLibrary.h"
#include "../transitions/LiveSetSession.h"
#include "../transitions/TransitionGraph.h"
#include <QDrag>
#include <QMouseEvent>
#include <QApplication>
#include <QAction>
#include <QClipboard>
#include <QMenu>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSettings>
#include <QUuid>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

namespace gvt {
namespace {
QString transitionSummary(const GvtFile& file) {
    const QString songs=file.from.title+" → "+file.to.title;
    return file.name.isEmpty() ? songs : file.name+'\n'+songs;
}
class PreparationOutputCombo final : public QComboBox {
public:
    using QComboBox::QComboBox;
    std::function<void()> populate;
    void showPopup() override { if(populate) populate(); QComboBox::showPopup(); }
};
constexpr auto queueMime="application/x-gravitino-play-order";
constexpr auto selectionMime="application/x-gravitino-transition-selection";
class QueueDragTable final : public QTableWidget {
public:
    bool available=false;
    int insertionMarker=-1, pressedRow=-1;
    QPoint pressPoint;
    bool internalDragging=false;
    bool deferredSelection=false;
    QSet<int> fadeBoundaries;
    QSet<int> plannedFadeBoundaries;
    std::function<void(bool,int,int)> dropped;
    QueueDragTable(bool source, QWidget* parent):QTableWidget(parent),available(source) {
        setDragEnabled(true); setAcceptDrops(!source); setDropIndicatorShown(!source);
        setDragDropMode(source ? QAbstractItemView::DragOnly : QAbstractItemView::DragDrop);
        setDefaultDropAction(source ? Qt::CopyAction : Qt::MoveAction);
    }
protected:
    void mousePressEvent(QMouseEvent* event) override {
        pressedRow=event->button()==Qt::LeftButton ? rowAt(event->position().toPoint().y()) : -1;
        pressPoint=event->position().toPoint(); internalDragging=false;
        deferredSelection=!available && pressedRow>=0 && event->modifiers()==Qt::NoModifier &&
            selectionModel()->isRowSelected(pressedRow,{}) && selectionModel()->selectedRows().size()>1;
        if(deferredSelection) {
            setCurrentCell(pressedRow,0,QItemSelectionModel::NoUpdate);
            event->accept(); return;
        }
        QTableWidget::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if(!available && pressedRow>=0 && event->modifiers()==Qt::NoModifier && (event->buttons() & Qt::LeftButton)) {
            if((event->position().toPoint()-pressPoint).manhattanLength()>=QApplication::startDragDistance()) internalDragging=true;
            if(internalDragging) {
                insertionMarker=insertionAt(event->position()); viewport()->update();
                if(event->position().y()<18) verticalScrollBar()->setValue(verticalScrollBar()->value()-1);
                if(event->position().y()>viewport()->height()-18) verticalScrollBar()->setValue(verticalScrollBar()->value()+1);
                event->accept(); return;
            }
        }
        QTableWidget::mouseMoveEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if(internalDragging) {
            const int source=pressedRow, insertion=insertionAt(event->position());
            internalDragging=false; deferredSelection=false; pressedRow=-1; insertionMarker=-1;
            if(dropped) dropped(false,source,insertion);
            viewport()->update(); event->accept(); return;
        }
        if(deferredSelection && pressedRow>=0) selectRow(pressedRow);
        deferredSelection=false; pressedRow=-1; QTableWidget::mouseReleaseEvent(event);
    }
    void startDrag(Qt::DropActions) override {
        if(!available || currentRow()<0) return;
        auto* mime=new QMimeData;
        mime->setData(queueMime,QJsonDocument(QJsonObject{{"owner",property("queueDragOwner").toString()},
            {"available",available},{"row",currentRow()}}).toJson(QJsonDocument::Compact));
        QDrag drag(this); drag.setMimeData(mime);
        drag.exec(available ? Qt::CopyAction : Qt::MoveAction);
    }
    bool accepts(const QMimeData* mime) const {
        return !available && mime->hasFormat(queueMime) &&
            QJsonDocument::fromJson(mime->data(queueMime)).object().value("owner").toString()==property("queueDragOwner").toString();
    }
    void dragEnterEvent(QDragEnterEvent* event) override {
        if(accepts(event->mimeData())) event->acceptProposedAction(); else event->ignore();
    }
    int insertionAt(const QPointF& point) const {
        int insertion=rowAt(point.toPoint().y());
        if(insertion<0) return rowCount();
        return insertion+(point.y()>visualItemRect(item(insertion,0)).center().y() ? 1 : 0);
    }
    void dragMoveEvent(QDragMoveEvent* event) override {
        if(accepts(event->mimeData())) {
            insertionMarker=insertionAt(event->position()); viewport()->update();
            if(event->position().y()<18) verticalScrollBar()->setValue(verticalScrollBar()->value()-1);
            if(event->position().y()>viewport()->height()-18) verticalScrollBar()->setValue(verticalScrollBar()->value()+1);
            event->acceptProposedAction();
        } else event->ignore();
    }
    void dragLeaveEvent(QDragLeaveEvent* event) override {
        insertionMarker=-1; viewport()->update(); event->accept();
    }
    void paintEvent(QPaintEvent* event) override {
        QTableWidget::paintEvent(event);
        QPainter fadePainter(viewport()); fadePainter.setPen(QPen(QColor(205,75,75,95),1));
        for(int row:fadeBoundaries) if(row>=0 && row<rowCount() && !isRowHidden(row))
            fadePainter.drawLine(0,visualItemRect(item(row,0)).top(),viewport()->width(),visualItemRect(item(row,0)).top());
        fadePainter.end();
        if(insertionMarker<0) return;
        int y=2;
        for(int row=0;row<rowCount();++row) {
            if(isRowHidden(row)) continue;
            if(row>=insertionMarker) { y=visualItemRect(item(row,0)).top(); break; }
            y=visualItemRect(item(row,0)).bottom()+1;
        }
        QPainter painter(viewport()); painter.setPen(QPen(QColor(82,226,207),3));
        painter.drawLine(0,y,viewport()->width(),y);
    }
    void dropEvent(QDropEvent* event) override {
        if(!accepts(event->mimeData())) { event->ignore(); return; }
        const auto data=QJsonDocument::fromJson(event->mimeData()->data(queueMime)).object();
        const int insertion=insertionAt(event->position());
        insertionMarker=-1; viewport()->update();
        if(dropped) dropped(data.value("available").toBool(),data.value("row").toInt(-1),insertion);
        event->acceptProposedAction();
    }
};
}
SetRenderWindow::SetRenderWindow(TrackLibrary* library,TransitionStore* store,StemSeparator* stems,QWidget* parent)
    : QMainWindow(parent),library_(library),store_(store),stems_(stems),cancelled_(std::make_shared<std::atomic<bool>>(false))
{
    setObjectName("setRenderWindow"); setWindowFlag(Qt::Window,true);
    setWindowTitle(tr("Set Recorder — Gravitino")); resize(1180,740); setMinimumSize(900,620);
    auto* central=new QWidget(this); auto* layout=new QVBoxLayout(central); setCentralWidget(central);
    auto* heading=new QLabel(tr("Build a set → export one continuous WAV"),central);
    heading->setObjectName("setHeading");
    heading->setStyleSheet("font-size:18px; font-weight:600;"); layout->addWidget(heading);
    auto* help=new QLabel(tr("Choose transitions in performance order. Recorded transitions stay intact; BPM and LOW / MID / HIGH EQ ramp smoothly across the solo sections to match the next setup. The first song starts at the beginning and the final song plays to its end."),central);
    help->setWordWrap(true); layout->addWidget(help);
    editing_=new QWidget(central); auto* editLayout=new QVBoxLayout(editing_); editLayout->setContentsMargins(0,0,0,0);
    auto* tools=new QHBoxLayout;
    title_=new QLineEdit(request_.title,editing_); title_->setObjectName("setTitle");
    tools->addWidget(new QLabel(tr("Set name"),editing_)); tools->addWidget(title_,1);
    auto* songs=new QPushButton(tr("From song list…"),editing_); songs->setObjectName("setFromSongs"); tools->addWidget(songs);
    auto* load=new QPushButton(tr("Open set…"),editing_); tools->addWidget(load);
    auto* save=new QPushButton(tr("Save set…"),editing_); tools->addWidget(save); editLayout->addLayout(tools);
    auto* split=new QSplitter(Qt::Horizontal,editing_);
    auto* availableHost=new QWidget(split); auto* left=new QVBoxLayout(availableHost); left->setContentsMargins(0,0,0,0);
    suggestions_=new QLabel(tr("AVAILABLE TRANSITIONS · double-click or drag to add"),availableHost);
    suggestions_->setObjectName("setSuggestions"); suggestions_->setWordWrap(true);
    suggestions_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); left->addWidget(suggestions_);
    search_=new QLineEdit(availableHost); search_->setObjectName("setTransitionSearch");
    search_->setPlaceholderText(tr("Search transitions or songs…")); search_->setClearButtonEnabled(true); left->addWidget(search_);
    legacy_=new QCheckBox(tr("Include legacy .gvt copies"),availableHost); left->addWidget(legacy_);
    availableTable_=new QueueDragTable(true,availableHost); availableTable_->setObjectName("setAvailableTransitions");
    availableTable_->setColumnCount(1); availableTable_->setHorizontalHeaderLabels({tr("Transition")});
    availableTable_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    availableTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    availableTable_->setSelectionBehavior(QAbstractItemView::SelectRows);
    availableTable_->setWordWrap(false);
    availableTable_->setTextElideMode(Qt::ElideMiddle);
    availableTable_->setSelectionMode(QAbstractItemView::SingleSelection); left->addWidget(availableTable_,1);
    auto* queueHost=new QWidget(split); auto* right=new QVBoxLayout(queueHost); right->setContentsMargins(8,0,0,0);
    right->addWidget(new QLabel(tr("PLAY ORDER"),queueHost));
    queueSearch_=new QLineEdit(queueHost); queueSearch_->setObjectName("setQueueSearch");
    queueSearch_->setPlaceholderText(tr("Search live queue…"));
    queueSearch_->setAccessibleName(tr("Search live queue"));
    queueSearch_->setToolTip(tr("Find a transition by its name or either song. Your full play order stays unchanged."));
    queueSearch_->setClearButtonEnabled(true); right->addWidget(queueSearch_);
    queueSearchCount_=new QLabel(queueHost); queueSearchCount_->setObjectName("setQueueSearchCount");
    right->addWidget(queueSearchCount_);
    queue_=new QueueDragTable(false,queueHost); queue_->setObjectName("setQueue"); queue_->setColumnCount(1);
    queue_->setHorizontalHeaderLabels({tr("Transition · drag to rearrange · right-click to play or replace")});
    queue_->horizontalHeader()->setSectionResizeMode(0,QHeaderView::Stretch);
    queue_->setWordWrap(false);
    queue_->setTextElideMode(Qt::ElideMiddle);

    queue_->setEditTriggers(QAbstractItemView::NoEditTriggers); queue_->setSelectionBehavior(QAbstractItemView::SelectRows);
    queue_->setSelectionMode(QAbstractItemView::ExtendedSelection); right->addWidget(queue_,1);
    auto* selectionHelp=new QLabel(tr("Shift-click a range · ⌘/Ctrl-click individual entries · paste after selection"),queueHost);
    selectionHelp->setWordWrap(true); right->addWidget(selectionHelp);
    const auto clipboardAction=[this](const QString& label,const QString& name,QKeySequence::StandardKey key) {
        auto* action=new QAction(label,queue_); action->setObjectName(name);
        action->setShortcuts(key); action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        queue_->addAction(action); return action;
    };
    cutAction_=clipboardAction(tr("Cut"),"setCut",QKeySequence::Cut);
    copyAction_=clipboardAction(tr("Copy"),"setCopy",QKeySequence::Copy);
    pasteAction_=clipboardAction(tr("Paste"),"setPaste",QKeySequence::Paste);
    connect(cutAction_,&QAction::triggered,this,[this]{copyQueueSelection(true);});
    connect(copyAction_,&QAction::triggered,this,[this]{copyQueueSelection(false);});
    connect(pasteAction_,&QAction::triggered,this,&SetRenderWindow::pasteQueueSelection);
    connect(QApplication::clipboard(),&QClipboard::dataChanged,this,&SetRenderWindow::refreshClipboardActions);
    auto* order=new QHBoxLayout;
    for(auto* action:{cutAction_,copyAction_,pasteAction_}) {
        auto* button=new QPushButton(action->text(),queueHost); order->addWidget(button);
        button->setToolTip(action->shortcut().toString(QKeySequence::NativeText));
        connect(button,&QPushButton::clicked,action,&QAction::trigger);
        connect(action,&QAction::changed,button,[button,action]{button->setEnabled(action->isEnabled());});
    }
    auto* remove=new QPushButton(tr("Remove"),queueHost); remove->setObjectName("setRemove"); order->addWidget(remove);
    auto* assets=new QPushButton(tr("Audio files…"),queueHost); order->addWidget(assets);
    right->addLayout(order); split->setSizes({380,760}); editLayout->addWidget(split,1);
    auto* options=new QHBoxLayout;
    keyLock_=new QCheckBox(tr("Preserve musical pitch (key lock)"),editing_); keyLock_->setChecked(true); options->addWidget(keyLock_);
    prepare_=new QPushButton(tr("Prepare missing stems"),editing_); prepare_->setObjectName("setPrepareMissingStems"); prepare_->hide(); options->addWidget(prepare_); options->addStretch();
    editLayout->addLayout(options); layout->addWidget(editing_,1);
    repeatedSongs_=new QLabel(central); repeatedSongs_->setObjectName("setRepeatedSongs");
    repeatedSongs_->setTextFormat(Qt::PlainText); repeatedSongs_->setWordWrap(true);
    repeatedSongs_->setStyleSheet("color:#ff7078; font-weight:600;");
    repeatedSongs_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); layout->addWidget(repeatedSongs_);
    status_=new QLabel(central); status_->setObjectName("setStatus"); status_->setWordWrap(true);
    status_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred); layout->addWidget(status_);
    progress_=new QProgressBar(central); progress_->setRange(0,1000); progress_->setValue(0); layout->addWidget(progress_);
    auto* actions=new QHBoxLayout;
    auto* format=new QLabel(tr("WAV • 48 kHz • stereo • 16-bit • embedded recipes + chapter markers"),central);
    format->setWordWrap(true); actions->addWidget(format,1);
    open_=new QPushButton(tr("Open WAV"),central); open_->setEnabled(false); actions->addWidget(open_);
    cancel_=new QPushButton(tr("Cancel export"),central); cancel_->setObjectName("setCancelExport"); cancel_->setEnabled(false); actions->addWidget(cancel_);
    export_=new QPushButton(tr("EXPORT WAV…"),central); export_->setObjectName("setExport"); actions->addWidget(export_); layout->addLayout(actions);
    connect(songs,&QPushButton::clicked,this,&SetRenderWindow::fromSongList);
    connect(load,&QPushButton::clicked,this,[this] { const auto path=QFileDialog::getOpenFileName(this,tr("Open set"),{},tr("Gravitino set (*.json)")); if(!path.isEmpty()) openSet(path); });
    connect(save,&QPushButton::clicked,this,&SetRenderWindow::saveSet);
    connect(search_,&QLineEdit::textChanged,this,[this](const QString& query) {
        for(int i=0;i<availableTable_->rowCount();++i) availableTable_->setRowHidden(i,!availableTable_->item(i,0)->toolTip().contains(query,Qt::CaseInsensitive));
    });
    connect(legacy_,&QCheckBox::toggled,this,&SetRenderWindow::refreshAvailable);
    connect(queueSearch_,&QLineEdit::textChanged,this,[this] {
        filterQueue(); refreshAvailable(); refreshClipboardActions();
        for(int row=0;row<queue_->rowCount();++row) if(!queue_->isRowHidden(row)) {
            queue_->scrollToItem(queue_->item(row,0)); break;
        }
    });
    const auto owner=QUuid::createUuid().toString();
    availableTable_->setProperty("queueDragOwner",owner); queue_->setProperty("queueDragOwner",owner);
    static_cast<QueueDragTable*>(queue_)->dropped=[this](bool available,int row,int insertion) {
        if(available) addTransition(row,insertion); else moveTransition(row,insertion);
    };
    connect(availableTable_,&QTableWidget::cellDoubleClicked,this,[this](int row,int) {
        addTransition(row,queue_->currentRow()<0 ? queue_->rowCount() : queue_->currentRow()+1);
    });
    connect(queue_,&QTableWidget::itemSelectionChanged,this,[this]{refreshAvailable(); refreshClipboardActions();});
    connect(queue_,&QTableWidget::currentCellChanged,this,[this]{refreshAvailable();});
    queue_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(queue_,&QWidget::customContextMenuRequested,this,[this](const QPoint& point) {
        const int row=queue_->indexAt(point).row(); if(row<0) return;
        if(!queue_->selectionModel()->isRowSelected(row,{})) queue_->selectRow(row);
        queue_->setCurrentCell(row,0,QItemSelectionModel::NoUpdate);
        QMenu menu(this);
        menu.addAction(cutAction_); menu.addAction(copyAction_); menu.addAction(pasteAction_); menu.addSeparator();
        if(live_) {
            menu.addAction(tr("Play from this song"),this,[this,row]{playRow(row,false);});
            menu.addAction(tr("Play this transition now"),this,[this,row]{playRow(row,true);});
            menu.addAction(tr("Play from %1").arg(request_.transitions[row].to.title),this,[this,row]{playRow(row,false,true);});
        }
        auto* replace=menu.addAction(tr("Replace with selected available transition"),this,[this,row] {
            const int source=availableTable_->currentRow(); if(source<0 || source>=int(available_.size())) return;
            if(live_ && live_->running() && row<live_->lockedTransitions()) { status_->setText(tr("This transition is already playing. Choose an upcoming entry.")); return; }
            const auto previous=request_; request_.transitions[row]=available_[source]; request_.assetPaths.clear(); commitEdit(previous);
        });
        replace->setEnabled(selectedQueueRows().size()==1 && availableTable_->currentRow()>=0);
        menu.exec(queue_->viewport()->mapToGlobal(point));
    });
    connect(remove,&QPushButton::clicked,this,&SetRenderWindow::removeQueueSelection);
    connect(assets,&QPushButton::clicked,this,&SetRenderWindow::chooseAssets);
    connect(prepare_,&QPushButton::clicked,this,&SetRenderWindow::prepareStems);
    connect(cancel_,&QPushButton::clicked,this,[this]{cancelled_->store(true); status_->setText(tr("Cancelling safely…"));});
    connect(open_,&QPushButton::clicked,this,[this]{QDesktopServices::openUrl(QUrl::fromLocalFile(completedPath_));});
    connect(export_,&QPushButton::clicked,this,[this] {
        const auto dir=QDir::homePath()+"/Music/Gravitino/Recordings"; QDir().mkpath(dir);
        const auto suggested=dir+"/set-"+QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")+".wav";
        const auto path=QFileDialog::getSaveFileName(this,tr("Export set to a new WAV"),suggested,tr("WAV audio (*.wav)"));
        if(!path.isEmpty()) exportTo(path);
    });
    connect(&watcher_,&QFutureWatcher<SetRenderResult>::finished,this,[this] {
        const auto result=watcher_.result(); editing_->setEnabled(true); cancel_->setEnabled(false); refreshQueue();
        if(liveStart_) liveStart_->setEnabled(queueReady_ && !live_->running());
        if(result.completed) showRecording(result.outputPath);
        else status_->setText(result.error);
        emit exportFinished(result.outputPath,result.completed);
    });
    if(store_) connect(store_,&TransitionStore::changed,this,&SetRenderWindow::refreshAvailable);
    if(stems_) {
        connect(stems_,&StemSeparator::progress,this,[this](const QString&,const QString& stage) {
            if(!watcher_.isRunning()) status_->setText(tr("Stems: %1").arg(stage));
        });
        connect(stems_,&StemSeparator::stemsReady,this,[this](const QString&,StemSetPtr) { if(!watcher_.isRunning()) refreshQueue(); });
        connect(stems_,&StemSeparator::stemsFailed,this,[this](const QString&,const QString& error) { if(!watcher_.isRunning()) status_->setText(error); });
    }
    if(library_) connect(library_, &TrackLibrary::pathsRelocated, this, [this](const QMap<QString, QString>& paths) {
        // File moves are disabled during export/live playback. A closed window
        // may still hold an editable queue; keep its in-memory choices current.
        for (auto& path : request_.assetPaths) if (paths.contains(path)) path = paths.value(path);
        for (auto& asset : request_.assets)
            if (asset && paths.contains(asset->filePath)) asset->filePath = paths.value(asset->filePath);
    });
    QString error; request_.assets=readSetCatalog({},&error);
    if(library_) {
        request_.catalogPath=library_->songCatalog()->path();
        for(int i=0;i<library_->trackCount();++i) if(auto t=library_->trackAt(i)) {
            const auto found=std::find_if(request_.assets.begin(),request_.assets.end(),[&](const auto& a){return a->filePath==t->filePath;});
            if(found!=request_.assets.end()) *found=setAssetProfile(*t); else request_.assets.push_back(setAssetProfile(*t));
        }
    }
    refreshAvailable(); refreshQueue();
}

SetRenderWindow::~SetRenderWindow() { cancelled_->store(true); watcher_.waitForFinished(); }
void SetRenderWindow::enableLiveQueue(LiveSetSession* session) {
    if(live_ || !session) return;
    live_=session;
    setWindowTitle(tr("Live Queue / Set Recorder — Gravitino"));
    findChild<QLabel*>("setHeading")->setText(tr("Build a set → play live or export WAV"));
    auto* layout=qobject_cast<QVBoxLayout*>(centralWidget()->layout());
    auto* explanation=new QLabel(tr("Plan a long set or take control with the Live queue decks. Drag upcoming entries to rearrange. Right-click to start at any song or transition, or replace an entry. Faint red lines mark fade-out / fade-in joins."),centralWidget());
    explanation->setWordWrap(true); layout->insertWidget(2,explanation);
    auto* preparationRow=new QHBoxLayout;
    preparationRow->addWidget(new QLabel(tr("Preparation output"),centralWidget()));
    auto* preparation=new PreparationOutputCombo(centralWidget()); preparation->setObjectName("liveQueuePreparationOutput");
    auto* engine=live_->outputEngine();
    preparation->populate=[preparation,engine] {
        const QSignalBlocker blocker(preparation); preparation->clear();
        preparation->addItem(tr("Automatic · FLX4 headphones (otherwise muted)"),QString());
        preparation->addItem(tr("Same as main output · shared"),QStringLiteral("__master__"));
        preparation->addItem(tr("Muted"),QStringLiteral("__muted__"));
        for(const auto& device:engine->availableOutputDevices())
            preparation->addItem(device.name + (device.name==engine->outputDeviceName() ? tr(" (shared with main)") : QString()),device.name);
        const auto preference=engine->preparationOutputPreference();
        if(preparation->findData(preference)<0) preparation->addItem(preference+tr(" (disconnected)"),preference);
        preparation->setCurrentIndex(preparation->findData(preference));
    };
    preparation->populate();
    preparationRow->addWidget(preparation,1); layout->addLayout(preparationRow);
    auto* preparationWarning=new QLabel(centralWidget());
    preparationWarning->setObjectName("liveQueuePreparationWarning");
    preparationWarning->setWordWrap(true);
    preparationWarning->setStyleSheet("QLabel { color: #f0b45b; }");
    layout->addWidget(preparationWarning);
    const auto updatePreparationWarning=[this,engine,preparationWarning] {
        const bool shared=engine->preparationSharesMaster();
        const bool muted=live_->protectedRouting() && !engine->headphoneOutputAvailable();
        preparationWarning->setText(shared
            ? tr("Warning: shared output plays live queue and preparation/editor audio together. Pause the live queue to audition edits by themselves.")
            : tr("Preparation is muted, including after pausing/stopping the queue. Choose Same as main output above, or connect a separate preparation device."));
        preparationWarning->setVisible(shared || muted);
    };
    updatePreparationWarning();
    connect(engine,&AudioEngine::outputDeviceChanged,this,updatePreparationWarning);
    connect(live_,&LiveSetSession::changed,this,updatePreparationWarning);
    connect(preparation,&QComboBox::activated,this,[this,preparation,engine] {
        QString error; const auto name=preparation->currentData().toString();
        engine->switchPreparationOutput(name,&error);
        preparation->setCurrentIndex(preparation->findData(engine->preparationOutputPreference()));
        QSettings().setValue("audio/preparationOutput",engine->preparationOutputPreference());
        if(!error.isEmpty()) status_->setText(error);
    });
    connect(engine,&AudioEngine::outputDeviceChanged,this,[this,preparation,engine] {
        const QSignalBlocker blocker(preparation);
        const auto name=engine->preparationOutputPreference();
        if(preparation->findData(name)<0) preparation->addItem(name,name);
        preparation->setCurrentIndex(preparation->findData(name));
        if(live_->protectedRouting()) emit live_->changed();
    });
    liveStatus_=new QLabel(tr("Live queue is off."),centralWidget()); liveStatus_->setObjectName("liveQueueStatus");
    liveStatus_->setWordWrap(true); layout->addWidget(liveStatus_);
    auto* controls=new QHBoxLayout;
    liveStart_=new QPushButton(tr("PLAY FROM SELECTED SONG"),centralWidget()); liveStart_->setObjectName("liveQueueStart");
    liveAppend_=new QPushButton(tr("APPEND to live queue"),centralWidget()); liveAppend_->setObjectName("liveQueueAppend");
    livePause_=new QPushButton(tr("Pause live"),centralWidget()); livePause_->setObjectName("liveQueuePause");
    liveStop_=new QPushButton(tr("Stop live"),centralWidget()); liveStop_->setObjectName("liveQueueStop");
    liveLeave_=new QPushButton(tr("Return decks to MASTER…"),centralWidget()); liveLeave_->setObjectName("liveQueueLeave");
    for(auto* button:{liveStart_,liveAppend_,livePause_,liveStop_,liveLeave_}) controls->addWidget(button);
    liveAppend_->hide(); livePause_->hide(); liveStop_->hide();
    layout->addLayout(controls);
    connect(liveStart_,&QPushButton::clicked,this,[this] {
        if(watcher_.isRunning()) return;
        playSelected(false);
    });
    connect(liveAppend_,&QPushButton::clicked,this,[this] {
        QString error;
        if(!live_->append(snapshot(),&error)) QMessageBox::warning(this,tr("Cannot append"),error);
        else status_->setText(tr("Append requested. It will be checked at the next safe song boundary; existing live songs remain unchanged."));
    });
    connect(live_,&LiveSetSession::appendFinished,this,[this](bool ok,const QString& message) {
        status_->setText(message);
        if(!ok) QMessageBox::warning(this,tr("Live queue unchanged"),message);
    });
    connect(livePause_,&QPushButton::clicked,this,[this]{live_->pause(!live_->paused());});
    connect(liveStop_,&QPushButton::clicked,this,[this] {
        if(QMessageBox::question(this,tr("Stop live music?"),tr("This stops the live queue. Preparation keeps its selected output."))==QMessageBox::Yes) live_->stop();
    });
    connect(liveLeave_,&QPushButton::clicked,this,[this] {
        if(QMessageBox::question(this,tr("Return to ordinary mixing?"),tr("Stop both preparation decks and editor preview first. After leaving, mouse and controller actions will affect MASTER again."))!=QMessageBox::Yes) return;
        QString error; if(!live_->leave(&error)) QMessageBox::warning(this,tr("Still protected"),error);
    });
    const auto refresh=[this] {
        refreshClipboardActions();
        const bool protectedRoute=live_->protectedRouting();
        liveStart_->setEnabled(queueReady_ && !watcher_.isRunning());
        liveAppend_->setEnabled(protectedRoute && live_->running());
        livePause_->setEnabled(protectedRoute && live_->running());
        livePause_->setText(live_->paused() ? tr("Resume live") : tr("Pause live"));
        liveStop_->setEnabled(protectedRoute && live_->running());
        liveLeave_->setEnabled(protectedRoute && !live_->running());
        liveStatus_->setText(!protectedRoute ? tr("Select any entry to start from there.") : live_->status());
        for(int row=0;row<queue_->rowCount();++row) {
            auto* item=queue_->item(row,0); if(!item) continue;
            QFont font=item->font(); font.setBold(live_->running() && row==live_->currentRow()); item->setFont(font);
        }
    };
    connect(live_,&LiveSetSession::changed,this,refresh); refresh();
    connect(live_,&LiveSetSession::transitionMarkersChanged,this,&SetRenderWindow::refreshFadeBoundaries);
    connect(live_,&LiveSetSession::routingChanged,this,[this]{refreshQueue();});
}
SetRenderRequest SetRenderWindow::snapshot() const {
    auto result=request_; result.title=title_->text().trimmed(); result.keyLock=keyLock_->isChecked();
    // Grid edits in the main library should also be used by a long-open queue.
    if(library_) for(int i=0;i<library_->trackCount();++i) if(auto t=library_->trackAt(i)) {
        const auto found=std::find_if(result.assets.begin(),result.assets.end(),[&](const auto& a){return a->filePath==t->filePath;});
        if(found!=result.assets.end()) *found=setAssetProfile(*t); else result.assets.push_back(setAssetProfile(*t));
    }
    return result;
}
void SetRenderWindow::setRequest(const SetRenderRequest& r) {
    if(watcher_.isRunning()) return;
    request_=r; title_->setText(r.title); keyLock_->setChecked(r.keyLock); refreshQueue();
}
bool SetRenderWindow::commitEdit(const SetRenderRequest& previous) {
    QString error;
    if(live_ && live_->running() && !live_->updateUpcoming(snapshot(),&error)) {
        request_=previous; refreshQueue(); status_->setText(error); return false;
    }
    refreshQueue(); return true;
}
bool SetRenderWindow::applyRequest(const SetRenderRequest& request,QString* error) {
    if(watcher_.isRunning()) { if(error) *error=tr("Wait for the current export to finish."); return false; }
    if(live_ && live_->running() && !live_->updateUpcoming(request,error)) return false;
    setRequest(request); return true;
}
bool SetRenderWindow::saveSetTo(const QString& path,QString* error,bool overwrite) const {
    const auto bytes=QJsonDocument(setRequestJson(snapshot())).toJson();
    if(!overwrite) {
        QFile file(path);
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) { if(error) *error=file.errorString(); return false; }
        if(file.write(bytes)!=bytes.size() || !file.flush()) { if(error) *error=file.errorString(); file.remove(); return false; }
        return true;
    }
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()) {
        if(error) *error=file.errorString(); return false;
    }
    return true;
}
void SetRenderWindow::playSelected(bool transition) {
    int row=queue_->currentRow();
    if(row<0 || queue_->isRowHidden(row)) {
        for(row=0;row<queue_->rowCount() && queue_->isRowHidden(row);++row) {}
    }
    if(row>=queue_->rowCount()) { status_->setText(tr("No transitions match the queue search.")); return; }
    playRow(row,transition);
}
void SetRenderWindow::playRow(int row,bool transition,bool incoming) {
    if(!live_ || watcher_.isRunning()) return;
    if(live_->running()) live_->stop();
    QString error;
    if(!live_->startAt(snapshot(),row,transition,&error,incoming)) { status_->setText(error); return; }
    emit liveViewRequested();
}
void SetRenderWindow::refreshAvailable() {
    if(!store_) return;
    const int oldSelection=availableTable_->currentRow();
    const QString selectedKey=oldSelection>=0 && oldSelection<int(available_.size())
        ? available_[oldSelection].id+available_[oldSelection].filePath : QString();
    available_.clear();
    for(const auto& f:store_->all()) if(legacy_->isChecked() || f.sourceFormat==TransitionSourceFormat::PortableYaml) available_.push_back(f);
    const int selected=queue_->currentRow();
    const GvtFile* suggestion=nullptr;
    if(selected>=0 && selected<int(request_.transitions.size())) suggestion=&request_.transitions[selected];
    else if(!request_.transitions.empty()) suggestion=&request_.transitions.back();
    const auto rank=[&](const GvtFile& f) {
        if(!suggestion) return 4;
        if(transitionGraphEndpointsMatch(f.from,suggestion->to)) return 0;
        if(transitionGraphEndpointsMatch(f.to,suggestion->from)) return 1;
        if(transitionGraphEndpointsMatch(f.from,suggestion->from)) return 2;
        if(transitionGraphEndpointsMatch(f.to,suggestion->to)) return 3;
        return 4;
    };
    std::stable_sort(available_.begin(),available_.end(),[&](const auto& a,const auto& b) {
        if(rank(a)!=rank(b)) return rank(a)<rank(b);
        return a.name.localeAwareCompare(b.name)<0;
    });
    suggestions_->setText(suggestion ? tr("Selected: %1\nY → * · * → X · X → * · * → Y").arg(suggestion->name.isEmpty() ? suggestion->from.title+" → "+suggestion->to.title : suggestion->name)
                                    : tr("AVAILABLE TRANSITIONS · double-click or drag to add"));
    suggestions_->setToolTip(suggestion ? tr("X = %1\nY = %2\nOther transitions follow these four groups. Double-click or drag to add.")
        .arg(suggestion->from.title,suggestion->to.title) : QString());
    availableTable_->setRowCount(int(available_.size()));
    availableTable_->setCurrentCell(-1,-1); availableTable_->clearSelection();
    for(int i=0;i<int(available_.size());++i) {
        const auto& f=available_[i];
        auto* name=new QTableWidgetItem((rank(f)==0 ? tr("★ ") : rank(f)==1 ? tr("↩ ") : QString())+f.name+
            (f.sourceFormat==TransitionSourceFormat::LegacyGvt ? " [.gvt]" : ""));
        name->setData(Qt::UserRole,rank(f)==0);
        name->setData(Qt::UserRole+1,rank(f));
        name->setToolTip(transitionSummary(f)); availableTable_->setItem(i,0,name);
        availableTable_->setRowHidden(i,!name->toolTip().contains(search_->text(),Qt::CaseInsensitive));
        if(!selectedKey.isEmpty() && f.id+f.filePath==selectedKey) availableTable_->selectRow(i);
    }
}
void SetRenderWindow::refreshQueue() {
    const QSignalBlocker queueSignals(queue_);
    const int selected=queue_->currentRow(); const auto selectedRows=selectedQueueRows();
    queue_->setRowCount(int(request_.transitions.size()));
    for(int i=0;i<queue_->rowCount();++i) {
        const auto& f=request_.transitions[i];
        auto* item=new QTableWidgetItem(f.name.isEmpty() ? f.from.title+" → "+f.to.title : f.name);
        item->setToolTip(transitionSummary(f));
        queue_->setItem(i,0,item);
    }
    queue_->clearSelection();
    for(int row:selectedRows) if(row<queue_->rowCount())
        queue_->selectionModel()->select(queue_->model()->index(row,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
    if(selected>=0 && selected<queue_->rowCount()) queue_->setCurrentCell(selected,0,QItemSelectionModel::NoUpdate);
    const auto plan=planTransitionSet(snapshot());
    queueReady_=plan.valid();
    export_->setEnabled(plan.valid() && !watcher_.isRunning() && !(live_ && live_->protectedRouting()));
    prepare_->setVisible(!plan.missingStemTracks.empty());
    prepare_->setEnabled(stems_ && !plan.missingStemTracks.empty());
    for(int row=0;row<queue_->rowCount();++row) {
        QStringList missing;
        for(const auto index:plan.missingStemTracks)
            if(size_t(row)<plan.outgoingTracks.size() && (plan.outgoingTracks[row]==index || plan.incomingTracks[row]==index) && plan.tracks[index])
                missing << plan.tracks[index]->title;
        if(live_ && live_->protectedRouting() && row<live_->lockedTransitions())
            for(int column=0;column<queue_->columnCount();++column)
                queue_->item(row,column)->setFlags(queue_->item(row,column)->flags() & ~Qt::ItemIsDragEnabled);
        if(!missing.isEmpty()) {
            queue_->item(row,0)->setText(queue_->item(row,0)->text()+tr(" · STEMS NOT READY: %1").arg(missing.join(", ")));
        }
        if(!missing.isEmpty()) for(int column=0;column<queue_->columnCount();++column) {
            queue_->item(row,column)->setBackground(QColor(92,58,20));
            auto* item=queue_->item(row,column);
            item->setToolTip(item->toolTip()+'\n'+tr("Stems not ready: %1").arg(missing.join(", ")));
        }
        if(row<int(plan.restartBefore.size()) && plan.restartBefore[row])
            queue_->item(row,0)->setToolTip(queue_->item(row,0)->toolTip()+'\n'+tr("Previous song fades out at its end; this outgoing song fades in from the beginning. No overlap."));
    }
    status_->setText(plan.valid() ? tr("%1 transitions • %2 songs • approximately %3:%4 • ready to export offline")
        .arg(request_.transitions.size()).arg(plan.tracks.size()).arg(int(plan.estimatedSeconds)/60)
        .arg(int(plan.estimatedSeconds)%60,2,10,QLatin1Char('0')) : plan.errors.mid(0,3).join('\n')+
            (plan.errors.size()>3 ? tr("\n…and %1 more. Hover here for details.").arg(plan.errors.size()-3) : QString{}));
    auto* dragTable=static_cast<QueueDragTable*>(queue_); dragTable->plannedFadeBoundaries.clear();
    for(int row=0;row<int(plan.restartBefore.size());++row) if(plan.restartBefore[row]) dragTable->plannedFadeBoundaries.insert(row);
    refreshFadeBoundaries();
    refreshRepeatedSongs(plan.restartBefore);
    status_->setToolTip((plan.errors+plan.warnings).join('\n'));
    if(liveStart_) liveStart_->setEnabled(plan.valid() && !watcher_.isRunning());
    filterQueue();
    refreshAvailable(); refreshClipboardActions();
}
void SetRenderWindow::filterQueue() {
    const QString query=queueSearch_->text().trimmed();
    int visible=0;
    const QSignalBlocker blocker(queue_);
    for(int row=0;row<queue_->rowCount();++row) {
        const bool matches=transitionSummary(request_.transitions[row]).contains(query,Qt::CaseInsensitive);
        queue_->setRowHidden(row,!matches);
        if(matches) ++visible;
        else queue_->selectionModel()->select(queue_->model()->index(row,0),QItemSelectionModel::Deselect|QItemSelectionModel::Rows);
    }
    if(queue_->currentRow()>=0 && queue_->isRowHidden(queue_->currentRow()))
        queue_->setCurrentCell(-1,-1,QItemSelectionModel::NoUpdate);
    queueSearchCount_->setText(tr("%1 of %2 transitions").arg(visible).arg(queue_->rowCount()));
    queueSearchCount_->setVisible(!query.isEmpty());
}
void SetRenderWindow::refreshFadeBoundaries() {
    auto* table=static_cast<QueueDragTable*>(queue_);
    auto boundaries=table->plannedFadeBoundaries;
    if(live_ && live_->protectedRouting())
        for(int row=0;row<queue_->rowCount();++row)
            if(live_->fadesBefore(row)) boundaries.insert(row);
    const auto previous=table->fadeBoundaries;
    for(int row=0;row<queue_->rowCount();++row) {
        auto* item=queue_->item(row,0); if(!item) continue;
        if(boundaries.contains(row) && !table->plannedFadeBoundaries.contains(row))
            item->setToolTip(transitionSummary(request_.transitions[row])+'\n'+tr("Live playback uses a fade-out / fade-in join here because the current song or position cannot chain into this entry."));
        else if(previous.contains(row) && !boundaries.contains(row) && !item->text().contains(tr("STEMS NOT READY")))
            item->setToolTip(transitionSummary(request_.transitions[row]));
    }
    table->fadeBoundaries=std::move(boundaries);
    table->viewport()->update();
}
void SetRenderWindow::addTransition(int row,int insertion) {
    if(watcher_.isRunning() || row<0 || row>=int(available_.size()) || request_.transitions.size()>=200) return;
    if(live_ && live_->protectedRouting()) insertion=std::max(insertion,live_->lockedTransitions());
    insertion=std::clamp(insertion,0,int(request_.transitions.size()));
    const auto previous=request_;
    request_.transitions.insert(request_.transitions.begin()+insertion,available_[row]);
    request_.assetPaths.clear();
    if(!commitEdit(previous)) return;
    // The search found the transition just added. Show the next-song
    // suggestions immediately instead of hiding them behind that old query.
    search_->clear(); availableTable_->setCurrentCell(-1,-1); availableTable_->clearSelection();
    selectQueueRows({insertion}); availableTable_->scrollToTop();
}
void SetRenderWindow::moveTransition(int row,int insertion) {
    if(watcher_.isRunning() || row<0 || row>=int(request_.transitions.size())) return;
    auto rows=selectedQueueRows(); if(!rows.contains(row)) rows={row};
    if(!canRemoveRows(rows)) { status_->setText(tr("The selection includes an entry that has already played or is playing. Select upcoming entries.")); return; }
    if(live_ && live_->protectedRouting()) {
        insertion=std::max(insertion,live_->lockedTransitions());
    }
    insertion=std::clamp(insertion,0,int(request_.transitions.size()));
    const auto previous=request_;
    std::vector<GvtFile> files; for(int selected:rows) files.push_back(request_.transitions[selected]);
    const int adjusted=insertion-int(std::count_if(rows.begin(),rows.end(),[insertion](int selected){return selected<insertion;}));
    for(auto it=rows.crbegin();it!=rows.crend();++it) request_.transitions.erase(request_.transitions.begin()+*it);
    request_.transitions.insert(request_.transitions.begin()+adjusted,files.begin(),files.end());
    request_.assetPaths.clear(); if(!commitEdit(previous)) return;
    QList<int> selection; for(int i=0;i<int(files.size());++i) selection << adjusted+i;
    selectQueueRows(selection);
}
QList<int> SetRenderWindow::selectedQueueRows() const {
    QList<int> rows;
    for(const auto& index:queue_->selectionModel()->selectedRows())
        if(!queue_->isRowHidden(index.row())) rows << index.row();
    std::sort(rows.begin(),rows.end()); return rows;
}
void SetRenderWindow::selectQueueRows(const QList<int>& rows) {
    {
        const QSignalBlocker blocker(queue_); queue_->clearSelection();
        queue_->setCurrentCell(-1,-1,QItemSelectionModel::NoUpdate);
        for(int row:rows) if(row>=0 && row<queue_->rowCount() && !queue_->isRowHidden(row)) {
            queue_->selectionModel()->select(queue_->model()->index(row,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
            if(queue_->currentRow()<0) queue_->setCurrentCell(row,0,QItemSelectionModel::NoUpdate);
        }
    }
    refreshAvailable(); refreshClipboardActions();
}
bool SetRenderWindow::canRemoveRows(const QList<int>& rows) const {
    if(watcher_.isRunning() || rows.isEmpty()) return false;
    return std::all_of(rows.begin(),rows.end(),[this](int row) {
        return row>=0 && row<int(request_.transitions.size()) &&
            !(live_ && live_->protectedRouting() && row<live_->lockedTransitions());
    });
}
void SetRenderWindow::refreshClipboardActions() {
    const auto rows=selectedQueueRows();
    cutAction_->setEnabled(canRemoveRows(rows));
    copyAction_->setEnabled(!rows.isEmpty());
    const auto* mime=QApplication::clipboard()->mimeData();
    pasteAction_->setEnabled(!watcher_.isRunning() && !clipboard_.transitions.empty() && mime &&
        !clipboardToken_.isEmpty() && mime->data(selectionMime)==clipboardToken_.toUtf8() &&
        request_.transitions.size()+clipboard_.transitions.size()<=200);
}
void SetRenderWindow::copyQueueSelection(bool cut) {
    const auto rows=selectedQueueRows(); if(rows.isEmpty()) return;
    if(cut && !canRemoveRows(rows)) {
        status_->setText(tr("The selection includes an entry that has already played or is playing. Select upcoming entries.")); return;
    }
    auto copied=snapshot(); copied.transitions.clear(); copied.assetPaths.clear();
    QStringList names;
    for(int row:rows) { copied.transitions.push_back(request_.transitions[row]); names << transitionSummary(request_.transitions[row]); }
    if(cut) {
        const auto previous=request_;
        for(auto it=rows.crbegin();it!=rows.crend();++it) request_.transitions.erase(request_.transitions.begin()+*it);
        request_.assetPaths.clear(); if(!commitEdit(previous)) return;
        selectQueueRows(queue_->rowCount() ? QList<int>{std::min(rows.front(),queue_->rowCount()-1)} : QList<int>{});
    }
    // Keep full recipe snapshots locally; the clipboard token distinguishes
    // this selection from text copied in another app or another queue window.
    clipboard_=std::move(copied); clipboardToken_=QUuid::createUuid().toString();
    auto* mime=new QMimeData; mime->setData(selectionMime,clipboardToken_.toUtf8()); mime->setText(names.join('\n'));
    QApplication::clipboard()->setMimeData(mime);
    refreshClipboardActions();
    status_->setText(cut ? tr("Cut %1 transitions. Select a destination and paste after it.").arg(rows.size())
                        : tr("Copied %1 transitions. Select a destination and paste after it.").arg(rows.size()));
}
void SetRenderWindow::pasteQueueSelection() {
    refreshClipboardActions(); if(!pasteAction_->isEnabled()) return;
    const auto rows=selectedQueueRows();
    int insertion=rows.isEmpty() ? queue_->rowCount() : rows.back()+1;
    if(live_ && live_->protectedRouting()) insertion=std::max(insertion,live_->lockedTransitions());
    insertion=std::clamp(insertion,0,int(request_.transitions.size()));
    const auto previous=request_;
    request_.transitions.insert(request_.transitions.begin()+insertion,clipboard_.transitions.begin(),clipboard_.transitions.end());
    for(const auto& asset:clipboard_.assets) if(asset && std::none_of(request_.assets.begin(),request_.assets.end(),
        [&](const auto& existing){return existing && existing->filePath==asset->filePath;})) request_.assets.push_back(asset);
    request_.assetPaths.clear(); if(!commitEdit(previous)) return;
    QList<int> selection; for(int i=0;i<int(clipboard_.transitions.size());++i) selection << insertion+i;
    selectQueueRows(selection); queue_->scrollToItem(queue_->item(insertion,0));
}
void SetRenderWindow::removeQueueSelection() {
    const auto rows=selectedQueueRows(); if(rows.isEmpty() || watcher_.isRunning()) return;
    if(!canRemoveRows(rows)) { status_->setText(tr("The selection includes an entry that has already played or is playing. Select upcoming entries.")); return; }
    const auto previous=request_;
    for(auto it=rows.crbegin();it!=rows.crend();++it) request_.transitions.erase(request_.transitions.begin()+*it);
    request_.assetPaths.clear(); if(!commitEdit(previous)) return;
    selectQueueRows(queue_->rowCount() ? QList<int>{std::min(rows.front(),queue_->rowCount()-1)} : QList<int>{});
}
void SetRenderWindow::refreshRepeatedSongs(const std::vector<bool>& restartBefore) {
    struct Occurrence { GvtTrackRef ref; QSet<int> rows; int group; int plays=1; };
    std::vector<Occurrence> songs;
    for(int row=0;row<int(request_.transitions.size());++row) {
        const auto& file=request_.transitions[row];
        const bool continuation=row>0 && transitionGraphEndpointsMatch(request_.transitions[row-1].to,file.from) &&
            !(row<int(restartBefore.size()) && restartBefore[row]);
        // Retain both endpoint identities when joining a handoff. The outgoing
        // reference may add aliases needed to recognize a later repeat.
        if(continuation) songs.push_back({file.from,{row},int(songs.size())-1,0});
        else songs.push_back({file.from,{row},int(songs.size())});
        songs.push_back({file.to,{row},int(songs.size())});
    }
    // Union identity aliases so old gvfp1 and newer structural references to
    // the same song are still one group, even through a bridging reference.
    const auto root=[&songs](int i) { while(songs[i].group!=i) i=songs[i].group; return i; };
    for(int i=0;i<int(songs.size());++i) for(int j=0;j<i;++j)
        if(transitionGraphEndpointsMatch(songs[i].ref,songs[j].ref)) songs[root(i)].group=root(j);
    QStringList warnings;
    for(int i=0;i<int(songs.size());++i) if(root(i)==i) {
        int count=0; QSet<int> rows;
        for(int j=0;j<int(songs.size());++j) if(root(j)==i) { count+=songs[j].plays; rows.unite(songs[j].rows); }
        if(count<2) continue;
        auto ordered=rows.values(); std::sort(ordered.begin(),ordered.end()); QStringList rowNames;
        for(int row:ordered) { rowNames << QString::number(row+1); queue_->item(row,0)->setForeground(QColor("#ff7078")); }
        const QString warning=tr("%1 (%2 plays; rows %3)").arg(songs[i].ref.title).arg(count).arg(rowNames.join(", "));
        warnings << warning;
        for(int row:ordered) queue_->item(row,0)->setToolTip(queue_->item(row,0)->toolTip()+'\n'+tr("Repeated song: %1").arg(warning));
    }
    repeatedSongs_->setVisible(!warnings.isEmpty());
    repeatedSongs_->setText(tr("Repeated songs: %1").arg(warnings.mid(0,3).join(" · "))+
        (warnings.size()>3 ? tr(" · +%1 more (hover for all)").arg(warnings.size()-3) : QString()));
    repeatedSongs_->setToolTip(warnings.join('\n'));
}
void SetRenderWindow::fromSongList() {
    if(!store_) return;
    if(live_ && live_->protectedRouting()) { status_->setText(tr("Leave the live session before replacing its queue.")); return; }
    bool ok=false;
    const auto text=QInputDialog::getMultiLineText(this,tr("Build set from songs"),tr("One song per line, in play order. Every adjacent pair must have exactly one .transition."),{},&ok);
    if(!ok) return;
    QStringList songs; for(const auto& line:text.split('\n')) if(!line.trimmed().isEmpty()) songs << line.trimmed();
    QStringList errors; auto files=transitionsForSetSongs(songs,store_->all(),&errors);
    if(!errors.isEmpty()) { QMessageBox::warning(this,tr("Set needs a choice"),errors.join('\n')); return; }
    request_.transitions=std::move(files); request_.assetPaths.clear(); refreshQueue();
}
bool SetRenderWindow::openSet(const QString& path) {
    if(live_ && live_->protectedRouting()) { status_->setText(tr("Leave the live session before replacing its queue.")); return false; }
    auto r=snapshot(); QString error;
    if(!readSetRequest(path,r,&error)) { status_->setText(error); return false; }
    setRequest(r); return true;
}
void SetRenderWindow::saveSet() {
    const auto path=QFileDialog::getSaveFileName(this,tr("Save set queue"),{},tr("Set plan (*.set.json)")); if(path.isEmpty()) return;
    QString error; if(!saveSetTo(path,&error,true)) status_->setText(error);
}
void SetRenderWindow::chooseAssets() {
    if(request_.transitions.empty()) return;
    QDialog dialog(this); dialog.setWindowTitle(tr("Choose each song's audio asset")); dialog.resize(1000,520);
    auto* layout=new QVBoxLayout(&dialog); const auto plan=planTransitionSet(snapshot());
    auto* table=new QTableWidget(int(plan.tracks.size()),2,&dialog);
    table->setHorizontalHeaderLabels({tr("Song"),tr("Compatible audio file")}); table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    std::vector<QComboBox*> choices;
    for(int i=0;i<table->rowCount();++i) {
        QString song;
        for(size_t edge=0;edge<request_.transitions.size();++edge) {
            if(plan.outgoingTracks[edge]==size_t(i)) song=request_.transitions[edge].from.title;
            if(plan.incomingTracks[edge]==size_t(i)) song=request_.transitions[edge].to.title;
        }
        table->setItem(i,0,new QTableWidgetItem(song));
        auto* combo=new QComboBox(table); for(const auto& t:setAssetCandidates(request_,i)) combo->addItem(t->filePath,t->filePath);
        if(i<request_.assetPaths.size() && !request_.assetPaths[i].isEmpty()) combo->setCurrentIndex(std::max(0,combo->findData(request_.assetPaths[i])));
        else if (plan.tracks[size_t(i)]) combo->setCurrentIndex(std::max(0, combo->findData(plan.tracks[size_t(i)]->filePath)));
        choices.push_back(combo); table->setCellWidget(i,1,combo);
    }
    layout->addWidget(table); auto* buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel,&dialog); layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,&QDialog::accept); connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    if(dialog.exec()!=QDialog::Accepted) return;
    request_.assetPaths.clear(); for(auto* choice:choices) request_.assetPaths << choice->currentData().toString(); refreshQueue();
}
void SetRenderWindow::prepareStems() {
    if(!stems_) return;
    const auto plan=planTransitionSet(snapshot()); int count=0;
    for(size_t i=0;i<plan.tracks.size();++i) if(plan.tracks[i] && setSongNeedsStems(request_,i) && !stems_->hasCached(*plan.tracks[i])) {
        stems_->requestStemsForProfile(*plan.tracks[i]); ++count;
    }
    status_->setText(count ? tr("Preparing stems for %1 songs; export will unlock when ready.").arg(count) : tr("Required stems are cached. Resolve any audio-file choices first."));
}
void SetRenderWindow::exportTo(const QString& path) {
    if(watcher_.isRunning() || (live_ && live_->protectedRouting())) return;
    const auto r=snapshot(); const auto plan=planTransitionSet(r);
    if(!plan.valid()) { status_->setText(plan.errors.join('\n')); return; }
    cancelled_->store(false); editing_->setEnabled(false); export_->setEnabled(false); cancel_->setEnabled(true); progress_->setValue(0);
    if(liveStart_) liveStart_->setEnabled(false);
    const auto cancel=cancelled_;
    watcher_.setFuture(QtConcurrent::run([this,r,path,cancel] {
        return renderTransitionSet(r,path,[this](double fraction,const QString& status) {
            QMetaObject::invokeMethod(this,[this,fraction,status]{progress_->setValue(int(fraction*1000)); status_->setText(status);},Qt::QueuedConnection);
        },[cancel]{return cancel->load();});
    }));
}
void SetRenderWindow::showRecording(const QString& path) {
    QString error; const auto manifest=readRecordingManifest(path,&error);
    if(manifest.isEmpty()) { status_->setText(error); return; }
    completedPath_=path; open_->setEnabled(true); progress_->setValue(1000);
    const int seconds=int(manifest.value("duration_seconds").toDouble());
    status_->setText(tr("Ready: %1:%2 — %3").arg(seconds/60).arg(seconds%60,2,10,QLatin1Char('0')).arg(path));
}
void SetRenderWindow::closeEvent(QCloseEvent* event) {
    if(watcher_.isRunning()) {
        if(QMessageBox::question(this,tr("Cancel export?"),tr("A WAV is still rendering. Cancel the export and close?"),QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes) { event->ignore(); return; }
        cancelled_->store(true);
    }
    event->accept();
}
}
