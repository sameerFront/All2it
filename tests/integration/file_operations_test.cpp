#include <gtest/gtest.h>
#include <windows.h>
#include <shellapi.h>
#include <QDir>
#include <QFile>
#include "application/bulk_rename.h"
#include "application/export.h"
#include "application/file_operations.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;
using K = FileOperation::Kind;
static QString q(const std::filesystem::path& p) { return QDir::fromNativeSeparators(QString::fromStdWString(p.wstring())); }
static std::string read(const std::filesystem::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
static const std::atomic<bool> never{false};

TEST(FileOps, CopyMoveAndCollisions) {
    TempDir d;
    writeFile(d / L"a.txt", "new"); writeFile(d / L"dst" / L"a.txt", "old"); writeFile(d / L"folder" / L"deep" / L"ملف.txt", "z");
    EXPECT_EQ(FileOperationRunner::collisions({q(d / L"a.txt"), q(d / L"folder")}, q(d / L"dst")), QStringList{"a.txt"});
    auto r = FileOperationRunner::run({K::Copy, {q(d / L"a.txt"), q(d / L"folder")}, q(d / L"dst"), FileOperation::Collision::Skip}, never, {});
    EXPECT_EQ(r.skipped, 1); EXPECT_TRUE(r.failures.isEmpty());
    EXPECT_EQ(read(d / L"dst" / L"a.txt"), "old");
    EXPECT_EQ(read(d / L"dst" / L"folder" / L"deep" / L"ملف.txt"), "z");
    r = FileOperationRunner::run({K::Copy, {q(d / L"a.txt")}, q(d / L"dst"), FileOperation::Collision::KeepBoth}, never, {});
    EXPECT_EQ(r.succeeded, 1);
    EXPECT_EQ(read(d / L"dst" / L"a.txt"), "old");
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator(d / L"dst"), {}), 3);
    r = FileOperationRunner::run({K::Move, {q(d / L"a.txt")}, q(d / L"dst"), FileOperation::Collision::Replace}, never, {});
    EXPECT_TRUE(r.failures.isEmpty());
    EXPECT_EQ(read(d / L"dst" / L"a.txt"), "new");
    EXPECT_FALSE(std::filesystem::exists(d / L"a.txt"));
}
TEST(FileOps, FolderIntoItselfAndMissingItemsFailCleanly) {
    TempDir d;
    writeFile(d / L"f" / L"x");
    auto r = FileOperationRunner::run({K::Move, {q(d / L"f"), q(d / L"missing")}, q(d / L"f"), {}}, never, {});
    EXPECT_EQ(r.failures.size(), 2);
    EXPECT_TRUE(std::filesystem::exists(d / L"f" / L"x"));
}
TEST(FileOps, RecycleGoesToTheRecycleBin) {
    TempDir d;
    const std::wstring name = L"a2 recycle test " + std::to_wstring(GetTickCount64()) + L".txt";
    writeFile(d / name, "x");
    SHQUERYRBINFO before{sizeof before}, after{sizeof after};
    const std::wstring root = d.path().root_path().wstring();
    SHQueryRecycleBinW(root.c_str(), &before);
    const auto r = FileOperationRunner::run({K::Recycle, {q(d / name)}, {}, {}}, never, {});
    ASSERT_TRUE(r.failures.isEmpty()) << r.failures[0].reason.toStdString();
    EXPECT_FALSE(std::filesystem::exists(d / name));
    SHQueryRecycleBinW(root.c_str(), &after);
    EXPECT_EQ(after.i64NumItems, before.i64NumItems + 1);
}
TEST(FileOps, LockedFileIsReported) {
    TempDir d;
    writeFile(d / L"busy.txt");
    const HANDLE h = CreateFileW((d / L"busy.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    const auto r = FileOperationRunner::run({K::Recycle, {q(d / L"busy.txt")}, {}, {}}, never, {});
    CloseHandle(h);
    ASSERT_EQ(r.failures.size(), 1);
    EXPECT_FALSE(r.failures[0].reason.isEmpty());
    EXPECT_TRUE(std::filesystem::exists(d / L"busy.txt"));
}
TEST(FileOps, CancelStopsTheBatch) {
    TempDir d;
    for (int i = 0; i < 50; ++i) writeFile(d / (L"c" + std::to_wstring(i)), std::string(100000, 'x'));
    std::filesystem::create_directories(d / L"out");
    QStringList s;
    for (int i = 0; i < 50; ++i) s << q(d / (L"c" + std::to_wstring(i)));
    std::atomic<bool> cancel{false};
    int calls = 0;
    const auto r = FileOperationRunner::run({K::Copy, s, q(d / L"out"), {}}, cancel, [&](int, const QString&) { if (++calls == 10) cancel = true; });
    EXPECT_TRUE(r.cancelled);
    EXPECT_LT(r.succeeded, 50);
}
TEST(FileNames, Validation) {
    for (const char* bad : {"", " ", ".", "a/b", "a:b", "x?", "con", "NUL.txt", "end.", "end "}) EXPECT_FALSE(fileNameProblem(bad).isEmpty()) << bad;
    for (const char* good : {"a", "ملف.txt", ".gitignore", "console.txt", "a b.c.d"}) EXPECT_TRUE(fileNameProblem(good).isEmpty()) << good;
}
TEST(FileNames, RenameNeverOverwrites) {
    TempDir d;
    writeFile(d / L"a", "1"); writeFile(d / L"b", "2");
    EXPECT_FALSE(renameItem(q(d / L"a"), "b").isEmpty());
    EXPECT_EQ(read(d / L"b"), "2");
    EXPECT_TRUE(renameItem(q(d / L"a"), "A").isEmpty());  // only the case changes
    EXPECT_TRUE(renameItem(q(d / L"A"), "c").isEmpty());
    EXPECT_EQ(read(d / L"c"), "1");
}

class Bulk : public ::testing::Test {
protected:
    QStringList make(std::initializer_list<const wchar_t*> names) { QStringList p; for (auto n : names) { writeFile(d / n, toUtf8(n)); p << q(d / n); } return p; }
    static QStringList newNames(const QVector<RenameItem>& v) { QStringList r; for (const auto& i : v) r << i.newName; return r; }
    TempDir d;
};
TEST_F(Bulk, RulesProduceNames) {
    const auto p = make({L"IMG 1.JPG", L"IMG 2.JPG"});
    RenameRule r;
    r.pattern = "Trip {n:3} {name}"; r.find = "img "; r.replace = "pic"; r.start = 9;
    EXPECT_EQ(newNames(planRename(p, r)), (QStringList{"Trip 009 pic1.JPG", "Trip 010 pic2.JPG"}));
    r = {}; r.useRegex = true; r.find = "(\\w+) (\\d)"; r.replace = "\\2-\\1"; r.letters = RenameRule::Case::Lower; r.extension = "jpeg";
    EXPECT_EQ(newNames(planRename(p, r)), (QStringList{"1-img.jpeg", "2-img.jpeg"}));
    r = {}; r.find = "1"; r.replace = "\\1";  // literal mode: backslashes are not references
    EXPECT_FALSE(planRename(p, r)[0].problem.isEmpty());
    QString err; r = {}; r.useRegex = true; r.find = "(";
    EXPECT_TRUE(planRename(p, r, &err).isEmpty());
    EXPECT_FALSE(err.isEmpty());
}
TEST_F(Bulk, DetectsCollisions) {
    const auto p = make({L"a.txt", L"b.txt"});
    writeFile(d / L"taken.txt");
    RenameRule r; r.pattern = "same";
    for (const auto& i : planRename(p, r)) EXPECT_FALSE(i.problem.isEmpty());
    r.pattern = "taken";
    const auto plan = planRename({p[0]}, r);
    EXPECT_FALSE(plan[0].problem.isEmpty());
    EXPECT_FALSE(applyRename(plan).error.isEmpty());
    EXPECT_TRUE(std::filesystem::exists(d / L"a.txt"));
}
TEST_F(Bulk, SwapsChainsAndUndoOnFailure) {
    const auto p = make({L"1.txt", L"2.txt", L"3.txt"});
    RenameRule r; r.pattern = "{n}"; r.start = 2;
    const auto plan = planRename(p, r);  // 1->2, 2->3, 3->4
    for (const auto& i : plan) EXPECT_TRUE(i.problem.isEmpty());
    EXPECT_EQ(applyRename(plan).renamed, 3);
    EXPECT_EQ(read(d / L"4.txt"), "3.txt");
    EXPECT_EQ(read(d / L"2.txt"), "1.txt");
    // a locked item in the middle: everything goes back
    const HANDLE h = CreateFileW((d / L"3.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    RenameRule back; back.pattern = "{n}"; back.start = 3;
    const auto out = applyRename(planRename({q(d / L"2.txt"), q(d / L"3.txt"), q(d / L"4.txt")}, back));
    CloseHandle(h);
    EXPECT_FALSE(out.error.isEmpty());
    EXPECT_TRUE(out.rolledBack);
    EXPECT_EQ(read(d / L"2.txt"), "1.txt"); EXPECT_EQ(read(d / L"3.txt"), "2.txt"); EXPECT_EQ(read(d / L"4.txt"), "3.txt");
}
TEST(Export, CsvAndText) {
    TempDir d;
    Tree t;
    t.file(1, "a \"quoted\", name.txt", 5); t.file(1, "=cmd.txt"); t.file(1, "ملف.txt");
    SearchOptions o; o.sort = SortKey::Name;
    const auto r = executeSearch(t.ix, *parseQuery("ext:txt").root, o, runner());
    const QString f = q(d / L"out.csv");
    EXPECT_EQ(exportResults(t.ix, r.refs, r.epoch, f, {}), QString());
    const std::string csv = read(d / L"out.csv");
    EXPECT_NE(csv.find("\"a \"\"quoted\"\", name.txt\",\"C:\\a \"\"quoted\"\", name.txt\",5,"), std::string::npos) << csv;
    EXPECT_NE(csv.find("\"'=cmd.txt\""), std::string::npos);
    EXPECT_NE(csv.find("ملف.txt"), std::string::npos);
    EXPECT_EQ(std::count(csv.begin(), csv.end(), '\n'), 4);
    EXPECT_EQ(exportResults(t.ix, r.refs, r.epoch, f, {ExportOptions::Format::Txt}), QString());
    EXPECT_NE(read(d / L"out.csv").find("C:\\ملف.txt\r\n"), std::string::npos);
    EXPECT_FALSE(exportResults(t.ix, r.refs, r.epoch + 1, f, {}).isEmpty());
    EXPECT_FALSE(exportResults(t.ix, r.refs, r.epoch, "C:/no/such/folder/x.csv", {}).isEmpty());
}
