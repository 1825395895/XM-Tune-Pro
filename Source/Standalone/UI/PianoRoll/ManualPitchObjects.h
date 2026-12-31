#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Utils/ManualCorrectionEdit.h"
#include "Utils/Note.h"
#include "Utils/PitchCurve.h"
#include "Utils/F0Timeline.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace OpenTune {

// Each anchor is a sample. Only explicit control frames and endpoints are handles.
inline bool validGraphF0(float f) noexcept { return f >= 20.0f && f <= 2000.0f; }

struct ManualPitchAnchor
{
    double time = 0.0;
    float freq = 0.0f;
    // 是否是可被抓取/拖动的「手柄点」：
    //   * 一条线的首尾两个端点永远可抓（每条线两端各一个点）；
    //   * Line 工具手动放下的锚点可抓（interactive = true）；
    bool interactive = false;
    float baseline = 0.f;
    float reference = 0.f;

    float handlePitch() const noexcept { return validGraphF0(reference) ? reference : freq; }
};

struct ManualPitchObject
{
    enum class Kind : uint8_t { Line = 0, Curve = 1 };

    int id = 0;
    Kind kind = Kind::Line;
    std::vector<ManualPitchAnchor> anchors;
    bool selected = false;
    bool guideSelected = false;
    bool hasSelectedGuide() const { return selected && guideSelected && strengthAuthored; }
    // Box selection may cover only part of a long voiced object.
    std::vector<F0FrameRange> autoRanges;
    bool corrected = false;
    bool manual = false;
    PitchCorrectionSegment::ParameterSnapshot parameters;
    // A guide retains the moved baseline separately from its reference and output.
    bool strengthAuthored = false;
    int brushGapAfter = 0;
    bool cutAfter = false;  // Explicit scissors boundary during this editing session.
};

inline bool isInteractiveManualAnchor(const ManualPitchObject& object, int index)
{
    const int count = static_cast<int>(object.anchors.size());
    if (index < 0 || index >= count)
        return false;
    return index == 0 || index == count - 1
        || object.anchors[static_cast<size_t>(index)].interactive;
}

struct ManualPitchObjectState
{
    std::vector<ManualPitchObject> objects;
    int nextId = 1;

    // 从内容快照重建对象的同步键：快照指针变化时再比对哈希。
    const PitchCurveSnapshot* syncedCurve = nullptr;
    uint64_t syncedManualSignature = 0;
    bool hasSyncedSignature = false;

    // Arrow 拖拽（整个对象或单个锚点）
    bool draggingBody = false;
    bool dragGuide = false;
    bool draggingAnchor = false;
    int dragObjectId = 0;
    int dragAnchorIndex = -1;
    float dragStartMouseFreq = 0.0f;
    float dragDeltaSemitones = 0.0f;
    bool dragDirty = false;
    std::vector<ManualPitchObject> dragBaseline;

    // Arrow 空区框选
    std::vector<F0FrameRange> timeRanges;
    std::vector<F0FrameRange> rangeBase;
    int rangeAnchor = -1;
    void clearTimeSelection() {
        timeRanges.clear();
        rangeBase.clear();
        rangeAnchor = -1;
    }
    bool boxSelecting = false;
    bool boxAdditive = false;
    juce::Point<int> boxStart;
    juce::Point<int> boxCurrent;

    // 幽灵锚点：只记录当前鼠标附近最近的一个锚点；鼠标接近才显示，
    // 两个锚点挨得很近时也只显示距离最近的那一个。
    juce::Point<float> hoverMousePos;
    bool hoverMouseValid = false;
    int hoveredAnchorObjectId = 0;
    int hoveredAnchorIndex = -1;

    void clearHover()
    {
        hoverMousePos = {};
        hoverMouseValid = false;
        hoveredAnchorObjectId = 0;
        hoveredAnchorIndex = -1;
    }

    void clearDrag()
    {
        draggingBody = false;
        dragGuide = false;
        draggingAnchor = false;
        dragObjectId = 0;
        dragAnchorIndex = -1;
        dragStartMouseFreq = 0.0f;
        dragDeltaSemitones = 0.0f;
        dragDirty = false;
        dragBaseline.clear();
    }

    void clearBoxSelect()
    {
        boxSelecting = false;
        boxAdditive = false;
        boxStart = {};
        boxCurrent = {};
    }
};

