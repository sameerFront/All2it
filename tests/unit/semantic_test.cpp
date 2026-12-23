// With A2_MODEL set to a folder with the language model, also checks tokens and search quality in English and Arabic.
#include <gtest/gtest.h>
#include <QFile>
#include <QList>
#include <algorithm>
#include "semantic/embedder.h"
#include "semantic/semantic_index.h"
#include "semantic/unigram_tokenizer.h"
#include "test_util.h"
using namespace a2;
using namespace a2::test;

TEST(Passages, CutsAtSensiblePlaces) {
    std::string t;
    for (int i = 0; i < 200; ++i) t += "Sentence number " + std::to_string(i) + " is here. ";
    const auto p = SemanticIndex::passages(t, 300, 100);
    std::string all;
    for (const auto& x : p) { EXPECT_LE(x.size(), 300u); EXPECT_TRUE(x.ends_with(". ") || &x == &p.back()) << x; all += x; }
    EXPECT_EQ(all, t);
    EXPECT_EQ(SemanticIndex::passages(std::string(5000, 'x'), 300, 4).size(), 4u);
    EXPECT_TRUE(SemanticIndex::passages(" \n ").empty());
    std::string arabic;
    for (int i = 0; i < 400; ++i) arabic += "م";
    for (const auto& x : SemanticIndex::passages(arabic, 101)) EXPECT_EQ(x.size() % 2, 0u);  // no half characters
}

