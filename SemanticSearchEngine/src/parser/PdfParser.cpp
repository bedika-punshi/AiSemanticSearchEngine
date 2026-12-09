#ifdef SSE_HAVE_PDFIUM

#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <fpdfview.h>

#include <mutex>
#include <vector>

#include "parser/Parsers.h"
#include "util/Text.h"
#include "util/Utf8.h"

namespace
{
// PDFium keeps global state and is not thread-safe: one global lock for all calls.
std::mutex& pdfiumMutex()
{
    static std::mutex m;
    return m;
}

void ensureInitialised()
{
    static std::once_flag once;
    std::call_once(once,
                   []
                   {
                       FPDF_LIBRARY_CONFIG cfg{};
                       cfg.version = 2;
                       FPDF_InitLibraryWithConfig(&cfg);
                   });
}

std::string metaText(FPDF_DOCUMENT doc, const char* tag)
{
    const unsigned long bytes = FPDF_GetMetaText(doc, tag, nullptr, 0);
    if (bytes <= 2) return "";
    std::vector<unsigned short> buf(bytes / 2 + 1, 0);
    FPDF_GetMetaText(doc, tag, buf.data(), bytes);
    return text::trim(utf8::fromUtf16le(buf.data(), buf.size()));
}

std::string describeError(unsigned long code)
{
    switch (code)
    {
        case FPDF_ERR_FILE: return "file not found or could not be opened";
        case FPDF_ERR_FORMAT: return "corrupt or not a PDF";
        case FPDF_ERR_PASSWORD: return "password-protected PDF";
        case FPDF_ERR_SECURITY: return "unsupported PDF security scheme";
        case FPDF_ERR_PAGE: return "page not found or content error";
        default: return "unknown PDFium error " + std::to_string(code);
    }
}
} // namespace

ParsedContent PdfParser::parse(const std::string& bytes, const std::string& fileName) const
{
    if (bytes.size() < 5 || bytes.compare(0, 5, "%PDF-") != 0)
        throw ParseError("missing %PDF- header (corrupt or not a PDF): " + fileName);

    std::lock_guard<std::mutex> lock(pdfiumMutex());
    ensureInitialised();

    FPDF_DOCUMENT doc = FPDF_LoadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (!doc) throw ParseError("PDF load failed: " + describeError(FPDF_GetLastError()));

    ParsedContent pc;
    std::string out;
    const int pages = FPDF_GetPageCount(doc);
    for (int p = 0; p < pages; ++p)
    {
        FPDF_PAGE page = FPDF_LoadPage(doc, p);
        if (!page) continue;
        FPDF_TEXTPAGE tp = FPDFText_LoadPage(page);
        if (tp)
        {
            const int chars = FPDFText_CountChars(tp);
            if (chars > 0)
            {
                std::vector<unsigned short> buf(static_cast<std::size_t>(chars) + 1, 0);
                const int written = FPDFText_GetText(tp, 0, chars, buf.data());
                if (written > 0) out += utf8::fromUtf16le(buf.data(), static_cast<std::size_t>(written));
            }
            FPDFText_ClosePage(tp);
        }
        FPDF_ClosePage(page);
        out += "\n\n";
    }
    pc.title = metaText(doc, "Title");
    pc.author = metaText(doc, "Author");
    FPDF_CloseDocument(doc);

    pc.text = text::normalizeWhitespace(out);
    if (pc.text.empty()) throw ParseError("no extractable text (image-only/scanned PDF?)");
    return pc;
}

#endif // SSE_HAVE_PDFIUM
