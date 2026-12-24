#include <gtest/gtest.h>
#include "common/path.h"
#include "common/types.h"
#include "indexing/exclusions.h"
#include "test_util.h"
using namespace a2;
using test::P;

TEST(Exclusions, FoldersExtensionsPatternsAttributes) {
    ExclusionRules::Config c;
    c.folders = {P("C:\\Windows\\"), "d:/Temp"};
    c.extensions = {".TMP", "bak"};
    c.namePatterns = {"node_modules", "~$*"};
    c.skipHidden = true;
    const ExclusionRules r(c);
    EXPECT_TRUE(r.excludes("C:", "Windows", attr::Directory));
    EXPECT_TRUE(r.excludes("c:", "WINDOWS", attr::Directory));
    EXPECT_FALSE(r.excludes(P("C:\\x"), "Windows", attr::Directory));
    EXPECT_FALSE(r.excludes("C:", "Windows", 0));  // a file of that name
    EXPECT_TRUE(r.excludes("D:", "temp", attr::Directory));
    EXPECT_TRUE(r.excludes(P("C:\\a"), "x.tmp", 0));
    EXPECT_FALSE(r.excludes(P("C:\\a"), "x.tmp", attr::Directory));
    EXPECT_TRUE(r.excludes(P("C:\\a\\b"), "node_modules", attr::Directory));
    EXPECT_TRUE(r.excludes(P("C:\\a"), "~$doc.docx", 0));
    EXPECT_TRUE(r.excludes(P("C:\\a"), "x.txt", attr::Hidden));
    EXPECT_FALSE(r.excludes(P("C:\\a"), "x.txt", 0));
    EXPECT_TRUE(ExclusionRules().empty());
}
TEST(Paths, FoldersAreCleanedUp) {
#ifdef _WIN32
    EXPECT_EQ(cleanFolder("C:/Data//Work/"), "C:\\Data\\Work");
    EXPECT_EQ(cleanFolder("C:/"), "C:");
    EXPECT_EQ(cleanFolder("//server/share/"), "\\\\server\\share");
    EXPECT_EQ(cleanFolder("\\\\?\\C:\\x\\"), "\\\\?\\C:\\x");
#else
    EXPECT_EQ(cleanFolder("/data//work/"), "/data/work");
    EXPECT_EQ(cleanFolder("//"), "/");
    EXPECT_EQ(cleanFolder("/a\\b"), "/a\\b") << "a backslash can be part of a name";
#endif
    EXPECT_EQ(cleanFolder(""), "");
}
