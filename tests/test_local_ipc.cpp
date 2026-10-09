#include "ipc/LocalServer.h"
#include "IpcTestClient.h"
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QProcess>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv); int failures=0, calls=0;
#define CHECK(x) do { if(!(x)) { std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); ++failures; } } while(0)
    QTemporaryDir dir("/tmp/gvt-ipc-XXXXXX"); const auto path=dir.filePath("control.sock"); QString error;
    gvt::LocalServer server([&](const QString& method,const QJsonObject& params)->QJsonValue {
        ++calls; if(method!="echo") throw gvt::LocalServer::Error{-32601,"unknown"}; return params;
    });
    CHECK(server.listen(path,&error));
    CHECK((QFileInfo(path).permissions() & (QFile::ReadGroup|QFile::WriteGroup|QFile::ReadOther|QFile::WriteOther))==0);
    auto response=ipcCall(path,"echo",{{"message","hello"}});
    CHECK(response["id"]==42); CHECK(response["result"].toObject()["message"]=="hello");
    CHECK(ipcCall(path,"missing")["error"].toObject()["code"]==-32601);
    CHECK(QJsonDocument::fromJson(ipcExchange(path,"{bad}\n")).object()["error"].toObject()["code"]==-32700);
    CHECK(QJsonDocument::fromJson(ipcExchange(path,"[]\n")).object()["error"].toObject()["code"]==-32600);
    CHECK(QJsonDocument::fromJson(ipcExchange(path,"{\"jsonrpc\":\"2.0\",\"method\":\"echo\"}\n")).object()["error"].toObject()["code"]==-32600);
    CHECK(QJsonDocument::fromJson(ipcExchange(path,"{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"echo\",\"params\":[]}\n")).object()["error"].toObject()["code"]==-32600);
    QLocalSocket fragmented; fragmented.connectToServer(path); CHECK(fragmented.waitForConnected(1000));
    fragmented.write("{\"jsonrpc\":\"2.0\",\"id\":7,"); fragmented.flush();
    app.processEvents(); CHECK(fragmented.bytesAvailable()==0);
    fragmented.write("\"method\":\"echo\",\"params\":{}}\n"); fragmented.flush();
    QElapsedTimer limit; limit.start(); while(fragmented.bytesAvailable()==0 && limit.elapsed()<2000) {app.processEvents(); QThread::msleep(1);}
    CHECK(QJsonDocument::fromJson(fragmented.readAll()).object()["id"]==7);
    const auto request=QJsonDocument(QJsonObject{{"jsonrpc","2.0"},{"id",1},{"method","echo"}}).toJson(QJsonDocument::Compact)+'\n';
    const int before=calls; CHECK(!ipcExchange(path,request+request).isEmpty()); CHECK(calls==before+1);
    CHECK(QJsonDocument::fromJson(ipcExchange(path,QByteArray(1024*1024+1,'x'))).object()["error"].toObject()["code"]==-32600);
    gvt::LocalServer second([](const QString&,const QJsonObject&)->QJsonValue {return {};});
    CHECK(!second.listen(path,&error)); CHECK(error.contains("already listening"));
    CHECK(ipcCall(path,"echo").contains("result"));
    const auto occupied=dir.filePath("keep.txt"); QFile file(occupied); CHECK(file.open(QIODevice::WriteOnly)); file.write("keep"); file.close();
    CHECK(!second.listen(occupied,&error)); CHECK(QFileInfo(occupied).size()==4);
    const auto stale=dir.filePath("stale.sock"); int fd=::socket(AF_UNIX,SOCK_STREAM,0); sockaddr_un address{}; address.sun_family=AF_UNIX;
    const auto encoded=QFile::encodeName(stale); std::memcpy(address.sun_path,encoded.constData(),size_t(encoded.size()+1));
    CHECK(::bind(fd,reinterpret_cast<sockaddr*>(&address),sizeof(address))==0); ::close(fd);
    CHECK(second.listen(stale,&error));
    const auto insecure=dir.filePath("public"); QDir().mkdir(insecure); QFile::setPermissions(insecure,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner|QFile::ReadOther);
    gvt::LocalServer third([](const QString&,const QJsonObject&)->QJsonValue {return {};});
    CHECK(!third.listen(insecure+"/socket",&error)); CHECK(error.contains("0700"));
    QProcess cli; cli.start("python3",{QFileInfo(QString::fromUtf8(__FILE__)).absoluteDir().filePath("../tools/gravitinoctl.py"),"echo","{\"cli\":true}","--socket",path});
    limit.restart(); while(cli.state()!=QProcess::NotRunning && limit.elapsed()<5000) { app.processEvents(); QThread::msleep(1); }
    CHECK(cli.exitCode()==0); CHECK(QJsonDocument::fromJson(cli.readAllStandardOutput()).object()["cli"]==true);
    std::printf("Local IPC: %d failures\n",failures); return failures ? 1 : 0;
}
