#include "ui/app_context.h"

#include <QDir>
#include <unordered_map>

#include "common/log.h"
#include "platform/shell.h"

namespace a2::ui {

static std::vector<std::string> list(const QStringList& l) { std::vector<std::string> r; for (const auto& s : l) r.push_back(QDir::toNativeSeparators(s).toStdString()); return r; }

ContentConfig AppContext::contentConfig(const Settings& s) {
    ContentConfig c;
    c.enabled = s.content.enabled;
    c.folders = list(s.content.folders);
    c.extensions = list(s.content.extensions);
    c.maxFileBytes = static_cast<std::uint64_t>(s.content.maxFileMB) << 20;
    c.maxPages = s.content.maxPages;
    c.timeoutSeconds = s.content.timeoutSeconds;
    c.workers = s.content.workers;
    c.cpuPercent = s.content.cpuPercent;
    c.memoryMB = s.content.memoryMB;
    c.ocrImages = s.content.ocrImages;
    return c;
}

AppContext::AppContext(DataLocation d) : data(std::move(d)), history(data.file("history.json")), settingsStore_(data.file("settings.json")), operations_(data.file("operations.log")) {
    qRegisterMetaType<ResponsePtr>();
    qRegisterMetaType<FileOperation>();
    qRegisterMetaType<FileOperationResult>();
    settings = settingsStore_.load();
    damaged_ = settingsStore_.damaged();
    log::init(data.file("all2it.log").toStdWString());
    log::info("app.start", {{"version", A2_VERSION}, {"portable", data.portable ? 1 : 0}});
    coordinator_ = std::make_unique<IndexCoordinator>(index, data.file("index.a2index").toStdWString(), settings.indexing);
    main_ = std::make_unique<SearchService>(index, [this](auto r) { QMetaObject::invokeMethod(this, [this, r] { Q_EMIT searchFinished(r); }, Qt::QueuedConnection); });
    quick_ = std::make_unique<SearchService>(index, [this](auto r) { QMetaObject::invokeMethod(this, [this, r] { Q_EMIT quickFinished(r); }, Qt::QueuedConnection); }, 2u);
    coordinator_->setChangeListener([this](const auto&) { if (content_) content_->notifyChanged(); });
    background_.setMaxThreadCount(1);
    connect(&poll_, &QTimer::timeout, this, &AppContext::poll);
}

void AppContext::start() {
    std::string error;
    store_ = ContentStore::open(data.file("content.db").toStdWString(), &error);
    if (store_) {
        content_ = std::make_unique<ContentIndexer>(index, *store_, contentConfig(settings));
        main_->setContentLookup([this](const QueryNode& n, const std::atomic<bool>& cancel) {
            const auto hits = store_->search(n.text, n.mask == 1, cancel);
            std::unordered_map<std::string, std::uint8_t> slots;
            { const auto l = index.read(); for (std::size_t i = 0; i < index.volumeCount(); ++i) slots[index.volumeInfo(static_cast<std::uint8_t>(i)).key] = static_cast<std::uint8_t>(i); }
            std::vector<SearchService::FileKey> keys;
            keys.reserve(hits.size());
            for (const auto& h : hits) if (const auto it = slots.find(h.volumeKey); it != slots.end()) keys.emplace_back(it->second, h.fileId);
            return keys;
        });
    } else {
        log::error("content.unavailable");
    }
    coordinator_->start();
    poll();
    poll_.start(400);
}

AppContext::~AppContext() { shutdown(); }

void AppContext::shutdown() {
    if (down_) return;
    down_ = true;
    poll_.stop();
    saveSettings();
    // Order matters: searches may still use the content store, and the coordinator calls the content indexer.
    background_.clear();
    background_.waitForDone();
    main_.reset();
    quick_.reset();
    coordinator_->stop(true);
    content_.reset();
    store_.reset();
    log::info("app.stop");
    log::shutdown();
}

bool AppContext::saveSettings() { return settingsStore_.save(settings); }

void AppContext::applySettings() {
    saveSettings();
    coordinator_->setConfig(settings.indexing);
    if (content_) { content_->setConfig(contentConfig(settings)); content_->notifyChanged(); }
    if (!settings.historyEnabled && !history.items().isEmpty()) { history.clear(); Q_EMIT historyChanged(); }
    if (shell::startsAtLogin() != settings.startWithWindows && !data.portable) shell::setStartAtLogin(settings.startWithWindows);
    Q_EMIT settingsChanged();
    poll();
}

void AppContext::setPaused(bool p) {
    coordinator_->setPaused(p);
    if (content_) content_->setPaused(p);
    poll();
}

void AppContext::poll() {
    indexing_ = coordinator_->status();
    if (content_) contentStatus_ = content_->status();
    const bool busy = indexing_.indexing();
    if (wasIndexing_ && !busy) {  // the first scan leaves freed memory behind that the system would otherwise keep assigned
        shell::trimWorkingSet();
        if (content_) content_->notifyChanged();
    }
    wasIndexing_ = busy;
    Q_EMIT statusChanged();
    if (const auto v = index.version(); v != seenVersion_) { seenVersion_ = v; Q_EMIT indexChanged(); }
}

}  // namespace a2::ui
