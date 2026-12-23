#pragma once
#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <memory>

#include "application/file_operations.h"
#include "application/search_service.h"
#include "application/settings.h"
#include "content/content_indexer.h"
#include "semantic/semantic_index.h"

namespace a2::ui {

using ResponsePtr = std::shared_ptr<const SearchResponse>;

// Owns the services and translates between them and the interface. Worker threads never touch widgets: their results
// arrive here through queued calls.
class AppContext : public QObject {
    Q_OBJECT
public:
    explicit AppContext(DataLocation data);
    ~AppContext() override;

    void start();
    void shutdown();  // stops all background work and saves; idempotent

    Settings settings;
    const DataLocation data;
    SearchHistory history;
    FileIndex index;

    void applySettings();  // after `settings` was edited: save it and hand changes to the services
    bool saveSettings();
    IndexCoordinator& coordinator() { return *coordinator_; }
    ContentIndexer* content() { return content_.get(); }
    ContentStore* contentStore() { return store_.get(); }
    SemanticIndex* meaning() { return meaning_.get(); }
    static bool meaningAvailable();  // this package contains the program that runs the language model
    FileOperationRunner& operations() { return operations_; }
    QThreadPool& background() { return background_; }  // one thread for short look-ups; drained before the services go away
    SearchService& mainSearch() { return *main_; }
    SearchService& quickSearch() { return *quick_; }

    const IndexingStatus& indexing() const { return indexing_; }
    const ContentStatus& contentStatus() const { return contentStatus_; }
    const SemanticStatus& meaningStatus() const { return meaningStatus_; }
    bool paused() const { return indexing_.paused; }
    void setPaused(bool p);
    bool settingsWereDamaged() const { return damaged_; }

Q_SIGNALS:
    void settingsChanged();
    void statusChanged();
    void indexChanged();
    void searchFinished(a2::ui::ResponsePtr response);
    void quickFinished(a2::ui::ResponsePtr response);
    void historyChanged();

private:
    void poll();
    static ContentConfig contentConfig(const Settings& s);
    SettingsStore settingsStore_;
    std::unique_ptr<IndexCoordinator> coordinator_;
    std::unique_ptr<ContentStore> store_;
    std::unique_ptr<ContentIndexer> content_;
    std::unique_ptr<SemanticIndex> meaning_;
    std::unique_ptr<SearchService> main_, quick_;
    FileOperationRunner operations_;
    QTimer poll_;
    QThreadPool background_;
    IndexingStatus indexing_;
    ContentStatus contentStatus_;
    SemanticStatus meaningStatus_;
    std::uint64_t seenVersion_ = 0;
    bool damaged_ = false, down_ = false, wasIndexing_ = false;
};

}  // namespace a2::ui
