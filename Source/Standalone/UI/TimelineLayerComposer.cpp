#include "TimelineLayerComposer.h"
#include "UIColors.h"
#include "ThemeTokens.h"
#include "../../Utils/ScaleUiMapping.h"
#include "../../Utils/TimeCoordinate.h"
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>

namespace OpenTune {

// ============================================================================
// 刻度间隔选择
// ============================================================================

double TimelineLayerComposer::selectBeatInterval(double pixelsPerBeat) {
    if (pixelsPerBeat < 2.5) return 32.0;
    if (pixelsPerBeat < 5.0) return 16.0;
    if (pixelsPerBeat < 10.0) return 8.0;
    if (pixelsPerBeat < 40.0) return 4.0;
    return 1.0;
}

double TimelineLayerComposer::selectMarkerInterval(double pixelsPerSecond) {
    if (pixelsPerSecond < 1.33) return 60.0;
    if (pixelsPerSecond < 4.0) return 30.0;
    if (pixelsPerSecond < 8.0) return 10.0;
    if (pixelsPerSecond < 60.0) return 5.0;
    return 1.0;
}

namespace {

/** Bars 网格的一次解析：拍长、稀疏步距（拍号分子的整数倍）、可见拍索引区间。
 *  网格线与标尺共用，秒 → 拍索引只有 TimeCoordinate::stepIndexAtOrBefore 一处判据。 */
struct BeatGrid
{
    double  beatSeconds = 0.0;
    int64_t beatInterval = 1;
    int64_t startBeat = 0;
    int64_t endBeat = 0;
    int64_t numerator = 1;
};

BeatGrid beatGridFor(const RenderParams& params, double pixelsPerSecond,
                     double clipStartSeconds, double clipEndSeconds, int64_t maxBeatCount)
{
    BeatGrid grid;
    grid.beatSeconds = TimeCoordinate::beatSecondsFor(params.tempo, params.timeSigDenominator);
    grid.numerator = params.timeSigNumerator > 0 ? params.timeSigNumerator : 1;
    if (!(grid.beatSeconds > 0.0))
        return grid;

    grid.beatInterval = static_cast<int64_t>(
        TimelineLayerComposer::selectBeatInterval(pixelsPerSecond * grid.beatSeconds));
    if (grid.beatInterval > 1)
        grid.beatInterval = ((grid.beatInterval + grid.numerator - 1) / grid.numerator) * grid.numerator;

    const int64_t firstVisible = TimeCoordinate::stepIndexAtOrBefore(clipStartSeconds, grid.beatSeconds);
    grid.startBeat = (firstVisible / grid.beatInterval) * grid.beatInterval;
    grid.endBeat = TimeCoordinate::stepIndexAtOrBefore(clipEndSeconds, grid.beatSeconds) + 1;
    if (maxBeatCount > 0 && grid.endBeat - grid.startBeat > maxBeatCount)
        grid.endBeat = grid.startBeat + maxBeatCount;
    return grid;
}

} // namespace

// ============================================================================
// resolveRulerStyle — 从 themeId 推导 ruler 视觉样式
// ============================================================================
TimelineRulerStyle TimelineLayerComposer::resolveRulerStyle(const std::string& viewKind, ThemeId themeId) {
    TimelineRulerStyle style;
    const bool isArrangement = (viewKind == "arrangement");

    if (themeId == ThemeId::Aurora) {
        style.labelColour = UIColors::textSecondary.withMultipliedAlpha(1.0f);
        style.tickColour = UIColors::pianoRollGrid.withAlpha(0.6f);
        style.separatorColour = UIColors::pianoRollGrid.withAlpha(0.6f);
        style.tickStroke = isArrangement ? 1.0f : 0.7f;
    } else if (themeId == ThemeId::BlueBreeze) {
        style.labelColour = UIColors::textSecondary.withAlpha(0.80f);
        style.tickColour = UIColors::pianoRollGrid.withAlpha(0.08f);
        style.separatorColour = UIColors::pianoRollGrid.withAlpha(0.06f);
        style.tickStroke = 0.7f;
    } else if (themeId == ThemeId::Overdose) {
        style.labelColour = UIColors::textSecondary.withAlpha(0.58f);
        style.tickColour = UIColors::pianoRollGrid.withAlpha(0.10f);
        style.separatorColour = UIColors::pianoRollGrid.withAlpha(0.08f);
        style.tickStroke = 0.7f;
    } else if (themeId == ThemeId::MilkCoral) {
        // 奶咖珊瑚：暖棕刻度 + 清晰但克制的标尺分隔
        style.labelColour = UIColors::textSecondary;
        style.tickColour = UIColors::pianoRollGrid.withAlpha(0.46f);
        style.separatorColour = UIColors::pianoRollGrid.withAlpha(0.62f);
        style.tickStroke = isArrangement ? 1.0f : 0.8f;
    } else {
        style.labelColour = UIColors::textSecondary;
        style.tickColour = UIColors::gridLine;
        style.separatorColour = UIColors::panelBorder;
        style.tickStroke = 1.0f;
    }
    return style;
}

// ============================================================================
// resolveGridLineColour — 业务语义统一：同一主题同一 grid token，同一 minor alpha
// Bars 仅在小节线使用 major alpha；Seconds 永远使用 minor alpha
// ============================================================================
static juce::Colour resolveGridLineColour(ThemeId themeId, bool isMeasure) {
    if (themeId == ThemeId::Aurora)
        return UIColors::pianoRollGrid.withAlpha(isMeasure ? 0.8f : 0.44f);
    if (themeId == ThemeId::BlueBreeze)
        return UIColors::pianoRollGrid.withAlpha(isMeasure ? 0.040f : 0.016f);
    if (themeId == ThemeId::Overdose)
        return UIColors::pianoRollGrid.withAlpha(isMeasure ? 0.10f : 0.05f);
    if (themeId == ThemeId::MilkCoral)
        return UIColors::pianoRollGrid.withAlpha(isMeasure ? 0.78f : 0.42f);
    if (themeId == ThemeId::DarkBlueGrey)
        return UIColors::textSecondary.withAlpha(0.18f);
    return UIColors::panelBorder.withAlpha(isMeasure ? 0.35f : 0.25f);
}

// ============================================================================
// drawGridLines — 在 tile 内按 absolute time 绘制网格线
// ============================================================================
void TimelineLayerComposer::drawGridLines(juce::Graphics& g, const RenderParams& params) {
    const int w = params.viewportWidth;
    const int h = params.viewportHeight;
    const auto themeId = static_cast<ThemeId>(params.themeId);
    const double pps = params.pixelsPerSecond;

    if (params.displayMode == TimelineDisplayMode::Bars) {
        // ── performance: narrow beat range to clip bounds ──
        const auto clip = g.getClipBounds();
        constexpr int kGridClipPadX = 2;
        const double gridClipStartTime = params.visibleStartSeconds +
            static_cast<double>(std::max(0, clip.getX() - kGridClipPadX)) / pps;
        const double gridClipEndTime = params.visibleStartSeconds +
            static_cast<double>(std::min(w, clip.getRight() + kGridClipPadX)) / pps;

        const BeatGrid grid = beatGridFor(params, pps, gridClipStartTime,
                                          std::min(gridClipEndTime, params.visibleEndSeconds), 2000);

        for (int64_t beatIndex = grid.startBeat; beatIndex <= grid.endBeat; beatIndex += grid.beatInterval) {
            const double time = TimeCoordinate::stepsToSeconds(beatIndex, grid.beatSeconds);
            int pixelX = static_cast<int>(std::llround((time - params.visibleStartSeconds) * pps));
            if (pixelX < -2 || pixelX > w + 2) continue;

            const bool isMeasure = (beatIndex % grid.numerator) == 0;
            g.setColour(resolveGridLineColour(themeId, isMeasure));
            g.drawVerticalLine(pixelX, 0.0f, static_cast<float>(h));
        }
    } else { // Seconds — 永远 minor alpha
        double markerInterval = selectMarkerInterval(pps);
        if (markerInterval < 0.001) markerInterval = 1.0;

        const auto clip = g.getClipBounds();
        constexpr int kGridClipPadX = 2;
        const double gridClipStartTime = params.visibleStartSeconds +
            static_cast<double>(std::max(0, clip.getX() - kGridClipPadX)) / pps;
        const double gridClipEndTime = params.visibleStartSeconds +
            static_cast<double>(std::min(w, clip.getRight() + kGridClipPadX)) / pps;

        double startTime = gridClipStartTime;
        if (startTime < 0.0) startTime = 0.0;
        const int64_t firstGridIndex =
            TimeCoordinate::stepIndexAtOrBefore(startTime, markerInterval);
        double endTime = std::min(gridClipEndTime, params.visibleEndSeconds);

        const auto minorColour = resolveGridLineColour(themeId, false);
        for (int64_t gridIndex = firstGridIndex;
             TimeCoordinate::stepsToSeconds(gridIndex, markerInterval) < endTime + markerInterval;
             ++gridIndex) {
            const double time = TimeCoordinate::stepsToSeconds(gridIndex, markerInterval);
            int pixelX = static_cast<int>(std::llround((time - params.visibleStartSeconds) * pps));
            if (pixelX < -2 || pixelX > w + 2) continue;

            g.setColour(minorColour);
            g.drawVerticalLine(pixelX, 0.0f, static_cast<float>(h));
        }
    }
}

// ============================================================================
// drawTimeRuler — 在 tile 内绘制时间标尺
// ============================================================================
void TimelineLayerComposer::drawTimeRuler(juce::Graphics& g, const RenderParams& params) {
    const int rulerHeight = params.rulerHeight;
    const juce::Rectangle<int> rulerPaintBounds { 0, 0, params.viewportWidth, rulerHeight };

    const auto themeId = static_cast<ThemeId>(params.themeId);
    const auto rulerStyle = resolveRulerStyle(params.viewKind, themeId);
    const double pps = params.pixelsPerSecond;

    int rulerTop = 0;
    int rulerBottom = rulerHeight;

    // Bottom separator line — Arrangement 的 separator 由组件层绘制
    if (params.viewKind != "arrangement") {
        g.setColour(rulerStyle.separatorColour);
        g.drawLine(0.0f, static_cast<float>(rulerBottom),
                   static_cast<float>(rulerPaintBounds.getWidth()), static_cast<float>(rulerBottom),
                   rulerStyle.tickStroke);
    }

    if (params.displayMode == TimelineDisplayMode::Bars) {
        // ── performance: narrow beat range to clip bounds ──
        const auto clip = g.getClipBounds();
        const double rulerClipStartTime = params.visibleStartSeconds +
            static_cast<double>(std::max(0, clip.getX() - kRulerLabelPaintOverflowX)) / pps;
        const double rulerClipEndTime = params.visibleStartSeconds +
            static_cast<double>(std::min(params.viewportWidth, clip.getRight() + kRulerLabelPaintOverflowX)) / pps;

        const BeatGrid grid = beatGridFor(params, pps, rulerClipStartTime,
                                          std::min(rulerClipEndTime, params.visibleEndSeconds), 0);

        g.setFont(UIColors::getUIFontExact((themeId==ThemeId::MilkCoral||themeId==ThemeId::Aurora)?16.0f:13.0f));

        for (int64_t beatIndex = grid.startBeat; beatIndex <= grid.endBeat; beatIndex += grid.beatInterval) {
            const double time = TimeCoordinate::stepsToSeconds(beatIndex, grid.beatSeconds);
            int pixelX = static_cast<int>(std::llround((time - params.visibleStartSeconds) * pps));

            g.setColour(rulerStyle.tickColour);
            g.drawLine(static_cast<float>(pixelX), static_cast<float>(rulerBottom - 10),
                       static_cast<float>(pixelX), static_cast<float>(rulerBottom),
                       rulerStyle.tickStroke);

            const auto position = TimeCoordinate::barBeatForBeatIndex(beatIndex, grid.numerator);
            juce::String label = (grid.beatInterval >= grid.numerator)
                ? juce::String(static_cast<long long>(position.bar))
                : juce::String::formatted("%lld.%lld", static_cast<long long>(position.bar),
                                          static_cast<long long>(position.beat));

            g.setColour(rulerStyle.labelColour);
            juce::Rectangle<int> labelRect { pixelX - 27, rulerTop + 2, 54, rulerHeight - 12 };
            if (labelRect.getX() < 0)
                labelRect.setX(0);
            if(params.viewKind=="pianoroll"&&labelRect.getRight()>params.viewportWidth)continue;
            g.drawText(label, labelRect, juce::Justification::centred, false);
        }
    } else { // Seconds
        double markerInterval = selectMarkerInterval(pps);

        // ── performance: narrow time range to clip bounds ──
        const auto clip = g.getClipBounds();
        const double rulerClipStartTime = params.visibleStartSeconds +
            static_cast<double>(std::max(0, clip.getX() - kRulerLabelPaintOverflowX)) / pps;
        const double rulerClipEndTime = params.visibleStartSeconds +
            static_cast<double>(std::min(params.viewportWidth, clip.getRight() + kRulerLabelPaintOverflowX)) / pps;

        double startTime = rulerClipStartTime;
        if (startTime < 0.0) startTime = 0.0;
        const int64_t firstMarkerIndex =
            TimeCoordinate::stepIndexAtOrBefore(startTime, markerInterval);
        double endTime = std::min(rulerClipEndTime, params.visibleEndSeconds);

        g.setFont(UIColors::getUIFontExact((themeId==ThemeId::MilkCoral||themeId==ThemeId::Aurora)?16.0f:13.0f));
        for (int64_t markerIndex = firstMarkerIndex;
             TimeCoordinate::stepsToSeconds(markerIndex, markerInterval) < endTime;
             ++markerIndex) {
            const double time = TimeCoordinate::stepsToSeconds(markerIndex, markerInterval);
            int pixelX = static_cast<int>(std::llround((time - params.visibleStartSeconds) * pps));

            g.setColour(rulerStyle.tickColour);
            g.drawLine(static_cast<float>(pixelX), static_cast<float>(rulerBottom - 10),
                       static_cast<float>(pixelX), static_cast<float>(rulerBottom),
                       rulerStyle.tickStroke);

            const juce::String timeStr = formatSecondsRulerLabel(static_cast<int>(time));

            g.setColour(rulerStyle.labelColour);
            juce::Rectangle<int> labelRect { pixelX - 27, rulerTop + 2, 54, rulerHeight - 12 };
            if (labelRect.getX() < 0)
                labelRect.setX(0);
            if(params.viewKind=="pianoroll"&&labelRect.getRight()>params.viewportWidth)continue;
            g.drawText(timeStr, labelRect, juce::Justification::centred, false);
        }
    }
}

// ============================================================================
// drawLaneStripRepeats — 垂直 lane strip
// ============================================================================
void TimelineLayerComposer::drawLaneStripRepeats(juce::Graphics& g, const RenderParams& params, float contrast) {
    const auto themeId = static_cast<ThemeId>(params.themeId);
    const float pixelsPerSemitone = params.pixelsPerSemitone;
    const float worldTopY = params.worldTopY;
    const bool isScaleAssist = params.scaleAssistEnabled;
    const float yOffset = laneBackgroundYOffset(
        static_cast<PianoGridStyle>(params.gridStyle), pixelsPerSemitone);

    const int w = params.viewportWidth;
    const int h = params.viewportHeight;
    const bool isAurora = themeId == ThemeId::Aurora;
    const bool isMilkCoral = themeId == ThemeId::MilkCoral;
    static constexpr float minMidi = 24.0f;
    static constexpr float maxMidi = 108.0f;

    const bool effectiveScaleAssist = isScaleAssist;
    const auto inScalePitchClass = effectiveScaleAssist
        ? buildInScalePitchClasses(params.scaleType, params.scaleRootNote)
        : std::array<bool, 12>{};

    for (int midi = static_cast<int>(minMidi); midi <= static_cast<int>(maxMidi); ++midi) {
        float y = (maxMidi - static_cast<float>(midi)) * pixelsPerSemitone - worldTopY + yOffset;
        float laneH = pixelsPerSemitone;

        if (y < -laneH || y > h) continue;

        const int pitchClass = ((midi % 12) + 12) % 12;
        const bool inScale = effectiveScaleAssist
            && inScalePitchClass[static_cast<std::size_t>(pitchClass)];

        // 角色由 classifyPitchRow 统一决定：
        // 物理键明暗：物理黑/白键；音阶明暗：调内/调外
        // 调内→WhiteKey（亮），调外→BlackKey（暗），Chromatic 全True→WhiteKey
        const auto role = classifyPitchRow(params.showPianoKeyboard, effectiveScaleAssist, midi, inScale);

        if (!params.pitchCenterLine)
        {
            if (isAurora || isMilkCoral) {
                auto lane = isAurora ? UIColors::pianoRollLane : juce::Colour(MilkCoral::Colors::LaneOutScale);
                const auto bg = UIColors::pianoRollBackground;
                const float strength=juce::jlimit(0.f,2.f,contrast);
                if (strength>1.f) lane=lane.interpolatedWith(UIColors::pianoRollGrid,(strength-1.f)*.35f);
                else lane=bg.interpolatedWith(lane,strength);
                g.setColour(role==PitchRowVisualRole::BlackKey ? lane : bg);
                g.fillRect(0.f,y,float(w),laneH);
            }
            else switch (role) {
                case PitchRowVisualRole::BlackKey:
                    // 暗色 lane（物理键明暗：物理黑键；音阶明暗：调外）
                    if (isAurora) {
                        g.setColour(UIColors::glassSurface.withAlpha(0.095f));
                    } else {
                        g.setColour((themeId == ThemeId::BlueBreeze || themeId == ThemeId::Overdose)
                            ? UIColors::pianoRollLane.withAlpha(0.16f)
                            : UIColors::backgroundDark.withAlpha(0.3f));
                    }
                    g.fillRect(0.0f, y, static_cast<float>(w), laneH);
                    break;

                case PitchRowVisualRole::WhiteKey:
                    // 亮色 lane（物理键明暗：物理白键；音阶明暗：调内）
                    if (isAurora) {
                        g.setColour(UIColors::pianoRollLane.withAlpha(0.032f));
                        g.fillRect(0.0f, y, static_cast<float>(w), laneH);
                    }
                    break;
            }
        }
        // ↑ 音准线打开时：不再画「调内/调外」行色块（AutoTune 式纯背景 + 中线）

        // row separators — 音准线打开时隐藏行分隔线，只保留各行中间的横线（AutoTune 式）
        if (!params.pitchCenterLine) {
            const auto rowLineColour = isMilkCoral || isAurora
                ? UIColors::pianoRollGrid.withAlpha(juce::jlimit(.08f,.8f,contrast*.34f))
                : (isAurora
                    ? UIColors::pianoRollGrid.withAlpha(0.022f)
                    : ((themeId == ThemeId::BlueBreeze || themeId == ThemeId::Overdose)
                        ? UIColors::pianoRollGrid.withAlpha(0.030f) : UIColors::panelBorder.withAlpha(0.25f)));
            g.setColour(rowLineColour);
            g.drawLine(0.0f, y, static_cast<float>(w), y,
                       (isMilkCoral || isAurora || themeId == ThemeId::BlueBreeze || themeId == ThemeId::Overdose) ? 0.55f : 1.0f);
        }

        // 音准线：「明暗音阶」下方的开关打开后，每行中央画一条「标准音高」中线（AutoTune 式）。
        // 线的对比度跟随该行的音阶角色 —— 调内更实、调外更灰，与行底色同一套调式对比度。
        if (params.pitchCenterLine) {
            const float centerY = y + laneH * 0.5f;
            const float lineThickness = juce::jlimit(1.0f, 2.2f, laneH * 0.075f);
            juce::Colour lineColour;
            if (isMilkCoral || isAurora) {
                lineColour = UIColors::textSecondary.withAlpha(
                    effectiveScaleAssist ? (inScale ? 0.38f : 0.16f) : 0.24f);
            } else {
                lineColour = UIColors::pianoRollGrid.withAlpha(
                    effectiveScaleAssist ? (inScale ? 0.55f : 0.26f) : 0.42f);
            }
            g.setColour(lineColour);
            g.fillRect(0.0f, centerY - lineThickness * 0.5f, static_cast<float>(w), lineThickness);
        }
    }
}

// ============================================================================
// formatSecondsRulerLabel
// ============================================================================
juce::String TimelineLayerComposer::formatSecondsRulerLabel(int totalSeconds)
{
    if (totalSeconds == 0)
        return "0";
    const auto digits = TimeCoordinate::clockDigitsFor(static_cast<double>(totalSeconds));
    return juce::String::formatted("%02d:%02d", static_cast<int>(digits.minutes), digits.seconds);
}

} // namespace OpenTune
