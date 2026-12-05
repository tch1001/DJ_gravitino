// Prove graph edits are atomic, acyclic and independent of source recipes.
#include "transitions/SetPlan.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QFile>
#include <cstdio>
#include <limits>
using namespace gvt;
namespace {
int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);++failures;}}while(0)
GvtFile edge(QString a,QString b){GvtFile f;f.id=a+"-"+b;f.filePath="/fixtures/"+f.id+".transition";f.name=f.id;f.from.title=a;f.from.fingerprint="fp:"+a;f.to.title=b;f.to.fingerprint="fp:"+b;return f;}
void edits_reject_cycles_without_changing_defaults_or_layout(){
    SetPlan p;QString e;CHECK(addSetPlanTransition(p,edge("A","B"),&e));CHECK(addSetPlanTransition(p,edge("B","C"),&e));CHECK(addSetPlanTransition(p,edge("B","D"),&e));
    CHECK(p.nodes.size()==4);CHECK(p.edges.size()==3);CHECK(defaultSetPlanRoute(p).edges.size()==2);
    const auto before=setPlanJson(p);CHECK(!addSetPlanTransition(p,edge("C","A"),&e));CHECK(e.contains("Cycle"));CHECK(setPlanJson(p)==before);
    CHECK(!addSetPlanTransition(p,edge("D","D"),&e));CHECK(setPlanJson(p)==before);
    CHECK(!addSetPlanTransition(p,edge("A","B"),&e));CHECK(setPlanJson(p)==before);
    auto alternate=p;for(auto& n:alternate.nodes)if(n.title=="B")n.defaultEdge=alternate.edges[2].id;
    CHECK(defaultSetPlanRoute(alternate).edges.back()==alternate.edges[2].id);
    removeSetPlanEdge(alternate,alternate.edges[2].id);CHECK(validateSetPlan(alternate).isEmpty());CHECK(defaultSetPlanRoute(alternate).edges.back()==p.edges[1].id);
    arrangeSetPlan(p);CHECK(p.nodes[1].position.x()>p.nodes[0].position.x());
}
void identity_aliases_merge_but_conflicting_recordings_do_not(){
    SetPlan p;QString e;auto ab=edge("A","B"),bc=edge("B","C");bc.from.fingerprints.push_back({"gravitino-structure-2","new-B",{}});
    CHECK(addSetPlanTransition(p,ab,&e));CHECK(addSetPlanTransition(p,bc,&e));CHECK(p.nodes.size()==3);
    auto other=edge("B","D");other.from.fingerprint="different recording";
    CHECK(addSetPlanTransition(p,other,&e));CHECK(p.nodes.size()==5);
}
void bounded_roundtrips_preserve_labels_defaults_and_fractional_positions(const QString& root){
    SetPlan p;QString e;CHECK(addSetPlanTransition(p,edge("A","B"),&e));p.edges[0].label="Crowd request ✨";p.nodes[0].position={-10.123456789,20.987654321};p.nodes[1].assetPath="/music/B.flac";
    const auto bytes=QJsonDocument(setPlanJson(p)).toJson();SetPlan loaded;CHECK(parseSetPlan(bytes,loaded,&e));CHECK(setPlanJson(loaded)==setPlanJson(p));
    const auto path=root+"/show.setplan.json";CHECK(saveSetPlan(path,p,&e));CHECK(loadSetPlan(path,loaded,&e));CHECK(setPlanJson(loaded)==setPlanJson(p));
    CHECK(!saveSetPlan(root+"/source.transition",p,&e));CHECK(!QFile::exists(root+"/source.transition"));
    const auto previous=setPlanJson(loaded);CHECK(!parseSetPlan("{}",loaded,&e));CHECK(setPlanJson(loaded)==previous);
    auto bad=setPlanJson(p);bad["version"]=2;CHECK(!parseSetPlan(QJsonDocument(bad).toJson(),loaded,&e));
    auto nodes=bad["nodes"].toArray();nodes.append(nodes[0]);bad=setPlanJson(p);bad["nodes"]=nodes;CHECK(!parseSetPlan(QJsonDocument(bad).toJson(),loaded,&e));
    bad=setPlanJson(p);auto edges=bad["edges"].toArray();auto self=edges[0].toObject();self["to"]=self["from"];edges[0]=self;bad["edges"]=edges;CHECK(!parseSetPlan(QJsonDocument(bad).toJson(),loaded,&e));
    CHECK(!parseSetPlan(QByteArray(2*1024*1024+1,' '),loaded,&e));CHECK(setPlanJson(loaded)==previous);
    auto missing=p;missing.nodes[0].defaultEdge="missing";CHECK(!validateSetPlan(missing).isEmpty());
    auto nan=p;nan.nodes[0].position.setX(std::numeric_limits<double>::quiet_NaN());CHECK(!validateSetPlan(nan).isEmpty());
}
void references_handle_renames_missing_files_and_conflicting_identifiers(){
    auto f=edge("A","B");SetPlan p;QString e;CHECK(addSetPlanTransition(p,f,&e));
    auto renamed=f;renamed.filePath="/renamed.transition";
    std::vector<GvtFile> files{renamed};CHECK(resolveSetPlanEdge(p,p.edges[0],files,&e));
    auto clone=renamed;clone.filePath="/duplicate.transition";files.push_back(clone);CHECK(!resolveSetPlanEdge(p,p.edges[0],files,&e));
    files.push_back(f);CHECK(resolveSetPlanEdge(p,p.edges[0],files,&e)==&files.back());
    files={renamed};files[0].from.fingerprint="wrong";CHECK(!resolveSetPlanEdge(p,p.edges[0],files,&e));
    SetRenderRequest out,context;out.title="keep";CHECK(!setPlanRequest(p,{},context,out,&e));CHECK(out.title=="keep");
    CHECK(setPlanRequest(p,{f},context,out,&e));CHECK(out.transitions.size()==1);CHECK(out.assetPaths.size()==2);
}
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);QTemporaryDir dir;edits_reject_cycles_without_changing_defaults_or_layout();identity_aliases_merge_but_conflicting_recordings_do_not();bounded_roundtrips_preserve_labels_defaults_and_fractional_positions(dir.path());references_handle_renames_missing_files_and_conflicting_identifiers();return failures?1:0;}
