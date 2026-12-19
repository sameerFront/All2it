#pragma once
#include <QString>

#include "content/extractors.h"

namespace a2::extract {
// Text recognition with the engine built into Windows (Windows.Media.Ocr). Works offline, in the languages the user has installed.
Result ocrPicture(const QString& path);
}
