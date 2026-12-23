#pragma once
#include <cstdint>

// The one language model this version knows. It is downloaded only when the user asks for it.
namespace a2::semantic {

inline constexpr int kDimensions = 384;
inline constexpr const char* kModelId = "multilingual-e5-small-q8-1";  // stored with the vectors; changing it rebuilds them
// Components of a unit vector are small (about 1/20), so a quarter maps to the largest byte value.
inline constexpr double kScale = 127 * 4;
struct ModelFile { const char* name; const char* url; std::uint64_t bytes; const char* sha256; };
inline constexpr ModelFile kModelFiles[] = {
    {"model.onnx", "https://huggingface.co/Xenova/multilingual-e5-small/resolve/761b726dd34fb83930e26aab4e9ac3899aa1fa78/onnx/model_quantized.onnx", 118308185,
     "f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193"},
    {"tokenizer.json", "https://huggingface.co/Xenova/multilingual-e5-small/resolve/761b726dd34fb83930e26aab4e9ac3899aa1fa78/tokenizer.json", 17082730,
     "0b44a9d7b51c3c62626640cda0e2c2f70fdacdc25bbbd68038369d14ebdf4c39"}};

}  // namespace a2::semantic
