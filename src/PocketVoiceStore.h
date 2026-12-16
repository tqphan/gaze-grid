#pragma once
#include <QString>
#include <QVariantList>

// Voice IDs are UUIDs. Source filenames never become paths in the managed store.
class PocketVoiceStore {
public:
 explicit PocketVoiceStore(QString directory):directory(std::move(directory)){}
 QVariantList voices() const;
 QString path(const QString &id) const;
 QString importVoice(const QString &source, QString &error);
 bool rename(const QString &id, const QString &name, QString &error);
 bool remove(const QString &id, QString &error);
 static bool validate(const QString &source, QString &error);
private:
 QString directory;
};
