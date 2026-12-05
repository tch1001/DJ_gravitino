// A saved branching set is a local arrangement of recipe references, never a
// rewrite of those recipes. Stable IDs keep layout and live choices independent.
#pragma once
#include "SetRenderer.h"
#include <QPointF>

namespace gvt {
struct SetPlanNode {
    QString id, title;
    QStringList identities;
    QPointF position;
    QString defaultEdge, assetPath;
};
struct SetPlanEdge {
    QString id, from, to, transitionId, filePath, label;
};
struct SetPlan {
    QString id, title=QStringLiteral("My set plan"), startNode;
    bool keyLock=true;
    std::vector<SetPlanNode> nodes;
    std::vector<SetPlanEdge> edges;
};
struct SetPlanRoute { QStringList nodes, edges; };
QStringList setPlanIdentity(const GvtTrackRef&, const QString& binding={});
bool setPlanNodeMatchesAsset(const SetPlanNode&,const TrackData&);
QStringList validateSetPlan(const SetPlan&);
bool addSetPlanTransition(SetPlan&, const GvtFile&, QString* error,
                          const QString& fromBinding={}, const QString& toBinding={});
void removeSetPlanEdge(SetPlan&, const QString& edgeId);
SetPlanRoute defaultSetPlanRoute(const SetPlan&);
void arrangeSetPlan(SetPlan&);
const GvtFile* resolveSetPlanEdge(const SetPlan&, const SetPlanEdge&,
                                const std::vector<GvtFile>&, QString* error);
bool setPlanRequest(const SetPlan&, const std::vector<GvtFile>&,
                    const SetRenderRequest& context, SetRenderRequest&, QString* error,
                    bool allowSingleSong=false);
QJsonObject setPlanJson(const SetPlan&);
bool parseSetPlan(const QByteArray&, SetPlan&, QString* error);
bool loadSetPlan(const QString&, SetPlan&, QString* error);
bool saveSetPlan(const QString&, const SetPlan&, QString* error);
}