inline uint64_t hashManualFloat(uint64_t h, float value) noexcept
{
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    h ^= static_cast<uint64_t>(bits);
    h *= 1099511628211ull;
    return h;
}

inline uint64_t computeManualSegmentsSignature(const PitchCurveSnapshot* curve) noexcept
{
    uint64_t h = 1469598103934665603ull;
    if (curve == nullptr)
        return h;
    // 所有被渲染的修正段（含音符自动修正 NoteBased）都是可见的「音高线」，
    // 必须纳入对象层签名，否则鼠标命中/剪刀会落到没有对象的黄线上。
    for (const auto& seg : curve->getCorrectionSegments()) {
        h = (h ^ static_cast<uint64_t>(seg.brushGapAfter)) * 1099511628211ull;
        for (float f : seg.referenceF0) h = hashManualFloat(h, f);
        for (int frame : seg.controlFrames)
            h = (h ^ static_cast<uint64_t>(frame)) * 1099511628211ull;
        h = hashManualFloat(h, seg.parameterSnapshot.retuneSpeed);
        h ^= static_cast<uint64_t>(seg.source);
        h *= 1099511628211ull;
        h ^= static_cast<uint64_t>(seg.startFrame);
        h *= 1099511628211ull;
        h ^= static_cast<uint64_t>(seg.endFrame);
        h *= 1099511628211ull;
        h ^= static_cast<uint64_t>(seg.f0Data.size());
        h *= 1099511628211ull;
        for (float f0 : seg.f0Data)
            h = hashManualFloat(h, f0);
        h ^= static_cast<uint64_t>(seg.baseF0Data.size());
        h *= 1099511628211ull;
        for (float f0 : seg.baseF0Data)
            h = hashManualFloat(h, f0);
    }
    // 还没有修正段时对象层是从原唱 F0 建出来的：把原始 F0 也纳入签名，
    // 分析结果更新（首次分析完成等）时才会重建可编辑的初始线。
    const auto& original = curve->getOriginalF0();
    h ^= static_cast<uint64_t>(original.size());
    h *= 1099511628211ull;
    for (float f0 : original)
        h = hashManualFloat(h, f0);
    return h;
}

inline F0FrameRange graphFrameRange(const ManualPitchObject& object, const F0Timeline& timeline)
{
    if (object.anchors.empty() || timeline.isEmpty()) return {};
    return {timeline.nearestFrameBoundary(object.anchors.front().time),
            std::min(timeline.endFrameExclusive(), timeline.nearestFrameBoundary(object.anchors.back().time) + 1)};
}

// Both saved and preview geometry use the same sample positions, including
// the final visible sample. Guide percentages are measured in semitones.
inline float pitchTowardGuide(float base, float guide, float strength) noexcept
{
    if (strength <= 0.f || base == guide) return base;
    if (strength >= 1.f) return guide;
    return base * std::exp2(strength * std::log2(guide / base));
}