class Model : public ::testing::Test {
protected:
    void SetUp() override { folder = qEnvironmentVariable("A2_MODEL"); if (folder.isEmpty()) GTEST_SKIP() << "A2_MODEL is not set"; }
    QString folder;
};
TEST_F(Model, TokensMatchTheReferenceImplementation) {
    QFile f(folder + "/tokenizer.json");
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    semantic::UnigramTokenizer t;
    QString error;
    ASSERT_TRUE(t.load(f.readAll(), &error)) << error.toStdString();
    using V = std::vector<std::int64_t>;
    // Reference values come from the Hugging Face tokenizers library through tests/data/make_tokens.py.
    QFile ref(QStringLiteral(A2_TEST_DATA "/tokens.txt"));
    ASSERT_TRUE(ref.open(QIODevice::ReadOnly));
    int n = 0;
    for (const QByteArray& line : ref.readAll().split('\n')) {
        const auto tab = line.indexOf('\t');
        if (tab < 0) continue;
        V want;
        for (const auto& x : line.left(tab).split(' ')) want.push_back(x.toLongLong());
        EXPECT_EQ(t.encode(QString::fromUtf8(line.mid(tab + 1)), 320), want) << line.mid(tab + 1).toStdString();
        ++n;
    }
    EXPECT_GT(n, 10);
}
TEST_F(Model, FindsDocumentsByMeaningInEnglishAndArabic) {
    const std::vector<std::pair<const char*, const char*>> docs{
        {"rental", "This lease agreement is made between the landlord and the tenant for the apartment at 12 Elm Street. The tenant shall pay 900 euros per month."},
        {"payment", "class CheckoutService { charge(card, amount) { return this.gateway.createTransaction(card.token, amount, 'USD'); } refund(id) { } }"},
        {"invoices", "Customer billing overview: invoice 1041 to Acme Ltd, amount due 2,300, invoice 1042 to Globex, paid on 3 March."},
        {"salaries", "Payroll March. Employee, gross wage, tax, net pay. Anna 4,200. Omar 3,900. Lina 4,650."},
        {"recipe", "Lentil soup: fry onions and garlic, add red lentils, cumin and water, and simmer for 25 minutes."},
        {"trip", "Flight to Istanbul on Friday at 9:40, hotel near the Galata tower, return on Tuesday evening."},
        {"contract_ar", "عقد إيجار شقة سكنية بين المؤجر والمستأجر، مدة العقد سنة واحدة والإيجار الشهري ثلاثة آلاف ريال."},
        {"health_ar", "تقرير طبي: يعاني المريض من ارتفاع ضغط الدم وينصح بتقليل الملح وممارسة الرياضة."},
        {"school_ar", "جدول الامتحانات النهائية للصف الثالث: الرياضيات يوم الأحد والعلوم يوم الثلاثاء."},
        {"meeting", "Minutes: the team agreed to move the product launch to September and hire two testers."}};
    struct Q { const char* text; std::vector<const char*> wanted; };
    const std::vector<Q> questions{
        {"Find the rental agreement document", {"rental", "contract_ar"}}, {"code responsible for payment processing", {"payment"}}, {"documents about customer invoices", {"invoices"}},
        {"files related to employee salaries", {"salaries"}}, {"how to cook something with lentils", {"recipe"}}, {"travel plans", {"trip"}}, {"what did we decide about the release date", {"meeting"}},
        {"عقد الإيجار", {"contract_ar", "rental"}}, {"رواتب الموظفين", {"salaries"}}, {"نتائج الفحص الطبي", {"health_ar"}}, {"متى الاختبارات في المدرسة", {"school_ar"}}, {"وصفة طعام", {"recipe"}}};
    QString error;
    const auto model = semantic::Embedder::open(folder, 2, &error);
    ASSERT_TRUE(model) << error.toStdString();
    std::vector<semantic::Vector> v(docs.size());
    for (std::size_t i = 0; i < docs.size(); ++i) ASSERT_TRUE(model->embed(QString::fromUtf8(docs[i].second), false, v[i]));
    int first = 0, top3 = 0;
    for (const auto& q : questions) {
        semantic::Vector x;
        const auto t0 = std::chrono::steady_clock::now();
        ASSERT_TRUE(model->embed(QString::fromUtf8(q.text), true, x));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::vector<std::pair<double, const char*>> s;
        for (std::size_t i = 0; i < docs.size(); ++i) { int d = 0; for (int k = 0; k < semantic::kDimensions; ++k) d += x[static_cast<std::size_t>(k)] * v[i][static_cast<std::size_t>(k)]; s.emplace_back(d / (semantic::kScale * semantic::kScale), docs[i].first); }
        std::sort(s.rbegin(), s.rend());
        const auto wanted = [&](const char* n) { return std::any_of(q.wanted.begin(), q.wanted.end(), [&](const char* w) { return std::string(w) == n; }); };
        first += wanted(s[0].second);
        top3 += wanted(s[0].second) || wanted(s[1].second) || wanted(s[2].second);
        std::printf("%-45s %s %.3f | %s %.3f | %s %.3f | last %.3f | %.1f ms\n", q.text, s[0].second, s[0].first, s[1].second, s[1].first, s[2].second, s[2].first, s.back().first, ms);
    }
    std::printf("right document first: %d of %zu, in the first three: %d\n", first, questions.size(), top3);
    EXPECT_GE(first, 9);
    EXPECT_GE(top3, 11);
}
TEST_F(Model, IndexFollowsTheContentStore) {
    TempDir d;
    auto store = ContentStore::open(d / L"c.db");
    ASSERT_TRUE(store);
    const auto doc = [](std::uint64_t id, std::uint32_t modified, std::string text) { ContentStore::Document x; x.volumeKey = "v"; x.fileId = id; x.modified = modified; x.text = std::move(text); return x; };
    store->write({doc(1, 5, "The tenant pays the landlord 900 euros of rent every month for the apartment."), doc(2, 5, "Fry the onions, add lentils and cumin, then simmer the soup."), doc(3, 5, "")});
    const std::atomic<bool> never{false};
    const auto best = [&](SemanticIndex& ix, const char* q) { const auto h = ix.search(q, never); return h.empty() ? 0 : h[0].fileId; };
    {
        SemanticIndex ix(*store, d / L"m.db", std::filesystem::path(folder.toStdU16String()));
        ix.setConfig({true, 100});
        ASSERT_TRUE(eventually([&] { return ix.status().documents == 3; }, std::chrono::seconds(120))) << ix.status().error;
        EXPECT_EQ(best(ix, "housing costs"), 1u);
        EXPECT_EQ(best(ix, "وصفة حساء"), 2u);
        store->write({doc(2, 9, "Minutes of the board meeting about the annual budget.")});  // changed
        store->remove({{"v", 1}});
        EXPECT_TRUE(eventually([&] { return best(ix, "a discussion about money") == 2 && best(ix, "housing costs") != 1; }, std::chrono::seconds(60)));
    }
    SemanticIndex again(*store, d / L"m.db", std::filesystem::path(folder.toStdU16String()));  // vectors are kept
    again.setConfig({true, 100});
    EXPECT_TRUE(eventually([&] { return again.status().documents == 2; }, std::chrono::seconds(10)));
}
