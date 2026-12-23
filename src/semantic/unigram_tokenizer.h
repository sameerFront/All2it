#pragma once
#include <QByteArray>
#include <QString>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace a2::semantic {

// SentencePiece "unigram" segmentation as used by XLM-RoBERTa models: the most probable split of the text into known pieces.
class UnigramTokenizer {
public:
    bool load(const QByteArray& tokenizerJson, QString* error = nullptr);
    // <s> text </s>, cut to `maxTokens`.
    std::vector<std::int64_t> encode(const QString& text, std::size_t maxTokens) const;
    std::size_t size() const { return scores_.size(); }

private:
    struct Hash { using is_transparent = void; std::size_t operator()(std::string_view s) const { return std::hash<std::string_view>()(s); } };
    std::unordered_map<std::string, std::int32_t, Hash, std::equal_to<>> pieces_;
    std::vector<float> scores_;
    std::size_t longest_ = 1;
    float unknownScore_ = -20;
    std::int32_t unknown_ = 3;
};

}  // namespace a2::semantic