inline std::vector<ManualCorrectionOp> planManualPitchObjectOps(
    const ManualPitchObject& object, const std::vector<float>& original,
    const F0Timeline& timeline, AudioEditingScheme::Scheme scheme, float strength = 0.4f,
    const std::vector<float>* effective = nullptr)
{
    const auto range = graphFrameRange(object, timeline);
    if (range.isEmpty()) return {};
    auto params = object.parameters;
    const bool freehand = object.kind == ManualPitchObject::Kind::Curve;
    strength = freehand ? 1.0f : std::clamp(strength, 0.0f, 1.0f);
    params.retuneSpeed = strength;
    const bool existingGuide = !freehand && object.strengthAuthored;
    const auto& points = object.anchors;
    if (existingGuide && points.size() != static_cast<size_t>(range.endFrameExclusive - range.startFrame))
        return {};
    size_t cursor = 0;
    auto ops = planManualCorrectionOps(scheme, original, range, [&](int frame) {
        const auto i = static_cast<size_t>(frame);
        if (i >= original.size() || !validGraphF0(original[i])) return 0.0f;
        if (existingGuide) return points[static_cast<size_t>(frame - range.startFrame)].reference;
        if (!freehand && effective && (i >= effective->size() || !validGraphF0((*effective)[i]))) return 0.f;
        if (points.size() == 1) return points.front().freq;
        const double time = timeline.timeAtFrame(frame);
        while (cursor + 1 < points.size() - 1 && points[cursor + 1].time <= time) ++cursor;
        const auto& a = points[cursor];
        const auto& b = points[cursor + 1];
        const float target = time <= a.time ? a.freq : time >= b.time ? b.freq
            : interpolateLogF0(a.freq, b.freq, static_cast<float>((time - a.time) / (b.time - a.time)));
        if (!validGraphF0(target)) return 0.0f;
        return target;
    }, freehand ? PitchCorrectionSegment::Source::HandDraw
                : PitchCorrectionSegment::Source::LineAnchor, params);
    size_t opIndex = 0;
    for (auto& op : ops) {
        if (op.endFrameExclusive == range.endFrameExclusive) op.brushGapAfter = object.brushGapAfter;
        if (freehand) {
            op.baseF0Data = op.f0Data;
            continue;
        }
        op.referenceF0 = op.f0Data;
        op.baseF0Data.resize(op.f0Data.size());
        for (size_t k = 0; k < op.f0Data.size(); ++k) {
            const size_t i = static_cast<size_t>(op.startFrame) + k;
            const float base = existingGuide ? points[i - range.startFrame].baseline
                : (effective ? *effective : original)[i];
            if (!validGraphF0(base) || !validGraphF0(op.referenceF0[k])) return {};
            op.baseF0Data[k] = base;
            op.f0Data[k] = pitchTowardGuide(base, op.referenceF0[k], strength);
        }
    }
    for (const auto& a : object.anchors) {
        if (!a.interactive) continue;
        const int frame = timeline.nearestFrameBoundary(a.time);
        while (opIndex < ops.size() && ops[opIndex].endFrameExclusive <= frame) ++opIndex;
        if (opIndex == ops.size()) break;
        auto& op = ops[opIndex];
        if (frame > op.startFrame && frame < op.endFrameExclusive - 1)
            op.controlFrames.push_back(frame);
    }
    return ops;
}

inline bool manualObjectFrameBounds(const ManualPitchObject& object,
                                    const F0Timeline& timeline,
                                    int& startFrame, int& endFrameExclusive)
{
    startFrame = 0;
    endFrameExclusive = 0;
    if (object.anchors.empty() || timeline.isEmpty())
        return false;
    const auto range = graphFrameRange(object, timeline);
    if (range.isEmpty())
        return false;
    startFrame = range.startFrame;
    endFrameExclusive = range.endFrameExclusive;
    return true;
}

