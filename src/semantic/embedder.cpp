#include "semantic/embedder.h"

#include <onnxruntime_cxx_api.h>

#include <QFile>
#include <algorithm>
#include <cmath>

#include "semantic/unigram_tokenizer.h"

namespace a2::semantic {

struct Embedder::Impl {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR, "a2"};
    Ort::Session session{nullptr};
    UnigramTokenizer tokenizer;
    bool typeIds = false;
};
Embedder::Embedder(std::unique_ptr<Impl> d) : d_(std::move(d)) {}
Embedder::~Embedder() = default;

std::unique_ptr<Embedder> Embedder::open(const QString& folder, int threads, QString* error) {
    auto d = std::make_unique<Impl>();
    QFile t(folder + "/tokenizer.json");
    if (!t.open(QIODevice::ReadOnly)) { if (error) *error = "tokenizer.json is missing"; return nullptr; }
    if (!d->tokenizer.load(t.readAll(), error)) return nullptr;
    try {
        Ort::SessionOptions o;
        o.SetIntraOpNumThreads(threads);
        o.SetInterOpNumThreads(1);
        o.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
        o.AddConfigEntry("session.intra_op.allow_spinning", "0");  // do not burn CPU between requests
        o.DisableCpuMemArena();
#ifdef _WIN32
        d->session = Ort::Session(d->env, (folder + "/model.onnx").toStdWString().c_str(), o);
#else
        d->session = Ort::Session(d->env, (folder + "/model.onnx").toUtf8().constData(), o);
#endif
        d->typeIds = d->session.GetInputCount() > 2;
    } catch (const Ort::Exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
        return nullptr;
    }
    return std::unique_ptr<Embedder>(new Embedder(std::move(d)));
}

bool Embedder::embed(const QString& text, bool question, Vector& out, QString* error) {
    std::vector<std::int64_t> ids = d_->tokenizer.encode((question ? "query: " : "passage: ") + text, 320);
    std::vector<std::int64_t> mask(ids.size(), 1), types(ids.size(), 0);
    const std::int64_t shape[] = {1, static_cast<std::int64_t>(ids.size())};
    try {
        const auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        std::vector<Ort::Value> in;
        for (auto* v : {&ids, &mask, &types}) in.push_back(Ort::Value::CreateTensor<std::int64_t>(memory, v->data(), v->size(), shape, 2));
        static const char* inputs[] = {"input_ids", "attention_mask", "token_type_ids"};
        static const char* outputs[] = {"last_hidden_state"};
        auto r = d_->session.Run(Ort::RunOptions{nullptr}, inputs, in.data(), d_->typeIds ? 3 : 2, outputs, 1);
        const auto dims = r[0].GetTensorTypeAndShapeInfo().GetShape();
        if (dims.size() != 3 || dims[1] != shape[1] || dims[2] != kDimensions) { if (error) *error = "unexpected model output"; return false; }
        const float* p = r[0].GetTensorData<float>();
        std::array<double, kDimensions> sum{};
        for (std::int64_t t = 0; t < dims[1]; ++t) for (int i = 0; i < kDimensions; ++i) sum[static_cast<std::size_t>(i)] += static_cast<double>(*p++);
        double norm = 0;
        for (double x : sum) norm += x * x;
        norm = std::sqrt(norm);
        if (!(norm > 0)) { if (error) *error = "empty vector"; return false; }
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = static_cast<std::int8_t>(std::clamp(std::lround(sum[i] / norm * kScale), -127L, 127L));
        return true;
    } catch (const Ort::Exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
        return false;
    }
}

}  // namespace a2::semantic
