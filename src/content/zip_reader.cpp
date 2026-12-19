#include "content/zip_reader.h"

#ifdef _WIN32
#include <QtZlib/zlib.h>
#else
#include <zlib.h>
#endif

#include <cstring>

namespace a2 {
namespace {
template <class T> bool get(const QByteArray& d, qint64 at, T& v) {
    if (at < 0 || at > d.size() - static_cast<qint64>(sizeof(T))) return false;
    std::memcpy(&v, d.constData() + at, sizeof(T));
    return true;
}
}  // namespace

ZipReader::ZipReader(const QByteArray& d, qint64 maxUnpacked) : d_(d), budget_(maxUnpacked) {
    // End-of-central-directory record: last 22 bytes plus at most a 64 KB comment.
    qint64 end = -1;
    for (qint64 i = d.size() - 22; i >= 0 && i >= d.size() - 22 - 65535; --i)
        if (std::memcmp(d.constData() + i, "PK\5\6", 4) == 0) { end = i; break; }
    quint16 count = 0;
    quint32 at = 0;
    if (end < 0 || !get(d, end + 10, count) || !get(d, end + 16, at) || count == 0xFFFF) return;
    qint64 p = at;
    for (int i = 0; i < count; ++i) {
        quint16 flags = 0, method = 0, nameLen = 0, extraLen = 0, commentLen = 0;
        Entry e{};
        if (p > d.size() - 46 || std::memcmp(d.constData() + p, "PK\1\2", 4) != 0) return;
        get(d, p + 8, flags); get(d, p + 10, method); get(d, p + 20, e.packed); get(d, p + 24, e.unpacked);
        get(d, p + 28, nameLen); get(d, p + 30, extraLen); get(d, p + 32, commentLen); get(d, p + 42, e.offset);
        if (p + 46 + nameLen > d.size()) return;
        e.method = method;
        if (flags & 1) encrypted_ = true;
        entries_.insert(QString::fromUtf8(d.constData() + p + 46, nameLen), e);
        p += 46 + nameLen + extraLen + commentLen;
    }
    valid_ = true;
}

QByteArray ZipReader::read(const QString& name) {
    const auto it = entries_.constFind(name);
    if (it == entries_.constEnd()) return {};
    quint16 nameLen = 0, extraLen = 0;
    const qint64 at = it->offset;
    if (at > d_.size() - 30 || std::memcmp(d_.constData() + at, "PK\3\4", 4) != 0 || !get(d_, at + 26, nameLen) || !get(d_, at + 28, extraLen)) return {};
    const qint64 data = at + 30 + nameLen + extraLen;
    if (data > d_.size() || it->packed > d_.size() - data) return {};
    if (it->unpacked > budget_) { limitHit_ = true; return {}; }
    if (it->method == 0) { budget_ -= it->packed; return d_.mid(data, it->packed); }
    if (it->method != 8) return {};
    QByteArray out(static_cast<qsizetype>(it->unpacked), Qt::Uninitialized);  // the declared size is also the hard limit for inflate
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return {};
    z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(d_.constData() + data));
    z.avail_in = it->packed;
    z.next_out = reinterpret_cast<Bytef*>(out.data());
    z.avail_out = static_cast<uInt>(out.size());
    const int r = inflate(&z, Z_FINISH);
    const auto produced = z.total_out;
    inflateEnd(&z);
    budget_ -= static_cast<qint64>(produced);
    if (r != Z_STREAM_END || produced != it->unpacked) return {};
    return out;
}

}  // namespace a2
