// A scoped share session. Closing this dialog terminates its network helper
// and removes only its own temporary copies; originals are never modified.
#pragma once
#include "../mobile/MobilePackage.h"
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

namespace gvt {
inline void showMobileShare(const GvtFile& file, std::array<TrackDataPtr,2> tracks,
                            AudioEngine* engine, QWidget* parent) {
    auto* dialog=new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QObject::tr("Send transition to phone"));
    dialog->resize(460,590);
    auto* layout=new QVBoxLayout(dialog);
    auto* title=new QLabel(file.name,dialog);title->setWordWrap(true);
    title->setStyleSheet("font-size:20px;font-weight:600");layout->addWidget(title);
    auto* explanation=new QLabel(QObject::tr("Open Gravitino Pocket on your phone and tap Scan.\n"
        "Keep this window and the phone app open until import finishes. The QR expires after 20 minutes; "
        "closing this window revokes it. Anyone with the QR can download this transition and its audio while it is open."),dialog);
    explanation->setWordWrap(true);layout->addWidget(explanation);
    auto* qr=new QLabel(dialog);qr->setAlignment(Qt::AlignCenter);qr->setMinimumSize(360,360);layout->addWidget(qr,1);
    auto* status=new QLabel(QObject::tr("Preparing copies with exact grids and required stems…"),dialog);
    status->setWordWrap(true);layout->addWidget(status);
    auto* copy=new QPushButton(QObject::tr("Copy private invite"),dialog);copy->setEnabled(false);layout->addWidget(copy);
    auto* close=new QPushButton(QObject::tr("Close and stop sharing"),dialog);layout->addWidget(close);
    QObject::connect(close,&QPushButton::clicked,dialog,&QDialog::close);
    auto temporary=std::make_shared<QTemporaryDir>(QDir::tempPath()+"/gravitino-phone-XXXXXX");
    auto* process=new QProcess(dialog);
    QObject::connect(dialog,&QDialog::finished,dialog,[process,temporary] {
        if(process->state()!=QProcess::NotRunning){process->terminate();if(!process->waitForFinished(1000)){process->kill();process->waitForFinished(1000);}}
    });
    const QString helper=QCoreApplication::applicationDirPath()+"/gravitino-share";
    std::array<bool,2> keyLock{};std::array<double,2> trim{.5,.5};
    // Snapshot metadata on the GUI thread, not hundreds of MB of immutable PCM.
    for(int i=0;i<2;++i) {
        for(int d=0;d<2;++d) if(engine->deck(d).track()==tracks[i]) {
            keyLock[i]=engine->deck(d).preservePitch.load();trim[i]=engine->deck(d).trim.load();
        }
        auto profile=std::make_shared<TrackData>();QString error;
        mobileReadProfile(mobileTrackProfile(*tracks[i]),*profile,&error);
        profile->filePath=tracks[i]->filePath;profile->assetSha256=tracks[i]->assetSha256;
        tracks[i]=std::move(profile);
    }
    auto* watcher=new QFutureWatcher<QString>(dialog);
    QObject::connect(watcher,&QFutureWatcher<QString>::finished,dialog,[=] {
        const auto error=watcher->result();
        if(!error.isEmpty()){status->setText(error);return;}
        status->setText(QObject::tr("Connecting private transfer…"));
        process->start(helper,{temporary->path()+"/package"});
    });
    auto pending=std::make_shared<QByteArray>();
    QObject::connect(process,&QProcess::readyReadStandardOutput,dialog,[=] {
        pending->append(process->readAllStandardOutput());
        while(pending->contains('\n')) {
            const auto end=pending->indexOf('\n');
            const auto o=QJsonDocument::fromJson(pending->left(end)).object();pending->remove(0,end+1);
            if(o.contains("invite")) {
                const QString invite=o["invite"].toString();
                qr->setStyleSheet("background:white;padding:18px");
                qr->setPixmap(QPixmap(o["qr"].toString()).scaled(340,340,Qt::KeepAspectRatio,Qt::FastTransformation));
                copy->setEnabled(true);
                QObject::connect(copy,&QPushButton::clicked,dialog,[invite]{QApplication::clipboard()->setText(invite);});
                status->setText(QObject::tr("Scan to import · internet or local network · available offline afterward"));
            } else if(o.contains("status")) status->setText(o["status"].toString());
        }
    });
    QObject::connect(process,&QProcess::errorOccurred,dialog,[=]{status->setText(process->errorString());});
    QObject::connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),dialog,[=](int code,QProcess::ExitStatus){
        copy->setEnabled(false);qr->clear();
        status->setText(code==0?QObject::tr("Sharing ended. Close this window and share again for a new QR."):
            QObject::tr("Sharing stopped: %1").arg(QString::fromUtf8(process->readAllStandardError()).left(2000)));
    });
    dialog->show();
    if(!QFileInfo::exists(helper)){status->setText(QObject::tr("The phone-transfer helper is not built. Run mobile/build.sh first."));return;}
    watcher->setFuture(QtConcurrent::run([file,tracks,keyLock,trim,temporary] {
        QString error;
        if(!temporary->isValid()) return QString("Cannot create a temporary export folder.");
        exportMobilePackage(file,tracks,temporary->path()+"/package",QDir::homePath()+"/.gravitino/stems",keyLock,trim,&error);
        return error;
    }));
}
} // namespace gvt
