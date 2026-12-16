#include "PocketVoiceStore.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUuid>
#include <QtEndian>
#include <algorithm>

namespace {
bool validId(const QString &id){return QUuid(id).toString(QUuid::WithoutBraces)==id;}
bool saveName(const QString &path,const QString &name){
 if(QFileInfo(path).isSymLink())return false;
 QSaveFile file(path);const auto bytes=QJsonDocument(QJsonObject{{"name",name}}).toJson();
 return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
}
}
bool PocketVoiceStore::validate(const QString &source,QString &error){
 error.clear();QFile file(source);
 auto invalid=[&]{error="Invalid Pocket voice file";return false;};
 if(QFileInfo(source).suffix().toLower()!="safetensors"||!file.open(QIODevice::ReadOnly)||file.size()<10||file.size()>128*1024*1024)return invalid();
 const auto prefix=file.read(8);if(prefix.size()!=8)return invalid();
 const auto length=qFromLittleEndian<quint64>(prefix.constData());
 if(length<2||length>1024*1024||length>quint64(file.size()-8))return invalid();
 QJsonParseError parse;const auto doc=QJsonDocument::fromJson(file.read(length),&parse);
 if(parse.error!=QJsonParseError::NoError||!doc.isObject())return invalid();
 const auto header=doc.object();QList<QPair<qint64,qint64>> spans;
 const qint64 available=file.size()-8-qint64(length);
 for(auto it=header.begin();it!=header.end();++it){
  if(it.key()=="__metadata__"){if(!it.value().isObject())return invalid();continue;}
  if(!it.value().isObject())return invalid();const auto tensor=it.value().toObject();
  const auto dtype=tensor["dtype"].toString();int width=dtype=="I64"?8:dtype=="F32"?4:dtype=="F16"||dtype=="BF16"?2:0;
  if(!width||!tensor["shape"].isArray()||!tensor["data_offsets"].isArray())return invalid();
  qint64 bytes=width;for(const auto &dimension:tensor["shape"].toArray()){
   const auto n=dimension.toDouble(-1);if(n<1||n>available||n!=qint64(n)||bytes>available/qint64(n))return invalid();bytes*=qint64(n);
  }
  const auto offsets=tensor["data_offsets"].toArray();if(offsets.size()!=2)return invalid();
  const auto start=offsets[0].toDouble(-1),end=offsets[1].toDouble(-1);
  if(start<0||end<start||end>available||start!=qint64(start)||end!=qint64(end)||end-start!=bytes)return invalid();
  spans.append({qint64(start),qint64(end)});
 }
 if(spans.isEmpty()||!header.contains("transformer.layers.0.self_attn/cache")||!header.contains("transformer.layers.0.self_attn/offset"))return invalid();
 std::sort(spans.begin(),spans.end());qint64 end=0;
 for(const auto &span:spans){if(span.first!=end)return invalid();end=span.second;}
 return end==available?true:invalid();
}
QVariantList PocketVoiceStore::voices()const{
 QVariantList result;const QDir root(directory);
 for(const auto &id:root.entryList(QDir::Dirs|QDir::NoDotAndDotDot,QDir::Name)){
  if(!validId(id)||QFileInfo(root.filePath(id)).isSymLink())continue;
  QFile file(root.filePath(id+"/name.json"));if(!file.open(QIODevice::ReadOnly))continue;
  const auto name=QJsonDocument::fromJson(file.read(4096)).object()["name"].toString();
  if(!name.isEmpty()&&!path(id).isEmpty())result.append(QVariantMap{{"id",id},{"name",name}});
 }
 return result;
}
QString PocketVoiceStore::path(const QString &id)const{
 if(!validId(id))return {};const auto parent=QDir(directory).filePath(id);const auto file=parent+"/voice.safetensors";
 if(QFileInfo(parent).isSymLink()||QFileInfo(file).isSymLink()||!QFileInfo(file).isFile())return {};
 return QFileInfo(file).absoluteFilePath();
}
QString PocketVoiceStore::importVoice(const QString &source,QString &error){
 if(!validate(source,error))return {};
 const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces),dest=QDir(directory).filePath(id);
 const auto name=QFileInfo(source).completeBaseName().trimmed().left(100);
 if(!QDir().mkpath(dest)){error="Could not create voice folder";return {};}
 if(!QFile::copy(source,dest+"/voice.safetensors")||!validate(dest+"/voice.safetensors",error)||!saveName(dest+"/name.json",name.isEmpty()?QString("Voice"):name)){
  QFile::remove(dest+"/voice.safetensors");QFile::remove(dest+"/name.json");QDir().rmdir(dest);error="Could not import voice";return {};
 }
 return id;
}
bool PocketVoiceStore::rename(const QString &id,const QString &name,QString &error){
 error.clear();if(path(id).isEmpty()||name.trimmed().isEmpty()||name.trimmed().size()>100||!saveName(QDir(directory).filePath(id+"/name.json"),name.trimmed())){error="Could not rename voice";return false;}return true;
}
bool PocketVoiceStore::remove(const QString &id,QString &error){
 error.clear();const auto file=path(id);if(file.isEmpty()||!QFile::remove(file)){error="Could not remove voice";return false;}
 QFile::remove(QDir(directory).filePath(id+"/name.json"));QDir(directory).rmdir(id);return true;
}
