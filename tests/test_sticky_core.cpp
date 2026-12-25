#include "livepin/core/annotation_model.h"
#include "livepin/core/ocr_preprocess.h"
#include "livepin/core/ppocr_postprocess.h"
#include "livepin/core/recent_captures.h"
#include "livepin/core/sticky_model.h"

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

void TestVectorAnnotationModelAndUndoRedo() {
    // 1. Arrow geometry returns 7-vertex polygon with exact tip at end point
    const auto empty_arrow = livepin::ComputeTaperedArrowPolygon({10.0f, 10.0f}, {11.0f, 11.0f}, 4.0f);
    LP_EXPECT_TRUE(empty_arrow.empty());
    const auto arrow = livepin::ComputeTaperedArrowPolygon({10.0f, 20.0f}, {110.0f, 20.0f}, 4.0f);
    LP_EXPECT_EQ(arrow.size(), static_cast<size_t>(7));
    LP_EXPECT_TRUE(arrow[3].x > 109.9f && arrow[3].x < 110.1f);
    LP_EXPECT_TRUE(arrow[3].y > 19.9f && arrow[3].y < 20.1f);

    // 2. Brush decimation skips sub-pixel jitter and records real movement
    std::vector<livepin::AnnotationPoint> pts;
    LP_EXPECT_TRUE(livepin::AppendBrushPointDecimated(pts, {10.0f, 10.0f}, 2.0f));
    LP_EXPECT_FALSE(livepin::AppendBrushPointDecimated(pts, {10.5f, 10.5f}, 2.0f));
    LP_EXPECT_TRUE(livepin::AppendBrushPointDecimated(pts, {15.0f, 10.0f}, 2.0f));
    LP_EXPECT_EQ(pts.size(), static_cast<size_t>(2));

    // 3. AnnotationDocument draft/commit/undo/redo lifecycle
    livepin::AnnotationDocument doc;
    LP_EXPECT_TRUE(doc.Empty());
    LP_EXPECT_FALSE(doc.CanUndo());

    livepin::AnnotationItem rect{};
    rect.tool = livepin::AnnotationTool::kRect;
    rect.start = {10.0f, 10.0f};
    rect.end = {10.0f, 10.0f};
    doc.BeginDraft(rect);
    LP_EXPECT_FALSE(doc.CommitDraft());  // zero-size rect rejected

    doc.BeginDraft(rect);
    doc.UpdateDraftEnd({80.0f, 50.0f});
    LP_EXPECT_TRUE(doc.CommitDraft());
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(1));

    livepin::AnnotationItem txt{};
    txt.tool = livepin::AnnotationTool::kText;
    txt.start = {20.0f, 30.0f};
    txt.text = "重点标注";
    doc.AddItem(std::move(txt));
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(2));

    LP_EXPECT_TRUE(doc.Undo());
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(1));
    LP_EXPECT_TRUE(doc.CanRedo());
    LP_EXPECT_TRUE(doc.Redo());
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(2));
    LP_EXPECT_EQ(doc.Items()[1].text, std::string("重点标注"));

    // 3b. Text annotation hit-testing, in-place re-editing, and empty-text removal
    LP_EXPECT_EQ(livepin::HitTestTextAnnotation(doc.Items(), 28.0f, 38.0f), 1);
    LP_EXPECT_EQ(livepin::HitTestTextAnnotation(doc.Items(), 200.0f, 200.0f), -1);
    LP_EXPECT_TRUE(doc.UpdateItemText(1u, "修改后文字"));
    LP_EXPECT_EQ(doc.Items()[1].text, std::string("修改后文字"));
    LP_EXPECT_FALSE(doc.UpdateItemText(0u, "not text"));
    LP_EXPECT_FALSE(doc.UpdateItemText(1u, ""));
    LP_EXPECT_TRUE(doc.RemoveItemAt(1u));
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(1));
    // Re-add text item so subsequent item count assertions stay unchanged
    livepin::AnnotationItem txt2{};
    txt2.tool = livepin::AnnotationTool::kText;
    txt2.start = {20.0f, 30.0f};
    txt2.text = "重点标注";
    doc.AddItem(std::move(txt2));

    // 4. Mosaic & Opaque Redact annotations + deterministic pixel baking tests
    livepin::AnnotationItem mosaic{};
    mosaic.tool = livepin::AnnotationTool::kMosaic;
    mosaic.start = {8.0f, 8.0f};
    mosaic.end = {24.0f, 24.0f};
    mosaic.stroke_width = static_cast<float>(livepin::MosaicBlockSizeForPreset(0));  // 8px block
    doc.BeginDraft(mosaic);
    LP_EXPECT_TRUE(doc.CommitDraft());

    livepin::AnnotationItem redact{};
    redact.tool = livepin::AnnotationTool::kRedact;
    redact.color = livepin::AnnotationColor{17, 24, 39, 255};
    redact.start = {0.0f, 0.0f};
    redact.end = {8.0f, 8.0f};
    doc.BeginDraft(redact);
    LP_EXPECT_TRUE(doc.CommitDraft());
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(4));
    LP_EXPECT_TRUE(doc.Undo());
    LP_EXPECT_EQ(doc.Items().size(), static_cast<size_t>(3));
    LP_EXPECT_TRUE(doc.Redo());

    // Build 32x32 checkerboard BGRA image (alternating 0 and 200 -> average = 100)
    const int32_t W = 32, H = 32;
    std::vector<uint8_t> buf(static_cast<size_t>(W) * static_cast<size_t>(H) * 4u, 0u);
    for (int32_t y = 0; y < H; ++y) {
        for (int32_t x = 0; x < W; ++x) {
            const uint8_t v = (((x + y) & 1) == 0) ? 0u : 200u;
            uint8_t* p = &buf[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 4u];
            p[0] = v; p[1] = v; p[2] = v; p[3] = 255u;
        }
    }
    livepin::ApplyMosaicRectToBgra(buf.data(), W, H, W * 4, {8.0f, 8.0f}, {24.0f, 24.0f}, 8);
    // Inside [8..24) x [8..24), every pixel must be uniformly averaged to 100
    const uint8_t* m0 = &buf[(10u * 32u + 10u) * 4u];
    const uint8_t* m1 = &buf[(10u * 32u + 11u) * 4u];
    LP_EXPECT_EQ(m0[0], static_cast<uint8_t>(100));
    LP_EXPECT_EQ(m1[0], static_cast<uint8_t>(100));
    LP_EXPECT_EQ(m0[3], static_cast<uint8_t>(255));
    // Outside mosaic rect remains original checkerboard (0 vs 200)
    LP_EXPECT_EQ(buf[(2u * 32u + 2u) * 4u], static_cast<uint8_t>(0));
    LP_EXPECT_EQ(buf[(2u * 32u + 3u) * 4u], static_cast<uint8_t>(200));

    // Opaque redaction replaces [0..8) x [0..8) with exact RGB(17, 24, 39)
    livepin::ApplyRedactRectToBgra(buf.data(), W, H, W * 4, {0.0f, 0.0f}, {8.0f, 8.0f}, {17, 24, 39, 255});
    const uint8_t* r0 = &buf[(3u * 32u + 4u) * 4u];
    LP_EXPECT_EQ(r0[0], static_cast<uint8_t>(39));   // B
    LP_EXPECT_EQ(r0[1], static_cast<uint8_t>(24));   // G
    LP_EXPECT_EQ(r0[2], static_cast<uint8_t>(17));   // R
    LP_EXPECT_EQ(r0[3], static_cast<uint8_t>(255));  // A
}

