#pragma once
#include <QLocalServer>
#include <QJsonObject>
#include <functional>

namespace gvt {
// GUI-thread JSON-RPC 2.0 over a private, same-user Unix socket. No audio work.
class LocalServer final : public QObject {
public:
    using Handler=std::function<QJsonValue(const QString&,const QJsonObject&)>;
    struct Error { int code; QString message; };
    explicit LocalServer(Handler handler,QObject* parent=nullptr);
    bool listen(const QString& path,QString* error);
    static QString defaultPath();
    QString path() const { return server_.fullServerName(); }
private:
    QLocalServer server_;
    Handler handler_;
    int activeClients_=0;
};
}
