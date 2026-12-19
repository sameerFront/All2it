// Pictures through the Qt image formats.
#include <QImageReader>

#include "content/extractors.h"

namespace a2::extract {
using worker::Status;

Picture decodePicture(const QString& path, int maxW, int maxH) {
    Picture p;
    QImageReader r(path);
    r.setAutoTransform(true);  // photos store their rotation separately
    r.setDecideFormatFromContent(true);
    if (!r.canRead()) { p.status = r.error() == QImageReader::UnsupportedFormatError ? Status::Unsupported : Status::Unreadable; return p; }
    const QSize full = r.size();
    if (full.isValid()) {
        if (qint64{full.width()} * full.height() > 400'000'000) { p.status = Status::TooLarge; return p; }
        const bool turned = r.transformation() & QImageIOHandler::TransformationRotate90;
        const QSize box = turned ? QSize(maxH, maxW) : QSize(maxW, maxH);
        if (full.width() > box.width() || full.height() > box.height()) r.setScaledSize(full.scaled(box, Qt::KeepAspectRatio).expandedTo({1, 1}));
    }
    QImage img = r.read();
    if (img.isNull()) { p.status = Status::Unreadable; return p; }
    if (img.width() > maxW || img.height() > maxH) img = img.scaled(maxW, maxH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    p.width = img.width();
    p.height = img.height();
    p.pages = 1;
    p.pixels.reserve(qsizetype{p.width} * p.height * 4);
    for (int y = 0; y < p.height; ++y) p.pixels.append(reinterpret_cast<const char*>(img.constScanLine(y)), qsizetype{p.width} * 4);
    return p;
}

}  // namespace a2::extract