// The editor owns every visible voiced frame, including untouched regions
// between corrections. Only explicit manual boundaries split a voiced run.
inline void rebuildManualPitchObjects(ManualPitchObjectState& state,
                                      const PitchCurveSnapshot* curve,
                                      const F0Timeline& timeline,
                                      const std::vector<F0FrameRange>& restored = {})
{
    auto previous = std::move(state.objects);
    state.objects.clear();
    state.clearHover();
    if (!curve || timeline.isEmpty()) return;
    const auto& original = curve->getOriginalF0();
    const int n = std::min(timeline.endFrameExclusive(), static_cast<int>(original.size()));
    const auto& segments = curve->getCorrectionSegments();
    std::vector<const PitchCorrectionSegment*> owner(static_cast<size_t>(n), nullptr);
    std::vector<bool> controls(static_cast<size_t>(n), false);
    for (const auto& seg : segments) {
        for (int i = std::max(0, seg.startFrame); i < std::min(n, seg.endFrame); ++i)
            if (static_cast<size_t>(i - seg.startFrame) < seg.f0Data.size())
                owner[static_cast<size_t>(i)] = &seg;
        for (int i : seg.controlFrames)
            if (i >= 0 && i < n) controls[static_cast<size_t>(i)] = true;
    }
    // A restored area is raw audio again. Isolate it in the editor so that
    // dragging it cannot pull an adjoining untouched syllable along with it.
    std::vector<bool> boundary;
    if (!restored.empty()) {
        boundary.resize(static_cast<size_t>(n), false);
        for (const auto& range : restored)
            for (int edge : {range.startFrame, range.endFrameExclusive})
                if (edge >= 0 && edge < n) boundary[static_cast<size_t>(edge)] = true;
    }
    const PitchCorrectionSegment* lastManual = nullptr;
    ManualPitchObject* active = nullptr;
    for (int i = 0; i < n; ++i) {
        const auto index = static_cast<size_t>(i);
        float target = original[index];
        if (!validGraphF0(target)) {
            active = nullptr;
            continue;
        }
        const auto* seg = owner[index];
        const auto* manual = seg && isManualCorrectionSource(seg->source) ? seg : nullptr;
        if (!active || manual != lastManual || active->corrected != (seg != nullptr)
            || (!boundary.empty() && boundary[index])) {
            active = &state.objects.emplace_back();
            active->id = state.nextId++;
            active->strengthAuthored = manual && manual->source == PitchCorrectionSegment::Source::LineAnchor
                && manual->referenceF0.size() == manual->f0Data.size()
                && manual->baseF0Data.size() == manual->f0Data.size()
                && std::all_of(manual->referenceF0.begin(), manual->referenceF0.end(), validGraphF0)
                && std::all_of(manual->baseF0Data.begin(), manual->baseF0Data.end(), validGraphF0);
            if (manual) active->brushGapAfter = manual->brushGapAfter;
            if (manual) active->parameters = manual->parameterSnapshot;
            if (!active->strengthAuthored) active->kind = ManualPitchObject::Kind::Curve;
        }
        active->manual = manual != nullptr;
        lastManual = manual;
        if (seg) {
            const auto k = static_cast<size_t>(i - seg->startFrame);
            if (validGraphF0(seg->f0Data[k])) target = seg->f0Data[k];
            active->corrected = true;
            if (active->strengthAuthored) {
                active->anchors.push_back({timeline.timeAtFrame(i), target, controls[index],
                                           seg->baseF0Data[k], seg->referenceF0[k]});
                continue;
            }
        }
        active->anchors.push_back({ timeline.timeAtFrame(i), target, controls[index] });
    }
    size_t cutIndex=0;
    for (auto& obj:state.objects) {
        const auto last=obj.anchors.back().time;
        while (cutIndex<previous.size() && previous[cutIndex].anchors.back().time<last) ++cutIndex;
        if (cutIndex<previous.size() && previous[cutIndex].anchors.back().time==last)
            obj.cutAfter=previous[cutIndex].cutAfter;
    }
    size_t j = 0;
    for (auto& obj : state.objects) {
        const auto a = obj.anchors.front().time;
        const auto b = obj.anchors.back().time;
        while (j < previous.size() && previous[j].anchors.back().time < a) ++j;
        for (size_t k = j; k < previous.size() && previous[k].anchors.front().time <= b; ++k) {
            const auto& old = previous[k];
            if (old.selected && old.anchors.front().time <= (a + b) * 0.5
                && old.anchors.back().time >= (a + b) * 0.5) {
                obj.selected = true;
                obj.guideSelected = obj.strengthAuthored && old.hasSelectedGuide();
                obj.autoRanges = old.autoRanges;
                break;
            }
        }
    }
}

inline void markManualPitchObjectsSynced(ManualPitchObjectState& state,
                                         const PitchCurveSnapshot* curve)
{
    state.syncedCurve = curve;
    state.syncedManualSignature = computeManualSegmentsSignature(curve);
    state.hasSyncedSignature = true;
}

// 外部内容（撤销/重做、音符自动修正等）变化时重建；本工具自己提交后应当调用
// markManualPitchObjectsSynced() 直接标记同步，保持对象/锚点/剪开状态不变。
inline void syncManualPitchObjects(ManualPitchObjectState& state,
                                   const PitchCurveSnapshot* curve,
                                   const F0Timeline& timeline)
{
    if (state.syncedCurve == curve)
        return;
    const uint64_t signature = computeManualSegmentsSignature(curve);
    if (state.hasSyncedSignature && signature == state.syncedManualSignature) {
        state.syncedCurve = curve;
        return;
    }
    state.clearDrag();
    state.clearBoxSelect();
    rebuildManualPitchObjects(state, curve, timeline);
    state.syncedCurve = curve;
    state.syncedManualSignature = signature;
    state.hasSyncedSignature = true;
}

inline ManualPitchObject* findManualPitchObject(ManualPitchObjectState& state, int id) noexcept
{
    for (auto& obj : state.objects)
        if (obj.id == id)
            return &obj;
    return nullptr;
}

inline const ManualPitchObject* findManualPitchObject(const ManualPitchObjectState& state,
                                                      int id) noexcept
{
    for (const auto& obj : state.objects)
        if (obj.id == id)
            return &obj;
    return nullptr;
}

} // namespace OpenTune
