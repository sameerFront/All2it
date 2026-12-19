#pragma once
#include <QString>
#include <array>
#include <memory>

#include "semantic/model.h"

namespace a2::semantic {

using Vector = std::array<std::int8_t, kDimensions>;  // unit length times kScale

// Turns text into a vector such that texts with a similar meaning get similar vectors. Runs locally through ONNX Runtime.
// Only linked into All2itEmbed and tests.
class Embedder {
public:
    static std::unique_ptr<Embedder> open(const QString& modelFolder, int threads, QString* error);
    ~Embedder();
    // Questions and documents are marked differently, which is how this model was trained.
    bool embed(const QString& text, bool question, Vector& out, QString* error = nullptr);

private:
    struct Impl;
    explicit Embedder(std::unique_ptr<Impl> d);
    std::unique_ptr<Impl> d_;
};

}  // namespace a2::semantic
