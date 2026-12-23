#include <gtest/gtest.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#endif
#include "content/content_indexer.h"
#include "content/worker_process.h"
#include "indexing/index_coordinator.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;
using worker::Status;
static const std::string kData = A2_TEST_DATA;

static WorkerProcess::Reply extractText(WorkerProcess& p, const std::string& path, std::chrono::milliseconds t = std::chrono::seconds(30), std::uint32_t flags = 0) {
    worker::Request q; q.maxTextBytes = 1 << 20; q.maxPages = 100; q.flags = flags;
    return p.call(q, path, t);
}
TEST(Worker, ExtractsInASandbox) {
    WorkerProcess p({100, 512, true});
    const auto r = extractText(p, kData + "/two_pages.pdf");
    EXPECT_EQ(r.head.status, Status::Ok);
    EXPECT_NE(r.payload.find("Annual inspection report"), std::string::npos);
    EXPECT_TRUE(p.sandboxed());
    EXPECT_EQ(extractText(p, kData + "/nope.txt").head.status, Status::Unreadable);
    EXPECT_NE(extractText(p, kData + "/letter.docx").payload.find("budget & forecast"), std::string::npos);
}
TEST(Worker, RendersPictures) {
    WorkerProcess p({100, 512, false});
    worker::Request q; q.task = worker::Task::RenderImage; q.width = 100; q.height = 100;
    const auto r = p.call(q, kData + "/teal.png", std::chrono::seconds(30));
    ASSERT_EQ(r.head.status, Status::Ok);
    EXPECT_EQ(r.head.width, 100u); EXPECT_EQ(r.head.height, 50u);
    EXPECT_EQ(static_cast<unsigned char>(r.payload[0]), 131); EXPECT_EQ(static_cast<unsigned char>(r.payload[2]), 15);
}
TEST(Worker, SurvivesBeingKilledAndTimeouts) {
    WorkerProcess p({100, 512, false});
    extractText(p, kData + "/teal.png");
#ifdef _WIN32
    const HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, p.processId());  // our own child
    ASSERT_NE(h, nullptr);
    TerminateProcess(h, 9);
    WaitForSingleObject(h, 5000);
    CloseHandle(h);
#else
    ASSERT_EQ(kill(static_cast<pid_t>(p.processId()), SIGKILL), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
#endif
    EXPECT_EQ(extractText(p, kData + "/letter.docx").head.status, Status::Crashed);
    EXPECT_EQ(extractText(p, kData + "/letter.docx").head.status, Status::Ok);
    EXPECT_EQ(extractText(p, kData + "/letter.docx", std::chrono::milliseconds(-1000)).head.status == Status::Ok, false);
    EXPECT_EQ(extractText(p, kData + "/letter.docx").head.status, Status::Ok);
}

TEST(ContentStore, MatchExpressions) {
    EXPECT_EQ(ContentStore::matchExpression("Hello wor", false), "\"hello\" AND \"wor\" *");
    EXPECT_EQ(ContentStore::matchExpression("net total", true), "\"net\" + \"total\"");
    EXPECT_EQ(ContentStore::matchExpression("a\"b OR *", false), "\"a\" AND \"b\" AND \"or\" *");
    EXPECT_EQ(ContentStore::matchExpression("写真", false), "\"写\" + \"真\"");
    EXPECT_EQ(ContentStore::matchExpression("...", false), "");
}
TEST(ContentStore, SearchSnippetsUpdateAndRemove) {
    TempDir d;
    const std::atomic<bool> no{false};
    auto s = ContentStore::open(d / L"c.db");
    ASSERT_TRUE(s);
    ContentStore::Document a{"v1", 0xF000000000000001ULL, 1, 10}, b{"v1", 2, 1, 10}, c{"v2", 2, 1, 10};
    a.text = "The quarterly INVOICE for the فاتورة أحمد project, 写真 included"; b.text = "nothing here"; c.text = "invoices are late";
    ASSERT_TRUE(s->write({a, b, c}));
    EXPECT_EQ(s->search("invoice", false, no).size(), 2u);  // the last word may be unfinished
    EXPECT_EQ(s->search("invoice for", true, no).size(), 1u);
    EXPECT_EQ(s->search("for invoice", true, no).size(), 0u);
    EXPECT_EQ(s->search("فاتوره احمد", false, no).size(), 1u);
    EXPECT_EQ(s->search("写真", false, no).size(), 1u);
    EXPECT_EQ(s->search("invoice", false, no)[0].fileId | s->search("invoice", false, no)[1].fileId, 0xF000000000000003ULL);
    const auto sn = s->snippet("v1", a.fileId, "invoice", false);
    EXPECT_TRUE(sn.found);
    EXPECT_NE(sn.text.find("\x02INVOICE\x03"), std::string::npos) << sn.text;
    a.text = "replaced";
    ASSERT_TRUE(s->write({a}));
    EXPECT_EQ(s->search("quarterly", false, no).size(), 0u);
    EXPECT_EQ(s->search("replaced", false, no).size(), 1u);
    ASSERT_TRUE(s->remove({{"v2", 2}}));
    EXPECT_EQ(s->search("late", false, no).size(), 0u);
    EXPECT_EQ(s->stats().indexed, 2u);
    s.reset();
    s = ContentStore::open(d / L"c.db");
    EXPECT_EQ(s->search("replaced", false, no).size(), 1u) << "contents survive a restart";
    EXPECT_EQ(s->documentText("v1", a.fileId), "replaced");
    ASSERT_TRUE(s->clear());
    EXPECT_EQ(s->stats().indexed, 0u);
}
TEST(ContentStore, DamagedDatabaseIsReplaced) {
    TempDir d;
    writeFile(d / L"c.db", std::string(20000, 'Z'));
    const auto s = ContentStore::open(d / L"c.db");
    ASSERT_TRUE(s);
    EXPECT_EQ(s->stats().indexed, 0u);
}

