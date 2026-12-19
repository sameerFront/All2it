#include <gtest/gtest.h>
#include "common/types.h"
#include "indexing/exclusions.h"
using namespace a2;

TEST(Exclusions, FoldersExtensionsPatternsAttributes) {
    ExclusionRules::Config c;
    c.folders = {"C:\\Windows\\", "d:/Temp"};
    c.extensions = {".TMP", "bak"};
    c.namePatterns = {"node_modules", "~$*"};
    c.skipHidden = true;
    const ExclusionRules r(c);
    EXPECT_TRUE(r.excludes("C:", "Windows", attr::Directory));
    EXPECT_TRUE(r.excludes("c:", "WINDOWS", attr::Directory));
    EXPECT_FALSE(r.excludes("C:\\x", "Windows", attr::Directory));
    EXPECT_FALSE(r.excludes("C:", "Windows", 0));  // a file of that name
    EXPECT_TRUE(r.excludes("D:", "temp", attr::Directory));
    EXPECT_TRUE(r.excludes("C:\\a", "x.tmp", 0));
    EXPECT_FALSE(r.excludes("C:\\a", "x.tmp", attr::Directory));
    EXPECT_TRUE(r.excludes("C:\\a\\b", "node_modules", attr::Directory));
    EXPECT_TRUE(r.excludes("C:\\a", "~$doc.docx", 0));
    EXPECT_TRUE(r.excludes("C:\\a", "x.txt", attr::Hidden));
    EXPECT_FALSE(r.excludes("C:\\a", "x.txt", 0));
    EXPECT_TRUE(ExclusionRules().empty());
}