void TestRecentCaptureStoreBudgetsAndEviction() {
    // 1. Item-count cap (max 3 items, generous byte budget)
    livepin::RecentCaptureStore store(3u, 1024u * 1024u);
    LP_EXPECT_TRUE(store.Empty());
    LP_EXPECT_EQ(store.TotalBytes(), static_cast<size_t>(0));

    auto make_buf = [](int32_t w, int32_t h, uint8_t v) {
        return std::vector<uint8_t>(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u, v);
    };
    const uint32_t id1 = store.Push("10:00:01", "复制", {0, 0, 10, 10}, 10, 10, make_buf(10, 10, 10u));
    const uint32_t id2 = store.Push("10:00:02", "贴纸", {0, 0, 10, 10}, 10, 10, make_buf(10, 10, 20u));
    const uint32_t id3 = store.Push("10:00:03", "保存", {0, 0, 10, 10}, 10, 10, make_buf(10, 10, 30u));
    const uint32_t id4 = store.Push("10:00:04", "画中画", {0, 0, 10, 10}, 10, 10, make_buf(10, 10, 40u));

    LP_EXPECT_EQ(store.Count(), static_cast<size_t>(3));
    LP_EXPECT_TRUE(store.FindById(id1) == nullptr);  // oldest evicted
    LP_EXPECT_TRUE(store.FindById(id2) != nullptr);
    LP_EXPECT_TRUE(store.FindById(id3) != nullptr);
    LP_EXPECT_TRUE(store.Latest() != nullptr && store.Latest()->id == id4);
    LP_EXPECT_EQ(store.TotalBytes(), static_cast<size_t>(3u * 10u * 10u * 4u));

    // 2. Byte-budget cap (max 10 items, 1024 bytes -> each 16x8 image is 512 bytes, so max 2 fit!)
    livepin::RecentCaptureStore byte_store(10u, 1024u);
    const uint32_t b1 = byte_store.Push("11:00:01", "复制", {0, 0, 16, 8}, 16, 8, make_buf(16, 8, 1u));
    const uint32_t b2 = byte_store.Push("11:00:02", "复制", {0, 0, 16, 8}, 16, 8, make_buf(16, 8, 2u));
    const uint32_t b3 = byte_store.Push("11:00:03", "复制", {0, 0, 16, 8}, 16, 8, make_buf(16, 8, 3u));
    LP_EXPECT_EQ(byte_store.Count(), static_cast<size_t>(2));
    LP_EXPECT_EQ(byte_store.TotalBytes(), static_cast<size_t>(1024));
    LP_EXPECT_TRUE(byte_store.FindById(b1) == nullptr);
    LP_EXPECT_TRUE(byte_store.FindById(b2) != nullptr);
    LP_EXPECT_TRUE(byte_store.FindById(b3) != nullptr);

    // 3. Disabling immediately clears and rejects future pushes
    byte_store.SetEnabled(false);
    LP_EXPECT_TRUE(byte_store.Empty());
    LP_EXPECT_EQ(byte_store.TotalBytes(), static_cast<size_t>(0));
    LP_EXPECT_EQ(byte_store.Push("11:00:04", "复制", {0, 0, 16, 8}, 16, 8, make_buf(16, 8, 4u)), 0u);
    LP_EXPECT_TRUE(byte_store.Empty());

    // 4. Oversized single capture (> byte budget) still retains the newest capture safely
    livepin::RecentCaptureStore tight_store(10u, 1024u);
    const uint32_t big_id = tight_store.Push("11:05:00", "贴纸", {0, 0, 32, 32}, 32, 32, make_buf(32, 32, 99u));
    LP_EXPECT_TRUE(big_id != 0u);
    LP_EXPECT_EQ(tight_store.Count(), static_cast<size_t>(1));
    LP_EXPECT_EQ(tight_store.TotalBytes(), static_cast<size_t>(32u * 32u * 4u));
}