// Files on disk -> name index -> worker -> store -> search, with changes, exclusions, failures, pause and clear.
TEST(ContentIndexer, FollowsTheFileSystem) {
    TempDir files, store;
    for (const char* n : {"letter.docx", "table.xlsx", "slides.pptx", "two_pages.pdf", "teal.png"}) std::filesystem::copy_file(std::filesystem::path(kData) / n, files.path() / n);
    writeFile(files / L"note.txt", "remember the milk");
    writeFile(files / L"broken.docx", "this is not a document");
    writeFile(files / L"big.txt", std::string(3 << 20, 'a'));
    writeFile(files / L"ignored.xyz", "milk");
    FileIndex ix;
    IndexingConfig cfg; cfg.discoverDrives = false; cfg.extraFolders = {files.utf8()}; cfg.pollInterval = std::chrono::milliseconds(50);
    IndexCoordinator co(ix, store / L"i.a2index", cfg);
    auto db = ContentStore::open(store / L"c.db");
    ASSERT_TRUE(db);
    ContentConfig cc;
    cc.folders = {files.utf8()}; cc.extensions = {"txt", "docx", "xlsx", "pptx", "pdf"}; cc.maxFileBytes = 2 << 20; cc.cpuPercent = 100; cc.workers = 2;
    ContentIndexer indexer(ix, *db, cc);
    co.setChangeListener([&](const auto&) { indexer.notifyChanged(); });
    co.start();
    const std::atomic<bool> no{false};
    const auto hits = [&](const char* q) { return db->search(q, false, no).size(); };
    EXPECT_TRUE(eventually([&] { return ix.liveCount() > 8; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    EXPECT_EQ(indexer.status().indexed, 0u) << "nothing may be read while content indexing is off";
    cc.enabled = true;
    indexer.setConfig(cc);
    EXPECT_TRUE(eventually([&] { const auto s = indexer.status(); return s.indexed == 5 && s.failed == 1 && s.pending == 0; }, std::chrono::seconds(60)));
    EXPECT_TRUE(eventually([&] { return hits("milk") == 1; }));
    EXPECT_EQ(hits("forecast"), 1u); EXPECT_EQ(hits("4711"), 1u); EXPECT_EQ(hits("roadmap"), 1u); EXPECT_EQ(hits("inspection"), 1u);
    EXPECT_EQ(hits("الميزانيه"), 1u);
    ASSERT_EQ(indexer.failures(10).size(), 1u);
    EXPECT_EQ(indexer.failures(10)[0].reason, static_cast<std::uint32_t>(Status::Unreadable));

    writeFile(files / L"note.txt", "remember the bread instead");  // changed
    std::filesystem::remove(files / L"table.xlsx");                 // deleted
    EXPECT_TRUE(eventually([&] { return hits("bread") == 1 && hits("milk") == 0 && hits("4711") == 0; }, std::chrono::seconds(40)));
    indexer.setPaused(true);
    writeFile(files / L"later.txt", "zebra");
    std::this_thread::sleep_for(std::chrono::seconds(5));
    EXPECT_EQ(hits("zebra"), 0u);
    indexer.setPaused(false);
    EXPECT_TRUE(eventually([&] { return hits("zebra") == 1; }, std::chrono::seconds(40)));
    cc.extensions = {"pdf"};  // narrowing the selection removes the rest
    indexer.setConfig(cc);
    EXPECT_TRUE(eventually([&] { return indexer.status().indexed == 1 && hits("zebra") == 0; }, std::chrono::seconds(40)));
    co.stop(false);
}
#ifdef _WIN32
TEST(Ocr, ReadsTextFromAPictureInTheSandbox) {
    // Draw words with GDI so the test needs no binary sample.
    TempDir d;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 900, 200, 1, 24, BI_RGB, 900 * 3 * 200, 0, 0, 0, 0};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    SelectObject(dc, bmp);
    RECT rc{0, 0, 900, 200};
    FillRect(dc, &rc, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HFONT font = CreateFontW(90, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    SelectObject(dc, font);
    DrawTextW(dc, L"Warehouse receipt", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    BITMAPFILEHEADER fh{0x4D42, static_cast<DWORD>(54 + 900 * 3 * 200), 0, 0, 54};
    writeFile(d / L"scan.bmp", std::string(reinterpret_cast<char*>(&fh), 14) + std::string(reinterpret_cast<char*>(&bi.bmiHeader), 40) + std::string(static_cast<char*>(bits), 900 * 3 * 200));
    DeleteDC(dc); DeleteObject(bmp); DeleteObject(font);
    WorkerProcess p({100, 1024, false});
    const auto r = extractText(p, utf8(d / L"scan.bmp"), std::chrono::seconds(60), worker::kOcrImages);
    ASSERT_EQ(r.head.status, Status::Ok);
    EXPECT_NE(asciiLowered(r.payload).find("warehouse"), std::string::npos) << r.payload;
}
#endif
