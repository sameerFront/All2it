#include "content/extractors.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <QFile>
#include <QFileInfo>
#include <QPdfDocument>
#include <QSet>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <algorithm>

#include "content/ocr.h"
#include "content/zip_reader.h"

namespace a2::extract {
using worker::Status;
using Microsoft::WRL::ComPtr;
namespace {

Status openStatus() {
    const DWORD e = GetLastError();
    return e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION ? Status::Locked : Status::Unreadable;
}
void clip(Result& r, const Limits& l) {
    if (r.text.size() * 2 <= l.maxText) return;
    r.text.truncate(l.maxText / 2);
    r.truncated = true;
}

Result plain(const QString& path, const Limits& l) {
    Result r;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { r.status = openStatus(); return r; }
    const QByteArray raw = f.read(l.maxText);
    r.truncated = f.size() > raw.size();
    if (!decodeText(raw, r.text)) r.status = Status::Unsupported;
    return r;
}

Result pdf(const QString& path, const Limits& l) {
    Result r;
    QPdfDocument d;
    switch (d.load(path)) {
        case QPdfDocument::Error::None: break;
        case QPdfDocument::Error::IncorrectPassword: case QPdfDocument::Error::UnsupportedSecurityScheme: r.status = Status::Protected; return r;
        default: r.status = Status::Unreadable; return r;
    }
    r.pages = d.pageCount();
    for (int i = 0; i < r.pages; ++i) {
        if (i >= l.maxPages || r.text.size() * 2 > l.maxText) { r.truncated = true; break; }
        if (i) r.text += '\f';
        r.text += d.getAllText(i).text();
    }
    return r;
}

// Text of the given elements; `breaks` end a line, `tabs` become a tab.
void xmlText(const QByteArray& xml, const QSet<QString>& take, const QSet<QString>& breaks, const QSet<QString>& tabs, QString& out, qsizetype limit) {
    QXmlStreamReader x(xml);
    int inside = 0;
    while (!x.atEnd() && out.size() < limit) {
        switch (x.readNext()) {
            case QXmlStreamReader::StartElement:
                if (take.contains(x.name().toString())) ++inside;
                else if (tabs.contains(x.name().toString())) out += '\t';
                break;
            case QXmlStreamReader::EndElement:
                if (take.contains(x.name().toString())) --inside;
                else if (breaks.contains(x.name().toString()) && !out.endsWith('\n')) out += '\n';
                break;
            case QXmlStreamReader::Characters: if (inside > 0) out += x.text(); break;
            default: break;
        }
    }
}
int trailingNumber(const QString& s) {
    int n = 0;
    for (QChar c : s.section('/', -1)) if (c.isDigit()) n = n * 10 + c.digitValue();
    return n;
}
QStringList parts(const ZipReader& z, const QString& prefix) {
    QStringList r;
    for (const auto& n : z.names()) if (n.startsWith(prefix) && n.endsWith(".xml")) r << n;
    std::sort(r.begin(), r.end(), [](const QString& a, const QString& b) { const int x = trailingNumber(a), y = trailingNumber(b); return x != y ? x < y : a < b; });
    return r;
}

void sheetText(ZipReader& z, QString& out, qsizetype limit) {
    QStringList shared;
    {
        QXmlStreamReader x(z.read("xl/sharedStrings.xml"));
        QString cur;
        int skip = 0;
        while (!x.atEnd() && shared.size() < 5'000'000) {
            x.readNext();
            if (x.isStartElement() && x.name() == u"si") cur.clear();
            else if (x.isStartElement() && x.name() == u"rPh") ++skip;  // phonetic guides are not cell text
            else if (x.isEndElement() && x.name() == u"rPh") --skip;
            else if (x.isStartElement() && x.name() == u"t" && skip == 0) cur += x.readElementText(QXmlStreamReader::SkipChildElements);
            else if (x.isEndElement() && x.name() == u"si") shared << cur;
        }
    }
    for (const auto& sheet : parts(z, "xl/worksheets/sheet")) {
        QXmlStreamReader x(z.read(sheet));
        QString type;
        while (!x.atEnd() && out.size() < limit) {
            x.readNext();
            if (x.isStartElement()) {
                if (x.name() == u"c") type = x.attributes().value("t").toString();
                else if (x.name() == u"v") {
                    const QString v = x.readElementText(QXmlStreamReader::SkipChildElements);
                    out += type == "s" ? shared.value(v.toInt()) : v;
                    out += '\t';
                } else if (x.name() == u"t") { out += x.readElementText(QXmlStreamReader::SkipChildElements); out += '\t'; }
            } else if (x.isEndElement() && x.name() == u"row") out += '\n';
        }
        out += '\f';
    }
}
}  // namespace

bool decodeText(const QByteArray& raw, QString& out) {
    const auto enc = QStringConverter::encodingForData(raw);
    if (enc && *enc != QStringConverter::Utf8) {
        QStringDecoder d(*enc);
        out = d(raw);
        return true;
    }
    const qsizetype sample = std::min<qsizetype>(raw.size(), 8192);
    if (raw.first(sample).contains('\0')) {
        // UTF-16 without a byte-order mark: zero bytes sit (almost) only at even or only at odd positions.
        qsizetype even = 0, odd = 0;
        for (qsizetype i = 0; i < sample; ++i) if (raw[i] == 0) ++(i % 2 ? odd : even);
        if (sample > 8 && (even == 0 || odd == 0) && even + odd > sample / 4) {
            QStringDecoder d(odd ? QStringConverter::Utf16LE : QStringConverter::Utf16BE);
            out = d(raw);
            return !d.hasError();
        }
        return false;
    }
    QStringDecoder utf8(QStringConverter::Utf8);
    out = utf8(raw);
    // A cut multi-byte character at the end is not an error: hasError() only reports invalid sequences.
    if (utf8.hasError()) { QStringDecoder local(QStringConverter::System); out = local(raw); }
    qsizetype control = 0;
    for (qsizetype i = 0; i < std::min<qsizetype>(out.size(), 4096); ++i) { const ushort c = out[i].unicode(); if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != '\f' && c != 27) ++control; }
    return control * 50 <= std::min<qsizetype>(out.size(), 4096);
}

