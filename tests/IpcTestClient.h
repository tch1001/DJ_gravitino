#pragma once
#include <QLocalSocket>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QThread>
inline QByteArray ipcExchange(const QString& path,const QByteArray& bytes) {
    QLocalSocket socket; socket.connectToServer(path);
    if(!socket.waitForConnected(1000)) return {};
    socket.write(bytes); socket.flush(); QByteArray result;
    QElapsedTimer limit; limit.start();
    while(!result.contains('\n') && limit.elapsed()<5000) {
        QCoreApplication::processEvents(); result+=socket.readAll(); QThread::msleep(1);
        if(socket.state()==QLocalSocket::UnconnectedState) break;
    }
    result+=socket.readAll(); return result;
}
inline QJsonObject ipcCall(const QString& path,const QString& method,const QJsonObject& params={}) {
    return QJsonDocument::fromJson(ipcExchange(path,QJsonDocument(QJsonObject{
        {"jsonrpc","2.0"},{"id",42},{"method",method},{"params",params}}).toJson(QJsonDocument::Compact)+'\n')).object();
}