void TestPrivacyRedactionAndHistorySync() {
    // 1. Privacy tool classification & AnnotationDocument::HasPrivacyAnnotations tracking
    LP_EXPECT_TRUE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kMosaic));
    LP_EXPECT_TRUE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kRedact));
    LP_EXPECT_FALSE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kRect));
    LP_EXPECT_FALSE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kArrow));
    LP_EXPECT_FALSE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kBrush));
    LP_EXPECT_FALSE(livepin::IsPrivacyAnnotationTool(livepin::AnnotationTool::kText));

    livepin::AnnotationDocument doc;
    LP_EXPECT_FALSE(doc.HasPrivacyAnnotations());

    livepin::AnnotationItem rect{};
    rect.tool = livepin::AnnotationTool::kRect;
    rect.start = {0.0f, 0.0f};
    rect.end = {20.0f, 20.0f};
    doc.AddItem(rect);
    LP_EXPECT_FALSE(doc.HasPrivacyAnnotations());

    livepin::AnnotationItem redact{};
    redact.tool = livepin::AnnotationTool::kRedact;
    redact.color = livepin::AnnotationColor{17, 24, 39, 255};
    redact.start = {4.0f, 4.0f};
    redact.end = {16.0f, 16.0f};
    doc.AddItem(redact);
    LP_EXPECT_TRUE(doc.HasPrivacyAnnotations());

    LP_EXPECT_TRUE(doc.Undo());
    LP_EXPECT_FALSE(doc.HasPrivacyAnnotations());
    LP_EXPECT_TRUE(doc.Redo());
    LP_EXPECT_TRUE(doc.HasPrivacyAnnotations());

    // 2. ApplyPrivacyAnnotationsToBgra redacts sensitive pixels & syncs into RecentCaptureStore
    const int32_t W = 24, H = 24;
    std::vector<uint8_t> raw_img(static_cast<size_t>(W) * static_cast<size_t>(H) * 4u, 250u);
    livepin::RecentCaptureStore store(5u, 1024u * 1024u);
    const uint32_t cid = store.Push("12:00:00", "贴纸", {0, 0, W, H}, W, H, raw_img);
    LP_EXPECT_TRUE(cid != 0u);

    std::vector<uint8_t> masked = raw_img;
    livepin::ApplyPrivacyAnnotationsToBgra(masked.data(), W, H, W * 4, doc.Items());
    LP_EXPECT_TRUE(store.UpdatePixelsById(cid, W, H, std::move(masked)));
    LP_EXPECT_EQ(store.TotalBytes(), static_cast<size_t>(W) * static_cast<size_t>(H) * 4u);

    // Restoring from history must see redacted RGB(17, 24, 39) inside [4..16), original 250 outside
    const livepin::RecentCaptureItem* restored = store.FindById(cid);
    LP_EXPECT_TRUE(restored != nullptr);
    if (restored != nullptr) {
        const uint8_t* inside = &restored->bgra_pixels[(10u * static_cast<size_t>(W) + 10u) * 4u];
        LP_EXPECT_EQ(inside[0], static_cast<uint8_t>(39));
        LP_EXPECT_EQ(inside[1], static_cast<uint8_t>(24));
        LP_EXPECT_EQ(inside[2], static_cast<uint8_t>(17));
        LP_EXPECT_EQ(inside[3], static_cast<uint8_t>(255));

        const uint8_t* outside = &restored->bgra_pixels[(1u * static_cast<size_t>(W) + 1u) * 4u];
        LP_EXPECT_EQ(outside[0], static_cast<uint8_t>(250));
    }

    // Invalid id / undersized buffer updates fail safely without corrupting TotalBytes
    LP_EXPECT_FALSE(store.UpdatePixelsById(99999u, W, H, raw_img));
    LP_EXPECT_FALSE(store.UpdatePixelsById(cid, W, H, std::vector<uint8_t>(4u, 0u)));
    LP_EXPECT_EQ(store.TotalBytes(), static_cast<size_t>(W) * static_cast<size_t>(H) * 4u);
}