Result officeText(const QByteArray& file, const QString& ext, const Limits& l) {
    Result r;
    if (file.startsWith("\xD0\xCF\x11\xE0")) { r.status = Status::Protected; return r; }  // encrypted Office files are stored in an OLE container
    ZipReader z(file, l.maxUnpacked);
    if (!z.valid()) { r.status = Status::Unreadable; return r; }
    if (z.encrypted()) { r.status = Status::Protected; return r; }
    const qsizetype limit = l.maxText / 2;
    if (ext == "docx") {
        if (!z.contains("word/document.xml")) { r.status = Status::Unsupported; return r; }
        QStringList docs{"word/document.xml"};
        docs << parts(z, "word/header") << parts(z, "word/footer") << parts(z, "word/footnotes") << parts(z, "word/endnotes") << parts(z, "word/comments");
        for (const auto& d : docs) { xmlText(z.read(d), {"t"}, {"p", "br", "cr"}, {"tab"}, r.text, limit); r.text += '\n'; }
    } else if (ext == "pptx") {
        const QStringList slides = parts(z, "ppt/slides/slide");
        if (slides.isEmpty() && !z.contains("ppt/presentation.xml")) { r.status = Status::Unsupported; return r; }
        r.pages = static_cast<int>(slides.size());
        for (int i = 0; i < slides.size() && i < l.maxPages; ++i) {
            if (i) r.text += '\f';
            xmlText(z.read(slides[i]), {"t"}, {"p", "br"}, {}, r.text, limit);
        }
        for (const auto& n : parts(z, "ppt/notesSlides/notesSlide")) { r.text += '\n'; xmlText(z.read(n), {"t"}, {"p", "br"}, {}, r.text, limit); }
    } else {
        if (!z.contains("xl/workbook.xml")) { r.status = Status::Unsupported; return r; }
        sheetText(z, r.text, limit);
    }
    r.truncated = r.truncated || z.limitHit() || r.text.size() >= limit;
    if (r.text.trimmed().isEmpty() && z.limitHit()) r.status = Status::TooLarge;
    return r;
}

static bool isPicture(const QString& ext) {
    static const QSet<QString> k{"jpg", "jpeg", "jfif", "png", "gif", "bmp", "tif", "tiff", "ico", "webp", "heic", "heif", "avif", "jxr", "wdp", "dds"};
    return k.contains(ext);
}

Result text(const QString& path, const Limits& l) {
    const QString ext = QFileInfo(path).suffix().toLower();
    Result r;
    if (ext == "pdf") r = pdf(path, l);
    else if (ext == "docx" || ext == "xlsx" || ext == "pptx") {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) r.status = openStatus();
        else r = officeText(f.readAll(), ext, l);
    } else if (isPicture(ext)) {
        if (l.ocr) r = ocrPicture(path);
        else r.status = Status::Unsupported;
    } else r = plain(path, l);
    clip(r, l);
    return r;
}

