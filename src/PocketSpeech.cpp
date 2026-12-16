#include "PocketSpeech.h"
#include <QAudioDevice>
#include <QAudioSink>
#include <QFileInfo>
#include <QMediaDevices>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QUrlQuery>
#include <QtEndian>
#include <algorithm>

bool PocketWavHeader::append(QByteArray &bytes,QString &error){
 if(ready())return true;
 const auto count=std::min<qsizetype>(44-header.size(),bytes.size());header.append(bytes.first(count));bytes.remove(0,count);
 if(!ready())return true;
 auto u16=[&](int offset){return qFromLittleEndian<quint16>(header.constData()+offset);};
 auto u32=[&](int offset){return qFromLittleEndian<quint32>(header.constData()+offset);};
 if(header.first(4)!="RIFF"||header.mid(8,8)!="WAVEfmt "||u32(16)!=16||u16(20)!=1||u16(22)!=1||u16(32)!=2||u16(34)!=16||header.mid(36,4)!="data"||u32(24)<8000||u32(24)>96000||u32(28)!=u32(24)*2){
  error="Unsupported Pocket audio format";return false;
 }
 rate=int(u32(24));return true;
}
PocketSpeech::PocketSpeech(QObject *parent):QObject(parent){
 network.setProxy(QNetworkProxy::NoProxy);
 timer.setInterval(10);connect(&timer,&QTimer::timeout,this,[this]{
  if(!pending.isEmpty()&&!ready){
   if(startup.elapsed()>120000){fail("Pocket TTS startup timed out");return;}
   if(!health&&process.state()==QProcess::Running)probe();
  }
  pump();
 });
 process.setProcessChannelMode(QProcess::MergedChannels);
 connect(&process,&QProcess::readyReadStandardOutput,this,[this]{diagnostic.append(process.readAllStandardOutput());diagnostic=diagnostic.right(8192);});
 connect(&process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
  if(!stopping&&error==QProcess::FailedToStart)fail("Could not start Pocket TTS; check Runtime");
 });
 connect(&process,&QProcess::finished,this,[this](int,QProcess::ExitStatus){
  const bool expected=stopping;stopping=false;ready=false;
  if(expected){if(!pending.isEmpty())launch();}
  else fail("Pocket TTS exited; check Model and Voice");
 });
}
PocketSpeech::~PocketSpeech(){
 pending.clear();stopping=true;timer.stop();disconnect(&process,nullptr,this,nullptr);
 clearPlayback();if(health){health->abort();health->deleteLater();health=nullptr;}
 process.kill();process.waitForFinished(2000);
}
void PocketSpeech::configure(QString program,QString config,QString selectedVoice){
 if(!program.isEmpty())program=QFileInfo(program).absoluteFilePath();
 if(!config.isEmpty())config=QFileInfo(config).absoluteFilePath();
 if(!selectedVoice.isEmpty())selectedVoice=QFileInfo(selectedVoice).absoluteFilePath();
 if(program==executable&&config==model&&selectedVoice==voice)return;
 stop();executable=std::move(program);model=std::move(config);voice=std::move(selectedVoice);
 if(process.state()!=QProcess::NotRunning){stopping=true;ready=false;process.kill();}
}
void PocketSpeech::speak(const QString &text){
 stop();pending=text;
 if(!QFileInfo(executable).isFile()||!QFileInfo(model).isFile()||!QFileInfo(voice).isFile()){
  fail("Choose Pocket Runtime, Model, and Voice");return;
 }
 if(stopping)return;
 if(ready){submit();return;}
 launch();
}
void PocketSpeech::clearPlayback(){
 ++generation;
 if(reply){auto old=reply;reply=nullptr;old->abort();old->deleteLater();}
 if(sink){sink->reset();sink->deleteLater();sink=nullptr;}output=nullptr;pcm.clear();wav={};received=false;
}
void PocketSpeech::stop(){
 const bool active=reply||!pending.isEmpty();pending.clear();clearPlayback();
 if(active&&process.state()!=QProcess::NotRunning){stopping=true;ready=false;process.kill();}
 if(health){auto old=health;health=nullptr;old->abort();old->deleteLater();}
 timer.stop();
}
void PocketSpeech::fail(const QString &message){
 stop();ready=false;
 if(process.state()!=QProcess::NotRunning){stopping=true;process.kill();}
 emit status(message);
}
void PocketSpeech::launch(){
 if(pending.isEmpty())return;
 QTcpServer reservation;if(!reservation.listen(QHostAddress::LocalHost,0)){fail("Could not reserve Pocket TTS port");return;}
 port=reservation.serverPort();reservation.close();
 diagnostic.clear();startup.start();ready=false;timer.start();
 process.setProgram(executable);
 process.setArguments({"serve","--host","127.0.0.1","--port",QString::number(port),"--config",model,"--default-voice",voice});
 process.setWorkingDirectory(QFileInfo(model).absolutePath());
 auto environment=QProcessEnvironment::systemEnvironment();environment.insert("HF_HUB_OFFLINE","1");process.setProcessEnvironment(environment);
 process.start();emit status("Loading Pocket TTS");
}
void PocketSpeech::probe(){
 // Wait for our own process to announce its listener before using the port.
 if(!diagnostic.contains("Server running on"))return;
 QNetworkRequest request(QUrl(QString("http://127.0.0.1:%1/health").arg(port)));request.setTransferTimeout(2000);
 request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
 auto probeReply=network.get(request);health=probeReply;const auto epoch=generation;
 connect(probeReply,&QNetworkReply::finished,this,[this,probeReply,epoch]{
  if(health==probeReply)health=nullptr;
  const bool ok=probeReply->error()==QNetworkReply::NoError&&probeReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()==200;
  probeReply->deleteLater();if(epoch!=generation||pending.isEmpty()||stopping)return;
  if(ok){ready=true;submit();}
 });
}
void PocketSpeech::submit(){
 if(pending.isEmpty())return;
 QNetworkRequest request(QUrl(QString("http://127.0.0.1:%1/tts").arg(port)));
 request.setHeader(QNetworkRequest::ContentTypeHeader,"application/x-www-form-urlencoded");
 request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);request.setTransferTimeout(60000);
 QUrlQuery form;form.addQueryItem("text",pending);pending.clear();
 // QUrlQuery leaves '+' literal; form decoding treats it as a space.
 const auto body=form.query(QUrl::FullyEncoded).replace("+","%2B").toUtf8();
 reply=network.post(request,body);reply->setReadBufferSize(256*1024);timer.start();
 const auto epoch=generation;
 connect(reply,&QNetworkReply::readyRead,this,[this,epoch]{if(epoch==generation)pump();});
 connect(reply,&QNetworkReply::finished,this,[this,epoch]{if(epoch==generation)pump();});
 emit status("Speech queued");
}
void PocketSpeech::pump(){
 if(!reply)return;
 if(reply->isFinished()&&reply->error()!=QNetworkReply::NoError){fail("Pocket speech failed; check Model and Voice");return;}
 if(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()&&reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()!=200){fail("Pocket speech request failed");return;}
 if(pcm.size()<256*1024){
  auto bytes=reply->read(256*1024-pcm.size());QString error;
  if(!wav.append(bytes,error)){fail(error);return;}pcm.append(bytes);
 }
 if(wav.ready()&&!sink&&!pcm.isEmpty()){
  QAudioFormat format;format.setSampleRate(wav.sampleRate());format.setChannelCount(1);format.setSampleFormat(QAudioFormat::Int16);
  const auto device=QMediaDevices::defaultAudioOutput();
  if(device.isNull()||!device.isFormatSupported(format)){fail("Audio output is unavailable for Pocket TTS");return;}
  sink=new QAudioSink(device,format,this);output=sink->start();
  if(!output){fail("Could not start audio output");return;}
  emit status("Speaking");
 }
 if(sink){
  if(sink->error()!=QtAudio::NoError){fail("Pocket audio output failed");return;}
  const auto available=std::min<qsizetype>(pcm.size(),sink->bytesFree())&~qsizetype(1);
  if(available>0){const auto count=output->write(pcm.constData(),available);if(count<0){fail("Pocket audio output failed");return;}pcm.remove(0,count);received=received||count>0;}
 }
 if(reply->isFinished()&&reply->bytesAvailable()==0){
  if(!wav.ready()||(!sink&&pcm.isEmpty())||(pcm.size()==1)){fail("Incomplete Pocket audio");return;}
  if(pcm.isEmpty()&&received&&sink&&sink->state()==QtAudio::IdleState){clearPlayback();timer.stop();emit status("Speech finished");emit completed();}
 }
}
