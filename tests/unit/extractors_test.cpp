#include <gtest/gtest.h>
#include <QFile>
#include <random>
#include "content/extractors.h"
#include "content/zip_reader.h"
using namespace a2;
using worker::Status;

static QByteArray data(const char* name) { QFile f(QStringLiteral(A2_TEST_DATA "/") + name); EXPECT_TRUE(f.open(QIODevice::ReadOnly)); return f.readAll(); }

TEST(Extract, OfficeDocuments) {
    auto r = extract::officeText(data("letter.docx"), "docx", {});
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_TRUE(r.text.contains("Quarterly budget & forecast"));
    EXPECT_TRUE(r.text.contains(QStringLiteral("الميزانية السنوية")));
    EXPECT_TRUE(r.text.contains("confidential footer"));
    r = extract::officeText(data("table.xlsx"), "xlsx", {});
    EXPECT_TRUE(r.text.contains("Region\tNorth West\t\n4711\tinline cell"));
    r = extract::officeText(data("slides.pptx"), "pptx", {});
    EXPECT_LT(r.text.indexOf("Second slide"), r.text.indexOf("Tenth slide"));
    EXPECT_TRUE(r.text.contains("speaker note"));
}
TEST(Extract, PdfPages) {
    auto r = extract::text(QStringLiteral(A2_TEST_DATA "/two_pages.pdf"), {});
    EXPECT_EQ(r.status, Status::Ok);
    EXPECT_EQ(r.pages, 2);
    EXPECT_TRUE(r.text.contains("Annual inspection report"));
    EXPECT_GT(r.text.indexOf("Appendix"), r.text.indexOf('\f'));
    extract::Limits l; l.maxPages = 1;
    r = extract::text(QStringLiteral(A2_TEST_DATA "/two_pages.pdf"), l);
    EXPECT_TRUE(r.truncated);
    EXPECT_FALSE(r.text.contains("Appendix"));
}
TEST(Extract, TextEncodings) {
    const QString want = QStringLiteral("ملف Größe 写真");
    QString out;
    EXPECT_TRUE(extract::decodeText(want.toUtf8(), out)); EXPECT_EQ(out, want);
    EXPECT_TRUE(extract::decodeText("\xEF\xBB\xBF" + want.toUtf8(), out)); EXPECT_EQ(out, want);
    QStringEncoder le(QStringConverter::Utf16LE, QStringConverter::Flag::WriteBom);
    EXPECT_TRUE(extract::decodeText(le(want), out)); EXPECT_EQ(out, want);
    EXPECT_TRUE(extract::decodeText(QByteArray("p\0l\0a\0i\0n\0 \0t\0e\0x\0t\0", 20), out)); EXPECT_EQ(out, "plain text");
    EXPECT_TRUE(extract::decodeText("", out));
    EXPECT_FALSE(extract::decodeText(QByteArray("MZ\x90\0\3\0\0\0\4\0\0\0\xff\xff\0\0\xb8\0\0\0", 20), out));
}
TEST(Extract, ProblemsAreReportedNotGuessed) {
    EXPECT_EQ(extract::officeText("not a zip", "docx", {}).status, Status::Unreadable);
    EXPECT_EQ(extract::officeText("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", "docx", {}).status, Status::Protected);
    EXPECT_EQ(extract::officeText(data("table.xlsx"), "docx", {}).status, Status::Unsupported);
    EXPECT_EQ(extract::text("C:/does/not/exist.txt", {}).status, Status::Unreadable);
    extract::Limits tiny; tiny.maxUnpacked = 10;
    EXPECT_EQ(extract::officeText(data("letter.docx"), "docx", tiny).status, Status::TooLarge);
}
TEST(Extract, DamagedPackagesNeverCrash) {
    std::mt19937 rng(2);
    for (const char* n : {"letter.docx", "table.xlsx", "slides.pptx"}) {
        const QByteArray good = data(n);
        for (int i = 0; i < 1500; ++i) {
            QByteArray b = good;
            if (i % 4 == 0) b.truncate(static_cast<qsizetype>(rng() % static_cast<unsigned>(b.size())));
            else for (unsigned k = 1 + rng() % 8; k--;) b[static_cast<qsizetype>(rng() % static_cast<unsigned>(b.size()))] = static_cast<char>(rng());
            extract::officeText(b, QString(n).section('.', 1), {});
        }
    }
}
TEST(Extract, PicturesAreScaledIntoTheBox) {
    auto p = extract::image(QStringLiteral(A2_TEST_DATA "/two_pages.pdf"), 300, 300, 1);
    ASSERT_EQ(p.status, Status::Ok);
    EXPECT_EQ(p.height, 300);
    EXPECT_EQ(p.pages, 2);
    EXPECT_EQ(p.pixels.size(), p.width * p.height * 4);
}
