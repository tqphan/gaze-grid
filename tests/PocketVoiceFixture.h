#pragma once
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
inline bool writePocketVoiceFixture(const QString &path){
 const QJsonObject cache{{"dtype","F32"},{"shape",QJsonArray{2,1,1,1,1}},{"data_offsets",QJsonArray{0,8}}};
 const QJsonObject offset{{"dtype","I64"},{"shape",QJsonArray{1}},{"data_offsets",QJsonArray{8,16}}};
 const auto header=QJsonDocument(QJsonObject{{"transformer.layers.0.self_attn/cache",cache},{"transformer.layers.0.self_attn/offset",offset}}).toJson(QJsonDocument::Compact);
 const auto size=qToLittleEndian<quint64>(header.size());QFile file(path);
 return file.open(QIODevice::WriteOnly)&&file.write(reinterpret_cast<const char *>(&size),8)==8&&file.write(header)==header.size()&&file.write(QByteArray(16,'\0'))==16;
}
