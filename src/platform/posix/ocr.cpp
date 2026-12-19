#include "content/ocr.h"

namespace a2::extract {

// Neither Linux nor macOS offers text recognition through an interface this program uses, so the setting is hidden there.
Result ocrPicture(const QString&) {
    Result r;
    r.status = worker::Status::Unsupported;
    return r;
}

}  // namespace a2::extract
