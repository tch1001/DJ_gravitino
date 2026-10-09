#pragma once
#include "../ipc/LocalServer.h"
#include <QJsonArray>
#include <deque>
namespace gvt {
class MainWindow;
class AppControl final : public QObject {
public:
    explicit AppControl(MainWindow* window);
    bool listen(const QString& path,QString* error) { return server_.listen(path,error); }
private:
    QJsonValue call(const QString& method,const QJsonObject& params);
    QJsonObject state() const;
    QJsonObject queue() const;
    QJsonObject events(const QJsonObject& params) const;
    void record(const QString& event,QJsonObject data={});
    MainWindow* window_;
    LocalServer server_;
    std::deque<QJsonObject> events_;
    qint64 sequence_=0;
};
}
