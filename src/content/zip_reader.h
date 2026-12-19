#pragma once
#include <QByteArray>
#include <QHash>
#include <QStringList>

namespace a2 {

// Minimal reader for ZIP containers held in memory (Office documents). Every offset is checked, and the total unpacked
// size is limited, so a hostile archive can neither read out of bounds nor expand without bound.
class ZipReader {
public:
    ZipReader(const QByteArray& data, qint64 maxUnpacked);
    bool valid() const { return valid_; }
    bool encrypted() const { return encrypted_; }
    QStringList names() const { return entries_.keys(); }
    bool contains(const QString& name) const { return entries_.contains(name); }
    QByteArray read(const QString& name);  // empty on any error
    bool limitHit() const { return limitHit_; }

private:
    struct Entry { quint32 offset, packed, unpacked; quint16 method; };
    const QByteArray& d_;
    QHash<QString, Entry> entries_;
    qint64 budget_;
    bool valid_ = false, encrypted_ = false, limitHit_ = false;
};

}  // namespace a2
