#include "PianoRollRenderer.h"
#include "../../../Utils/TimeCoordinate.h"
#include "PianoRollTimeMap.h"
#include "../UiAssets.h"
#include "../UIColors.h"
#include "../../../Utils/AppLogger.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <utility>

namespace OpenTune {

// ============================================================================
// Visible time window helpers
// ============================================================================
namespace {

struct VisibleTimeWindow {
    int viewportStartX = 0;
    int viewportEndX = 0;
    double visibleStartTime = 0.0;
    double visibleEndTime = 0.0;
    double visibleContentStartTime = 0.0;
    double visibleContentEndTime = 0.0;

    bool isValid() const
    {
        return viewportEndX > viewportStartX
            && visibleEndTime > visibleStartTime
            && visibleContentEndTime > visibleContentStartTime;
    }
};

// Core: project explicit X bounds through timeline → content → tauInverse(source).
static VisibleTimeWindow computeTimeWindowFromXBounds(
    const PianoRollRenderer::RenderContext& ctx,
    PianoRollRenderer::PlacedContent item,
    int startX, int endX)
{
    VisibleTimeWindow window;
    if (!item.placement.projection.isValid())
        return window;

    window.viewportStartX = startX;
    window.viewportEndX = endX;
    if (window.viewportEndX <= window.viewportStartX)
        return {};

    window.visibleStartTime = ctx.coords.xToTime(window.viewportStartX);
    window.visibleEndTime = ctx.coords.xToTime(window.viewportEndX);
    if (window.visibleEndTime <= window.visibleStartTime)
        return {};

    // vocal-time-stretch §8.5 — projectTimelineTimeToContent returns OUTPUT time
    // inside the content, but Notes / PitchCurve / F0 timeline / WaveformMipmap
    // are all indexed by SOURCE time. Convert to source time via tauInverse.
    jassert(item.content.committedSnapshot->timeGrid);
    const PianoRollTimeMap map(item.placement.projection,
                               *item.content.renderGrid(), ctx.coords);
    window.visibleContentStartTime = map.timelineToSource(window.visibleStartTime);
    window.visibleContentEndTime = map.timelineToSource(window.visibleEndTime);
    return window;
}

// Damage-aware window for waveform/notes/unvoiced/anchors/F0.
VisibleTimeWindow computeVisibleTimeWindow(const PianoRollRenderer::RenderContext& ctx,
                                            PianoRollRenderer::PlacedContent item)
{
    const int startX = ctx.rasterBounds.isEmpty()
        ? ctx.contentStartX
        : std::max(ctx.rasterBounds.getX(), ctx.contentStartX);
    const int endX = ctx.rasterBounds.isEmpty()
        ? ctx.width
        : std::min(ctx.rasterBounds.getRight(), ctx.width);
    return computeTimeWindowFromXBounds(ctx, item, startX, endX);
}

// 帧下标随机访问迭代器：让 std::lower_bound/upper_bound 直接在 [0, totalFrames)
// 的帧号上二分，不构造容器；比较经单调不减的连续投影 X(f) 正向完成，不做时间反算。
struct FrameIndexIterator {
    using iterator_category = std::random_access_iterator_tag;
    using value_type = int;
    using difference_type = std::ptrdiff_t;
    using pointer = const value_type*;
    using reference = value_type;

    int frame = 0;

    reference operator*() const { return frame; }
    FrameIndexIterator& operator++() { ++frame; return *this; }
    bool operator==(const FrameIndexIterator& rhs) const { return frame == rhs.frame; }
    bool operator!=(const FrameIndexIterator& rhs) const { return frame != rhs.frame; }
    FrameIndexIterator& operator+=(difference_type n) { frame += static_cast<int>(n); return *this; }
    FrameIndexIterator operator+(difference_type n) const { return FrameIndexIterator{frame + static_cast<int>(n)}; }
    difference_type operator-(const FrameIndexIterator& rhs) const { return frame - rhs.frame; }
    bool operator<(const FrameIndexIterator& rhs) const { return frame < rhs.frame; }
};

// 全视口帧区间：对单调不减的连续投影 X(f) = sourceToXExact(timeAtFrame(f)) 在帧
// 下标上 std::lower_bound/upper_bound 二分（正向投影与视口边界比较），取视口
// [viewportLeftX, viewportRightX] 内首末帧后各外扩 marginFrames 帧并 clamp 到
// [0, totalFrames)。与原 rangeForTimesWithMargin 同口径，方向为正向投影。
static F0FrameRange visibleFrameRange(const PianoRollTimeMap& map,
                                      const F0Timeline& timeline,
                                      int totalFrames,
                                      int viewportLeftX,
                                      int viewportRightX)
{
    if (viewportRightX <= viewportLeftX)
        return {};

    constexpr int marginFrames = 10;
    const auto frameXExact = [&](int frame) {
        return map.sourceToXExact(timeline.timeAtFrame(frame));
    };
    const FrameIndexIterator frameBegin{0};
    const FrameIndexIterator frameEnd{totalFrames};
    const int firstVisible = static_cast<int>(
        std::lower_bound(frameBegin, frameEnd, static_cast<double>(viewportLeftX),
                         [&](int frame, double x) { return frameXExact(frame) < x; })
        - frameBegin);
    const int pastVisible = static_cast<int>(
        std::upper_bound(FrameIndexIterator{firstVisible}, frameEnd, static_cast<double>(viewportRightX),
                         [&](double x, int frame) { return x < frameXExact(frame); })
        - frameBegin);
    return {juce::jlimit(0, totalFrames, firstVisible - marginFrames),
            juce::jlimit(0, totalFrames, pastVisible + marginFrames)};
}

// 绘制条带（屏幕 X 域，含描边/辉光余量）：段级命中判定用。命中段保持全段
// 连续 X 投影与完整点列（渐变端点、色标口径与整绘一致），Y 与 path 构造只
// 覆盖条带周边；与条带无交集的段跳过全部逐帧几何。

static void appendLinearF0Path(juce::Path& path,
                               const std::vector<F0VisualPoint>& points,
                               std::size_t startIndex,
                               std::size_t endIndexInclusive)
{
    if (points.empty() || startIndex >= points.size())
        return;

    endIndexInclusive = std::min(endIndexInclusive, points.size() - 1);
    if (endIndexInclusive <= startIndex) {
        const auto& point = points[startIndex];
        path.startNewSubPath(point.x - 0.01f, point.y);
        path.lineTo(point.x + 0.01f, point.y);
        return;
    }

    path.startNewSubPath(points[startIndex].x, points[startIndex].y);
    for (std::size_t i = startIndex + 1; i <= endIndexInclusive; ++i) {
        path.lineTo(points[i].x, points[i].y);
    }
}

// vocal-time-stretch §8.5 — convert a SOURCE-time anchor (Note.startTime,
// f0Timeline frame timestamp, WaveformMipmap peak) into screen X via the
// item's projection. Identity TimeGrid → degenerates to existing pipeline.
inline int sourceTimeToScreenX(double sourceTime,
                                const PianoRollRenderer::RenderContext& ctx,
                                PianoRollRenderer::PlacedContent item)
{
    jassert(item.content.committedSnapshot->timeGrid);
    const PianoRollTimeMap map(item.placement.projection,
                               *item.content.renderGrid(), ctx.coords);
    return map.sourceToX(sourceTime);
}

// OpenDyne waveform blob：按 Note 的 F0Timeline 帧范围索引持久 originalEnergy，构建闭合波形 Path。
// 几何按投影后的实际像素列分组采样：同列帧合并为一组，每组保留首/最低/最高/末帧，
// 点数随屏幕像素间隔自适应。drawNotes 与选中高亮共用，保证 blob 几何完全一致。
static bool buildNoteBlobPath(
    const Note& note,
    const PianoRollRenderer::RenderContext& ctx,
    PianoRollRenderer::PlacedContent item,
    const std::vector<float>& energy,
    const F0Timeline& timeline,
    float clipRefMag,
    const AutomationLane* volumeEnvelope,
    float centerY,
    float halfH,
    int x1,
    int x2,
    juce::Path& outPath)
{
    if (x2 <= x1) x2 = x1 + 1;
    const auto range = timeline.rangeForTimes(note.startTime, note.endTime);
    const int end = std::min(range.endFrameExclusive, static_cast<int>(energy.size()));
    const int first = std::max(0, range.startFrame);
    const int samples = std::clamp((x2 - x1) / 3, 4, 256);
    const float cap = std::min(halfH * 1.25f, (x2 - x1) * 0.32f);
    const float body = (x2 - x1) - 2.f * cap;
    std::vector<juce::Point<float>> top, bottom;
    for (int i = 0; i <= samples; ++i) {
        float u = static_cast<float>(i) / samples;
        float level = 0.65f;
        if (end > first && clipRefMag > 0.f) {
            int index = first + juce::roundToInt(u * (end - first - 1));
            float mag = 0;
            for (int j = -2; j <= 2; ++j)
                mag += energy[std::clamp(index + j, first, end - 1)] * (3 - std::abs(j));
            level = std::sqrt(std::clamp(mag / (9.f * clipRefMag), 0.f, 1.f));
        }
        const double t = note.startTime + (note.endTime-note.startTime)*std::clamp(u,.06f,.94f);
        const float gainDb = volumeEnvelope ? volumeEnvelope->evalAt(t) : 0.f;
        const float gainHeight = std::exp2(std::clamp(gainDb,-24.f,12.f)/10.f);
        float radius = std::max(1.6f, halfH * (0.34f + 0.66f*level) * (1.f-.16f*u*u) * gainHeight);
        if(ctx.passiveGuide) radius = std::max(radius,halfH*.93f) + std::clamp(halfH*.23f,2.8f,5.f);
        top.emplace_back(x1 + cap + body * u, centerY - radius);
        bottom.emplace_back(x1 + cap + body * u, centerY + radius);
    }
    auto contour = [&](auto it, auto last) {
        for (; it != last; ++it) outPath.quadraticTo(*it, (*it + *(it+1)) * 0.5f);
        outPath.lineTo(*last);
    };
    outPath.startNewSubPath(top.front());
    contour(top.begin(), top.end()-1);
    outPath.cubicTo(x2 + cap * 0.33f, top.back().y, x2 + cap * 0.33f, bottom.back().y, bottom.back().x, bottom.back().y);
    contour(bottom.rbegin(), bottom.rend()-1);
    outPath.cubicTo(x1 - cap * 0.33f, bottom.front().y, x1 - cap * 0.33f, top.front().y, top.front().x, top.front().y);
    outPath.closeSubPath();
    return true;
}

} // namespace

void PianoRollRenderer::drawUnvoicedFrameBands(juce::Graphics& g,
                                               const RenderContext& ctx,
                                               PlacedContent item)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    if (!ctx.showUnvoicedFrames || item.content.f0Timeline.isEmpty())
        return;
    const auto& pitchSnapshot = item.content.ownerSnapshot->pitchCurve;
    if (!pitchSnapshot || pitchSnapshot->size() == 0)
        return;

