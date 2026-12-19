#include <gtest/gtest.h>
#include <QFile>
#include <random>
#include "application/settings.h"
#include "core/query.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;
static QString q(const std::filesystem::path& p) { return QString::fromStdWString(p.wstring()); }

TEST(Settings, RoundTrip) {
    Settings s;
    s.theme = Settings::Theme::Dark; s.hotkey = "Alt+F"; s.favorites = {"C:\\مجلد"}; s.content.extensions = {"txt"}; s.content.enabled = true;
    s.indexing.exclusions.namePatterns = {"node_modules"}; s.indexing.extraFolders = {"\\\\nas\\share"};
    s.saved = {{"Big", "report", {"video", "mp4", ">1GB", "thisyear", "", "D:\\", "hidden"}, true, false, true, false}};
    s.shortcuts["open"] = "Ctrl+O"; s.windowGeometry = QByteArray("\0\1\2", 3);
    bool ok = false;
    const Settings r = Settings::fromJson(s.toJson(), &ok);
    EXPECT_TRUE(ok);
    EXPECT_EQ(r.toJson(), s.toJson());
    EXPECT_EQ(r.saved, s.saved);
    EXPECT_EQ(r.windowGeometry, s.windowGeometry);
}
TEST(Settings, ContentIndexingIsOffByDefault) { EXPECT_FALSE(Settings::fromJson("{}").content.enabled); EXPECT_FALSE(Settings().content.enabled); }
TEST(Settings, OutOfRangeAndWrongTypesFallBack) {
    const Settings r = Settings::fromJson(R"({"rowHeight":9999,"debounceMs":"x","theme":5,"content":{"workers":-4,"extensions":7},"savedSearches":[1,{"name":""}],"favorites":"no"})");
    EXPECT_EQ(r.rowHeight, 48);
    EXPECT_EQ(r.debounceMs, 20);
    EXPECT_EQ(r.content.workers, 1);
    EXPECT_FALSE(r.content.extensions.isEmpty());
    EXPECT_TRUE(r.saved.isEmpty());
}
TEST(SettingsStore, DamagedFileFallsBackToBackup) {
    TempDir d;
    const QString f = q(d / L"settings.json");
    SettingsStore st(f);
    Settings s; s.hotkey = "F9";
    ASSERT_TRUE(st.save(s));
    s.hotkey = "F10";
    ASSERT_TRUE(st.save(s));
    EXPECT_EQ(SettingsStore(f).load().hotkey, "F10");
    { QFile x(f); ASSERT_TRUE(x.open(QIODevice::WriteOnly)); x.write("{\"hotkey\": \"F1"); }
    SettingsStore again(f);
    EXPECT_EQ(again.load().hotkey, "F9");
    EXPECT_TRUE(again.damaged());
}
TEST(Filters, EveryCombinationParsesWithoutDiagnostics) {
    const FilterState f{"image", "jpg; png", "1MB..5MB", "7d", "2024", "C:\\My Files", "hidden !readonly"};
    const auto p = parseQuery(f.toQuery().toStdString());
    EXPECT_TRUE(p.diagnostics.empty()) << f.toQuery().toStdString() << (p.diagnostics.empty() ? "" : p.diagnostics[0].message);
    EXPECT_EQ(p.root->kids.size(), 8u);
    EXPECT_TRUE(FilterState().toQuery().isEmpty());
}
TEST(History, NewestFirstUniqueLimitedAndErasable) {
    TempDir d;
    const QString f = q(d / L"h.json");
    SearchHistory h(f);
    for (const char* t : {"one", "two", "three", "one", "x", "one"}) h.add(t, 3);
    EXPECT_EQ(h.items(), (QStringList{"one", "three", "two"}));
    EXPECT_EQ(SearchHistory(f).items(), h.items());
    EXPECT_EQ(h.suggestions("T", 5), (QStringList{"three", "two"}));
    h.clear();
    EXPECT_FALSE(QFile::exists(f));
    EXPECT_TRUE(SearchHistory(f).items().isEmpty());
}
