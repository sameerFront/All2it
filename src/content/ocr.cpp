#include "content/ocr.h"

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

namespace a2::extract {

Result ocrPicture(const QString& path) {
    Result r;
    const Picture p = image(path, 2600, 2600, 0);
    if (p.status != worker::Status::Ok) { r.status = p.status; return r; }
    try {
        using namespace winrt::Windows;
        const auto buffer = Security::Cryptography::CryptographicBuffer::CreateFromByteArray(
            winrt::array_view<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(p.pixels.constData()), static_cast<std::uint32_t>(p.pixels.size())));
        const auto bitmap = Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(buffer, Graphics::Imaging::BitmapPixelFormat::Bgra8, p.width, p.height, Graphics::Imaging::BitmapAlphaMode::Premultiplied);
        // Each installed language reads its own script; keep the one that recognised the most text.
        for (const auto& lang : Media::Ocr::OcrEngine::AvailableRecognizerLanguages()) {
            const auto engine = Media::Ocr::OcrEngine::TryCreateFromLanguage(lang);
            if (!engine) continue;
            QString t;
            for (const auto& line : engine.RecognizeAsync(bitmap).get().Lines()) t += QString::fromWCharArray(line.Text().c_str()) + '\n';
            if (t.size() > r.text.size()) r.text = t;
        }
        r.pages = 1;
    } catch (const winrt::hresult_error&) {
        r.status = worker::Status::Unsupported;
    }
    return r;
}

}  // namespace a2::extract