    const auto visibleWindow = computeVisibleTimeWindow(ctx, item);
    if (!visibleWindow.isValid())
        return;

    const auto& originalF0 = pitchSnapshot->getOriginalF0();
    if (originalF0.empty())
        return;

    const auto bandColour = UIColors::currentThemeId() == ThemeId::DarkBlueGrey
        ? UIColors::backgroundDark.withAlpha(0.28f)
        : UIColors::backgroundMedium.withAlpha(0.22f);
    g.setColour(bandColour);

    // Scan only the visible F0 frame range for unvoiced intervals directly.
    int unvoicedStart = -1;
    const int totalFrames = static_cast<int>(originalF0.size());
    const auto visibleFrames = item.content.f0Timeline.rangeForTimes(
        visibleWindow.visibleContentStartTime,
        visibleWindow.visibleContentEndTime);
    const int startFrame = visibleFrames.startFrame;
    const int endFrameExclusive = std::min(visibleFrames.endFrameExclusive, totalFrames);
    if (endFrameExclusive <= startFrame)
        return;

    for (int frame = startFrame; frame < endFrameExclusive; ++frame) {
        const bool isVoiced = originalF0[static_cast<std::size_t>(frame)] > 0.0f;
        if (isVoiced) {
            if (unvoicedStart >= 0) {
                // End unvoiced interval
                const double intervalStartTime = item.content.f0Timeline.timeAtFrame(unvoicedStart);
                const double intervalEndTime = item.content.f0Timeline.timeAtFrame(frame);

                if (intervalEndTime > visibleWindow.visibleContentStartTime &&
                    intervalStartTime < visibleWindow.visibleContentEndTime) {
                    const int x1 = sourceTimeToScreenX(intervalStartTime, ctx, item);
                    const int x2 = sourceTimeToScreenX(intervalEndTime, ctx, item);

                    if (x2 > ctx.contentStartX && x1 < ctx.width) {
                        const float drawX = static_cast<float>(std::max(x1, ctx.contentStartX));
                        const float drawW = static_cast<float>(std::min(x2, ctx.width)) - drawX;
                        if (drawW > 0.5f) {
                            g.fillRect(drawX, static_cast<float>(ctx.rulerHeight),
                                       drawW, static_cast<float>(ctx.height - ctx.rulerHeight));
                        }
                    }
                }
                unvoicedStart = -1;
            }
        } else {
            if (unvoicedStart < 0) {
                unvoicedStart = frame;
            }
        }
    }
    // Handle trailing unvoiced interval
    if (unvoicedStart >= 0) {
        const double intervalStartTime = item.content.f0Timeline.timeAtFrame(unvoicedStart);
        const double intervalEndTime = item.content.f0Timeline.timeAtFrame(endFrameExclusive);

        if (intervalEndTime > visibleWindow.visibleContentStartTime &&
            intervalStartTime < visibleWindow.visibleContentEndTime) {
            const int x1 = sourceTimeToScreenX(intervalStartTime, ctx, item);
            const int x2 = sourceTimeToScreenX(intervalEndTime, ctx, item);

            if (x2 > ctx.contentStartX && x1 < ctx.width) {
                const float drawX = static_cast<float>(std::max(x1, ctx.contentStartX));
                const float drawW = static_cast<float>(std::min(x2, ctx.width)) - drawX;
                if (drawW > 0.5f) {
                    g.fillRect(drawX, static_cast<float>(ctx.rulerHeight),
                               drawW, static_cast<float>(ctx.height - ctx.rulerHeight));
                }
            }
        }
    }
}

std::pair<int, int> PianoRollRenderer::waveformColumnBounds(
    bool fullRaster, const juce::Rectangle<int>& rasterBounds,
    int width, int contentStartX, int segStartX, int segEndX) noexcept
{
    // 损伤扩边 2px（全量栅格无损伤 = 内容视口），placement 整数列界硬裁。
    const auto damage = fullRaster ? juce::Rectangle<int>() : rasterBounds.expanded(2, 0);
    const int startX = damage.isEmpty() ? contentStartX : std::max(damage.getX(), contentStartX);
    const int endX = damage.isEmpty() ? width : std::min(damage.getRight(), width);
    return { std::max(startX, segStartX), std::min(endX, segEndX) };
}

