#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "indexing/Scanner.h"
#include "parser/DocumentParser.h"
#include "parser/ParserRegistry.h"
#include "parser/Parsers.h"
#include "util/Text.h"
#include "util/Utf8.h"

namespace
{
const std::string kDir = std::string(SSE_TEST_DATA_DIR) + "/parsers/";

std::string readAll(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

ParsedContent parseFixture(const std::string& name)
{
    static const ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser(registry);
    return parser.parseBytes(readAll(kDir + name), kDir + name);
}

bool contains(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}
} // namespace

// ------------------------------------------------------------------ registry
TEST(ParserRegistry, MapsExtensionsCaseInsensitively)
{
    const ParserRegistry r = ParserRegistry::withDefaults();
    ASSERT_NE(r.find(".md"), nullptr);
    EXPECT_EQ(r.find(".MD"), r.find("md"));
    EXPECT_EQ(r.find(".md")->name(), "markdown");
    EXPECT_EQ(r.forPath("/a/b/File.HTML")->name(), "html");
    EXPECT_EQ(r.forPath("x.cpp")->name(), "source");
    EXPECT_EQ(r.forPath("x.docx")->name(), "docx");
    EXPECT_EQ(r.forPath("x.xyz"), nullptr);
    EXPECT_FALSE(r.isSupported("noext"));
#ifdef SSE_HAVE_PDFIUM
    EXPECT_EQ(r.forPath("x.pdf")->name(), "pdf");
#endif
}

TEST(ParserRegistry, CustomParserCanBeRegistered)
{
    struct Upper : IParser
    {
        std::string name() const override { return "upper"; }
        std::vector<std::string> extensions() const override { return {"UPR"}; }
        ParsedContent parse(const std::string& b, const std::string&) const override { return {b, "", ""}; }
    };
    ParserRegistry r;
    r.registerParser(std::make_shared<Upper>());
    ASSERT_NE(r.find(".upr"), nullptr);
    EXPECT_EQ(r.supportedExtensions(), std::vector<std::string>{".upr"});
}

// ------------------------------------------------------------------ plain text
TEST(PlainTextParser, NormalisesWhitespace)
{
    const auto pc = parseFixture("sample.txt");
    EXPECT_EQ(pc.text, "Semantic search finds documents by meaning.\n\nIt uses embeddings and vector indexes.");
}

TEST(PlainTextParser, RejectsEmptyWhitespaceAndBinary)
{
    EXPECT_THROW(parseFixture("empty.txt"), ParseError);
    EXPECT_THROW(parseFixture("whitespace_only.txt"), ParseError);
    try
    {
        parseFixture("binary.txt");
        FAIL() << "expected ParseError";
    }
    catch (const ParseError& e)
    {
        EXPECT_TRUE(contains(e.what(), "binary")) << e.what();
    }
}

TEST(PlainTextParser, DecodesLegacyEncodingAsCp1252)
{
    const auto pc = parseFixture("latin1.txt");
    EXPECT_TRUE(utf8::isValid(pc.text));
    EXPECT_EQ(pc.text, "caf\xC3\xA9 cr\xC3\xA8me \xE2\x80\x9Cquoted\xE2\x80\x9D");
}

// ------------------------------------------------------------------ markdown
TEST(MarkdownParser, StripsSyntaxAndKeepsText)
{
    const auto pc = parseFixture("sample.md");
    EXPECT_EQ(pc.title, "Front Matter Title");
    EXPECT_EQ(pc.author, "Jane Doe");
    const std::string& t = pc.text;
    EXPECT_TRUE(contains(t, "Getting Started"));
    EXPECT_FALSE(contains(t, "# Getting"));
    EXPECT_TRUE(contains(t, "This is bold, italic, struck and inline_code text with a link and diagram alt."));
    EXPECT_TRUE(contains(t, "snake_case_names"));
    EXPECT_TRUE(contains(t, "A quoted line."));
    EXPECT_TRUE(contains(t, "first item\nsecond item\nnumbered item"));
    EXPECT_TRUE(contains(t, "Name; Role\nAnn; Dev"));
    EXPECT_TRUE(contains(t, "def hello():"));
    EXPECT_TRUE(contains(t, "Escaped *stars* and & entity."));
    for (const char* gone : {"**", "](", "```", "https://example.com", "hidden comment", "title:", "|---", "> A"})
        EXPECT_FALSE(contains(t, gone)) << "should be stripped: " << gone;
}

TEST(MarkdownParser, TitleFromFirstH1WithoutFrontMatter)
{
    MarkdownParser p;
    const auto pc = p.parse("Intro text\n\n# Real Title #\n\nBody", "x.md");
    EXPECT_EQ(pc.title, "Real Title");
    EXPECT_EQ(pc.text, "Intro text\n\nReal Title\n\nBody");
}

// ------------------------------------------------------------------ CSV
TEST(CsvParser, ConvertsRowsToReadableText)
{
    const auto pc = parseFixture("sample.csv");
    EXPECT_EQ(pc.text, "Columns: name, city, notes.\n\n"
                       "name: Alice; city: Paris; notes: Likes \"quoted\" text, and commas.\n"
                       "name: Bob; city: Berlin; notes: Multi\nline note.\n"
                       "name: Carol; city: Tokyo.");
}

TEST(CsvParser, DetectsSemicolonDelimiter)
{
    const auto pc = parseFixture("semicolon.csv");
    EXPECT_EQ(pc.text, "Columns: id, score.\n\nid: 1; score: 9.5.\nid: 2; score: 7.25.");
}

TEST(CsvParser, NumericFirstRowIsNotAHeader)
{
    CsvParser p;
    const auto pc = p.parse("1,2\n3,4\n", "n.csv");
    EXPECT_EQ(pc.text, "1; 2.\n3; 4.");
}

TEST(CsvParser, UnterminatedQuoteIsLenient)
{
    CsvParser p;
    const auto pc = p.parse("a,b\n1,\"open quote never closed", "q.csv");
    EXPECT_TRUE(contains(pc.text, "b: open quote never closed"));
}

// ------------------------------------------------------------------ HTML
TEST(HtmlParser, StripsTagsScriptsStylesAndDecodesEntities)
{
    const auto pc = parseFixture("sample.html");
    EXPECT_EQ(pc.title, "Caf\xC3\xA9 & Bistro");
    const std::string& t = pc.text;
    EXPECT_TRUE(contains(t, "Menu"));
    EXPECT_TRUE(contains(t, "Fresh bread \xE2\x80\x94 baked daily. Price < \xE2\x82\xAC"
                            "5 & tax!"));
    EXPECT_TRUE(contains(t, "Coffee\nTea"));
    EXPECT_TRUE(contains(t, "Mon 8am"));
    EXPECT_TRUE(contains(t, "Math: 3 < 4 is true."));
    for (const char* gone : {"<", "color: red", "secret", "not text", "a comment", "Enable JavaScript", "DOCTYPE"})
    {
        if (std::string(gone) == "<") continue; // literal '<' is legitimately kept above
        EXPECT_FALSE(contains(t, gone)) << "should be stripped: " << gone;
    }
    EXPECT_FALSE(contains(t, "<p>"));
}

TEST(HtmlParser, HandlesTruncatedMarkup)
{
    HtmlParser p;
    EXPECT_EQ(p.parse("<p>Hello <b>world</b><scr", "t.html").text, "Hello world");
    EXPECT_EQ(p.parse("<p>a</p><script>never closed", "t.html").text, "a");
    EXPECT_THROW(p.parse("<html><script>x</script></html>", "t.html"), ParseError);
}

TEST(TextUtil, DecodesNumericAndNamedEntities)
{
    EXPECT_EQ(text::decodeEntities("&lt;a&gt; &#65;&#x42; &unknown; & &copy;"), "<a> AB &unknown; & \xC2\xA9");
    EXPECT_EQ(text::decodeEntities("&#xZZ; &#;"), "&#xZZ; &#;");
}

// ------------------------------------------------------------------ source code
TEST(SourceCodeParser, KeepsCodeAndAddsLanguageHeader)
{
    const auto cpp = parseFixture("sample.cpp");
    EXPECT_EQ(cpp.text.rfind("File: sample.cpp (C++ source)\n\n", 0), 0u);
    EXPECT_TRUE(contains(cpp.text, "double cosineSimilarity(const double* a"));
    EXPECT_TRUE(contains(cpp.text, "// Computes the cosine similarity"));

    EXPECT_EQ(parseFixture("sample.h").text.rfind("File: sample.h (C/C++ header source)", 0), 0u);
    EXPECT_TRUE(contains(parseFixture("sample.py").text, "(Python source)"));
    EXPECT_TRUE(contains(parseFixture("sample.py").text, "\"\"\"Split text into lowercase words.\"\"\""));
    EXPECT_TRUE(contains(parseFixture("sample.java").text, "(Java source)"));
    EXPECT_TRUE(contains(parseFixture("sample.js").text, "(JavaScript source)"));
}

// ------------------------------------------------------------------ DOCX
TEST(DocxParser, ExtractsParagraphsTablesAndMetadata)
{
    const auto pc = parseFixture("sample.docx");
    EXPECT_EQ(pc.title, "Q3 Report");
    EXPECT_EQ(pc.author, "Ada Lovelace");
    // The paragraph that only held deleted text becomes an empty paragraph (blank line).
    EXPECT_EQ(pc.text, "Quarterly Report\nRevenue grew twelve percent in the caf\xC3\xA9 segment.\n\nRegion North");
    EXPECT_FALSE(contains(pc.text, "deleted words"));
}

TEST(DocxParser, CorruptOrIncompleteArchivesThrow)
{
    EXPECT_THROW(parseFixture("corrupt.docx"), ParseError);
    EXPECT_THROW(parseFixture("missing_document.docx"), ParseError);
    DocxParser p;
    EXPECT_THROW(p.parse("not a zip at all", "x.docx"), ParseError);
}

// ------------------------------------------------------------------ PDF
#ifdef SSE_HAVE_PDFIUM
TEST(PdfParser, ExtractsTextFromAllPagesAndMetadata)
{
    const auto pc = parseFixture("sample.pdf");
    EXPECT_EQ(pc.title, "Search Notes");
    EXPECT_EQ(pc.author, "Grace Hopper");
    EXPECT_TRUE(contains(pc.text, "Vector databases store embeddings.")) << pc.text;
    EXPECT_TRUE(contains(pc.text, "FAISS supports inner product search.")) << pc.text;
    EXPECT_TRUE(contains(pc.text, "Second page mentions PostgreSQL.")) << pc.text;
}

TEST(PdfParser, CorruptPdfThrows)
{
    EXPECT_THROW(parseFixture("corrupt.pdf"), ParseError);
    EXPECT_THROW(parseFixture("not_really.pdf"), ParseError);
}
#endif

// ------------------------------------------------------------------ DocumentParser
TEST(DocumentParser, UnsupportedAndOversizedFilesThrowWithReason)
{
    const ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser(registry);
    try
    {
        parser.parse(kDir + "unknown.xyz");
        FAIL();
    }
    catch (const ParseError& e)
    {
        EXPECT_TRUE(contains(e.what(), "unsupported file type '.xyz'"));
    }
    DocumentParser tiny(registry, 10);
    try
    {
        tiny.parse(kDir + "sample.txt");
        FAIL();
    }
    catch (const ParseError& e)
    {
        EXPECT_TRUE(contains(e.what(), "too large"));
    }
    EXPECT_THROW(parser.parse(kDir + "does_not_exist.txt"), ParseError);
}

TEST(DocumentParser, ScanAndParseSkipsBadFilesWithReasons)
{
    const ParserRegistry registry = ParserRegistry::withDefaults();
    DocumentParser parser(registry);
    const ScanResult scan = scanDirectory(kDir, registry);
    EXPECT_GE(scan.unsupported, 1); // unknown.xyz is never handed to a parser
    std::map<std::string, ParsedContent> ok;
    std::map<std::string, std::string> skipped;
    for (const auto& f : scan.files)
    {
        const std::string name = std::filesystem::path(f.path).filename().string();
        try
        {
            ok[name] = parser.parse(f.path);
        }
        catch (const ParseError& e)
        {
            skipped[name] = e.what();
        }
    }
    EXPECT_TRUE(ok.count("sample.md"));
    EXPECT_TRUE(ok.count("sample.docx"));
    EXPECT_TRUE(ok.count("sample.csv"));
    EXPECT_TRUE(skipped.count("binary.txt"));
    EXPECT_TRUE(skipped.count("corrupt.docx"));
    EXPECT_TRUE(skipped.count("empty.txt"));
    EXPECT_FALSE(ok.count("unknown.xyz") || skipped.count("unknown.xyz"));
    for (const auto& [name, reason] : skipped) EXPECT_FALSE(reason.empty()) << name;
    ASSERT_TRUE(ok.count("sample.docx"));
    EXPECT_EQ(ok["sample.docx"].title, "Q3 Report");
    EXPECT_EQ(ok["sample.docx"].author, "Ada Lovelace");
}
