#include "SpeechOutput.h"
#include "PocketSpeech.h"
SpeechOutput::SpeechOutput(QObject *parent):SpeechOutput(nativeBackend(),parent){}
SpeechOutput::SpeechOutput(Backend backend,QObject *parent):QObject(parent),backend(std::move(backend)),worker(new QObject){
 worker->moveToThread(&thread);connect(&thread,&QThread::finished,worker,&QObject::deleteLater);thread.start();
}
SpeechOutput::~SpeechOutput(){
 if(pocket)pocket->stop();
 ++generation;
 QMetaObject::invokeMethod(worker,[this]{if(connected){backend.cancel();backend.close();connected=false;}},Qt::BlockingQueuedConnection);
 thread.quit();thread.wait();
}
void SpeechOutput::speak(QString text){
 if(text.isEmpty()){emit status("Scratchpad is empty");return;}
 if(usePocket){pocket->speak(text);return;}
 const auto epoch=++generation;
 QMetaObject::invokeMethod(worker,[this,epoch,text=std::move(text)]{
  if(epoch!=generation)return;
  if(!connected)connected=backend.open();
  if(epoch!=generation)return;
  if(!connected){emit status("Speech service is unavailable; typing remains available");return;}
  if(!backend.say(text)){backend.close();connected=false;emit status("Speech request failed; retry after checking Speech service");return;}
  emit status("Speech queued");
 },Qt::QueuedConnection);
}
void SpeechOutput::stop(){
 if(pocket)pocket->stop();
 const auto epoch=++generation;
 const bool reportNative=!usePocket;
 if(usePocket)emit status("Speech stopped");
 QMetaObject::invokeMethod(worker,[this,epoch,reportNative]{
  const bool ok=!connected||backend.cancel();
  if(!ok){backend.close();connected=false;}
  if(epoch==generation&&reportNative)emit status(ok?"Speech stopped":"Could not cancel speech; connection closed");
 },Qt::QueuedConnection);
}
void SpeechOutput::configure(QString engine,QString runtime,QString model,QString voice){
 stop();
 ++generation;
 usePocket=engine=="pocket";
 if(!pocket&&!usePocket)return;
 if(!pocket){pocket=new PocketSpeech(this);connect(pocket,&PocketSpeech::status,this,&SpeechOutput::status);connect(pocket,&PocketSpeech::completed,this,&SpeechOutput::completed);}
 pocket->configure(usePocket?std::move(runtime):QString(),usePocket?std::move(model):QString(),usePocket?std::move(voice):QString());
}