void PianoRollRenderer::drawWaveform(juce::Graphics& g,
                                      const RenderContext& ctx,
                                      PlacedContent item,
                                      const WaveformMipmap& waveform)
{
    const double sampleRate = item.content.committedSnapshot->audioSampleRate;
    if (sampleRate <= 0.0)
        return;

    auto damageContext = ctx;
    const bool fullRaster = ctx.rasterBounds.isEmpty();
    if (!fullRaster)
        damageContext.rasterBounds = ctx.rasterBounds.expanded(2, 0);
    const auto visibleWindow = computeVisibleTimeWindow(damageContext, item);
    if (!visibleWindow.isValid())
        return;

    const int startX = visibleWindow.viewportStartX;
    const int endX = visibleWindow.viewportEndX;
    const int w = endX - startX;
    if (w <= 0) return;

    const double contentVisibleDuration = visibleWindow.visibleContentEndTime - visibleWindow.visibleContentStartTime;
    if (contentVisibleDuration <= 0.0) return;

    // Clip pixel loop to segment timeline bounds. Without this, pixels outside
    // [timelineStartSeconds, timelineEndSeconds] get clamped by tauInverse to
    // boundary peaks, drawing a solid bar of waveform amplitude beyond the
    // segment edges (visible when T_start > 0, e.g. capture segments).
    const int segStartX = ctx.coords.timeToX(item.placement.projection.timelineStartSeconds);
    const int segEndX = ctx.coords.timeToX(item.placement.projection.timelineEndSeconds());
    const auto [drawStartX, drawEndX] = waveformColumnBounds(
        fullRaster, ctx.rasterBounds, ctx.width, ctx.contentStartX, segStartX, segEndX);
    if (drawEndX <= drawStartX) return;

    // 波形是时间参考，垂直居中在当前视口，不跟随音高滚动或纵向缩放。
    const float centerY = ctx.height / 2.0f;
    const float amplitudeScale = ctx.height / 2.0f;

    const auto themeId = UIColors::currentThemeId();
    const bool isAurora = themeId == ThemeId::Aurora;
    const bool isBlueBreeze = themeId == ThemeId::BlueBreeze;
    const bool isOverdose = themeId == ThemeId::Overdose;

    juce::Path waveformPath;

    // Invert the output -> source mapping (tau_inverse) so the screen X axis
    // (output time) reads from the SOURCE peaks at the tau-inverted time.
    jassert(item.content.committedSnapshot->timeGrid);
    const PianoRollTimeMap map(item.placement.projection,
                               *item.content.renderGrid(), ctx.coords);

    // [PR-Perf] WaveformQuery：逐像素 queryExactPeak 查询环累计耗时（缓存命中的
    // 区块消费与未建区块的 PCM 下沉扫描都计入），全量波形栅格由调用方结算。
    const double waveformQueryStartMs = OpenTune::TimeCoordinate::monotonicMilliseconds();

    double sourceStart = map.xToSource(drawStartX);
    for (int x = drawStartX; x < drawEndX; ++x)
    {
        const double sourceEnd = map.xToSource(x + 1);
        const auto peak = waveform.queryExactPeak(
            TimeCoordinate::secondsToSamplesFloor(sourceStart, sampleRate),
            TimeCoordinate::secondsToSamplesCeil(sourceEnd, sampleRate));
        sourceStart = sourceEnd;
        if (!peak || peak->isZero())
            continue;

        const float yMin = centerY - peak->getMax() * amplitudeScale;
        const float yMax = centerY - peak->getMin() * amplitudeScale;
        const float fx = static_cast<float>(x) + 0.5f;
        const float padding = 0.5f * std::max(0.0f, 1.0f - (yMax - yMin));

        waveformPath.startNewSubPath(fx, yMin - padding);
        waveformPath.lineTo(fx, yMax + padding);
    }

    waveformQueryMs += OpenTune::TimeCoordinate::monotonicMilliseconds() - waveformQueryStartMs;

    if (!waveformPath.isEmpty())
    {
        if (isAurora)
        {
            const auto waveformColour = UIColors::pianoRollWaveform.brighter(0.08f);
            g.setColour(waveformColour.withAlpha(0.12f));
            g.strokePath(waveformPath, juce::PathStrokeType(3.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(waveformColour.withAlpha(0.26f));
            g.strokePath(waveformPath, juce::PathStrokeType(1.25f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else if (isBlueBreeze || isOverdose)
        {
            const auto waveformColour = UIColors::pianoRollWaveform;
            g.setColour(waveformColour.withAlpha(0.13f));
            g.strokePath(waveformPath, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(waveformColour.withAlpha(0.24f));
            g.strokePath(waveformPath, juce::PathStrokeType(1.05f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else if (themeId == ThemeId::MilkCoral)
        {
            // 奶咖珊瑚：柔和暖棕参考波形
            const auto waveformColour = juce::Colour { 0xFF747D88 };
            g.setColour(waveformColour.withAlpha(0.13f));
            g.strokePath(waveformPath, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour(waveformColour.withAlpha(0.25f));
            g.strokePath(waveformPath, juce::PathStrokeType(1.05f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            g.setColour(UIColors::waveformFill.withAlpha(0.20f));
            g.strokePath(waveformPath, juce::PathStrokeType(1.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
    }
}

void PianoRollRenderer::drawPianoKeys(juce::Graphics& g, const RenderContext& ctx)
{
    const int height = ctx.height;
    const int w = ctx.pianoKeyWidth;
    const float blackKeyWidthRatio = 0.46f;
    const float blackKeyW = w * blackKeyWidthRatio;
    static constexpr int kScaleTypeChromatic = 3;

    const bool isBlueBreeze = UIColors::currentThemeId() == ThemeId::BlueBreeze;
    const bool isOverdose = UIColors::currentThemeId() == ThemeId::Overdose;
    const bool isMilkCoral = UIColors::currentThemeId() == ThemeId::MilkCoral;
    const bool isLightTheme = isBlueBreeze || isOverdose || isMilkCoral || UIColors::currentThemeId()==ThemeId::Aurora;
    const auto& overdoseAtlas = UiAssets::get(UiAssetId::PianoKeyAtlas, g);
    const bool hasOverdoseAtlas = isOverdose && overdoseAtlas.isValid() && overdoseAtlas.getHeight() >= 5;
    const int overdoseAtlasSliceHeight = hasOverdoseAtlas ? overdoseAtlas.getHeight() / 5 : 0;

    const auto overdoseAtlasSliceIndex = [](int noteInOctave) noexcept -> int {
        switch (noteInOctave)
        {
            case 1:  return 0;
            case 3:  return 1;
            case 6:  return 2;
            case 8:  return 3;
            case 10: return 4;
            default: return 0;
        }
    };

    // Note name lookup tables
    static const char* kSharpNames[12] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    static const char* kFlatNames[12]  = {"C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B"};
    static constexpr bool kUseFlatsByRoot[12] = {false,true,false,true,false,false,true,false,true,false,true,false};
    static constexpr float kNoteLabelFontSize = 12.0f;
    static constexpr float kShowAllLabelsMinPPS = 14.0f;
    static constexpr float kShowCOnlyMinPPS = 12.0f;

    // Compute effective note name display mode (zoom-adaptive downgrade)
    int effectiveNoteNameMode = static_cast<int>(ctx.noteNameMode); // 0=ShowAll, 1=COnly, 2=Hide
    if (effectiveNoteNameMode == 0 && ctx.pixelsPerSemitone < kShowAllLabelsMinPPS)
        effectiveNoteNameMode = 1; // downgrade to C-only
    if (effectiveNoteNameMode <= 1 && ctx.pixelsPerSemitone < kShowCOnlyMinPPS)
        effectiveNoteNameMode = 2; // downgrade to hidden

    // Note name 升降号选择沿用 scale 配置；键盘材质恒为物理黑白键。
    const bool useFlats = ctx.scaleType != kScaleTypeChromatic
        && kUseFlatsByRoot[juce::jlimit(0, 11, ctx.scaleRootNote)];

    const auto drawNoteLabel = [&](int drawMidi, float y, float h, bool isBlackKey) {
        const int noteInOctave = drawMidi % 12;
        if (effectiveNoteNameMode != 0
            && (effectiveNoteNameMode != 1 || noteInOctave != 0))
            return;

        g.setFont(UIColors::getUIFontExact(isLightTheme ? 15.f : kNoteLabelFontSize, juce::Font::bold));
        const int octave = (drawMidi / 12) - 1;
        const char* name = useFlats ? kFlatNames[noteInOctave] : kSharpNames[noteInOctave];
        const juce::String noteName = juce::String(name) + juce::String(octave);
        const int tx = 0;
        const int ty = static_cast<int>(y);
        const int tw = w - 4;
        const int th = static_cast<int>(h);

        g.setColour(isBlackKey
            ? juce::Colours::white.withAlpha(0.7f)
            : juce::Colours::black.withAlpha(0.5f));
        for (int ox = -1; ox <= 1; ++ox)
            for (int oy = -1; oy <= 1; ++oy)
                if (!isLightTheme && (ox != 0 || oy != 0))
                    g.drawText(noteName, tx + ox, ty + oy, tw, th, juce::Justification::centredRight);

        const juce::Colour labelColour = isBlackKey
            ? juce::Colour(0xFF2A2A2A)
            : (isLightTheme ? juce::Colour(0xFF25303A).withMultipliedAlpha(0.90f)
                            : juce::Colour(0xFFE0E0E0));
        g.setColour(ctx.labelsOnly?UIColors::textPrimary:labelColour);
        g.drawText(noteName, tx, ty, tw, th, juce::Justification::centredRight);
    };

    if (ctx.labelsOnly)
    {
        for (int midi = static_cast<int>(ctx.minMidi); midi <= static_cast<int>(ctx.maxMidi); ++midi)
        {
            const float y = ctx.coords.midiToY(static_cast<float>(midi));
            if (y < -50.0f || y > height + 50.0f)
                continue;
            const bool isBlackKey = isPhysicalBlackKey(midi);
            drawNoteLabel(midi, y, ctx.pixelsPerSemitone, isBlackKey);
        }
        return;
    }

    g.setColour(isLightTheme ? UIColors::keyBedWhite : UIColors::backgroundDark);
    g.fillRect(0, 0, w, height);

    juce::Colour cWhite1 = isLightTheme ? UIColors::keyBedWhite : juce::Colour(0xFFF7F9F9);
    juce::Colour cWhite2 = isOverdose ? juce::Colour { Overdose::Colors::KeyBedWhiteBottom }
                              : (isBlueBreeze ? juce::Colour { BlueBreeze::Colors::KeyBedBottom }
                                              : (isMilkCoral ? juce::Colour { MilkCoral::Colors::KeyBedWhiteBottom } : juce::Colour(0xFFECF0F1)));

    juce::Colour cBlackBottom = isOverdose ? juce::Colour { Overdose::Colors::KeyBedBlackBottom }
                                  : (isBlueBreeze ? juce::Colour { BlueBreeze::Colors::KeyBlackBottom }
                                                  : (isMilkCoral ? juce::Colour { MilkCoral::Colors::KeyBlackBottom } : juce::Colour(0xFF1B2026)));


    for (int midi = static_cast<int>(ctx.minMidi); midi <= static_cast<int>(ctx.maxMidi); ++midi)
    {
        int drawMidi = midi;
        float y = ctx.coords.midiToY(static_cast<float>(drawMidi));
        float h = ctx.pixelsPerSemitone;

        if (y < -50.0f || y > height + 50.0f) continue;

        const bool isBlackKey = isPhysicalBlackKey(drawMidi);

        float drawH = h + 1.0f;

        if (!isBlackKey)
        {
            // Physical white key: full-width rectangle
            juce::Rectangle<float> keyRect(0.0f, y, static_cast<float>(w), drawH);

            juce::ColourGradient grad(cWhite1,
                                      static_cast<float>(0),
                                      y,
                                      cWhite2.interpolatedWith(UIColors::keyBedDivider, isLightTheme ? 0.08f : 0.0f),
                                      static_cast<float>(0 + w),
                                      y + drawH,
                                      false);
            if (isLightTheme)
                grad.addColour(0.16, cWhite1.interpolatedWith(juce::Colours::white, 0.12f));
            g.setGradientFill(grad);
            g.fillRect(keyRect);

            if (isLightTheme)
            {
                g.setColour(juce::Colours::white.withAlpha(0.24f));
                g.drawLine(keyRect.getX() + 2.0f, keyRect.getY() + 1.0f,
                           keyRect.getRight() - 1.0f, keyRect.getY() + 1.0f, 1.0f);
                g.setColour(UIColors::keyBedDivider.withAlpha(0.24f));
                g.drawLine(keyRect.getRight() - 1.0f, keyRect.getY(),
                           keyRect.getRight() - 1.0f, keyRect.getBottom(), 1.0f);
            }

            // Note name labels (with outline for readability)
            drawNoteLabel(drawMidi, y, h, false);
        }
        else
        {
            // Physical black key: extension

            juce::Rectangle<float> extensionRect(blackKeyW, y, static_cast<float>(w) - blackKeyW, drawH);

            juce::ColourGradient grad(cWhite1,
                                      static_cast<float>(0) + blackKeyW,
                                      y,
                                      cWhite2.interpolatedWith(UIColors::keyBedDivider, isLightTheme ? 0.08f : 0.0f),
                                      static_cast<float>(0 + w),
                                      y + drawH,
                                      false);
            g.setGradientFill(grad);
            g.fillRect(extensionRect);

            g.setColour(UIColors::panelBorder.withAlpha(isLightTheme ? 0.22f : 1.0f));
            g.drawLine(blackKeyW, y + h * 0.5f, static_cast<float>(w), y + h * 0.5f, 1.0f);
        }
    }

    for (int midi = static_cast<int>(ctx.minMidi); midi <= static_cast<int>(ctx.maxMidi); ++midi)
    {
        int drawMidi = midi;
        float y = ctx.coords.midiToY(static_cast<float>(drawMidi));
        float h = ctx.pixelsPerSemitone;
        if (y < -50.0f || y > height + 50.0f) continue;

        int noteInOctave = drawMidi % 12;
        if (noteInOctave == 5 || noteInOctave == 0)
        {
            g.setColour(isLightTheme ? UIColors::keyBedDivider.withAlpha(0.36f) : UIColors::panelBorder);
            g.drawLine(0.0f, y + h, static_cast<float>(w), y + h, 1.0f);
        }
    }

    for (int midi = static_cast<int>(ctx.minMidi); midi <= static_cast<int>(ctx.maxMidi); ++midi)
    {
        int drawMidi = midi;
        float y = ctx.coords.midiToY(static_cast<float>(drawMidi));
        float h = ctx.pixelsPerSemitone;

        if (y < -50.0f || y > height + 50.0f) continue;

        const int noteInOctave = ((drawMidi % 12) + 12) % 12;
        const bool isBlackKey = isPhysicalBlackKey(drawMidi);

        if (isBlackKey)
        {
            float keyH = h * 0.8f;
            float keyY = y + (h - keyH) * 0.5f;

            juce::Rectangle<float> keyRect(0.0f, keyY, blackKeyW, keyH);

            // Physical black key material (atlas + gradient + shadow)
            const bool useOverdoseAtlas = hasOverdoseAtlas && overdoseAtlasSliceHeight > 0;

            if (useOverdoseAtlas)
            {
                const auto sliceIndex = overdoseAtlasSliceIndex(noteInOctave);
                UiAssets::drawAssetSliceStretch(g,
                                               UiAssetId::PianoKeyAtlas,
                                               keyRect,
                                               { 0, sliceIndex * overdoseAtlasSliceHeight,
                                                 overdoseAtlas.getWidth(), overdoseAtlasSliceHeight });
            }
            else
            {
                juce::DropShadow ds;
                ds.colour = juce::Colours::black.withAlpha(isLightTheme ? 0.28f : 0.25f);
                ds.radius = isLightTheme ? 6 : 5;
                ds.offset = {0, 1};

                juce::Path shadowPath;
                shadowPath.addRoundedRectangle(keyRect, 2.0f);
                ds.drawForPath(g, shadowPath);

                juce::ColourGradient sideShadow(juce::Colours::black.withAlpha(isLightTheme ? 0.12f : 0.2f), blackKeyW, keyY,
                                                juce::Colours::transparentBlack, blackKeyW + 1.25f, keyY, false);
                g.setGradientFill(sideShadow);
                g.fillRect(static_cast<int>(blackKeyW), static_cast<int>(keyY + 1.0f),
                           static_cast<int>(1.25f), static_cast<int>(keyH - 1.0f));

                juce::Colour cTop = isLightTheme ? UIColors::keyBedBlack : juce::Colour(0xFF34495E);
                juce::Colour cBottom = cBlackBottom;

                juce::ColourGradient grad(cTop, 0.0f, keyRect.getY(),
                                          cBottom, 0.0f, keyRect.getBottom(), false);
                g.setGradientFill(grad);
                g.fillRoundedRectangle(keyRect, 2.0f);

                if (isLightTheme)
                {
                    juce::ColourGradient keySource(juce::Colours::white.withAlpha(0.14f),
                                                   keyRect.getX() + keyRect.getWidth() * 0.18f,
                                                   keyRect.getY(),
                                                   juce::Colours::transparentWhite,
                                                   keyRect.getCentreX(),
                                                   keyRect.getY() + keyRect.getHeight() * 0.42f,
                                                   false);
                    g.setGradientFill(keySource);
                    g.fillRoundedRectangle(keyRect.reduced(0.5f), 1.8f);
                }

                g.setColour(juce::Colours::white.withAlpha(isLightTheme ? 0.14f : 0.2f));
                g.fillRect(keyRect.getX() + 2.0f, keyRect.getY(), keyRect.getWidth() - 4.0f, keyH * 0.15f);

                if (isOverdose)
                {
                    g.setColour(juce::Colour(Overdose::Colors::PanelBorder).withAlpha(0.32f));
                    g.drawRoundedRectangle(keyRect.reduced(0.5f), 2.0f, 1.0f);
                }
                else
                {
                    g.setColour(juce::Colours::black.withAlpha(isLightTheme ? 0.50f : 0.6f));
                    g.drawRoundedRectangle(keyRect.reduced(0.5f), 2.0f, 1.0f);
                }
            }

            // Note name labels for black keys (drawn on top of the black key body with outline)
            drawNoteLabel(drawMidi, y, h, true);
        }
    }

    g.setColour(isLightTheme ? UIColors::keyBedDivider.withAlpha(0.84f) : UIColors::panelBorder);
    g.drawVerticalLine(w, 0.0f, static_cast<float>(height));
}

struct NoteDisplayStyle
{
    juce::Colour colour;
    float bodyAlpha = 0.72f;
};

// HiFiGAN vocoder: colour each note relative to the nearest chromatic pitch of its raw OriginalF0.
static NoteDisplayStyle vocoderShiftedColour(
    juce::Colour base,
    const Note& note,
    const PitchCurveSnapshot& snap,
    const F0Timeline& tl)
{
    if (snap.isEmpty())
        return { base };

    const auto range = tl.rangeForTimes(note.startTime, note.endTime);
    const auto& originalF0 = snap.getOriginalF0();
    std::vector<float> voicedOriginalF0;
    voicedOriginalF0.reserve(static_cast<size_t>(range.endFrameExclusive - range.startFrame));
    for (int f = range.startFrame; f < range.endFrameExclusive; ++f) {
        if (f < 0 || f >= static_cast<int>(originalF0.size())) continue;
        const float original = originalF0[static_cast<size_t>(f)];
        if (original > 0.0f) voicedOriginalF0.push_back(original);
    }
    if (voicedOriginalF0.empty()) return { base };
    std::sort(voicedOriginalF0.begin(), voicedOriginalF0.end());
    const float standardMidi = std::round(PitchUtils::freqToMidi(
        voicedOriginalF0[voicedOriginalF0.size() / 2]));

    // Corrected segment F0 is in the Effective domain; compare it to the raw OriginalF0 standard pitch
    // so global pitch shift is visible as an up/down displacement from the original reference.
    float totalSignedCents = 0.0f;
    int count = 0;
    for (int f = range.startFrame; f < range.endFrameExclusive; ++f) {
        if (f < 0 || f >= static_cast<int>(snap.size())) continue;
        const float original = originalF0[static_cast<size_t>(f)];
        if (original <= 0.0f) continue;
        float corrected = 0.0f;
        for (const auto& seg : snap.getCorrectionSegments()) {
            if (f >= seg.startFrame && f < seg.endFrame) {
                const int off = f - seg.startFrame;
                if (off < static_cast<int>(seg.f0Data.size()) && seg.f0Data[off] > 0.0f)
                    corrected = seg.f0Data[off];
                break;
            }
        }
        if (corrected <= 0.0f) continue;
        const float cents = 100.0f * (PitchUtils::freqToMidi(corrected) - standardMidi);
        totalSignedCents += cents;
        ++count;
    }
    if (count == 0) return { base };

    const float avgSignedCents = totalSignedCents / static_cast<float>(count);
    if (avgSignedCents == 0.0f) return { base };
    const float avgDistanceCents = std::abs(avgSignedCents);

    constexpr float kMinCents = 75.0f;
    constexpr float kMaxCents = 300.0f;
    const float t = juce::jlimit(0.0f, 1.0f, (avgDistanceCents - kMinCents) / (kMaxCents - kMinCents));

    static const juce::Colour kWarmTarget(0xFFFFA040);
    static const juce::Colour kCoolTarget(0xFF40A0FF);

    const auto target = avgSignedCents < 0.0f
        ? base.interpolatedWith(kWarmTarget, t)
        : base.interpolatedWith(kCoolTarget, t);

    const auto colour = base.interpolatedWith(target, t);
    const float blueShiftMix = avgSignedCents > 0.0f ? t * t : 0.0f;
    return { colour, 0.72f - 0.18f * blueShiftMix };
}

// Compute the final display colour for a note, fully reusing drawNotes logic:
// base = EQ active ? placement.displayColour.darker(0.30f) : placement.displayColour
// if vocoder-needed, shift via vocoderShiftedColour; otherwise return base.
static NoteDisplayStyle computeNoteDisplayStyle(
    PianoRollRenderer::PlacedContent item,
    const Note& note)
{
    const auto base = (note.eq.has_value() && note.eq->active)
        ? item.placement.displayColour.darker(0.30f)
        : item.placement.displayColour;
    const auto* pitchSnapshot = item.content.correctionCurve();
    if (pitchSnapshot
        && pitchSnapshot->noteNeedsVocoder(note.startTime, note.endTime, item.content.f0Timeline))
        return vocoderShiftedColour(base, note, *pitchSnapshot, item.content.f0Timeline);
    return { base };
}

void PianoRollRenderer::drawNotes(juce::Graphics& g,
                                  const RenderContext& ctx,
                                  PlacedContent item)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    const auto& notes = *item.content.displayNotes;
    if (notes.empty()) return;

    const auto visibleWindow = computeVisibleTimeWindow(ctx, item);
    if (!visibleWindow.isValid())
        return;

    auto firstVisibleNote = std::lower_bound(
        notes.begin(),
        notes.end(),
        visibleWindow.visibleContentStartTime,
        [](const Note& note, double visibleContentStartTime) {
            return note.startTime < visibleContentStartTime;
        });

    if (firstVisibleNote != notes.begin())
    {
        const auto previousVisibleNote = std::prev(firstVisibleNote);
        if (previousVisibleNote->endTime > visibleWindow.visibleContentStartTime)
            firstVisibleNote = previousVisibleNote;
    }

    const auto lastVisibleNote = std::lower_bound(
        firstVisibleNote,
        notes.end(),
        visibleWindow.visibleContentEndTime,
        [](const Note& note, double visibleContentEndTime) {
            return note.startTime < visibleContentEndTime;
        });

    // ── OpenDyne waveform blob 模式 ──────────────────────────────
    if (item.content.notesPrimaryScheme)
    {
        const auto& pitchSnapshot = item.content.ownerSnapshot->pitchCurve;
        // blob 是主音符图形：只依赖持久 originalEnergy + F0Timeline，不依赖可选 PCM/mipmap
        if (!pitchSnapshot || item.content.f0Timeline.isEmpty())
            return;

        // clip 级振幅参考值随能量一起发布在快照内，绘制期不再扫描整段 energy
        const float clipRefMag = pitchSnapshot->getClipRefMag();
        // A roll can be created before the editor installs its palette.
        const auto noteTint=ctx.voiceColour.isTransparent()
            ?Theme::getTokens(UIColors::currentThemeId()).noteBlock:ctx.voiceColour;

        const auto& energy = pitchSnapshot->getOriginalEnergy();

        // blob 音量包络由 owner 在构建 item 时决定（含拖拽预览）
        const AutomationLane* volumeEnvelope = item.content.volumeEnvelope;

        for (auto noteIt = firstVisibleNote; noteIt != lastVisibleNote; ++noteIt)
        {
            const auto& note = *noteIt;
            float adjustedPitch = note.getAdjustedPitch();
            if (adjustedPitch <= 0.0f) continue;

            float midi = ctx.coords.freqToMidi(adjustedPitch);
            float centerY = ctx.coords.midiToY(midi);
            // 正常响度音频在 clipRefMag=1.0 时占 3 个 key（1.5 semitones × 2）
            constexpr float kBlobHalfKeys = 0.58f;
            const float halfH = std::max(4.0f, ctx.pixelsPerSemitone * kBlobHalfKeys);

            int x1 = sourceTimeToScreenX(note.startTime, ctx, item);
            int x2 = sourceTimeToScreenX(note.endTime,   ctx, item);
            if (x2 <= visibleWindow.viewportStartX || x1 >= visibleWindow.viewportEndX)
                continue;

            juce::Path blob;
            if (!buildNoteBlobPath(note, ctx, item, energy, item.content.f0Timeline,
                                   clipRefMag, volumeEnvelope, centerY, halfH, x1, x2, blob)) continue;
            if(ctx.passiveGuide){
                g.setColour(juce::Colour(0xff82a8c2).withAlpha(.18f));
                g.fillPath(blob);
                g.setColour(juce::Colour(0xff94b3ca).withAlpha(.74f));
                g.strokePath(blob,juce::PathStrokeType(1.4f));
                continue;
            }
            const auto tint=noteTint;
            const auto fill=juce::ColourGradient(tint.brighter(.14f),0,centerY-halfH,
                                                 tint.darker(.12f),0,centerY+halfH,false);
            g.setGradientFill(fill);
            g.fillPath(blob);
            g.setColour(tint.brighter(.20f));
            g.strokePath(blob, juce::PathStrokeType(.95f));
        }
        // Use the transient note list so both neighbours follow pitch and boundary drags.
        if(ctx.passiveGuide && ctx.voiceColour.isTransparent())return;
        for (auto it = firstVisibleNote; it != notes.end(); ++it) {
            if (it != notes.begin()) {
                const auto& a = *std::prev(it);
                const auto& b = *it;
                if (b.startTime - a.endTime <= 0.22 && a.getAdjustedPitch() > 0 && b.getAdjustedPitch() > 0) {
                    float x = static_cast<float>(sourceTimeToScreenX(a.endTime, ctx, item));
                    float z = static_cast<float>(sourceTimeToScreenX(b.startTime, ctx, item));
                    float y = ctx.coords.midiToY(ctx.coords.freqToMidi(a.getAdjustedPitch()));
                    float w = ctx.coords.midiToY(ctx.coords.freqToMidi(b.getAdjustedPitch()));
                    float mid = (x + z) * 0.5f;
                    x -= std::clamp((x - sourceTimeToScreenX(a.startTime,ctx,item)) * 0.22f, 0.f, 10.f);
                    z += std::clamp((sourceTimeToScreenX(b.endTime,ctx,item) - z) * 0.22f, 0.f, 10.f);
                    juce::Path link;
                    link.startNewSubPath(x,y);
                    link.cubicTo(mid,y,mid,w,z,w);
                    g.setColour(ctx.voiceColour.isTransparent()?noteTint:noteTint.brighter(.33f));
                    g.strokePath(link,juce::PathStrokeType(2.6f));
                    g.setColour(ctx.voiceColour.isTransparent()?UIColors::backgroundDark:ctx.voiceColour.darker(.36f));
                    g.strokePath(link,juce::PathStrokeType(1.15f));
                    if (ctx.currentTool==ToolId::Pitch && z-x>=6.f) {
                        const float cy=(y+w)*.5f;
                        g.setColour(juce::Colour(0xff181b1e));
                        g.fillEllipse(mid-4.5f,cy-4.5f,9.f,9.f);
                        g.setColour(juce::Colour(0xffffffff));
                        g.fillEllipse(mid-2.8f,cy-2.8f,5.6f,5.6f);
                    }
                }
            }
            if (it == lastVisibleNote) break;
        }
        return;
    }

    // ── 线模式（AutoTune 手动式）：不画方块与任何横杠，只保留 drawF0Curve 的真实音高线 ──
    if (ctx.lineOnlyMode)
        return;

    // ── OpenTune 矩形音符（使用 track theme colour 联动） ───────
    const auto themeId = UIColors::currentThemeId();
    const bool isAurora = themeId == ThemeId::Aurora;
    const bool isBlueBreeze = themeId == ThemeId::BlueBreeze;
    const bool isOverdose = themeId == ThemeId::Overdose;
    for (auto noteIt = firstVisibleNote; noteIt != lastVisibleNote; ++noteIt)
    {
        const auto& note = *noteIt;
        float adjustedPitch = note.getAdjustedPitch();
        if (adjustedPitch <= 0.0f) continue;

        float midi = ctx.coords.freqToMidi(adjustedPitch);
        float y = ctx.coords.midiToY(midi) - (ctx.pixelsPerSemitone * 0.5f);
        float h = ctx.pixelsPerSemitone;

        int x1 = sourceTimeToScreenX(note.startTime, ctx, item);
        int x2 = sourceTimeToScreenX(note.endTime,   ctx, item);
        if (x2 <= visibleWindow.viewportStartX || x1 >= visibleWindow.viewportEndX)
            continue;

        float w = std::max(1.0f, static_cast<float>(x2 - x1));
        auto noteBounds = juce::Rectangle<float>(static_cast<float>(x1), y, w, h);

        const auto noteStyle = computeNoteDisplayStyle(item, note);
        const auto& drawColor = noteStyle.colour;

        if (isAurora)
        {
            g.setColour(drawColor.withAlpha(noteStyle.bodyAlpha));
            g.fillRect(noteBounds);

            auto topSheenBounds = noteBounds.withHeight(juce::jmin(noteBounds.getHeight() * 0.42f, 7.0f));
            juce::ColourGradient topSheen(drawColor.brighter(0.58f).withAlpha(0.12f),
                                          topSheenBounds.getX(),
                                          topSheenBounds.getY(),
                                          juce::Colours::transparentWhite,
                                          topSheenBounds.getX(),
                                          topSheenBounds.getBottom(),
                                          false);
            g.setGradientFill(topSheen);
            g.fillRect(topSheenBounds);

            g.setColour(UIColors::noteBlockBorder.withAlpha(0.56f));
            g.drawRect(noteBounds, 1.0f);

            if (note.eq.has_value() && note.eq->active)
            {
                g.setColour(item.placement.displayColour.withAlpha(0.85f));
                g.drawRect(noteBounds.expanded(1.0f), 2.0f);
            }

            g.setColour(UIColors::glassHighlight.withAlpha(0.14f));
            g.drawLine(noteBounds.getX() + 1.0f,
                       noteBounds.getY() + 1.0f,
                       noteBounds.getRight() - 1.0f,
                       noteBounds.getY() + 1.0f,
                       1.0f);
        }
        else if (isBlueBreeze || isOverdose)
        {
            g.setColour(drawColor.withAlpha(noteStyle.bodyAlpha));
            g.fillRect(noteBounds);

            auto topSheenBounds = noteBounds.withHeight(juce::jmin(noteBounds.getHeight() * 0.42f, 6.0f));
            juce::ColourGradient topSheen(drawColor.brighter(0.42f).withAlpha(0.10f),
                                          topSheenBounds.getX(),
                                          topSheenBounds.getY(),
                                          juce::Colours::transparentWhite,
                                          topSheenBounds.getX(),
                                          topSheenBounds.getBottom(),
                                          false);
            g.setGradientFill(topSheen);
            g.fillRect(topSheenBounds);

            g.setColour(UIColors::noteBlockBorder.withAlpha(0.08f));
            g.drawRect(noteBounds.expanded(1.0f, 0.5f), 2.0f);

            g.setColour(UIColors::noteBlockBorder.withAlpha(0.48f));
            g.drawRect(noteBounds, 0.9f);

            if (note.eq.has_value() && note.eq->active)
            {
                g.setColour(item.placement.displayColour.withAlpha(0.85f));
                g.drawRect(noteBounds.expanded(1.5f), 2.0f);
            }
        }
        else
        {
            g.setColour(drawColor.withAlpha(noteStyle.bodyAlpha));
            g.fillRect(noteBounds);

            g.setColour(UIColors::noteBlockBorder.withAlpha(0.50f));
            g.drawRect(noteBounds, 1.0f);

            if (note.eq.has_value() && note.eq->active)
            {
                g.setColour(item.placement.displayColour.withAlpha(0.85f));
                g.drawRect(noteBounds.expanded(1.0f), 2.0f);
            }
        }
    }

}

void PianoRollRenderer::drawSelectedNoteHighlights(juce::Graphics& g,
                                                    const RenderContext& ctx,
                                                    PlacedContent item,
                                                    const std::vector<int>& selectedNoteIndices,
                                                    bool asPlayheadHighlight)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    const auto& notes = *item.content.displayNotes;
    if (notes.empty() || selectedNoteIndices.empty())
        return;

    const auto visibleWindow = computeVisibleTimeWindow(ctx, item);
    if (!visibleWindow.isValid())
        return;

    const auto themeId = UIColors::currentThemeId();
    const bool isAurora = themeId == ThemeId::Aurora;

    // ── OpenDyne：选中高亮直接叠加在波形 blob 上（blob 几何与 drawNotes 完全一致） ──
    if (item.content.notesPrimaryScheme)
    {
        const auto& pitchSnapshot = item.content.ownerSnapshot->pitchCurve;
        // blob 是主音符图形：只依赖持久 originalEnergy + F0Timeline，不依赖可选 PCM/mipmap
        if (!pitchSnapshot || item.content.f0Timeline.isEmpty())
            return;

        const auto& energy = pitchSnapshot->getOriginalEnergy();

        // blob 音量包络由 owner 在构建 item 时决定（含拖拽预览），与 drawNotes 一致
        const AutomationLane* volumeEnvelope = item.content.volumeEnvelope;

        // clip 级振幅参考值：与 drawNotes 一致，读取快照参考值
        const float clipRefMag = pitchSnapshot->getClipRefMag();


        constexpr float kBlobHalfKeys = 0.58f;
        const float halfH = std::max(4.0f, ctx.pixelsPerSemitone * kBlobHalfKeys);

        for (int idx : selectedNoteIndices)
        {
            if (idx < 0 || idx >= static_cast<int>(notes.size()))
                continue;

            const auto& note = notes[static_cast<size_t>(idx)];
            float adjustedPitch = note.getAdjustedPitch();
            if (adjustedPitch <= 0.0f)
                continue;

            float midi = ctx.coords.freqToMidi(adjustedPitch);
            float centerY = ctx.coords.midiToY(midi);

            int x1 = sourceTimeToScreenX(note.startTime, ctx, item);
            int x2 = sourceTimeToScreenX(note.endTime, ctx, item);
            if (x2 <= visibleWindow.viewportStartX || x1 >= visibleWindow.viewportEndX)
                continue;

            // Clip to content viewport to prevent drawing into piano key area
            juce::Path blob;
            if (!buildNoteBlobPath(note, ctx, item, energy, item.content.f0Timeline,
                                   clipRefMag, volumeEnvelope, centerY, halfH, x1, x2, blob))
                continue;

            // 播放头高亮采用主题强调色，与真实选中态的轨道色描边区分。
            g.setColour(asPlayheadHighlight ? juce::Colour(0x40fff7b9) : juce::Colour(0x66fff9df));
            g.fillPath(blob);
            g.setColour(asPlayheadHighlight ? juce::Colour(0xfffff6c6) : juce::Colour(0xfffff9eb));
            g.strokePath(blob, juce::PathStrokeType(asPlayheadHighlight ? 1.4f : 1.8f,
                                                    juce::PathStrokeType::curved,
                                                    juce::PathStrokeType::rounded));
                if (!asPlayheadHighlight && !ctx.selectionCovered && x2-x1>28) {
                    for (int x : {x1,x2}) {
                        g.setColour(juce::Colours::white);
                        g.fillEllipse(x-4.5f,centerY-4.5f,9.f,9.f);
                        g.setColour(UIColors::backgroundDark);
                        g.drawEllipse(x-4.5f,centerY-4.5f,9.f,9.f,1.4f);
                    }
                    if (ctx.currentTool!=ToolId::TimeTool && selectedNoteIndices.size()==1 && x2-x1>48) {
                        const int cents=juce::roundToInt(100.f*(midi-std::round(midi)));
                        juce::Rectangle<float> badge(.5f*(x1+x2)-34,centerY-halfH-37,68,26);
                        if (badge.getY()<1) badge.setY(centerY+halfH+10);
                        g.setColour(juce::Colour(0xff111418));
                        g.fillRoundedRectangle(badge,8);
                        g.setColour(juce::Colour(0xffffd49b));
                        g.drawRoundedRectangle(badge,8,1);
                        g.setColour(juce::Colour(0xfff9e5c8));
                        g.setFont(juce::FontOptions(17,juce::Font::bold));
                        g.drawText(juce::String(cents>0?"+":"")+juce::String(cents)+" ct",badge,juce::Justification::centred);
                    }
                }
        }
        return;
    }

    for (int idx : selectedNoteIndices)
    {
        if (idx < 0 || idx >= static_cast<int>(notes.size()))
            continue;

        const auto& note = notes[static_cast<size_t>(idx)];
        float adjustedPitch = note.getAdjustedPitch();
        if (adjustedPitch <= 0.0f)
            continue;

        float midi = ctx.coords.freqToMidi(adjustedPitch);
        float y = ctx.coords.midiToY(midi) - (ctx.pixelsPerSemitone * 0.5f);
        float h = ctx.pixelsPerSemitone;

        int x1 = sourceTimeToScreenX(note.startTime, ctx, item);
        int x2 = sourceTimeToScreenX(note.endTime, ctx, item);
        if (x2 <= visibleWindow.viewportStartX || x1 >= visibleWindow.viewportEndX)
            continue;

        // Clip to content viewport to prevent drawing into piano key area
        x1 = juce::jmax(x1, visibleWindow.viewportStartX);
        x2 = juce::jmin(x2, visibleWindow.viewportEndX);

        float w = std::max(1.0f, static_cast<float>(x2 - x1));
        auto noteBounds = juce::Rectangle<float>(static_cast<float>(x1), y, w, h);

        // 播放头高亮用主题强调色，真实选中态继续使用轨道色。
        const auto highlightColour = asPlayheadHighlight
            ? UIColors::accent
            : item.placement.displayColour;
        g.setColour(asPlayheadHighlight
            ? highlightColour.withAlpha(0.16f)
            : highlightColour.brighter(0.55f).withAlpha(isAurora ? 0.30f : 0.25f));
        g.fillRect(noteBounds);

        g.setColour(asPlayheadHighlight
            ? highlightColour.withAlpha(0.95f)
            : highlightColour.brighter(0.75f).withAlpha(isAurora ? 0.90f : 0.85f));
        g.drawRect(noteBounds, asPlayheadHighlight ? 1.4f : (isAurora ? 1.5f : 1.2f));
    }
}
// ============================================================================
// TimeGrid Anchors (cached slot — neutral lines, no interaction)
// ============================================================================
void PianoRollRenderer::drawTimeGridAnchors(juce::Graphics& g, const RenderContext& ctx, PlacedContent item)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    jassert(item.content.committedSnapshot->timeGrid);

    const int contentTop    = ctx.rulerHeight;
    const int contentBottom = ctx.height;
    if (contentBottom <= contentTop) return;

    const auto& grid = *item.content.renderGrid();
    for (const auto& h : grid.handles()) {
        const double timelineTime = item.placement.projection.projectContentTimeToTimeline(h.output_seconds);
        const int x = ctx.coords.timeToX(timelineTime);
        if (x < ctx.contentStartX || x >= ctx.width) continue;

        const float alpha = h.isEndpoint() ? 0.3f : 0.4f;
        g.setColour(juce::Colours::white.withAlpha(alpha));
        g.drawLine(static_cast<float>(x),
                   static_cast<float>(contentTop),
                   static_cast<float>(x),
                   static_cast<float>(contentBottom),
                   1.0f);
    }
}

// ============================================================================
// TimeGrid Handles (overlay — hover/selected/drag affordances)
// ============================================================================
void PianoRollRenderer::drawTimeGridHandles(juce::Graphics& g, const RenderContext& ctx,
                                            const ContentTimelineProjection& projection,
                                            const TimeGridSnapshot& grid)
{
    if (!ctx.isTimeView()) return;

    const int contentTop    = ctx.rulerHeight;
    const int contentBottom = ctx.height;
    if (contentBottom <= contentTop) return;

    auto colorForKind = [](HandleKind k) -> juce::Colour {
        switch (k) {
            case HandleKind::ClipStart:     return juce::Colours::lightgrey;
            case HandleKind::ClipEnd:       return juce::Colours::lightgrey;
            case HandleKind::OnsetVoiced:   return juce::Colour::fromRGB(64, 200, 220);
            case HandleKind::OnsetSibilant: return juce::Colour::fromRGB(220, 200, 64);
            case HandleKind::OnsetSilence:  return juce::Colours::dimgrey;
            case HandleKind::InternalOnset: return juce::Colour::fromRGB(180, 140, 220);
            case HandleKind::UserAdded:     return juce::Colours::white;
        }
        return juce::Colours::white;
    };

    const juce::Colour kHighConfidenceColour = juce::Colour::fromRGB(0xE0, 0xB0, 0x40);

    for (const auto& h : grid.handles()) {
        const bool selected = (ctx.timeGridSelectedHandleId == h.id);
        const bool hovered  = (ctx.timeGridHoveredHandleId  == h.id);
        const bool isAdditional = std::find(ctx.additionalSelectedHandleIds.begin(), ctx.additionalSelectedHandleIds.end(), h.id) != ctx.additionalSelectedHandleIds.end();
        if (!selected && !hovered && !isAdditional) continue;

        const double timelineTime = projection.projectContentTimeToTimeline(h.output_seconds);
        const int x = ctx.coords.timeToX(timelineTime);
        if (x < ctx.contentStartX || x >= ctx.width) continue;

        juce::Colour col = colorForKind(h.kind);
        if (h.isEndpoint()) {
            col = col.withAlpha(0.45f);
        } else if (h.confidence == Confidence::High) {
            col = kHighConfidenceColour;
        }

        const bool isHigh = (!h.isEndpoint() && h.confidence == Confidence::High);
        const float baseThickness = isHigh ? 1.5f : 1.0f;
        const float lineThickness = (selected ? 2.0f : (hovered ? 1.5f : baseThickness));

        g.setColour(col.withMultipliedAlpha(selected ? 1.0f : (hovered ? 0.85f : 0.65f)));
        g.drawLine(static_cast<float>(x),
                   static_cast<float>(contentTop),
                   static_cast<float>(x),
                   static_cast<float>(contentBottom),
                   lineThickness);

        constexpr float kDiamondSize = 6.0f;
        const float cy = static_cast<float>(contentTop) + kDiamondSize;
        juce::Path diamond;
        diamond.startNewSubPath(static_cast<float>(x), cy - kDiamondSize);
        diamond.lineTo(static_cast<float>(x) + kDiamondSize, cy);
        diamond.lineTo(static_cast<float>(x), cy + kDiamondSize);
        diamond.lineTo(static_cast<float>(x) - kDiamondSize, cy);
        diamond.closeSubPath();
        g.setColour(col);
        g.fillPath(diamond);
        g.setColour(col.darker(0.35f));
        g.strokePath(diamond, juce::PathStrokeType(0.8f));
    }
}

void PianoRollRenderer::drawF0SelectionHighlight(juce::Graphics& g,
                                                  const RenderContext& ctx,
                                                  PlacedContent item)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    if (item.content.f0Timeline.isEmpty()) return;
    const auto& pitchSnapshot = item.content.ownerSnapshot->pitchCurve;
    if (!pitchSnapshot || pitchSnapshot->size() == 0) return;
    if (item.content.notesPrimaryScheme) return;   // OpenDyne：notes-primary 无 F0 框选
    if (!ctx.hasF0Selection || ctx.f0SelectionRanges.empty()) return;

    if (!item.placement.projection.isValid()) return;

    const std::vector<float>* originalEnergy = &pitchSnapshot->getOriginalEnergy();
    if (originalEnergy->empty()) originalEnergy = nullptr;

    const PianoRollTimeMap map(item.placement.projection,
                               *item.content.renderGrid(), ctx.coords);
    const auto makeFrameToX = [&](int frame) -> float {
        return static_cast<float>(map.sourceToXExact(item.content.f0Timeline.timeAtFrame(frame)));
    };

    auto makeFrameToY = [&](int, float frequency) -> float {
        return ctx.coords.freqToY(frequency);
    };

    // 帧区间：全视口 [contentStartX, width] 上对单调不减的连续投影 X(f) 正向二分，
    // 首末帧各外扩 marginFrames 并 clamp；不做时间反算。
    const auto [startFrame, endFrame] = visibleFrameRange(map, item.content.f0Timeline,
        static_cast<int>(pitchSnapshot->size()), ctx.contentStartX, ctx.width);

    const auto themeId = UIColors::currentThemeId();
    const bool isAurora = themeId == ThemeId::Aurora;
    const bool isBlueBreeze = themeId == ThemeId::BlueBreeze;
    const bool isOverdose = themeId == ThemeId::Overdose;

    const juce::Colour selectionColour = ctx.originalF0Colour.brighter(isAurora ? 0.18f : 0.14f);
    const float baseLineWidth = isAurora ? 1.35f : ((isBlueBreeze || isOverdose) ? 1.15f : 1.25f);
    const float selectionLineWidth = baseLineWidth + (isAurora ? 0.85f : 0.65f);
    const juce::PathStrokeType selectionStrokeType(selectionLineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    const float glowLineWidth = selectionLineWidth + (isAurora ? 2.2f : 1.8f);
    const juce::PathStrokeType glowStrokeType(glowLineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    // 每个选中范围独立裁剪到可见窗口并绘制
    for (const auto& [selStartFrame, selEndFrame] : ctx.f0SelectionRanges) {
        const int selStart = std::max(selStartFrame, startFrame);
        const int selEnd = std::min(selEndFrame, endFrame);
        if (selEnd <= selStart) continue;

        const auto& originalF0 = pitchSnapshot->getOriginalF0();
        const int origEnd = std::min(selEnd, static_cast<int>(originalF0.size()));
        if (origEnd <= selStart) continue;

        auto selectionProducer = [&](auto&& sink) {
            sink(selStart, originalF0.data() + selStart, origEnd - selStart, 1.0f);
        };

        // 条带 = 全域：所有段命中，行为与基线一致。
        const auto visualSegments = buildF0VisualSegments(
            originalEnergy, origEnd, makeFrameToX, makeFrameToY, selectionProducer,
            std::numeric_limits<float>::lowest(), std::numeric_limits<float>::max());

        for (const auto& segment : visualSegments) {
            if (segment.points.empty()) continue;

            if (segment.points.size() == 1) {
                const auto& p = segment.points.front();
                juce::Path ptPath;
                ptPath.startNewSubPath(p.x - 0.01f, p.y);
                ptPath.lineTo(p.x + 0.01f, p.y);
                if (isAurora) {
                    g.setColour(selectionColour.withAlpha(0.10f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(selectionColour.withAlpha(0.96f));
                    g.strokePath(ptPath, selectionStrokeType);
                } else if (isBlueBreeze || isOverdose) {
                    g.setColour(selectionColour.withAlpha(0.075f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(selectionColour.withAlpha(0.96f));
                    g.strokePath(ptPath, selectionStrokeType);
                } else {
                    g.setColour(selectionColour.withAlpha(0.96f));
                    g.strokePath(ptPath, selectionStrokeType);
                }
                continue;
            }

            juce::Path runPath;
            appendLinearF0Path(runPath, segment.points, segment.pathFirst, segment.pathLast);

            if (isAurora) {
                g.setColour(selectionColour.withAlpha(0.10f));
                g.strokePath(runPath, glowStrokeType);
                g.setColour(selectionColour.withAlpha(0.96f));
                g.strokePath(runPath, selectionStrokeType);
            } else if (isBlueBreeze || isOverdose) {
                g.setColour(selectionColour.withAlpha(0.075f));
                g.strokePath(runPath, glowStrokeType);
                g.setColour(selectionColour.withAlpha(0.96f));
                g.strokePath(runPath, selectionStrokeType);
            } else {
                g.setColour(selectionColour.withAlpha(0.96f));
                g.strokePath(runPath, selectionStrokeType);
            }
        }
    }
}

void PianoRollRenderer::drawF0Curve(juce::Graphics& g,
                                     const RenderContext& ctx,
                                     PlacedContent item,
                                     F0VisualCacheStore& f0CacheStore)
{
    juce::Graphics::ScopedSaveState scopedClip(g);
    const auto& regionBounds = item.placement.projection;
    const int regionLeft = ctx.coords.timeToX(regionBounds.timelineStartSeconds);
    const int regionRight = ctx.coords.timeToX(regionBounds.timelineEndSeconds());
    if (regionRight <= regionLeft || !g.reduceClipRegion(regionLeft, 0, regionRight-regionLeft, ctx.height)) return;

    if (item.content.f0Timeline.isEmpty())
        return;

    const auto& pitchSnapshot = item.content.ownerSnapshot->pitchCurve;
    if (!pitchSnapshot || pitchSnapshot->size() == 0)
        return;

    const F0VisualCacheEntry* f0Cache = f0CacheStore.resolve(item.content.ownerSnapshot,
                                                             item.content.committedSnapshot,
                                                             item.placement.projection);

    // 绘制条带（屏幕 X 域，扩描边/辉光余量）决定段级命中域；全视口帧区间固定
    // 着色参考，命中段渐变使用真实端点，折线只覆盖条带周边且条带内与整绘一致。
    // X 域扩边先于时间映射——TimeGrid 压缩下按帧数换算会低估帧到条带边界的跨屏距离。
    constexpr float kStrokeGlowPx = 3.0f;  // Aurora 修正曲线 glow 半宽 2.475px 为全部 F0 线宽上界
    // 不钳到视口：中心在视口外半段的 glow 仍覆盖视口边缘列，段命中判定允许越界
    const float bandX0 = static_cast<float>(
        (ctx.rasterBounds.isEmpty() ? ctx.contentStartX : ctx.rasterBounds.getX())
            - static_cast<int>(kStrokeGlowPx));
    const float bandX1 = static_cast<float>(
        (ctx.rasterBounds.isEmpty() ? ctx.width : std::min(ctx.rasterBounds.getRight(), ctx.width))
            + static_cast<int>(kStrokeGlowPx));

    const std::vector<float>* originalEnergy = &pitchSnapshot->getOriginalEnergy();
    if (originalEnergy->empty()) originalEnergy = nullptr;

    const PianoRollTimeMap map(item.placement.projection,
                               *item.content.renderGrid(), ctx.coords);
    const auto makeFrameToX = [&](int frame) -> float {
        // 缓存命中：X = coords.timeToXExact(缓存 timeline 秒)。缓存条目的 timeline 秒
        // 由同一 (projection, timeGrid, 曲线帧时间) 经 sourceToTimeline 计算，与其复合链
        // sourceToXExact(t) = coords.timeToXExact(sourceToTimeline(t)) 逐位一致。
        if (f0Cache != nullptr)
            return static_cast<float>(ctx.coords.timeToXExact(f0Cache->timelineSeconds[static_cast<std::size_t>(frame)]));
        return static_cast<float>(map.sourceToXExact(item.content.f0Timeline.timeAtFrame(frame)));
    };

    auto makeFrameToY = [&](int, float frequency) -> float {
        return ctx.coords.freqToY(frequency);
    };

    // 帧区间：全视口 [contentStartX, width] 上对单调不减的连续投影 X(f) 正向二分，
    // 首末帧各外扩 marginFrames 并 clamp；不做时间反算。
    const auto [startFrame, endFrame] = visibleFrameRange(map, item.content.f0Timeline,
        static_cast<int>(pitchSnapshot->size()), ctx.contentStartX, ctx.width);

    if (ctx.passiveGuide || (ctx.lineOnlyMode && !ctx.drawGraphInOverlay)) {
        juce::Path ghost;
        int previous=-2;
        item.content.ownerSnapshot->forEachEffectiveF0Span(startFrame,endFrame,
            [&](int first,const float* f,int n,float gain) {
                for (int j=0;j<n;++j) {
                    const float hz=f[j]*gain;
                    if (!(hz>0.f)) continue;
                    const int frame=first+j;
                    float x=makeFrameToX(frame), y=makeFrameToY(frame,hz);
                    if (previous+1!=frame) ghost.startNewSubPath(x,y); else ghost.lineTo(x,y);
                    previous=frame;
                }
            },item.content.correctionCurve());
        g.setColour(ctx.passiveGuide ? juce::Colour(0xff94b3ca).withAlpha(.68f) :
            item.placement.sameTrackSibling?UIColors::accent:juce::Colour(0xff94b3ca).withAlpha(.64f));
        g.strokePath(ghost,juce::PathStrokeType(ctx.passiveGuide&&ctx.lineOnlyMode?2.35f:1.55f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
        return;
    }
    const auto themeId = UIColors::currentThemeId();
    const bool isAurora = themeId == ThemeId::Aurora;
    const bool isBlueBreeze = themeId == ThemeId::BlueBreeze;
    const bool isOverdose = themeId == ThemeId::Overdose;

    const auto makeFrameToColour = [&]() {
        const auto& notes = *item.content.displayNotes;
        return [&, noteIt = notes.begin(), noteEnd = notes.end(), hasNoteColour = false,
                currentNoteColour = item.placement.displayColour](int globalFrame) mutable -> juce::Colour {
            const double timeSec = item.content.f0Timeline.timeAtFrame(globalFrame);
            while (noteIt != noteEnd && noteIt->endTime <= timeSec) {
                ++noteIt;
                hasNoteColour = false;
            }
            if (noteIt != noteEnd && noteIt->startTime <= timeSec) {
                if (!hasNoteColour) {
                    currentNoteColour = computeNoteDisplayStyle(item, *noteIt).colour;
                    hasNoteColour = true;
                }
                return currentNoteColour;
            }
            return item.placement.displayColour;
        };
    };

    struct OklabColour { float l, a, b; };
    const auto toOklab = [](juce::Colour colour) {
        const auto linearise = [](float channel) {
            const float srgb = channel / 255.0f;
            return srgb <= 0.04045f ? srgb / 12.92f
                                    : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
        };
        const float r = linearise(static_cast<float>(colour.getRed()));
        const float g = linearise(static_cast<float>(colour.getGreen()));
        const float b = linearise(static_cast<float>(colour.getBlue()));
        const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
        const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
        const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
        return OklabColour {
            0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
            1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s
        };
    };
    const auto curveContrastColour = [&](juce::Colour noteColour, juce::Colour curveColour, float opacity) {
        const auto noteLab = toOklab(noteColour);
        const auto curveLab = toOklab(curveColour);
        const float deltaL = noteLab.l - curveLab.l;
        const float deltaA = noteLab.a - curveLab.a;
        const float deltaB = noteLab.b - curveLab.b;
        // Only add the outline when the main curve is perceptually close to its note fill.
        const bool lowContrast = std::sqrt(deltaL * deltaL + deltaA * deltaA + deltaB * deltaB) < 0.08f;
        const juce::Colour outline = noteLab.l < 0.55f
            ? juce::Colour(0xFFE8EDF2)
            : juce::Colour(0xFF101820);
        return outline.withAlpha(lowContrast ? opacity : 0.0f);
    };
    // 渐变色标稀疏（防长段 O(n²)：ColourGradient::addColour 顺序扫描插入，色标数
    // 决定其复杂度）：首末色标固定在位置 0 与 1（真实端点色，窄段不产生 <1 的
    // 末端位置或同位重复色标）；内部色标按 ≥2px 屏幕间隔统一采样，2px 内的颜色
    // 迁移由下一个色标承接。几何点列不变，只影响渐变色标数。
    const auto buildSparseGradient = [](const auto& points, float leftX, float rightX,
                                        auto&& colourAtPoint) {
        juce::ColourGradient gradient;
        gradient.isRadial = false;
        gradient.point1 = { leftX, 0.0f };
        gradient.point2 = { rightX, 0.0f };
        gradient.addColour(0.0, colourAtPoint(points.front()));
        const float span = rightX - leftX;
        if (span > 0.0f) {
            float lastStopX = points.front().x;
            for (std::size_t i = 1; i + 1 < points.size(); ++i) {
                const auto& point = points[i];
                if (point.x - lastStopX >= 2.0f) {
                    gradient.addColour(static_cast<double>((point.x - leftX) / span),
                                       colourAtPoint(point));
                    lastStopX = point.x;
                }
            }
        }
        gradient.addColour(1.0, colourAtPoint(points.back()));
        return gradient;
    };
    const auto buildContrastGradient = [&](const auto& points, float leftX, float rightX, float opacity,
                                           const auto& curveColourAtPoint) {
        return buildSparseGradient(points, leftX, rightX, [&](const auto& point) {
            return curveContrastColour(point.noteColour, curveColourAtPoint(point), opacity);
        });
    };

    // Use dark ink against filled notes only. An empty viewport may contain
    // a bare curve even if this clip has notes elsewhere. Use the full visible
    // frame span so every local redraw uses the same contrast.
    bool overNotes=false;
    if(item.content.notesPrimaryScheme && item.content.displayNotes){
        const auto& notes=*item.content.displayNotes;
        const auto first=item.content.f0Timeline.timeAtFrame(startFrame);
        const auto last=item.content.f0Timeline.timeAtFrame(endFrame);
        auto it=std::lower_bound(notes.begin(),notes.end(),first,
            [](const Note& n,double t){return n.startTime<t;});
        overNotes=(it!=notes.end() && it->startTime<=last)
            || (it!=notes.begin() && std::prev(it)->endTime>=first);
    }
    const auto curveInk=overNotes?juce::Colour(0xff28211c):ctx.correctedF0Colour;
    static const juce::Colour kLevelHotGold { 0xFFFFC24A };
    const auto blendLevelHotColour = [&](float hm) {
        const float hotMix = juce::jlimit(0.0f, 0.42f, hm);
        return curveInk.interpolatedWith(kLevelHotGold, hotMix);
    };

    // Draw original F0 (thin) — single contiguous span producer
    if (!item.content.notesPrimaryScheme) {
        const auto& originalF0 = pitchSnapshot->getOriginalF0();
        const int origStart = startFrame;
        const int origEnd = std::min(endFrame, static_cast<int>(originalF0.size()));

        auto originalProducer = [&](auto&& sink) {
            if (origStart < origEnd)
                sink(origStart, originalF0.data() + origStart, origEnd - origStart, 1.0f);
        };

        auto originalFrameToColour = makeFrameToColour();
        const auto visualSegments = buildF0VisualSegments(
            originalEnergy, origEnd, makeFrameToX, makeFrameToY, originalProducer,
            originalFrameToColour, bandX0, bandX1);

        const juce::Colour colour = ctx.originalF0Colour;
        const float alpha = 1.0f;

        const float lineWidth = isAurora ? 1.35f : ((isBlueBreeze || isOverdose) ? 1.15f : 1.25f);
        const juce::PathStrokeType strokeType(lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const float glowLineWidth = lineWidth + (isAurora ? 2.2f : 1.8f);
        const juce::PathStrokeType glowStrokeType(glowLineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType innerGlowStrokeType(lineWidth + 0.72f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

        for (const auto& segment : visualSegments) {
            if (segment.points.empty()) continue;

            if (segment.points.size() == 1) {
                const auto& p = segment.points.front();
                juce::Path ptPath;
                ptPath.startNewSubPath(p.x - 0.01f, p.y);
                ptPath.lineTo(p.x + 0.01f, p.y);
                if (isAurora) {
                    g.setColour(colour.withAlpha(alpha * 0.080f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(curveContrastColour(p.noteColour, colour, 0.46f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(colour.withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                } else if (isBlueBreeze || isOverdose) {
                    g.setColour(colour.withAlpha(alpha * 0.055f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(curveContrastColour(p.noteColour, colour, 0.40f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(colour.withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                } else {
                    g.setColour(curveContrastColour(p.noteColour, colour, 0.38f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(colour.withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                }
                continue;
            }

            juce::Path runPath;
            appendLinearF0Path(runPath, segment.points, segment.pathFirst, segment.pathLast);

            if (isAurora) {
                g.setColour(colour.withAlpha(alpha * 0.080f));
                g.strokePath(runPath, glowStrokeType);
                const auto edgeGradient = buildContrastGradient(segment.points, segment.points.front().x,
                    segment.points.back().x, 0.46f, [&](const auto&) { return ctx.originalF0Colour; });
                g.setGradientFill(edgeGradient);
                g.strokePath(runPath, innerGlowStrokeType);
                g.setColour(colour.withAlpha(1.0f));
                g.strokePath(runPath, strokeType);
            } else if (isBlueBreeze || isOverdose) {
                g.setColour(colour.withAlpha(alpha * 0.055f));
                g.strokePath(runPath, glowStrokeType);
                const auto edgeGradient = buildContrastGradient(segment.points, segment.points.front().x,
                    segment.points.back().x, 0.40f, [&](const auto&) { return ctx.originalF0Colour; });
                g.setGradientFill(edgeGradient);
                g.strokePath(runPath, innerGlowStrokeType);
                g.setColour(colour.withAlpha(1.0f));
                g.strokePath(runPath, strokeType);
            } else {
                const auto edgeGradient = buildContrastGradient(segment.points, segment.points.front().x,
                    segment.points.back().x, 0.38f, [&](const auto&) { return ctx.originalF0Colour; });
                g.setGradientFill(edgeGradient);
                g.strokePath(runPath, innerGlowStrokeType);
                g.setColour(colour.withAlpha(1.0f));
                g.strokePath(runPath, strokeType);
            }
        }
    }

    // Draw corrected F0 (thicker).
    // 拖拽预览 item 已携带临时 snapshot（noteDrag.previewSnapshot）：其 pitchCurve
    // 是 scratch + applyCorrectionToRange 的烘焙结果，OpenTune 的 shouldDrawCorrected
    // 由该临时 curve 的 correction layer 自然成立，无需任何覆盖注入。
    // OpenDyne（notesPrimaryScheme）：显示有效F0（修正段+回退OriginalF0）；
    // OpenTune：仅 correction segment 覆盖的区域（绘制的音符范围）派生CorrectedF0，
    // 其余区域只显示OriginalF0红色细线。
    const auto* correctionCurve = item.content.correctionCurve();
    if (ctx.drawGraphInOverlay) return;
    const bool shouldDrawCorrected = item.content.notesPrimaryScheme
        ? pitchSnapshot->hasOriginalF0Data()
        : correctionCurve->hasCorrectionLayer();
    if (shouldDrawCorrected) {
        auto correctedProducer = [&](auto&& sink) {
            if (item.content.notesPrimaryScheme)
                item.content.ownerSnapshot->forEachEffectiveF0Span(startFrame, endFrame, sink, correctionCurve);
            else
                correctionCurve->forEachCorrectionF0Span(startFrame, endFrame,
                    [&](int spanStartFrame, const float* values, int count) {
                        sink(spanStartFrame, values, count, 1.0f);
                    });
        };

        auto frameToColour = makeFrameToColour();

        // 发射/合并/长度判定语义在直算原语内（修正段守卫依赖窗口端点）；
        // 缓存只替换 makeFrameToX 的 X 源（timeline 秒），发射域仍是本窗口。
        const auto visualSegments = buildF0VisualSegments(
            originalEnergy, endFrame, makeFrameToX, makeFrameToY, correctedProducer,
            frameToColour, bandX0, bandX1);

        const float alpha = 1.0f;

        const float lineWidth = isAurora ? 2.25f : ((isBlueBreeze || isOverdose) ? 1.85f : 2.05f);
        const juce::PathStrokeType strokeType(lineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const float glowLineWidth = lineWidth + (isAurora ? 2.7f : 1.8f);
        const juce::PathStrokeType glowStrokeType(glowLineWidth, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType innerGlowStrokeType(lineWidth + 0.95f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
        const juce::PathStrokeType highlightStrokeType(juce::jmax(0.75f, lineWidth * 0.46f), juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

        for (const auto& segment : visualSegments) {
            if (segment.points.empty()) continue;

            if (segment.points.size() == 1) {
                const auto& p = segment.points.front();
                juce::Path ptPath;
                ptPath.startNewSubPath(p.x - 0.01f, p.y);
                ptPath.lineTo(p.x + 0.01f, p.y);
                if (isAurora) {
                    g.setColour(blendLevelHotColour(p.levelHotMix).withAlpha(alpha * 0.095f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(curveContrastColour(p.noteColour,
                        curveInk, 0.46f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(blendLevelHotColour(p.levelHotMix).withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                } else if (isBlueBreeze || isOverdose) {
                    g.setColour(blendLevelHotColour(p.levelHotMix).withAlpha(alpha * 0.070f));
                    g.strokePath(ptPath, glowStrokeType);
                    g.setColour(curveContrastColour(p.noteColour,
                        curveInk, 0.40f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(blendLevelHotColour(p.levelHotMix).withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                } else {
                    g.setColour(curveContrastColour(p.noteColour,
                        curveInk, 0.38f));
                    g.strokePath(ptPath, innerGlowStrokeType);
                    g.setColour(blendLevelHotColour(p.levelHotMix).withAlpha(1.0f));
                    g.strokePath(ptPath, strokeType);
                }
                continue;
            }

            juce::Path runPath;
            appendLinearF0Path(runPath, segment.points, segment.pathFirst, segment.pathLast);

            if (isAurora) {
                const auto& pts = segment.points;
                const float leftX = pts.front().x;
                const float rightX = pts.back().x;

                auto buildGradient = [&](float alphaScale, bool brighter = false) {
                    return buildSparseGradient(pts, leftX, rightX, [&](const auto& pt) {
                        const juce::Colour c = brighter
                            ? blendLevelHotColour(pt.levelHotMix).brighter(0.20f)
                            : blendLevelHotColour(pt.levelHotMix);
                        return c.withAlpha(alpha * alphaScale);
                    });
                };

                g.setGradientFill(buildGradient(0.095f));
                g.strokePath(runPath, glowStrokeType);
                g.setGradientFill(buildContrastGradient(pts, leftX, rightX, 0.46f,
                    [&](const auto&) { return curveInk; }));
                g.strokePath(runPath, innerGlowStrokeType);
                g.setGradientFill(buildGradient(1.0f));
                g.strokePath(runPath, strokeType);
                g.setGradientFill(buildGradient(0.15f, true));
                g.strokePath(runPath, highlightStrokeType);
            } else if (isBlueBreeze || isOverdose) {
                const auto& pts = segment.points;
                const float leftX = pts.front().x;
                const float rightX = pts.back().x;

                auto buildGradient = [&](float alphaScale, bool brighter = false) {
                    return buildSparseGradient(pts, leftX, rightX, [&](const auto& pt) {
                        const juce::Colour c = brighter
                            ? blendLevelHotColour(pt.levelHotMix).brighter(0.16f)
                            : blendLevelHotColour(pt.levelHotMix);
                        return c.withAlpha(alpha * alphaScale);
                    });
                };

                g.setGradientFill(buildGradient(0.070f));
                g.strokePath(runPath, glowStrokeType);
                g.setGradientFill(buildContrastGradient(pts, leftX, rightX, 0.40f,
                    [&](const auto&) { return curveInk; }));
                g.strokePath(runPath, innerGlowStrokeType);
                g.setGradientFill(buildGradient(1.0f));
                g.strokePath(runPath, strokeType);
                g.setGradientFill(buildGradient(0.12f, true));
                g.strokePath(runPath, highlightStrokeType);
            } else {
                const auto& pts = segment.points;
                const float leftX = pts.front().x;
                const float rightX = pts.back().x;

                const auto mainGradient = buildSparseGradient(pts, leftX, rightX, [&](const auto& pt) {
                    return blendLevelHotColour(pt.levelHotMix).withAlpha(1.0f);
                });
                g.setGradientFill(buildContrastGradient(pts, leftX, rightX, 0.38f,
                    [&](const auto&) { return curveInk; }));
                g.strokePath(runPath, innerGlowStrokeType);
                g.setGradientFill(mainGradient);
                g.strokePath(runPath, strokeType);

                // OpenDyne：极细深色描边叠加在 corrected F0 上
                if (item.content.notesPrimaryScheme) {
                    const auto kOpenDyneAccentStroke=juce::Colour(overNotes?0xff1c1d20u:0xffcd482au);
                    g.setColour((ctx.voiceColour.isTransparent()?kOpenDyneAccentStroke:ctx.voiceColour.darker(.5f)).withAlpha(0.65f));
                    g.strokePath(runPath, juce::PathStrokeType(0.55f,
                                                              juce::PathStrokeType::curved,
                                                              juce::PathStrokeType::rounded));
                }
            }
        }
    }
}

} // namespace OpenTune
