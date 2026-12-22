#ifndef LIVEPIN_CORE_ANNOTATION_MODEL_H_
#define LIVEPIN_CORE_ANNOTATION_MODEL_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace livepin {

enum class AnnotationTool : uint8_t {
    kNone = 0,
    kRect = 1,
    kArrow = 2,
    kBrush = 3,
    kText = 4,
    kMosaic = 5,
    kRedact = 6
};

struct AnnotationPoint {
    float x = 0.0f;
    float y = 0.0f;
};

struct AnnotationColor {
    uint8_t r = 239;
    uint8_t g = 68;
    uint8_t b = 68;
    uint8_t a = 255;
};

struct AnnotationItem {
    AnnotationTool tool = AnnotationTool::kNone;
    AnnotationColor color{239, 68, 68, 255};
    float stroke_width = 4.0f;            // Image-space pixels (2 / 4 / 7)
    AnnotationPoint start{};              // Used by kRect, kArrow, kText
    AnnotationPoint end{};                // Used by kRect, kArrow
    std::vector<AnnotationPoint> points;  // Used by kBrush
    std::string text;                     // UTF-8 text used by kText
    float font_size_px = 22.0f;           // Image-space font height for kText
};

// Standard 6-swatch Snipaste-inspired palette (Red, Yellow, Green, Blue, White, Black).
inline constexpr std::array<AnnotationColor, 6> kAnnotationPalette = {{
    {239, 68, 68, 255},   // Red
    {250, 204, 21, 255},  // Yellow
    {34, 197, 94, 255},   // Green
    {59, 130, 246, 255},  // Blue
    {255, 255, 255, 255}, // White
    {17, 24, 39, 255}     // Black
}};

// Returns 3 preset stroke widths (thin / medium / thick), text font sizes, and mosaic block sizes.
float AnnotationStrokeForPreset(int preset_index) noexcept;
float AnnotationFontSizeForPreset(int preset_index) noexcept;
int32_t MosaicBlockSizeForPreset(int preset_index) noexcept;

// Returns true for privacy-masking tools whose coverage must propagate to OCR and history.
bool IsPrivacyAnnotationTool(AnnotationTool tool) noexcept;

// Pure irreversible pixelation & solid opaque redaction filters operating on top-down 32-bit BGRA buffers.
void ApplyMosaicRectToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    AnnotationPoint start,
    AnnotationPoint end,
    int32_t block_size_px) noexcept;

void ApplyRedactRectToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    AnnotationPoint start,
    AnnotationPoint end,
    AnnotationColor color) noexcept;

// Applies all privacy annotations (kMosaic / kRedact) in order onto a top-down 32-bit BGRA buffer.
void ApplyPrivacyAnnotationsToBgra(
    uint8_t* bgra,
    int32_t width,
    int32_t height,
    int32_t stride_bytes,
    const std::vector<AnnotationItem>& items) noexcept;

// Computes a 7-vertex tapered vector arrow polygon (tail -> shaft -> head -> tip -> head -> shaft -> tail)
// in image-space coordinates. Returns empty vector if start and end are too close (< 4 px).
std::vector<AnnotationPoint> ComputeTaperedArrowPolygon(
    AnnotationPoint start,
    AnnotationPoint end,
    float stroke_width);

// Appends a freehand brush point if it is at least `min_dist_px` away from the previous point.
bool AppendBrushPointDecimated(
    std::vector<AnnotationPoint>& points,
    AnnotationPoint pt,
    float min_dist_px = 1.8f);

// Returns the topmost (most recently added) kText item index containing (img_x, img_y),
// or -1 if no text annotation is hit.
int HitTestTextAnnotation(
    const std::vector<AnnotationItem>& items,
    float img_x,
    float img_y) noexcept;

// Manages committed annotations with deterministic Undo/Redo and an optional live draft item.
class AnnotationDocument {
public:
    void BeginDraft(AnnotationItem draft);
    void UpdateDraftEnd(AnnotationPoint pt) noexcept;
    void AppendDraftBrushPoint(AnnotationPoint pt);
    bool CommitDraft();
    void CancelDraft() noexcept;

    void AddItem(AnnotationItem item);
    bool UpdateItemText(size_t index, std::string new_text);
    bool RemoveItemAt(size_t index) noexcept;
    bool Undo() noexcept;
    bool Redo() noexcept;
    void Clear() noexcept;

    bool HasDraft() const noexcept { return has_draft_; }
    const AnnotationItem& Draft() const noexcept { return draft_; }
    const std::vector<AnnotationItem>& Items() const noexcept { return items_; }
    bool Empty() const noexcept { return items_.empty() && !has_draft_; }
    bool HasPrivacyAnnotations() const noexcept;
    bool CanUndo() const noexcept { return !items_.empty(); }
    bool CanRedo() const noexcept { return !redo_stack_.empty(); }

private:
    std::vector<AnnotationItem> items_;
    std::vector<AnnotationItem> redo_stack_;
    AnnotationItem draft_{};
    bool has_draft_ = false;
};

}  // namespace livepin

#endif  // LIVEPIN_CORE_ANNOTATION_MODEL_H_
