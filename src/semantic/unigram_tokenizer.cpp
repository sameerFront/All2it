#include "semantic/unigram_tokenizer.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <limits>

namespace a2::semantic {

bool UnigramTokenizer::load(const QByteArray& json, QString* error) {
    const auto fail = [&](const char* m) { if (error) *error = QString::fromLatin1(m); return false; };
    const QJsonObject model = QJsonDocument::fromJson(json).object()["model"].toObject();
    if (model["type"].toString() != "Unigram") return fail("not a unigram tokenizer");
    const QJsonArray vocab = model["vocab"].toArray();
    if (vocab.size() < 1000 || vocab.size() > 2'000'000) return fail("unexpected vocabulary");
    unknown_ = model["unk_id"].toInt(3);
    pieces_.reserve(static_cast<std::size_t>(vocab.size()));
    scores_.reserve(static_cast<std::size_t>(vocab.size()));
    float lowest = 0;
    for (qsizetype i = 0; i < vocab.size(); ++i) {
        const QJsonArray e = vocab[i].toArray();
        std::string piece = e[0].toString().toStdString();
        const auto score = static_cast<float>(e[1].toDouble());
        scores_.push_back(score);
        lowest = std::min(lowest, score);
        if (i <= 3 || piece == "<mask>") continue;  // control symbols never come from text
        longest_ = std::max(longest_, piece.size());
        pieces_.emplace(std::move(piece), static_cast<std::int32_t>(i));
    }
    unknownScore_ = lowest - 10;
    return true;
}

std::vector<std::int64_t> UnigramTokenizer::encode(const QString& text, std::size_t maxTokens) const {
    // The model was trained on NFKC text in which every space is written as U+2581.
    QString clean = text.normalized(QString::NormalizationForm_KC).simplified();
    clean.replace(' ', QChar(0x2581));
    const std::string s = QString(QChar(0x2581)).toStdString() + clean.toStdString();

    struct Step { float score = -std::numeric_limits<float>::infinity(); std::size_t from = 0; std::int32_t piece = -1; };
    std::vector<Step> best(s.size() + 1);
    best[0].score = 0;
    const auto charLength = [&](std::size_t i) { const auto c = static_cast<unsigned char>(s[i]); return std::min<std::size_t>(s.size() - i, c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2); };
    for (std::size_t i = 0; i < s.size(); i += charLength(i)) {
        if (best[i].piece < 0 && i != 0) continue;
        bool single = false;
        const std::size_t first = charLength(i);
        for (std::size_t end = i + first; end <= s.size() && end - i <= longest_; end += end < s.size() ? charLength(end) : 1) {
            const auto it = pieces_.find(std::string_view(s).substr(i, end - i));
            if (it == pieces_.end()) continue;
            single |= end == i + first;
            const float score = best[i].score + scores_[static_cast<std::size_t>(it->second)];
            if (score > best[end].score) best[end] = {score, i, it->second};
        }
        if (!single && best[i].score + unknownScore_ > best[i + first].score) best[i + first] = {best[i].score + unknownScore_, i, unknown_};
    }
    std::vector<std::int64_t> ids;
    for (std::size_t at = s.size(); at > 0; at = best[at].from)
        if (best[at].piece != unknown_ || ids.empty() || ids.back() != unknown_) ids.push_back(best[at].piece);  // a run of unknown characters is one token
    std::reverse(ids.begin(), ids.end());
    if (ids.size() > maxTokens - 2) ids.resize(maxTokens - 2);
    ids.insert(ids.begin(), 0);
    ids.push_back(2);
    return ids;
}

}  // namespace a2::semantic
