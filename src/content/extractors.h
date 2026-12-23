#pragma once
#include <QByteArray>
#include <QString>

#include "content/worker_protocol.h"

namespace a2::extract {

struct Limits { qsizetype maxText = 8 << 20; int maxPages = 300; qint64 maxUnpacked = 200 << 20; bool ocr = false; };
struct Result { worker::Status status = worker::Status::Ok; QString text; bool truncated = false; int pages = 0; };

// Chooses an extractor by extension and checks the file's signature, so a mislabelled file is reported, not misread.
Result text(const QString& path, const Limits& limits);

struct Picture { worker::Status status = worker::Status::Ok; int width = 0, height = 0, pages = 0; QByteArray pixels; };
Picture image(const QString& path, int maxWidth, int maxHeight, int page);  // also pages of PDF files

Picture decodePicture(const QString& path, int maxWidth, int maxHeight);  // Windows codecs, or the Qt image formats elsewhere

// Exposed for tests.
bool decodeText(const QByteArray& raw, QString& out);  // false: the data is binary
Result officeText(const QByteArray& file, const QString& extension, const Limits& limits);

}  // namespace a2::extract
