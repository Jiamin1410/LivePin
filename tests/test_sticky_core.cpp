#include "livepin/core/ocr_preprocess.h"
#include "livepin/core/ppocr_postprocess.h"
#include "livepin/core/sticky_model.h"
#include "livepin/core/table_reconstructor.h"
#include "livepin/core/translation_protocol.h"

#include <cstdint>
#include <string>
#include <vector>

#include "test_harness.h"

namespace {

void TestTextSelectionAndSmartParagraphMerge() {
    livepin::OcrDocument doc{};
    doc.image_width = 400;
    doc.image_height = 200;

    // Two wrapped English lines forming 1 paragraph + 1 separate Chinese line below
    livepin::OcrLine l1{};
    l1.text = "Hello world from";
    l1.bounds = {20, 20, 180, 22};
    l1.words = {
        {"Hello", {20, 20, 50, 22}},
        {"world", {78, 20, 55, 22}},
        {"from", {142, 20, 58, 22}}
    };

    livepin::OcrLine l2{};
    l2.text = "LivePin sticky.";
    l2.bounds = {22, 48, 150, 22};
    l2.words = {
        {"LivePin", {22, 48, 70, 22}},
        {"sticky.", {100, 48, 72, 22}}
    };

    livepin::OcrLine l3{};
    l3.text = "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C";  // 你好世界
    l3.bounds = {20, 110, 100, 24};

    doc.lines = {l3, l2, l1};  // intentionally unsorted
    livepin::NormalizeOcrDocument(doc);
    LP_EXPECT_EQ(doc.lines[0].text, std::string("Hello world from"));
    LP_EXPECT_EQ(doc.lines[1].text, std::string("LivePin sticky."));

    // Hover & drag selection across line 0 and line 1
    LP_EXPECT_TRUE(livepin::IsPointOverOcrText(doc, 85.0f, 30.0f));
    LP_EXPECT_FALSE(livepin::IsPointOverOcrText(doc, 380.0f, 180.0f));

    livepin::TextSelection sel{};
    sel.anchor = livepin::TextCaret{0, 6};   // "world from"
    sel.focus = livepin::TextCaret{1, 7};    // "LivePin"
    const std::string extracted = livepin::ExtractSelectedText(doc, sel);
    LP_EXPECT_EQ(extracted, std::string("world from\nLivePin"));

    const auto rects = livepin::ComputeSelectionHighlightRects(doc, sel);
    LP_EXPECT_EQ(rects.size(), static_cast<size_t>(2));
    LP_EXPECT_TRUE(rects[0].width > 50 && rects[1].width > 50);

    // Smart paragraph merging: l1 + l2 merged into 1 English sentence; l3 stays separate!
    const auto paras = livepin::MergeOcrLinesToParagraphs(doc);
    LP_EXPECT_EQ(paras.size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(paras[0].source_text, std::string("Hello world from LivePin sticky."));
    LP_EXPECT_EQ(paras[1].source_text, l3.text);
}

void TestBackgroundColorAndContrastSampling() {
    const int32_t w = 80, h = 60;
    std::vector<uint8_t> dark_bg(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (size_t i = 0; i < dark_bg.size(); i += 4u) {
        dark_bg[i + 0] = 35;  // B
        dark_bg[i + 1] = 26;  // G
        dark_bg[i + 2] = 20;  // R
        dark_bg[i + 3] = 255;
    }
    livepin::StickyRgb bg{}, fg{};
    livepin::SampleBoxBackgroundAndForeground(dark_bg.data(), w, h, w * 4, {15, 15, 40, 20}, &bg, &fg);
    LP_EXPECT_EQ(bg.r, static_cast<uint8_t>(20));
    LP_EXPECT_EQ(bg.g, static_cast<uint8_t>(26));
    LP_EXPECT_EQ(bg.b, static_cast<uint8_t>(35));
    LP_EXPECT_TRUE(fg.r > 200 && fg.g > 200 && fg.b > 200);  // light text on dark bg

    std::vector<uint8_t> light_bg(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 250);
    livepin::SampleBoxBackgroundAndForeground(light_bg.data(), w, h, w * 4, {15, 15, 40, 20}, &bg, &fg);
    LP_EXPECT_TRUE(bg.r >= 245 && fg.r < 40);  // dark text on light bg
}

void Test5x4TableReconstructionBorderlessAndBordered() {
    // PRD gate: 5 rows x 4 columns table reconstructed accurately for Excel (HTML+TSV) & Markdown!
    const char* data[5][4] = {
        {"Name", "Dept", "Q1", "Q2"},
        {"Alice", "Eng", "120", "145"},
        {"Bob", "Ops", "98", "110"},
        {"Carol", "PM", "130", "152"},
        {"Dave", "QA", "88", "95"}
    };

    livepin::OcrDocument doc{};
    doc.image_width = 440;
    doc.image_height = 220;
    for (int r = 0; r < 5; ++r) {
        livepin::OcrLine line{};
        line.bounds = {20, 16 + r * 38, 390, 22};
        for (int c = 0; c < 4; ++c) {
            if (c > 0) line.text += "   ";
            line.text += data[r][c];
            line.words.push_back(livepin::OcrWord{data[r][c], {20 + c * 105, 16 + r * 38, 55, 22}});
        }
        doc.lines.push_back(std::move(line));
    }

    // 1. Borderless OCR clustering reconstruction
    const auto grid = livepin::ReconstructTableFromOcr(doc);
    LP_EXPECT_EQ(grid.row_count, 5);
    LP_EXPECT_EQ(grid.col_count, 4);
    LP_EXPECT_EQ(grid.rows[0][0].text, std::string("Name"));
    LP_EXPECT_EQ(grid.rows[4][3].text, std::string("95"));

    const std::string tsv = livepin::FormatTableAsTsv(grid);
    LP_EXPECT_TRUE(tsv.find("Name\tDept\tQ1\tQ2\r\nAlice\tEng\t120\t145") != std::string::npos);

    const std::string html = livepin::FormatTableAsHtml(grid);
    LP_EXPECT_TRUE(html.find("<table><tr><td>Name</td><td>Dept</td><td>Q1</td><td>Q2</td></tr>") == 0);
    LP_EXPECT_TRUE(html.find("<td>95</td></tr></table>") != std::string::npos);

    const std::string md = livepin::FormatTableAsMarkdown(grid);
    LP_EXPECT_TRUE(md.find("| Name | Dept | Q1 | Q2 |\n| --- | --- | --- | --- |\n| Alice | Eng | 120 | 145 |") == 0);

    // 2. Bordered image with drawn grid lines
    const int32_t w = 440, h = 220;
    std::vector<uint8_t> img(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, 255);
    auto draw_h = [&](int y) {
        for (int x = 10; x < 430; ++x) {
            const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            img[o + 0] = img[o + 1] = img[o + 2] = 60;
        }
    };
    auto draw_v = [&](int x) {
        for (int y = 8; y < 208; ++y) {
            const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4u;
            img[o + 0] = img[o + 1] = img[o + 2] = 60;
        }
    };
    for (int r = 0; r <= 5; ++r) draw_h(8 + r * 38);
    for (int c = 0; c <= 4; ++c) draw_v(10 + c * 105);

    const auto bordered = livepin::ReconstructTableFromOcr(doc, img.data(), w, h, w * 4);
    LP_EXPECT_TRUE(bordered.detected_grid_lines);
    LP_EXPECT_EQ(bordered.row_count, 5);
    LP_EXPECT_EQ(bordered.col_count, 4);
    LP_EXPECT_EQ(bordered.rows[3][2].text, std::string("130"));
}

void TestTranslationProtocolAndUrlParser() {
    auto u1 = livepin::ParseHttpUrl("https://api.deepseek.com/v1/chat/completions");
    LP_EXPECT_TRUE(u1.ok());
    LP_EXPECT_TRUE(u1.value().is_https);
    LP_EXPECT_EQ(u1.value().host, std::string("api.deepseek.com"));
    LP_EXPECT_EQ(u1.value().port, static_cast<uint16_t>(443));
    LP_EXPECT_EQ(u1.value().path_and_query, std::string("/v1/chat/completions"));
    LP_EXPECT_FALSE(u1.value().IsLocalhost());

    auto u2 = livepin::ParseHttpUrl("http://localhost:11434/api/chat");
    LP_EXPECT_TRUE(u2.ok());
    LP_EXPECT_FALSE(u2.value().is_https);
    LP_EXPECT_EQ(u2.value().port, static_cast<uint16_t>(11434));
    LP_EXPECT_TRUE(u2.value().IsLocalhost());

    const std::string req = livepin::BuildTranslationRequestJson("gpt-4o-mini", "zh-CN", {"Hello", "Save file"});
    LP_EXPECT_TRUE(req.find("\"gpt-4o-mini\"") != std::string::npos);
    LP_EXPECT_TRUE(req.find("Save file") != std::string::npos);

    // OpenAI response format (with accidental markdown code fences)
    const char* openai_resp =
        R"({"choices":[{"message":{"role":"assistant","content":"```json\n[\"你好\",\"保存文件\"]\n```"}}]})";
    auto r1 = livepin::ParseTranslationResponseJson(openai_resp, 2);
    LP_EXPECT_TRUE(r1.ok());
    LP_EXPECT_EQ(r1.value().size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(r1.value()[0], std::string("你好"));
    LP_EXPECT_EQ(r1.value()[1], std::string("保存文件"));

    // Ollama response format
    const char* ollama_resp = R"({"message":{"role":"assistant","content":"[\"确认\",\"取消\"]"}})";
    auto r2 = livepin::ParseTranslationResponseJson(ollama_resp, 2);
    LP_EXPECT_TRUE(r2.ok());
    LP_EXPECT_EQ(r2.value()[1], std::string("取消"));
}

void TestOcrPreprocessAndDualLanguageFusion() {
    // 1. Dark-mode image triggers automatic luminance inversion + upscaling + border padding
    std::vector<uint8_t> dark(100u * 40u * 4u, 24u);
    for (size_t i = 3; i < dark.size(); i += 4) dark[i] = 255u;
    for (int y = 10; y < 30; ++y) {
        for (int x = 10; x < 90; ++x) {
            uint8_t* p = &dark[(static_cast<size_t>(y) * 100u + static_cast<size_t>(x)) * 4u];
            p[0] = 230u; p[1] = 230u; p[2] = 230u; p[3] = 255u;
        }
    }
    const auto prep = livepin::PreprocessImageForOcr(dark.data(), 100, 40, 100 * 4);
    LP_EXPECT_TRUE(prep.inverted);
    LP_EXPECT_TRUE(prep.scale >= 2.0);
    LP_EXPECT_TRUE(prep.pad_x >= 16);
    LP_EXPECT_TRUE(prep.width > 200);
    // Reverse coordinate mapping stays strictly in original pixel bounds
    const auto mapped = livepin::MapPreprocessedRectToOriginal(
        static_cast<float>(prep.pad_x) + 10.0f * static_cast<float>(prep.scale),
        static_cast<float>(prep.pad_y) + 10.0f * static_cast<float>(prep.scale),
        80.0f * static_cast<float>(prep.scale),
        20.0f * static_cast<float>(prep.scale),
        prep, 100, 40);
    LP_EXPECT_EQ(mapped.x, 10);
    LP_EXPECT_EQ(mapped.y, 10);
    LP_EXPECT_EQ(mapped.width, 80);
    LP_EXPECT_EQ(mapped.height, 20);

    // 2. Dual-language fusion: upgrades pure English/code line, preserves Chinese line, no duplicates
    livepin::OcrDocument zh{};
    zh.lines.push_back({"H 刨 0 World!", {10, 10, 140, 20}, {}, 1.0f});
    zh.lines.push_back({"中文标题测试", {10, 40, 140, 20}, {}, 1.0f});
    livepin::OcrDocument en{};
    en.lines.push_back({"Hello World!", {10, 10, 140, 20}, {{"Hello", {10, 10, 60, 20}}, {"World!", {75, 10, 75, 20}}}, 1.0f});
    en.lines.push_back({"garbage", {10, 40, 140, 20}, {{"garbage", {10, 40, 140, 20}}}, 1.0f});

    LP_EXPECT_TRUE(livepin::ShouldConsultEnglishOcr(zh));
    livepin::FuseDualLanguageOcrDocuments(zh, en);
    LP_EXPECT_EQ(zh.lines.size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(zh.lines[0].text, std::string("Hello World!"));
    LP_EXPECT_EQ(zh.lines[1].text, std::string("中文标题测试"));
}

void TestPpOcrPostProcessAndCtcDecoder() {
    // 1. Dictionary parsing handles CRLF/LF + UTF-8 BOM + trailing space class
    const std::string raw = "\xEF\xBB\xBF\xE9\x93\xB6\r\n\xE8\xA1\x8C\nA\n";  // 银, 行, A
    const auto dict = livepin::ParsePpOcrDictionaryBytes(raw);
    LP_EXPECT_EQ(dict.size(), static_cast<size_t>(5));  // blank, 银, 行, A, " "
    LP_EXPECT_EQ(dict[0], std::string(""));
    LP_EXPECT_EQ(dict[1], std::string("银"));
    LP_EXPECT_EQ(dict[2], std::string("行"));
    LP_EXPECT_EQ(dict[4], std::string(" "));

    // 2. Det tensor prep produces 32-aligned dimensions and finite normalized floats
    std::vector<uint8_t> img(120u * 40u * 4u, 240u);
    const auto det = livepin::PreparePpOcrDetInput(img.data(), 120, 40, 120 * 4);
    LP_EXPECT_TRUE((det.tensor_w % 32) == 0 && (det.tensor_h % 32) == 0);
    LP_EXPECT_EQ(det.tensor_chw.size(), static_cast<size_t>(det.tensor_w) * static_cast<size_t>(det.tensor_h) * 3u);

    // 3. Connected-component DBNet box extraction maps unclipped box into original bounds
    std::vector<float> prob(static_cast<size_t>(det.tensor_w) * static_cast<size_t>(det.tensor_h), 0.0f);
    for (int y = 30; y < 44; ++y) {
        for (int x = 35; x < 120; ++x) {
            if (x < det.scaled_w && y < det.scaled_h) {
                prob[static_cast<size_t>(y) * static_cast<size_t>(det.tensor_w) + static_cast<size_t>(x)] = 0.92f;
            }
        }
    }
    const auto boxes = livepin::ExtractPpOcrDetBoxes(prob.data(), det, 120, 40);
    LP_EXPECT_EQ(boxes.size(), static_cast<size_t>(1));
    LP_EXPECT_TRUE(boxes[0].x >= 0 && boxes[0].Right() <= 120);
    LP_EXPECT_TRUE(boxes[0].y >= 0 && boxes[0].Bottom() <= 40);

    // 4. CTC greedy decoding collapses repeats, skips blank 0, and maps word X bounds
    // Sequence: [0, 1(银), 1(银), 0, 2(行), 4(' '), 3(A)]
    const int32_t T = 7, C = 5;
    std::vector<float> logits(static_cast<size_t>(T * C), 0.01f);
    const int seq[7] = {0, 1, 1, 0, 2, 4, 3};
    for (int t = 0; t < T; ++t) logits[static_cast<size_t>(t * C + seq[t])] = 0.95f;
    const auto dec = livepin::DecodePpOcrCtcGreedy(logits.data(), T, C, dict, livepin::PhysicalRect{10, 5, 70, 20});
    LP_EXPECT_EQ(dec.text, std::string("银行 A"));
    LP_EXPECT_EQ(dec.words.size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(dec.words[0].text, std::string("银行"));
    LP_EXPECT_EQ(dec.words[1].text, std::string("A"));
    LP_EXPECT_TRUE(dec.confidence > 0.9f);
}

}  // namespace

int main() {
    TestTextSelectionAndSmartParagraphMerge();
    TestBackgroundColorAndContrastSampling();
    Test5x4TableReconstructionBorderlessAndBordered();
    TestTranslationProtocolAndUrlParser();
    TestOcrPreprocessAndDualLanguageFusion();
    TestPpOcrPostProcessAndCtcDecoder();
    return livepin_test::FinalizeSuite("test_sticky_core");
}
