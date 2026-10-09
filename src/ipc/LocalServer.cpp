#include "LocalServer.h"
#include <QLocalSocket>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTimer>
#include <sys/stat.h>
#include <unistd.h>
#include <memory>

namespace gvt {
namespace {
constexpr qint64 maxRequest=1024*1024, maxResponse=8*1024*1024;
QByteArray reply(const QJsonValue& id,const QJsonValue& result,int code=0,const QString& message={}) {
    QJsonObject object{{"jsonrpc","2.0"},{"id",id.isUndefined() ? QJsonValue() : id}};
    if(code) object["error"]=QJsonObject{{"code",code},{"message",message}};
    else object["result"]=result;
    return QJsonDocument(object).toJson(QJsonDocument::Compact)+'\n';
}
}
QString LocalServer::defaultPath() {
    return qEnvironmentVariable("GRAVITINO_IPC_SOCKET",QDir::homePath()+"/.gravitino/ipc/control.sock");
}
LocalServer::LocalServer(Handler handler,QObject* parent):QObject(parent),handler_(std::move(handler)) {
    server_.setMaxPendingConnections(8);
    server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&server_,&QLocalServer::newConnection,this,[this] {
        while(auto* socket=server_.nextPendingConnection()) {
            if(activeClients_>=8) { socket->abort(); socket->deleteLater(); continue; }
            ++activeClients_;
            socket->setParent(this); socket->setReadBufferSize(maxRequest+1);
            auto* timeout=new QTimer(socket); timeout->setSingleShot(true); timeout->start(10000);
            connect(timeout,&QTimer::timeout,socket,&QLocalSocket::abort);
            connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
            connect(socket,&QLocalSocket::disconnected,this,[this] { --activeClients_; });
            auto buffer=std::make_shared<QByteArray>();
            auto handled=std::make_shared<bool>(false);
            connect(socket,&QLocalSocket::readyRead,this,[this,socket,buffer,handled] {
                if(*handled) return;
                buffer->append(socket->readAll());
                if(buffer->size()>maxRequest) { *handled=true; socket->write(reply({}, {},-32600,"Request exceeds 1 MiB")); socket->disconnectFromServer(); return; }
                const auto newline=buffer->indexOf('\n'); if(newline<0) return;
                *handled=true;
                // One request per connection; avoids unbounded pipelined work.
                const auto bytes=buffer->left(newline); buffer->clear();
                QJsonParseError parse; const auto doc=QJsonDocument::fromJson(bytes,&parse);
                const auto request=doc.object(); auto id=request.value("id");
                QByteArray response;
                try {
                    if(parse.error!=QJsonParseError::NoError) throw Error{-32700,"Invalid JSON"};
                    if(!doc.isObject() || request["jsonrpc"]!="2.0" || !request["method"].isString() ||
                       !request.contains("id") || !(id.isString() || id.isDouble() || id.isNull()) ||
                       (request.contains("params") && !request["params"].isObject()))
                        throw Error{-32600,"Expected JSON-RPC 2.0 request with id, method and object params"};
                    response=reply(id,handler_(request["method"].toString(),request["params"].toObject()));
                    if(response.size()>maxResponse) response=reply(id,{},-32000,"Response too large; use pagination");
                } catch(const Error& e) { response=reply(id,{},e.code,e.message); }
                catch(...) { response=reply(id,{},-32603,"Internal command error"); }
                socket->write(response); socket->disconnectFromServer();
            });
        }
    });
}
bool LocalServer::listen(const QString& path,QString* error) {
    const auto fail=[&](const QString& why) { if(error) *error=why; return false; };
    if(server_.isListening()) return fail("IPC server is already listening");
    if(!QFileInfo(path).isAbsolute()) return fail("IPC socket path must be absolute");
    if(path.toUtf8().size()>100) return fail("IPC socket path must be at most 100 bytes");
    const QString dir=QFileInfo(path).absolutePath();
    if(!QFileInfo::exists(dir)) {
        if(!QDir().mkpath(dir) || !QFile::setPermissions(dir,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner))
            return fail("Cannot create private IPC directory");
    }
    struct stat info{};
    if(::lstat(QFile::encodeName(dir).constData(),&info)!=0 || !S_ISDIR(info.st_mode) ||
       info.st_uid!=::geteuid() || (info.st_mode & 0077))
        return fail("IPC directory must belong to this user and have mode 0700");
    if(::lstat(QFile::encodeName(path).constData(),&info)==0) {
        if(!S_ISSOCK(info.st_mode) || info.st_uid!=::geteuid()) return fail("Refusing to replace a non-owned or non-socket IPC path");
        QLocalSocket probe; probe.connectToServer(path);
        if(probe.waitForConnected(100)) return fail("Another IPC server is already listening");
        if(!QLocalServer::removeServer(path)) return fail("Cannot remove stale IPC socket");
    }
    if(!server_.listen(path)) return fail(server_.errorString());
    return true;
}
}
