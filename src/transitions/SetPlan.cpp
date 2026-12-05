// Validate DAGs before editing or playback; persistence is bounded and atomic.
#include "SetPlan.h"
#include "TransitionGraph.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <functional>

namespace gvt {
namespace {
QString uuid(){return QUuid::createUuid().toString(QUuid::WithoutBraces);}
bool fail(QString* error,const QString& text){if(error)*error=text;return false;}
bool overlaps(const QStringList& a,const QStringList& b){for(const auto& s:a)if(b.contains(s))return true;return false;}
const SetPlanNode* node(const SetPlan& p,const QString& id){for(const auto& n:p.nodes)if(n.id==id)return &n;return nullptr;}
}
QStringList setPlanIdentity(const GvtTrackRef& ref,const QString& binding){
    QStringList keys;
    if(!binding.isEmpty()) keys << "song:"+binding;
    if(!ref.fingerprint.isEmpty()) keys << "fingerprint:"+ref.fingerprint.toCaseFolded();
    for(const auto& f:ref.fingerprints) if(!f.value.isEmpty()) keys << f.algorithm.toCaseFolded()+":"+f.value.toCaseFolded();
    if(!ref.isrc.isEmpty()) keys << "isrc:"+ref.isrc.toCaseFolded();
    if(!ref.musicBrainzRecording.isEmpty()) keys << "musicbrainz:"+ref.musicBrainzRecording.toCaseFolded();
    if(keys.isEmpty()) keys << transitionGraphEndpointKey(ref);
    keys.removeDuplicates();return keys;
}
bool setPlanNodeMatchesAsset(const SetPlanNode& song,const TrackData& t){
    GvtTrackRef ref;ref.title=t.title;ref.fingerprint=t.fingerprint;ref.isrc=t.isrc;ref.musicBrainzRecording=t.musicBrainzRecording;
    if(!t.structureFingerprint.isEmpty())ref.fingerprints.push_back({"gravitino-structure-2",t.structureFingerprint,{}});
    return overlaps(song.identities,setPlanIdentity(ref,t.songId));
}
QStringList validateSetPlan(const SetPlan& p){
    QStringList errors; QSet<QString> ids,edgeIds; QHash<QString,QStringList> children;
    if(p.id.isEmpty() || p.id.size()>256 || p.title.size()>1000)errors << "Invalid plan ID or title.";
    if(p.nodes.size()>256 || p.edges.size()>1024)return {"A plan supports at most 256 songs and 1024 edges."};
    for(const auto& n:p.nodes){
        if(n.id.isEmpty() || ids.contains(n.id) || n.id.size()>256)errors << "Song IDs must be unique and nonempty.";
        ids.insert(n.id);
        if(n.title.size()>1000 || n.identities.isEmpty() || n.identities.size()>64 || n.assetPath.size()>8192 ||
            !std::isfinite(n.position.x()) || !std::isfinite(n.position.y()) ||
            std::abs(n.position.x())>1e6 || std::abs(n.position.y())>1e6)errors << "Invalid song metadata or position.";
        for(const auto& key:n.identities)if(key.isEmpty() || key.size()>4096)errors << "Invalid song identity.";
    }
    if((!p.nodes.empty() && !ids.contains(p.startNode)) || (p.nodes.empty() && !p.startNode.isEmpty()))errors << "Choose a start song in this graph.";
    for(const auto& e:p.edges){
        if(e.id.isEmpty() || edgeIds.contains(e.id) || e.id.size()>256)errors << "Edge IDs must be unique and nonempty.";
        edgeIds.insert(e.id);
        if(!ids.contains(e.from) || !ids.contains(e.to))errors << "An edge refers to a missing song.";
        if(e.transitionId.isEmpty() || e.filePath.isEmpty() || e.transitionId.size()>256 || e.filePath.size()>8192 || e.label.size()>1000)
            errors << "Invalid transition reference or edge label.";
        children[e.from].append(e.to);
    }
    for(const auto& n:p.nodes){
        const auto found=std::find_if(p.edges.begin(),p.edges.end(),[&](const auto& e){return e.id==n.defaultEdge && e.from==n.id;});
        if((children.contains(n.id) && found==p.edges.end()) || (!children.contains(n.id) && !n.defaultEdge.isEmpty()))
            errors << "Every branching song needs one default outgoing edge.";
    }
    if(!errors.isEmpty())return errors;
    QHash<QString,int> color;
    std::function<bool(const QString&)> visit=[&](const QString& id){
        if(color.value(id)==1)return false;if(color.value(id)==2)return true;
        color[id]=1;for(const auto& next:children.value(id))if(!visit(next))return false;color[id]=2;return true;
    };
    for(const auto& n:p.nodes)if(!visit(n.id)){errors << "Cycle detected: this connection would return to an earlier song. The graph was not changed.";break;}
    return errors;
}
bool addSetPlanTransition(SetPlan& p,const GvtFile& f,QString* error,const QString& fromBinding,const QString& toBinding){
    if(f.id.isEmpty() || f.filePath.isEmpty())return fail(error,"Save the transition before adding it to a plan.");
    auto candidate=p;if(candidate.id.isEmpty())candidate.id=uuid();
    for(const auto& e:candidate.edges)if(e.transitionId==f.id && e.filePath==f.filePath)return fail(error,"This transition is already in the graph.");
    const auto song=[&](const GvtTrackRef& ref,const QString& binding)->QString{
        const auto keys=setPlanIdentity(ref,binding);SetPlanNode* match=nullptr;
        for(auto& n:candidate.nodes)if(overlaps(n.identities,keys)){
            if(match){fail(error,"Ambiguous song identity: two existing nodes match. Remove the duplicate node's edges first.");return {};}
            match=&n;
        }
        if(match){match->identities.append(keys);match->identities.removeDuplicates();return match->id;}
        SetPlanNode n;n.id=uuid();n.title=ref.title;n.identities=keys;
        n.position={double(candidate.nodes.size()%5)*260,double(candidate.nodes.size()/5)*140};
        candidate.nodes.push_back(n);return n.id;
    };
    const QString from=song(f.from,fromBinding);if(from.isEmpty())return false;
    const QString to=song(f.to,toBinding);if(to.isEmpty())return false;
    SetPlanEdge e{uuid(),from,to,f.id,f.filePath,{}};candidate.edges.push_back(e);
    for(auto& n:candidate.nodes)if(n.id==from && n.defaultEdge.isEmpty())n.defaultEdge=e.id;
    if(candidate.startNode.isEmpty())candidate.startNode=from;
    const auto errors=validateSetPlan(candidate);if(!errors.isEmpty())return fail(error,errors.join('\n'));
    p=std::move(candidate);return true;
}
void removeSetPlanEdge(SetPlan& p,const QString& id){
    std::erase_if(p.edges,[&](const auto& e){return e.id==id;});
    for(auto& n:p.nodes)if(n.defaultEdge==id){
        n.defaultEdge.clear();for(const auto& e:p.edges)if(e.from==n.id){n.defaultEdge=e.id;break;}
    }
    // Keep isolated songs: their positions/start choice are still user data.
}
SetPlanRoute defaultSetPlanRoute(const SetPlan& p){
    SetPlanRoute route;if(!validateSetPlan(p).isEmpty())return route;
    const auto* n=node(p,p.startNode);
    while(n){route.nodes << n->id;if(n->defaultEdge.isEmpty())break;
        const auto e=std::find_if(p.edges.begin(),p.edges.end(),[&](const auto& e){return e.id==n->defaultEdge;});
        if(e==p.edges.end())break;route.edges << e->id;n=node(p,e->to);
    }return route;
}
void arrangeSetPlan(SetPlan& p){
    QHash<QString,int> indegree,depth,row;
    for(const auto& n:p.nodes)indegree[n.id]=0;
    for(const auto& e:p.edges)++indegree[e.to];
    QStringList ready;for(const auto& n:p.nodes)if(indegree[n.id]==0)ready<<n.id;
    for(int i=0;i<ready.size();++i)for(const auto& e:p.edges)if(e.from==ready[i]){
        depth[e.to]=std::max(depth.value(e.to),depth.value(e.from)+1);if(--indegree[e.to]==0)ready<<e.to;
    }
    for(auto& n:p.nodes){const int d=depth.value(n.id);n.position={double(d)*280,double(row[QString::number(d)]++)*150};}
}
const GvtFile* resolveSetPlanEdge(const SetPlan& p,const SetPlanEdge& e,const std::vector<GvtFile>& files,QString* error){
    const GvtFile* result=nullptr;
    for(const auto& f:files)if(f.id==e.transitionId && QFileInfo(f.filePath).absoluteFilePath()==QFileInfo(e.filePath).absoluteFilePath()){result=&f;break;}
    if(!result)for(const auto& f:files)if(f.id==e.transitionId){
        if(result){fail(error,"Multiple recipes share this ID; re-add the intended transition.");return nullptr;}result=&f;
    }
    if(!result){fail(error,"Missing transition: "+QFileInfo(e.filePath).fileName());return nullptr;}
    const auto* from=node(p,e.from);const auto* to=node(p,e.to);
    // Bindings can add identity aliases; ordinary fingerprints remain available
    // so a renamed recipe can still be checked without trusting just its title.
    if(!from || !to || !overlaps(from->identities,setPlanIdentity(result->from)) || !overlaps(to->identities,setPlanIdentity(result->to))){
        fail(error,"Transition endpoints changed; remove and re-add: "+result->name);return nullptr;
    }return result;
}
bool setPlanRequest(const SetPlan& p,const std::vector<GvtFile>& files,const SetRenderRequest& context,SetRenderRequest& out,QString* error,bool allowSingleSong){
    const auto errors=validateSetPlan(p);if(!errors.isEmpty())return fail(error,errors.join('\n'));
    const auto route=defaultSetPlanRoute(p);
    if(route.edges.isEmpty() && allowSingleSong && route.nodes.size()==1){
        const auto* song=node(p,route.nodes.front());std::vector<TrackDataPtr> candidates;
        for(const auto& t:context.assets){
            if(!t || !QFileInfo::exists(t->filePath) || (!song->assetPath.isEmpty() && t->filePath!=song->assetPath))continue;
            if(setPlanNodeMatchesAsset(*song,*t))candidates.push_back(t);
        }
        if(candidates.size()!=1)return fail(error,candidates.empty()?"No compatible local audio for the selected song.":"Choose audio for the selected song: multiple compatible files exist.");
        auto r=context;r.title=p.title;r.keyLock=p.keyLock;r.transitions.clear();r.assetPaths={candidates.front()->filePath};out=std::move(r);return true;
    }
    if(route.edges.isEmpty() || route.edges.size()>200)return fail(error,"The default route must contain 1–200 transitions. Choose its start song and outgoing defaults.");
    auto r=context;r.title=p.title;r.keyLock=p.keyLock;r.transitions.clear();r.assetPaths.clear();
    for(const auto& id:route.edges){const auto e=std::find_if(p.edges.begin(),p.edges.end(),[&](const auto& e){return e.id==id;});
        const auto* f=resolveSetPlanEdge(p,*e,files,error);if(!f)return false;r.transitions.push_back(*f);}
    for(const auto& id:route.nodes)r.assetPaths << node(p,id)->assetPath;
    out=std::move(r);return true;
}
QJsonObject setPlanJson(const SetPlan& p){
    QJsonArray nodes,edges;
    for(const auto& n:p.nodes)nodes.append(QJsonObject{{"id",n.id},{"title",n.title},{"identities",QJsonArray::fromStringList(n.identities)},
        {"x",n.position.x()},{"y",n.position.y()},{"default_edge",n.defaultEdge},{"asset_path",n.assetPath}});
    for(const auto& e:p.edges)edges.append(QJsonObject{{"id",e.id},{"from",e.from},{"to",e.to},{"transition_id",e.transitionId},{"transition_path",e.filePath},{"label",e.label}});
    return {{"format","gravitino.set-plan"},{"version",1},{"id",p.id},{"title",p.title},{"start_node",p.startNode},{"key_lock",p.keyLock},{"nodes",nodes},{"edges",edges}};
}
bool parseSetPlan(const QByteArray& bytes,SetPlan& out,QString* error){
    if(bytes.size()>2*1024*1024)return fail(error,"Plan exceeds 2 MiB.");
    QJsonParseError why;const auto doc=QJsonDocument::fromJson(bytes,&why);const auto o=doc.object();
    if(why.error!=QJsonParseError::NoError || !doc.isObject())return fail(error,"Invalid plan JSON: "+why.errorString());
    if(o["format"]!="gravitino.set-plan" || o["version"]!=1)return fail(error,"Unsupported set-plan format or version.");
    if(!o["nodes"].isArray() || !o["edges"].isArray() || !o["key_lock"].isBool())return fail(error,"Invalid graph fields.");
    if(o["nodes"].toArray().size()>256 || o["edges"].toArray().size()>1024)return fail(error,"A plan supports at most 256 songs and 1024 edges.");
    SetPlan p;p.id=o["id"].toString();p.title=o["title"].toString();p.startNode=o["start_node"].toString();p.keyLock=o["key_lock"].toBool();
    for(const auto& v:o["nodes"].toArray()){
        const auto n=v.toObject();if(!v.isObject() || !n["identities"].isArray() || !n["x"].isDouble() || !n["y"].isDouble())return fail(error,"Invalid song node.");
        SetPlanNode item;item.id=n["id"].toString();item.title=n["title"].toString();
        for(const auto& k:n["identities"].toArray()){if(!k.isString())return fail(error,"Invalid song identity.");item.identities<<k.toString();}
        item.position={n["x"].toDouble(),n["y"].toDouble()};item.defaultEdge=n["default_edge"].toString();item.assetPath=n["asset_path"].toString();p.nodes.push_back(item);
    }
    for(const auto& v:o["edges"].toArray()){if(!v.isObject())return fail(error,"Invalid edge.");const auto e=v.toObject();
        p.edges.push_back({e["id"].toString(),e["from"].toString(),e["to"].toString(),e["transition_id"].toString(),e["transition_path"].toString(),e["label"].toString()});}
    const auto errors=validateSetPlan(p);if(!errors.isEmpty())return fail(error,errors.join('\n'));out=std::move(p);return true;
}
bool loadSetPlan(const QString& path,SetPlan& out,QString* error){
    QFile file(path);if(!file.open(QIODevice::ReadOnly))return fail(error,file.errorString());
    if(file.size()>2*1024*1024)return fail(error,"Plan exceeds 2 MiB.");SetPlan p;
    if(!parseSetPlan(file.readAll(),p,error))return false;
    const QDir base=QFileInfo(path).absoluteDir();
    for(auto& e:p.edges)e.filePath=base.absoluteFilePath(e.filePath);
    for(auto& n:p.nodes)if(!n.assetPath.isEmpty())n.assetPath=base.absoluteFilePath(n.assetPath);
    out=std::move(p);return true;
}
bool saveSetPlan(const QString& path,const SetPlan& p,QString* error){
    if(!path.endsWith(".setplan.json",Qt::CaseInsensitive))return fail(error,"Save graph plans as .setplan.json, never over a transition or audio file.");
    const auto errors=validateSetPlan(p);if(!errors.isEmpty())return fail(error,errors.join('\n'));
    const auto bytes=QJsonDocument(setPlanJson(p)).toJson();if(bytes.size()>2*1024*1024)return fail(error,"Plan exceeds 2 MiB.");
    QSaveFile file(path);if(!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit())return fail(error,file.errorString());return true;
}
}
