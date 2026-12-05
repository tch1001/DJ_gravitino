// Non-destructive graph authoring and live branch selection over LiveSetSession.
#pragma once
#include "../transitions/SetPlanLive.h"
#include <QMainWindow>
class QCheckBox; class QComboBox; class QLabel; class QLineEdit;
class QListWidget; class QPushButton; class QTimer; class QDoubleSpinBox;
namespace gvt {
class TrackLibrary; class TransitionStore; class StemSeparator; class SetPlanCanvas;
class SetPlannerWindow final:public QMainWindow {
    Q_OBJECT
public:
    SetPlannerWindow(TrackLibrary*,TransitionStore*,LiveSetSession*,StemSeparator* =nullptr,QWidget* parent=nullptr);
    const SetPlan& plan()const{return plan_;}
    bool applyPlan(const SetPlan&,QString* error);
    bool addTransition(const GvtFile&,QString* error);
    bool startPlayback(QString* error);
    bool startFromNode(const QString& nodeId,QString* error,double fadeInSeconds=0,bool silent=false);
    bool openPlan(const QString&,QString* error);
    bool saveTo(const QString&,QString* error);
    bool confirmClose();
    bool isDirty()const{return dirty_;}
    bool attached()const{return playback_.attached();}
    const SetRenderRequest& liveRequest()const{return playback_.request();}
    // The same snapshot entry point also supports isolated UI fixtures.
    void setSources(std::vector<GvtFile>,const SetRenderRequest&);
signals:
    void preparationViewRequested();
    void liveViewRequested();
    void queueRequested(const gvt::SetRenderRequest&);
protected:
    void closeEvent(QCloseEvent*)override;
private:
    SetRenderRequest context()const;
    bool requestFor(const SetPlan&,SetRenderRequest&,QString*)const;
    SetPlan playbackPlan(const SetPlan&)const;
    void rebuildGraph();
    void refreshAvailable();
    void refreshValidation();
    void refreshLive();
    void selectItem(const QString&,bool edge);
    void markDirty();
    bool saveDialog();
    void importSet();
    void chooseAsset();
    TrackLibrary* library_;TransitionStore* store_;LiveSetSession* live_;StemSeparator* stems_;
    SetPlanLive playback_;SetPlan plan_;SetRenderRequest context_;
    std::vector<GvtFile> files_;
    QString path_,selection_;bool selectedEdge_=false,dirty_=false,refreshing_=false;
    QString playbackStart_;
    SetPlanCanvas* canvas_;QListWidget* available_;QLineEdit *search_,*title_,*label_;
    QComboBox *start_,*preparation_;QCheckBox *keyLock_,*legacy_;
    QLabel *inspector_,*validation_,*status_,*liveStatus_;
    QPushButton *makeDefault_,*remove_,*asset_,*play_,*pause_,*stop_,*leave_,*toQueue_;
    QPushButton *playSelected_,*fadeInSelected_,*silentSelected_,*fadeOut_;
    QDoubleSpinBox* fadeSeconds_;
    QTimer* validationTimer_;
};
}
