// Headless, read-only companion to the desktop QR action. Reuses confirmed
// catalog matching and refuses a catalog/cache grid disagreement, never fixes it.
#include "mobile/MobilePackage.h"
#include "transitions/SetRenderer.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <cstdio>

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if(argc!=3 && argc!=5) {
        std::fprintf(stderr,"Usage: gravitino-mobile-export RECIPE NEW_DIRECTORY [OUTGOING_AUDIO INCOMING_AUDIO]\n");return 1;
    }
    using namespace gvt;
    QString error;GvtFile file;
    if(!loadTransitionFile(QString::fromUtf8(argv[1]),file,&error)){std::fprintf(stderr,"%s\n",qPrintable(error));return 1;}
    SetRenderRequest request;request.transitions={file};request.assets=readSetCatalog({},&error);
    if(argc==5) request.assetPaths={QString::fromUtf8(argv[3]),QString::fromUtf8(argv[4])};
    const auto plan=planTransitionSet(request);
    if(!plan.valid()){std::fprintf(stderr,"%s\n",qPrintable(plan.errors.join('\n')));return 1;}
    for(const auto& t:plan.tracks) {
        const auto key=QCryptographicHash::hash(t->filePath.toUtf8(),QCryptographicHash::Sha1).toHex();
        QFile cached(QDir::homePath()+"/.gravitino/cache/"+key+".json");
        if(!cached.open(QIODevice::ReadOnly)){std::fprintf(stderr,"Missing saved grid for %s\n",qPrintable(t->title));return 1;}
        const auto o=QJsonDocument::fromJson(cached.readAll()).object();
        if(o["path"].toString()!=t->filePath || o["assetSha256"].toString()!=t->assetSha256 ||
           std::abs(o["bpm"].toDouble()-t->bpm)>1e-9 || std::abs(o["firstBeatSec"].toDouble()-t->firstBeatSec)>1e-9) {
            std::fprintf(stderr,"Saved cache/catalog disagreement for %s. Nothing was changed.\n",qPrintable(t->title));return 1;
        }
        t->camelotKey=o["camelotKey"].toString();
    }
    if(!exportMobilePackage(file,{plan.tracks[0],plan.tracks[1]},QString::fromUtf8(argv[2]),
        QDir::homePath()+"/.gravitino/stems",{true,true},{.5,.5},&error)) {
        std::fprintf(stderr,"%s\n",qPrintable(error));return 1;
    }
    std::printf("Exported copies only: %s → %s\n",qPrintable(plan.tracks[0]->title),qPrintable(plan.tracks[1]->title));
}
