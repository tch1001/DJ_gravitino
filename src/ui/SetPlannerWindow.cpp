// A small DAG editor: stable item IDs, explicit defaults, atomic saves and safe
// live suffix edits. Scene rebuilds never occur inside an item's drag callback.
#include "SetPlannerWindow.h"
#include "../library/TrackLibrary.h"
#include "../library/SongCatalog.h"
#include "../analysis/StemSeparator.h"
#include <QtWidgets>
#include <algorithm>
#include <cmath>
#include <functional>

namespace gvt {
namespace {
const QColor lime("#c4f466"),cyan("#52dccc"),amber("#efb65c");
QString name(const GvtFile& f){return f.name.isEmpty()?f.from.title+" → "+f.to.title:f.name;}
QString uid(){return QUuid::createUuid().toString(QUuid::WithoutBraces);}
class PlanNode final:public QGraphicsItem {
public:
    QString id,title,badge;QColor color=QColor("#56616b");
    std::function<void()> moved;std::function<void(QPointF)> dropped;
    PlanNode(){setFlags(ItemIsMovable|ItemIsSelectable|ItemSendsGeometryChanges);setZValue(2);setCursor(Qt::OpenHandCursor);}
    QRectF boundingRect()const override{return {-4,-4,218,86};}
    void paint(QPainter* p,const QStyleOptionGraphicsItem*,QWidget*)override{
        p->setRenderHint(QPainter::Antialiasing);p->setPen(QPen(isSelected()?Qt::white:color,isSelected()?2.5:1.5));p->setBrush(QColor("#151d25"));p->drawRoundedRect(QRectF(0,0,210,78),10,10);
        p->setPen(QColor("#f1f1ed"));QFont f=p->font();f.setPointSize(11);f.setBold(true);p->setFont(f);
        p->drawText(QRectF(12,8,186,43),Qt::AlignLeft|Qt::AlignVCenter|Qt::TextWordWrap,title);
        f.setPointSize(8);f.setBold(false);p->setFont(f);p->setPen(color);p->drawText(QRectF(12,55,186,17),Qt::AlignLeft,badge);
    }
    QVariant itemChange(GraphicsItemChange c,const QVariant& value)override{auto r=QGraphicsItem::itemChange(c,value);if(c==ItemPositionHasChanged&&moved)moved();return r;}
    void mouseReleaseEvent(QGraphicsSceneMouseEvent* e)override{QGraphicsItem::mouseReleaseEvent(e);if(dropped)dropped(pos());}
};
class PlanEdge final:public QGraphicsPathItem {
public:
    QString id,captionText;QPointF end;QGraphicsSimpleTextItem* caption;bool available=true;
    PlanEdge(){setFlag(ItemIsSelectable);setZValue(0);caption=new QGraphicsSimpleTextItem(this);caption->setBrush(QColor("#9da6ad"));QFont font;font.setPointSize(8);caption->setFont(font);}
    QPainterPath shape()const override{QPainterPathStroker s;s.setWidth(16);return s.createStroke(path());}
    void paint(QPainter* p,const QStyleOptionGraphicsItem* option,QWidget* widget)override{
        QGraphicsPathItem::paint(p,option,widget);p->setBrush(pen().color());p->setPen(Qt::NoPen);
        const auto before=path().pointAtPercent(.97);const double a=std::atan2(end.y()-before.y(),end.x()-before.x());
        QPolygonF arrow;arrow<<end<<end-QPointF(10*std::cos(a-.45),10*std::sin(a-.45))<<end-QPointF(10*std::cos(a+.45),10*std::sin(a+.45));p->drawPolygon(arrow);
    }
};
class PrepCombo final:public QComboBox {
public:using QComboBox::QComboBox;std::function<void()> populate;
protected:void showPopup()override{if(populate)populate();QComboBox::showPopup();}
};
}
class SetPlanCanvas final:public QGraphicsView {
public:
    std::function<void(QString,bool)> selected;
    std::function<void(QString,QPointF)> dropped;
    QHash<QString,PlanNode*> nodes;QHash<QString,PlanEdge*> edges;SetPlan graph;
    bool building=false;
    QTimer sceneRectTimer;
    SetPlanCanvas():sceneRectTimer(this){setScene(new QGraphicsScene(this));setRenderHint(QPainter::Antialiasing);setDragMode(ScrollHandDrag);setBackgroundBrush(QColor("#0d1218"));setMinimumSize(350,280);setObjectName("setPlanCanvas");
        sceneRectTimer.setSingleShot(true);
        connect(&sceneRectTimer,&QTimer::timeout,this,[this]{
            // Changing scroll ranges can synchronously deliver another mouse
            // move. Keep bounds fixed throughout the grab, then resize only
            // after the release event has returned to the event loop.
            if(!scene()->mouseGrabberItem())scene()->setSceneRect(scene()->itemsBoundingRect().adjusted(-100,-100,100,100));
        });
        connect(scene(),&QGraphicsScene::selectionChanged,this,[this]{if(building)return;const auto list=scene()->selectedItems();if(selected)selected(list.isEmpty()?QString():list.front()->data(0).toString(),!list.isEmpty()&&list.front()->data(1).toBool());});}
    ~SetPlanCanvas()override{
        // QObject deletes the child scene after this class's callbacks/maps
        // have been destroyed. Its selected-item cleanup must not call them.
        disconnect(scene(),nullptr,this,nullptr);
    }
    void paths(){
        for(const auto& e:graph.edges){auto* a=nodes.value(e.from);auto* b=nodes.value(e.to);auto* line=edges.value(e.id);if(!a||!b||!line)continue;
            int parallel=0,count=0;for(const auto& other:graph.edges)if(other.from==e.from&&other.to==e.to){if(other.id==e.id)parallel=count;++count;}
            const double bend=(parallel-(count-1)/2.0)*70;
            QPointF start=a->pos()+QPointF(210,39),end=b->pos()+QPointF(0,39);
            const QRectF corridor=QRectF(start,end).normalized().adjusted(0,-42,0,42);
            bool obstructed=end.x()<start.x()+30;
            double ceiling=std::min(a->pos().y(),b->pos().y());
            for(auto* n:nodes)if(n!=a&&n!=b&&corridor.intersects(n->sceneBoundingRect())){
                obstructed=true;ceiling=std::min(ceiling,n->pos().y());
            }
            QPainterPath path;
            if(obstructed){
                // Route skip edges above intervening songs instead of drawing
                // through them. Also works after nodes are dragged backwards.
                start=a->pos()+QPointF(150,0);end=b->pos()+QPointF(60,0);
                const double lane=ceiling-100-std::abs(end.x()-start.x())*.12-parallel*40;
                path.moveTo(start);path.cubicTo(QPointF(start.x(),lane),QPointF(end.x(),lane),end);
            }else{
                const double span=std::max(40.0,std::abs(end.x()-start.x())*.5);
                path.moveTo(start);path.cubicTo(start+QPointF(span,bend),end-QPointF(span,-bend),end);
            }
            line->setPath(path);line->end=end;
            const int labelWidth=obstructed?170:std::clamp(int(QLineF(start,end).length())-8,40,170);
            line->caption->setText(QFontMetrics(line->caption->font()).elidedText(line->captionText,Qt::ElideRight,labelWidth));
            const auto middle=path.pointAtPercent(.5);line->caption->setPos(middle-QPointF(line->caption->boundingRect().width()/2,20));
        }
        sceneRectTimer.start();
    }
    void rebuild(const SetPlan& p,const std::vector<GvtFile>& files,const QString& selection,bool edge){
        building=true;nodes.clear();edges.clear();scene()->clear();graph=p;
        for(const auto& n:p.nodes){auto* item=new PlanNode;item->id=n.id;item->title=n.title;item->setToolTip(n.title+"\nDrag to arrange; select to choose audio or see its outgoing transitions.");item->setData(0,n.id);item->setData(1,false);scene()->addItem(item);nodes[n.id]=item;item->setPos(n.position);
            item->moved=[this]{if(!building)paths();};item->dropped=[this,id=n.id](QPointF pos){if(dropped)dropped(id,pos);sceneRectTimer.start();};
            if(!edge&&selection==n.id)item->setSelected(true);
        }
        for(const auto& e:p.edges){auto* item=new PlanEdge;item->id=e.id;item->setData(0,e.id);item->setData(1,true);QString error;const auto* f=resolveSetPlanEdge(p,e,files,&error);
            item->available=f!=nullptr;
            const auto caption=e.label.isEmpty()?(f?name(*f):QFileInfo(e.filePath).completeBaseName()):e.label;
            item->captionText=e.label; // Recipe names remain in the tooltip/inspector.
            item->setToolTip(caption+"\n"+(f?name(*f)+"\n"+e.filePath:error));item->setPen(QPen(f?QColor("#56616b"):QColor("#ef7777"),2));scene()->addItem(item);edges[e.id]=item;
            if(edge&&selection==e.id)item->setSelected(true);
        }paths();building=false;
    }
    void highlights(const SetPlanRoute& route,int current,int locked,bool live){
        for(const auto& n:graph.nodes){auto* item=nodes.value(n.id);item->color=route.nodes.contains(n.id)?lime:QColor("#56616b");
            item->badge=n.id==graph.startNode?"START":n.defaultEdge.isEmpty()?"END":"";
            if(live&&current<route.nodes.size()&&route.nodes[current]==n.id){item->color=cyan;item->badge="LIVE · playing";}item->update();}
        for(const auto& e:graph.edges){auto* item=edges.value(e.id);const int index=route.edges.indexOf(e.id);QColor color=index>=0?lime:QColor("#56616b");
            bool isDefault=false;for(const auto& n:graph.nodes)if(n.defaultEdge==e.id)isDefault=true;
            if(live&&index>=0&&index<locked)color=amber;else if(live&&index==current)color=cyan;
            if(!item->available)color=QColor("#ef7777");item->setPen(QPen(color,index>=0?2.5:1.5,isDefault?Qt::SolidLine:Qt::DashLine));
        }
    }
protected:
    void wheelEvent(QWheelEvent* e)override{if(e->modifiers()&Qt::ControlModifier || e->modifiers()&Qt::MetaModifier){const double target=std::clamp(transform().m11()*std::pow(1.05,e->angleDelta().y()/120.0),.25,2.0);scale(target/transform().m11(),target/transform().m11());e->accept();}else QGraphicsView::wheelEvent(e);}
};

SetPlannerWindow::SetPlannerWindow(TrackLibrary* library,TransitionStore* store,LiveSetSession* live,StemSeparator* stems,QWidget* parent)
    :QMainWindow(parent),library_(library),store_(store),live_(live),stems_(stems),playback_(live){
    setObjectName("setPlannerWindow");setWindowTitle(tr("Set Planner — Gravitino"));resize(1220,780);plan_.id=uid();
    auto* host=new QWidget;setCentralWidget(host);auto* layout=new QVBoxLayout(host);
    auto* top=new QHBoxLayout;title_=new QLineEdit(plan_.title);title_->setObjectName("setPlanTitle");top->addWidget(title_,1);
    const auto button=[&](const QString& text,const QString& id,QBoxLayout* row){auto* b=new QPushButton(text);b->setObjectName(id);row->addWidget(b);return b;};
    auto* fresh=button(tr("New"),"setPlanNew",top);auto* open=button(tr("Open…"),"setPlanOpen",top);auto* save=button(tr("Save"),"setPlanSave",top);auto* saveAs=button(tr("Save as…"),"setPlanSaveAs",top);auto* import=button(tr("Import linear set…"),"setPlanImport",top);layout->addLayout(top);
    auto* help=new QLabel(tr("Add transitions to build branches. Solid edges are defaults; the lime path plays hands-off. Select an edge to label it or make it the default. Cycles and late live branches are refused."));help->setWordWrap(true);layout->addWidget(help);
    auto* settings=new QHBoxLayout;settings->addWidget(new QLabel(tr("Start song")));start_=new QComboBox;start_->setObjectName("setPlanStartSong");settings->addWidget(start_,1);
    keyLock_=new QCheckBox(tr("Key lock"));keyLock_->setChecked(true);settings->addWidget(keyLock_);layout->addLayout(settings);
    auto* splitter=new QSplitter;layout->addWidget(splitter,1);auto* browser=new QWidget;auto* left=new QVBoxLayout(browser);left->setContentsMargins(0,0,0,0);
    search_=new QLineEdit;search_->setObjectName("setPlanSearch");search_->setPlaceholderText(tr("Search available transitions…"));search_->setClearButtonEnabled(true);left->addWidget(search_);
    legacy_=new QCheckBox(tr("Include .gvt"));left->addWidget(legacy_);available_=new QListWidget;available_->setObjectName("setPlanAvailable");available_->setMinimumWidth(230);left->addWidget(available_,1);
    auto* add=new QPushButton(tr("Add selected transition →"));add->setObjectName("setPlanAdd");left->addWidget(add);splitter->addWidget(browser);
    auto* right=new QWidget;auto* graphLayout=new QVBoxLayout(right);graphLayout->setContentsMargins(0,0,0,0);
    auto* navigation=new QHBoxLayout;auto* arrange=button(tr("Auto arrange"),"setPlanArrange",navigation);auto* fit=button(tr("Fit graph"),"setPlanFit",navigation);
    auto* zoom=new QSlider(Qt::Horizontal);zoom->setRange(25,200);zoom->setValue(100);zoom->setToolTip(tr("Graph zoom"));navigation->addWidget(zoom,1);graphLayout->addLayout(navigation);
    canvas_=new SetPlanCanvas;graphLayout->addWidget(canvas_,1);splitter->addWidget(right);splitter->setSizes({280,900});
    inspector_=new QLabel(tr("Select a song or transition edge."));inspector_->setWordWrap(true);graphLayout->addWidget(inspector_);
    auto* edit=new QHBoxLayout;label_=new QLineEdit;label_->setObjectName("setPlanEdgeLabel");label_->setPlaceholderText(tr("Optional edge label (this plan only)"));label_->setMaxLength(1000);edit->addWidget(label_,1);
    makeDefault_=button(tr("Make default / arm"),"setPlanDefault",edit);asset_=button(tr("Choose audio…"),"setPlanAudio",edit);remove_=button(tr("Remove"),"setPlanRemove",edit);graphLayout->addLayout(edit);
    auto* selectedTransport=new QHBoxLayout;
    playSelected_=button(tr("▶ Play from here"),"setPlanPlaySelected",selectedTransport);
    fadeInSelected_=button(tr("Fade in from here"),"setPlanFadeInSelected",selectedTransport);
    silentSelected_=button(tr("Play silently from here"),"setPlanPlaySilent",selectedTransport);
    fadeOut_=button(tr("Fade out"),"setPlanFadeOut",selectedTransport);
    fadeSeconds_=new QDoubleSpinBox;fadeSeconds_->setObjectName("setPlanFadeSeconds");fadeSeconds_->setRange(.1,30);fadeSeconds_->setSingleStep(.5);fadeSeconds_->setValue(3);fadeSeconds_->setSuffix(tr(" s"));fadeSeconds_->setToolTip(tr("Fade-in and fade-out duration"));selectedTransport->addWidget(fadeSeconds_);
    graphLayout->addLayout(selectedTransport);
    playSelected_->setToolTip(tr("Start the selected song from its beginning, then follow its default branches. Stop or fade out the current route first."));
    fadeInSelected_->setToolTip(tr("Start the selected song with an output fade-in, then follow its default branches."));
    silentSelected_->setToolTip(tr("Play the selected song with its channel fader at zero. Seek or jump in the live decks, then raise the fader yourself. Automatic transitions wait until you open it."));
    fadeOut_->setToolTip(tr("Fade the current live route to silence and stop. Then choose another song to play."));
    validation_=new QLabel;validation_->setObjectName("setPlanValidation");validation_->setWordWrap(true);layout->addWidget(validation_);
    auto* routing=new QHBoxLayout;routing->addWidget(new QLabel(tr("Preparation output")));auto* prep=new PrepCombo;preparation_=prep;prep->setObjectName("setPlanPreparationOutput");routing->addWidget(prep,1);
    auto* prepView=button(tr("Preparation decks"),"setPlanPrepView",routing);auto* liveView=button(tr("Live decks"),"setPlanLiveView",routing);layout->addLayout(routing);
    if(live_){auto* engine=live_->outputEngine();prep->populate=[prep,engine]{const QSignalBlocker b(prep);prep->clear();prep->addItem(tr("Automatic · FLX4 headphones (otherwise muted)"),QString());prep->addItem(tr("Muted"),"__muted__");prep->addItem(tr("Same as main output · shared"),"__master__");for(const auto& d:engine->availableOutputDevices())prep->addItem(d.name,d.name);const auto value=engine->preparationOutputPreference();if(prep->findData(value)<0)prep->addItem(value+tr(" (disconnected)"),value);prep->setCurrentIndex(prep->findData(value));};prep->populate();
        connect(prep,&QComboBox::activated,this,[this,prep,engine]{QString error;engine->switchPreparationOutput(prep->currentData().toString(),&error);QSettings().setValue("audio/preparationOutput",engine->preparationOutputPreference());prep->populate();if(!error.isEmpty())status_->setText(error);refreshLive();});
        connect(engine,&AudioEngine::outputDeviceChanged,this,[this,prep]{prep->populate();refreshLive();});
    }else prep->setEnabled(false);
    liveStatus_=new QLabel;liveStatus_->setObjectName("setPlanLiveStatus");liveStatus_->setWordWrap(true);layout->addWidget(liveStatus_);
    auto* transport=new QHBoxLayout;play_=button(tr("▶ Play default route"),"setPlanPlay",transport);pause_=button(tr("Pause"),"setPlanPause",transport);stop_=button(tr("Stop…"),"setPlanStop",transport);leave_=button(tr("Return to ordinary mixing…"),"setPlanLeave",transport);
    auto* prepare=button(tr("Prepare stems"),"setPlanStems",transport);prepare->setEnabled(stems_!=nullptr);toQueue_=button(tr("Queue / Record route…"),"setPlanToQueue",transport);layout->addLayout(transport);
    status_=new QLabel;status_->setObjectName("setPlanStatus");status_->setWordWrap(true);status_->setStyleSheet("color:#efb65c");layout->addWidget(status_);
    validationTimer_=new QTimer(this);validationTimer_->setSingleShot(true);validationTimer_->setInterval(180);connect(validationTimer_,&QTimer::timeout,this,&SetPlannerWindow::refreshValidation);
    canvas_->selected=[this](QString id,bool edge){selectItem(id,edge);};
    canvas_->dropped=[this](QString id,QPointF position){for(auto& n:plan_.nodes)if(n.id==id&&n.position!=position){n.position=position;markDirty();}};
    connect(search_,&QLineEdit::textChanged,this,[this]{refreshAvailable();});connect(legacy_,&QCheckBox::toggled,this,[this]{refreshAvailable();});
    const auto addSelected=[this]{auto* item=available_->currentItem();if(!item)return;const int i=item->data(Qt::UserRole).toInt();if(i<0||i>=int(files_.size()))return;QString error;if(!addTransition(files_[i],&error))status_->setText(error);};
    connect(add,&QPushButton::clicked,this,addSelected);connect(available_,&QListWidget::itemDoubleClicked,this,[addSelected]{addSelected();});
    connect(title_,&QLineEdit::editingFinished,this,[this]{auto p=plan_;p.title=title_->text().trimmed();QString e;if(!applyPlan(p,&e))status_->setText(e);});
    connect(start_,&QComboBox::activated,this,[this]{auto p=plan_;p.startNode=start_->currentData().toString();QString e;if(!applyPlan(p,&e)){status_->setText(e);rebuildGraph();}});
    connect(keyLock_,&QCheckBox::clicked,this,[this]{auto p=plan_;p.keyLock=keyLock_->isChecked();QString e;if(!applyPlan(p,&e)){status_->setText(e);keyLock_->setChecked(plan_.keyLock);}});
    connect(label_,&QLineEdit::editingFinished,this,[this]{if(refreshing_||!selectedEdge_)return;auto p=plan_;for(auto& e:p.edges)if(e.id==selection_)e.label=label_->text();QString e;if(!applyPlan(p,&e))status_->setText(e);});
    connect(makeDefault_,&QPushButton::clicked,this,[this]{auto p=plan_;for(const auto& e:p.edges)if(e.id==selection_)for(auto& n:p.nodes)if(n.id==e.from)n.defaultEdge=e.id;QString e;if(!applyPlan(p,&e))status_->setText(e);});
    connect(remove_,&QPushButton::clicked,this,[this]{auto p=plan_;if(selectedEdge_)removeSetPlanEdge(p,selection_);else{
        const bool connected=std::any_of(p.edges.begin(),p.edges.end(),[&](const auto& e){return e.from==selection_||e.to==selection_;});
        if(connected){status_->setText(tr("Remove this song's edges first. Removing a graph item never deletes a recipe."));return;}
        std::erase_if(p.nodes,[this](const auto& n){return n.id==selection_;});if(p.startNode==selection_)p.startNode=p.nodes.empty()?QString():p.nodes.front().id;
    }QString e;if(!applyPlan(p,&e))status_->setText(e);});
    connect(asset_,&QPushButton::clicked,this,&SetPlannerWindow::chooseAsset);
    connect(arrange,&QPushButton::clicked,this,[this]{auto p=plan_;arrangeSetPlan(p);QString e;if(!applyPlan(p,&e))status_->setText(e);});
    connect(fit,&QPushButton::clicked,this,[this,zoom]{canvas_->fitInView(canvas_->scene()->itemsBoundingRect().adjusted(-30,-30,30,30),Qt::KeepAspectRatio);const QSignalBlocker b(zoom);zoom->setValue(int(canvas_->transform().m11()*100));});
    connect(zoom,&QSlider::valueChanged,this,[this](int v){QTransform t;t.scale(v/100.0,v/100.0);canvas_->setTransform(t);});
    connect(save,&QPushButton::clicked,this,[this]{saveDialog();});connect(saveAs,&QPushButton::clicked,this,[this]{const auto old=path_;path_.clear();if(!saveDialog())path_=old;});
    connect(open,&QPushButton::clicked,this,[this]{if(live_&&live_->running()){status_->setText(tr("Stop live playback before opening a different plan."));return;}if(!confirmClose())return;const auto path=QFileDialog::getOpenFileName(this,tr("Open set plan"),{},tr("Graph plans (*.setplan.json)"));if(path.isEmpty())return;QString e;if(!openPlan(path,&e))status_->setText(e);});
    connect(fresh,&QPushButton::clicked,this,[this]{if(live_&&live_->running()){status_->setText(tr("Stop live playback before replacing the plan."));return;}if(!confirmClose())return;plan_=SetPlan{};plan_.id=uid();path_.clear();dirty_=false;selection_.clear();rebuildGraph();});
    connect(import,&QPushButton::clicked,this,&SetPlannerWindow::importSet);
    connect(play_,&QPushButton::clicked,this,[this]{QString e;if(!startPlayback(&e))status_->setText(e);});
    connect(playSelected_,&QPushButton::clicked,this,[this]{QString e;if(!startFromNode(selection_,&e))status_->setText(e);});
    connect(fadeInSelected_,&QPushButton::clicked,this,[this]{QString e;if(!startFromNode(selection_,&e,fadeSeconds_->value()))status_->setText(e);});
    connect(silentSelected_,&QPushButton::clicked,this,[this]{QString e;if(!startFromNode(selection_,&e,0,true))status_->setText(e);});
    connect(fadeOut_,&QPushButton::clicked,this,[this]{if(attached()){live_->fadeOut(fadeSeconds_->value());refreshLive();}});
    connect(pause_,&QPushButton::clicked,this,[this]{if(attached())live_->pause(!live_->paused());});
    connect(stop_,&QPushButton::clicked,this,[this]{if(attached()&&QMessageBox::question(this,tr("Stop live music?"),tr("Stop this plan on MASTER? Preparation retains its selected output."))==QMessageBox::Yes)live_->stop();});
    connect(leave_,&QPushButton::clicked,this,[this]{if(!live_)return;if(QMessageBox::question(this,tr("Return to ordinary mixing?"),tr("Stop preparation decks and editor preview first. Preparation will affect MASTER again after leaving."))!=QMessageBox::Yes)return;QString e;if(!live_->leave(&e))status_->setText(e);});
    connect(prepView,&QPushButton::clicked,this,&SetPlannerWindow::preparationViewRequested);connect(liveView,&QPushButton::clicked,this,&SetPlannerWindow::liveViewRequested);
    connect(prepare,&QPushButton::clicked,this,[this]{SetRenderRequest request;QString e;if(!requestFor(plan_,request,&e)){status_->setText(e);return;}const auto result=planTransitionSet(request);int count=0;for(size_t i=0;i<result.tracks.size();++i)if(result.tracks[i]&&setSongNeedsStems(request,i)&&!stems_->hasCached(*result.tracks[i])){stems_->requestStemsForProfile(*result.tracks[i]);++count;}status_->setText(tr("Preparing stems for %1 song(s) on the default route. Playback is not restarted.").arg(count));});
    connect(toQueue_,&QPushButton::clicked,this,[this]{SetRenderRequest r;QString e;if(requestFor(plan_,r,&e))emit queueRequested(r);else status_->setText(e);});
    if(store_)connect(store_,&TransitionStore::changed,this,[this]{refreshAvailable();validationTimer_->start();status_->setText(tr("Transition library updated. New recipes are available to add; the playing route keeps its accepted snapshots."));});
    if(library_){
        context_.catalogPath=library_->songCatalog()->path();
        connect(library_,&QAbstractItemModel::dataChanged,this,[this]{validationTimer_->start();});
        connect(library_,&QAbstractItemModel::modelReset,this,[this]{validationTimer_->start();});
        connect(library_,&TrackLibrary::pathsRelocated,this,[this](const QMap<QString,QString>& paths){
            // Library moves are guarded while live/visible. A hidden plan still
            // follows local audio relocation, without rewriting the saved file.
            bool changed=false;
            for(auto& n:plan_.nodes)if(paths.contains(n.assetPath)){n.assetPath=paths[n.assetPath];changed=true;}
            for(auto& t:context_.assets)if(t&&paths.contains(t->filePath)){
                t=setAssetProfile(*t);t->filePath=paths[t->filePath];
            }
            if(changed){markDirty();rebuildGraph();}
        });
    }
    if(stems_)connect(stems_,&StemSeparator::stemsReady,this,[this]{validationTimer_->start();});
    // A presentation timer, not an audio scheduler. No disk/planning work here.
    auto* timer=new QTimer(this);timer->setInterval(200);connect(timer,&QTimer::timeout,this,&SetPlannerWindow::refreshLive);timer->start();
    if(live_)connect(live_,&LiveSetSession::routingChanged,this,[this]{refreshLive();});
    QString error;context_.assets=readSetCatalog(context_.catalogPath,&error);refreshAvailable();rebuildGraph();
}
void SetPlannerWindow::setSources(std::vector<GvtFile> files,const SetRenderRequest& context){files_=std::move(files);context_=context;refreshAvailable();rebuildGraph();}
SetRenderRequest SetPlannerWindow::context()const{
    auto r=context_;if(library_)for(int i=0;i<library_->trackCount();++i)if(auto t=library_->profileAt(i)){
        if(t->bpm<=0)continue;const auto it=std::find_if(r.assets.begin(),r.assets.end(),[&](const auto& a){return a&&a->filePath==t->filePath;});
        if(it==r.assets.end())r.assets.push_back(setAssetProfile(*t));else *it=setAssetProfile(*t);
    }return r;
}
bool SetPlannerWindow::requestFor(const SetPlan& plan,SetRenderRequest& out,QString* error)const{return setPlanRequest(plan,files_,context(),out,error,true);}
SetPlan SetPlannerWindow::playbackPlan(const SetPlan& p)const{auto result=p;if(attached()&&!playbackStart_.isEmpty())result.startNode=playbackStart_;return result;}
bool SetPlannerWindow::applyPlan(const SetPlan& p,QString* error){
    const auto errors=validateSetPlan(p);if(!errors.isEmpty()){if(error)*error=errors.join('\n');return false;}
    if(setPlanJson(p)==setPlanJson(plan_))return true;
    if(attached()){
        if(p.startNode!=plan_.startNode){if(error)*error=tr("The saved start song is locked while this route plays.");return false;}
        // Non-musical edits do not consult mutable recipe files or re-prime audio.
        const auto active=playbackPlan(p);const auto route=defaultSetPlanRoute(active),old=playback_.route();
        bool musical=route.edges!=old.edges||p.startNode!=plan_.startNode||p.keyLock!=plan_.keyLock;
        for(const auto& n:p.nodes){const auto it=std::find_if(plan_.nodes.begin(),plan_.nodes.end(),[&](const auto& v){return v.id==n.id;});if(it!=plan_.nodes.end()&&it->assetPath!=n.assetPath&&route.nodes.contains(n.id))musical=true;}
        if(musical){SetRenderRequest r;if(!requestFor(active,r,error)||!playback_.update(active,r,error))return false;}
    }
    plan_=p;markDirty();rebuildGraph();status_->setText(attached()?tr("Plan updated. The live route continues; playing/completed edges stay locked."):tr("Graph updated. Source transitions and song cues are unchanged."));return true;
}
bool SetPlannerWindow::addTransition(const GvtFile& f,QString* error){auto p=plan_;if(!addSetPlanTransition(p,f,error,store_?store_->endpointSongBinding(f,true):QString(),store_?store_->endpointSongBinding(f,false):QString()))return false;
    // Place newly introduced songs to the right of their outgoing song.
    for(auto& n:p.nodes)if(std::none_of(plan_.nodes.begin(),plan_.nodes.end(),[&](const auto& old){return old.id==n.id;})){
        for(const auto& e:p.edges)if(e.to==n.id)for(const auto& from:p.nodes)if(from.id==e.from)n.position=from.position+QPointF(280,120*int(std::count_if(plan_.edges.begin(),plan_.edges.end(),[&](const auto& prior){return prior.from==from.id;})));
    }
    return applyPlan(p,error);
}
bool SetPlannerWindow::startPlayback(QString* error){return startFromNode(plan_.startNode,error);}
bool SetPlannerWindow::startFromNode(const QString& id,QString* error,double fadeInSeconds,bool silent){
    if(std::none_of(plan_.nodes.begin(),plan_.nodes.end(),[&](const auto& n){return n.id==id;})){if(error)*error=tr("Select a song node first.");return false;}
    auto p=plan_;p.startNode=id;SetRenderRequest r;
    if(!requestFor(p,r,error)||!playback_.start(p,r,error,fadeInSeconds,silent))return false;
    playbackStart_=id;status_->setText(silent?tr("Playing silently in the live decks. Seek to the part you want, then raise its channel fader yourself."):tr("Playing from the selected song. Its default branches continue automatically; the saved start song is unchanged."));
    if(silent)emit liveViewRequested();else emit preparationViewRequested();refreshLive();return true;
}
void SetPlannerWindow::markDirty(){dirty_=true;setWindowTitle(plan_.title+tr(" * — Set Planner"));}
void SetPlannerWindow::rebuildGraph(){
    refreshing_=true;{const QSignalBlocker a(start_),b(keyLock_),c(title_);start_->clear();for(const auto& n:plan_.nodes)start_->addItem(n.title,n.id);start_->setCurrentIndex(start_->findData(plan_.startNode));keyLock_->setChecked(plan_.keyLock);title_->setText(plan_.title);}
    canvas_->rebuild(plan_,files_,selection_,selectedEdge_);refreshing_=false;selectItem(selection_,selectedEdge_);refreshValidation();refreshLive();
    setWindowTitle(plan_.title+(dirty_?" *":"")+tr(" — Set Planner"));
}
void SetPlannerWindow::refreshAvailable(){
    if(store_)files_=store_->all();const QString chosen=available_->currentItem()?available_->currentItem()->data(Qt::UserRole+1).toString():QString();available_->clear();
    for(size_t i=0;i<files_.size();++i){const auto& f=files_[i];if(!legacy_->isChecked()&&f.sourceFormat==TransitionSourceFormat::LegacyGvt)continue;
        const QString text=name(f),searchable=text+" "+f.from.title+" "+f.to.title;if(!searchable.contains(search_->text(),Qt::CaseInsensitive))continue;
        auto* item=new QListWidgetItem(text,available_);item->setData(Qt::UserRole,int(i));item->setData(Qt::UserRole+1,f.filePath);item->setToolTip(f.from.title+" → "+f.to.title+"\n"+f.filePath);if(chosen==f.filePath)available_->setCurrentItem(item);
    }
}
void SetPlannerWindow::selectItem(const QString& id,bool edge){
    if(refreshing_)return;selection_=id;selectedEdge_=edge;label_->setEnabled(edge&&!id.isEmpty());makeDefault_->setEnabled(edge&&!id.isEmpty());remove_->setEnabled(!id.isEmpty());asset_->setEnabled(!edge&&!id.isEmpty());
    const QSignalBlocker b(label_);label_->clear();inspector_->setText(tr("Select a song or transition edge."));
    for(const auto& e:plan_.edges)if(edge&&e.id==id){label_->setText(e.label);QString error;const auto* f=resolveSetPlanEdge(plan_,e,files_,&error);inspector_->setText(f?name(*f)+tr(" · entry beat %1 · %2 BPM").arg(f->anchorFromBeat,0,'f',2).arg(f->masterBpm,0,'f',2):error);}
    for(const auto& n:plan_.nodes)if(!edge&&n.id==id)inspector_->setText(n.title+"\n"+(n.assetPath.isEmpty()?tr("Audio: use confirmed transition defaults (or choose a compatible file).") : n.assetPath));
    refreshLive();
}
void SetPlannerWindow::refreshValidation(){
    SetRenderRequest r;QString e;const auto active=playbackPlan(plan_);const auto route=defaultSetPlanRoute(active);
    if(!requestFor(active,r,&e)){validation_->setText(e);validation_->setStyleSheet("color:#efb65c");return;}
    const auto p=planLiveSet(r);QStringList messages=p.errors;
    for(size_t i=0;i<p.restartBefore.size();++i)if(p.restartBefore[i])messages<<tr("Incompatible/passed entry: %1 — choose another default.").arg(r.transitions[i].name);
    const int unreachable=int(plan_.nodes.size())-route.nodes.size();
    validation_->setText(messages.isEmpty()?tr("Default path: %1 songs · about %2 min · %3 other branch song(s). Lime plays automatically; dashed edges are alternatives.").arg(route.nodes.size()).arg(p.estimatedSeconds/60,0,'f',1).arg(unreachable):messages.join('\n'));
    validation_->setStyleSheet(messages.isEmpty()?"color:#b8d978":"color:#efb65c");
}
void SetPlannerWindow::refreshLive(){
    const bool own=attached(),running=live_&&live_->running();play_->setEnabled(live_&&!running);pause_->setEnabled(own);stop_->setEnabled(own);leave_->setEnabled(live_&&live_->protectedRouting()&&!running);toQueue_->setEnabled(!running);start_->setEnabled(!own);keyLock_->setEnabled(!own);
    const bool songSelected=!selectedEdge_&&std::any_of(plan_.nodes.begin(),plan_.nodes.end(),[this](const auto& n){return n.id==selection_;});
    playSelected_->setEnabled(live_&&!running&&songSelected);fadeInSelected_->setEnabled(playSelected_->isEnabled());silentSelected_->setEnabled(playSelected_->isEnabled());fadeOut_->setEnabled(own&&live_->diagnosticState()["fade_out_frames"].toInteger()==0);
    toQueue_->setEnabled(!running&&!defaultSetPlanRoute(plan_).edges.isEmpty());
    pause_->setText(live_&&live_->paused()?tr("Resume live"):tr("Pause live"));
    QString text=own?live_->status()+"\n"+live_->transitionStatus():running?tr("Another queue or manual live-deck session is active. This graph is offline; editing it cannot replace that music."):tr("Graph is offline. Closing this window never stops live music.");
    if(live_){auto* output=live_->outputEngine();text+="\n"+(output->preparationSharesMaster()?tr("WARNING: preparation shares MASTER — your audition will be audible to the audience."):tr("Preparation → %1. Controller follows the selected workspace; use Preparation decks to keep MASTER protected.").arg(output->preparationOutputName().isEmpty()?tr("MUTED (choose headphones above)"):output->preparationOutputName()));}
    liveStatus_->setText(text);canvas_->highlights(own?playback_.route():defaultSetPlanRoute(plan_),own?live_->currentRow():-1,own?live_->lockedTransitions():0,own);
}
bool SetPlannerWindow::openPlan(const QString& path,QString* error){if(live_&&live_->running()){if(error)*error=tr("Stop live playback before opening a different plan.");return false;}SetPlan p;if(!loadSetPlan(path,p,error))return false;plan_=std::move(p);path_=path;dirty_=false;selection_.clear();rebuildGraph();return true;}
bool SetPlannerWindow::saveTo(const QString& path,QString* error){if(!saveSetPlan(path,plan_,error))return false;path_=path;dirty_=false;setWindowTitle(plan_.title+tr(" — Set Planner"));status_->setText(tr("Graph saved. No transition recipes were modified."));return true;}
bool SetPlannerWindow::saveDialog(){auto path=path_;if(path.isEmpty())path=QFileDialog::getSaveFileName(this,tr("Save branching set"),plan_.title+".setplan.json",tr("Graph plan (*.setplan.json)"));if(path.isEmpty())return false;if(!path.endsWith(".setplan.json",Qt::CaseInsensitive))path+=".setplan.json";QString e;if(saveTo(path,&e))return true;QMessageBox::warning(this,tr("Could not save plan"),e);return false;}
bool SetPlannerWindow::confirmClose(){if(!dirty_)return true;const auto answer=QMessageBox::question(this,tr("Save set plan?"),tr("Save your graph, labels and default choices? Live music is not stopped by closing this window."),QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel);if(answer==QMessageBox::Cancel)return false;if(answer==QMessageBox::Save)return saveDialog();return true;}
void SetPlannerWindow::closeEvent(QCloseEvent* e){if(!confirmClose()){e->ignore();return;}QMainWindow::closeEvent(e);}
void SetPlannerWindow::importSet(){if(live_&&live_->running()){status_->setText(tr("Stop live playback before importing a different plan."));return;}if(!confirmClose())return;const auto path=QFileDialog::getOpenFileName(this,tr("Import linear set as graph"),{},tr("Linear set (*.set.json)"));if(path.isEmpty())return;auto r=context();QString e;if(!readSetRequest(path,r,&e)){status_->setText(e);return;}SetPlan p;p.id=uid();p.title=r.title;p.keyLock=r.keyLock;for(const auto& f:r.transitions)if(!addSetPlanTransition(p,f,&e,store_?store_->endpointSongBinding(f,true):QString(),store_?store_->endpointSongBinding(f,false):QString())){status_->setText(tr("Cannot import a repeating/cyclic set as a DAG: ")+e);return;}
    const auto route=defaultSetPlanRoute(p);for(int i=0;i<route.nodes.size()&&i<r.assetPaths.size();++i)for(auto& n:p.nodes)if(n.id==route.nodes[i])n.assetPath=r.assetPaths[i];arrangeSetPlan(p);plan_=p;path_.clear();selection_.clear();markDirty();rebuildGraph();}
void SetPlannerWindow::chooseAsset(){
    const auto node=std::find_if(plan_.nodes.begin(),plan_.nodes.end(),[this](const auto& n){return n.id==selection_;});if(node==plan_.nodes.end())return;
    QStringList choices{tr("Use transition defaults")},paths{QString()};const auto ctx=context();
    for(const auto& track:ctx.assets){if(!track)continue;bool match=true,connected=false;for(const auto& e:plan_.edges)if(e.from==node->id||e.to==node->id){connected=true;QString why;const auto* f=resolveSetPlanEdge(plan_,e,files_,&why);if(!f){match=false;break;}
        if(store_){if(!store_->matchesEndpoint(*f,e.from==node->id,*track)){match=false;break;}}
        else {SetRenderRequest probe=ctx;probe.transitions={*f};const auto candidates=setAssetCandidates(probe,e.from==node->id?0:1);if(std::none_of(candidates.begin(),candidates.end(),[&](const auto& a){return a->filePath==track->filePath;})){match=false;break;}}
    }if(match&&(connected||setPlanNodeMatchesAsset(*node,*track))){choices<<track->filePath;paths<<track->filePath;}}
    bool ok=false;const auto choice=QInputDialog::getItem(this,tr("Audio for %1").arg(node->title),tr("Compatible with every connected edge; paths stay local to this plan."),choices,std::max(0,int(paths.indexOf(node->assetPath))),false,&ok);if(!ok)return;
    auto p=plan_;for(auto& n:p.nodes)if(n.id==selection_)n.assetPath=paths.value(choices.indexOf(choice));QString e;if(!applyPlan(p,&e))status_->setText(e);
}
}
