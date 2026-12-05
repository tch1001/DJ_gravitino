// Connect a DAG route to the existing live decks, with exclusive plan ownership
// and transactional suffix edits. This class never renders or dispatches audio.
#pragma once
#include "SetPlan.h"
#include "LiveSetSession.h"
namespace gvt {
class SetPlanLive {
public:
    explicit SetPlanLive(LiveSetSession* live):live_(live){}
    bool attached() const;
    bool start(const SetPlan&,const SetRenderRequest&,QString* error,double fadeInSeconds=0,bool silent=false);
    bool update(const SetPlan&,const SetRenderRequest&,QString* error);
    const SetPlanRoute& route() const {return route_;}
    const SetRenderRequest& request() const {return request_;}
private:
    LiveSetSession* live_;
    quint64 revision_=0;
    bool started_=false;
    SetPlanRoute route_;
    SetRenderRequest request_;
    SetRenderPlan resolved_;
};
}
