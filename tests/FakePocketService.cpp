// A deterministic local service for lifecycle tests; no model or audio device.
#include <QCoreApplication>
#include <QFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QDebug>
#include <memory>
#include <cstdio>
int main(int argc,char **argv){
 QCoreApplication app(argc,argv);const auto args=app.arguments();
 auto value=[&](const QString &flag){const int i=args.indexOf(flag);return i>=0&&i+1<args.size()?args[i+1]:QString();};
 const auto config=value("--config");QFile modeFile(config);if(!modeFile.open(QIODevice::ReadOnly))return 2;const auto mode=modeFile.readAll();
 if(mode=="crash")return 3;
 QTcpServer server;if(!server.listen(QHostAddress::LocalHost,value("--port").toUShort()))return 4;
 std::fprintf(stdout,"Server running on local test listener\n");std::fflush(stdout);
 QObject::connect(&server,&QTcpServer::newConnection,&app,[&]{
  while(auto socket=server.nextPendingConnection()){
   auto bytes=std::make_shared<QByteArray>();
   QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
   QObject::connect(socket,&QTcpSocket::readyRead,socket,[socket,bytes,config,mode]{
    bytes->append(socket->readAll());const auto split=bytes->indexOf("\r\n\r\n");if(split<0)return;
    const auto headers=bytes->first(split);qint64 size=0;
    for(const auto &line:headers.split('\n'))if(line.toLower().startsWith("content-length:"))size=line.mid(15).trimmed().toLongLong();
    if(bytes->size()<split+4+size)return;
    if(bytes->startsWith("GET /health ")){
     socket->write("HTTP/1.1 200 OK\r\nContent-Length: 20\r\nConnection: close\r\n\r\n{\"status\":\"healthy\"}");socket->disconnectFromHost();
    }else{
     QFile record(config+".request");if(!record.open(QIODevice::WriteOnly)){QCoreApplication::exit(5);return;}record.write(bytes->mid(split+4));record.close();
     if(mode=="silence"){
      auto audio=QByteArray::fromHex("5249464624a8b27557415645666d74201000000001000100c05d000080bb0000020010006461746100a8b275");audio.append(QByteArray(4800,'\0'));
      socket->write("HTTP/1.1 200 OK\r\nContent-Length: "+QByteArray::number(audio.size())+"\r\nConnection: close\r\n\r\n");socket->write(audio);socket->disconnectFromHost();
     }else if(mode=="malformed"){
      socket->write("HTTP/1.1 200 OK\r\nContent-Length: 44\r\nConnection: close\r\n\r\n");socket->write(QByteArray(44,'x'));socket->disconnectFromHost();
     }else if(mode=="http-error"){
      socket->write("HTTP/1.1 500 Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");socket->disconnectFromHost();
     }
    }
   });
  }
 });
 return app.exec();
}