void TestAnchoredStickyToolbarPlacement() {
    const livepin::PhysicalRect wa{0, 0, 1920, 1040};
    const int32_t pad = 2;
    const int32_t min_w = 104;
    const int32_t tb_h = 34;

    // 1. Idle (toolbar hidden): exact pure-image bounds, zero toolbar padding
    const livepin::PhysicalRect mid_img{400, 300, 240, 160};
    const auto hidden = livepin::ComputeAnchoredStickyPlacement(mid_img, wa, pad, min_w, tb_h, 0, false);
    LP_EXPECT_FALSE(hidden.toolbar_above);
    LP_EXPECT_EQ(hidden.window_bounds.x, 398);
    LP_EXPECT_EQ(hidden.window_bounds.y, 298);
    LP_EXPECT_EQ(hidden.window_bounds.width, 244);
    LP_EXPECT_EQ(hidden.window_bounds.height, 164);
    LP_EXPECT_EQ(hidden.window_bounds.x + hidden.image_offset_x, mid_img.x);
    LP_EXPECT_EQ(hidden.window_bounds.y + hidden.image_offset_y, mid_img.y);

    // 2. Hover in middle of screen: expands downward, image screen origin stays 100% locked
    const auto shown_below = livepin::ComputeAnchoredStickyPlacement(mid_img, wa, pad, min_w, tb_h, 0, true);
    LP_EXPECT_FALSE(shown_below.toolbar_above);
    LP_EXPECT_EQ(shown_below.window_bounds.x, 398);
    LP_EXPECT_EQ(shown_below.window_bounds.y, 298);
    LP_EXPECT_EQ(shown_below.window_bounds.width, 244);
    LP_EXPECT_EQ(shown_below.window_bounds.height, 164 + tb_h);
    LP_EXPECT_EQ(shown_below.window_bounds.x + shown_below.image_offset_x, mid_img.x);
    LP_EXPECT_EQ(shown_below.window_bounds.y + shown_below.image_offset_y, mid_img.y);

    // 3. Hover near bottom taskbar edge: automatically flips toolbar ABOVE image, image screen origin stays 100% locked
    const livepin::PhysicalRect bottom_img{400, 860, 240, 170};  // Bottom = 1030, only 8px below
    const auto shown_above = livepin::ComputeAnchoredStickyPlacement(bottom_img, wa, pad, min_w, tb_h, 28, true);
    LP_EXPECT_TRUE(shown_above.toolbar_above);
    LP_EXPECT_EQ(shown_above.window_bounds.height, 174 + tb_h + 28);
    LP_EXPECT_EQ(shown_above.window_bounds.Bottom(), bottom_img.Bottom() + pad);
    LP_EXPECT_EQ(shown_above.window_bounds.x + shown_above.image_offset_x, bottom_img.x);
    LP_EXPECT_EQ(shown_above.window_bounds.y + shown_above.image_offset_y, bottom_img.y);

    // 4. Tiny narrow screenshot (< min_w) keeps exact small bounds when hidden and centers cleanly when shown
    const livepin::PhysicalRect tiny_img{500, 300, 48, 36};
    const auto tiny_hidden = livepin::ComputeAnchoredStickyPlacement(tiny_img, wa, pad, min_w, tb_h, 0, false);
    LP_EXPECT_EQ(tiny_hidden.window_bounds.width, 52);
    LP_EXPECT_EQ(tiny_hidden.window_bounds.height, 40);
    const auto tiny_shown = livepin::ComputeAnchoredStickyPlacement(tiny_img, wa, pad, min_w, tb_h, 0, true);
    LP_EXPECT_EQ(tiny_shown.window_bounds.width, min_w);
    LP_EXPECT_EQ(tiny_shown.window_bounds.x + tiny_shown.image_offset_x, tiny_img.x);
    LP_EXPECT_EQ(tiny_shown.window_bounds.y + tiny_shown.image_offset_y, tiny_img.y);
}

}  // namespace

int main() {
    TestTextSelectionAndSmartParagraphMerge();
    TestBackgroundColorAndContrastSampling();
    TestOcrPreprocessAndDualLanguageFusion();
    TestPpOcrPostProcessAndCtcDecoder();
    TestVectorAnnotationModelAndUndoRedo();
    TestRecentCaptureStoreBudgetsAndEviction();
    TestPrivacyRedactionAndHistorySync();
    TestAnchoredStickyToolbarPlacement();
    return livepin_test::FinalizeSuite("test_sticky_core");
}