Picture image(const QString& path, int maxW, int maxH, int page) {
    Picture p;
    maxW = std::clamp(maxW, 16, 4096);
    maxH = std::clamp(maxH, 16, 4096);
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == "pdf") {
        QPdfDocument d;
        const auto e = d.load(path);
        if (e != QPdfDocument::Error::None) { p.status = e == QPdfDocument::Error::IncorrectPassword ? Status::Protected : Status::Unreadable; return p; }
        p.pages = d.pageCount();
        if (page < 0 || page >= p.pages) { p.status = Status::Unreadable; return p; }
        const QSizeF s = d.pagePointSize(page).scaled(maxW, maxH, Qt::KeepAspectRatio);
        QImage white(std::max(1, int(s.width())), std::max(1, int(s.height())), QImage::Format_ARGB32_Premultiplied);
        white.fill(Qt::white);
        const QImage img = d.render(page, white.size()).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (img.isNull()) { p.status = Status::Unreadable; return p; }
        for (int y = 0; y < white.height(); ++y) {  // PDF pages are transparent where nothing is drawn
            auto* dst = reinterpret_cast<QRgb*>(white.scanLine(y));
            const auto* src = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < white.width(); ++x) { const int k = 255 - qAlpha(src[x]); dst[x] = qRgba(std::min(255, qRed(src[x]) + k), std::min(255, qGreen(src[x]) + k), std::min(255, qBlue(src[x]) + k), 255); }
        }
        p.width = white.width();
        p.height = white.height();
        p.pixels = QByteArray(reinterpret_cast<const char*>(white.constBits()), white.sizeInBytes());
        return p;
    }
    if (!isPicture(ext)) { p.status = Status::Unsupported; return p; }
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr)) hr = wic->CreateDecoderFromFilename(reinterpret_cast<const wchar_t*>(path.utf16()), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &frame);
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) { p.status = hr == WINCODEC_ERR_COMPONENTNOTFOUND ? Status::Unsupported : Status::Unreadable; return p; }
    if (std::uint64_t{w} * h > 400'000'000ULL) { p.status = Status::TooLarge; return p; }

    ComPtr<IWICBitmapSource> src = frame;
    const double k = std::min({1.0, double(maxW) / w, double(maxH) / h});
    ComPtr<IWICBitmapScaler> scaler;
    if (k < 1.0 && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) && SUCCEEDED(scaler->Initialize(src.Get(), std::max(1u, UINT(w * k)), std::max(1u, UINT(h * k)), WICBitmapInterpolationModeFant))) src = scaler;
    ComPtr<IWICFormatConverter> conv;
    hr = wic->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    src = conv;
    // Photos store their rotation separately (EXIF orientation).
    ComPtr<IWICMetadataQueryReader> meta;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(hr) && SUCCEEDED(frame->GetMetadataQueryReader(&meta)) && SUCCEEDED(meta->GetMetadataByName(L"System.Photo.Orientation", &v)) && v.vt == VT_UI2) {
        const WICBitmapTransformOptions turn = v.uiVal == 3 ? WICBitmapTransformRotate180 : v.uiVal == 6 ? WICBitmapTransformRotate90 : v.uiVal == 8 ? WICBitmapTransformRotate270 : WICBitmapTransformRotate0;
        ComPtr<IWICBitmap> held;  // rotating needs random access
        ComPtr<IWICBitmapFlipRotator> rot;
        if (turn != WICBitmapTransformRotate0 && SUCCEEDED(wic->CreateBitmapFromSource(src.Get(), WICBitmapCacheOnLoad, &held)) && SUCCEEDED(wic->CreateBitmapFlipRotator(&rot)) && SUCCEEDED(rot->Initialize(held.Get(), turn))) src = rot;
    }
    PropVariantClear(&v);
    UINT ow = 0, oh = 0;
    if (SUCCEEDED(hr)) hr = src->GetSize(&ow, &oh);
    if (SUCCEEDED(hr)) {
        p.pixels.resize(qsizetype{ow} * oh * 4);
        hr = src->CopyPixels(nullptr, ow * 4, static_cast<UINT>(p.pixels.size()), reinterpret_cast<BYTE*>(p.pixels.data()));
    }
    if (FAILED(hr)) { p.status = Status::Unreadable; p.pixels.clear(); return p; }
    p.width = static_cast<int>(ow);
    p.height = static_cast<int>(oh);
    p.pages = 1;
    return p;
}

}  // namespace a2::extract
