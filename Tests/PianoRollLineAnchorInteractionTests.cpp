#include "Standalone/UI/PianoRoll/PianoRollToolHandler.h"
#include "Utils/F0Timeline.h"
#include "Inference/PCNSFHifiGANVocoder.h"
#include "DSP/MelSpectrogram.h"
#include "Utils/PitchCurve.h"
#include "Utils/TimeGrid.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <iostream>
#include <memory>
#include <utility>
#include <vector>

#include "TestAssert.h"

namespace {

using namespace OpenTune;

constexpr int kContentStartX = 60;
constexpr int kRulerHeight = 30;

bool nearDouble(double actual, double expected, double tolerance = 1.0e-9)
{
    return OpenTune::TestSupport::nearlyEqual(actual, expected, tolerance);
}

// 直接驱动 PianoRollToolHandler 的 Context：真实 InteractionState / ViewMapper，
// 只把内容快照、编辑提交和通知换成记录器。
struct InteractionHarness
{
    InteractionState state;
    std::vector<Note> notes;
    std::vector<float> originalF0{ 100.0f, 100.0f, 0.0f, 0.0f, 200.0f, 200.0f };
    std::shared_ptr<const PitchCurveSnapshot> pitchCurve;
    std::shared_ptr<const EditableContentSnapshot> contentSnapshot;
    std::shared_ptr<const TimeGridSnapshot> timeGrid;

    std::vector<std::pair<double, bool>> playheadChanges;
    int pitchCurveEditedCount = 0;
    int invalidateCount = 0;
    int cursorSetCount = 0;
    juce::MouseCursor lastCursor;
    int editManualCorrectionCount = 0;
    std::vector<ManualCorrectionOp> lastOps;
    ManualCorrectionEditStatus editStatus = ManualCorrectionEditStatus::Applied;

    InteractionHarness()
    {
        pitchCurve = std::make_shared<const PitchCurveSnapshot>(
            originalF0,
            std::vector<float>(originalF0.size(), 1.0f),
            std::vector<PitchCorrectionSegment>{},
            160,
            16000.0);
        // 3 秒 identity 网格：测试要把 x 映射到不同帧。bootstrapIdentity 只有
        // 0.001 秒，会把所有像素夹到同一个源时间。
        timeGrid = TimeGridSnapshot::makeIdentity(3.0);
        auto snapshot = std::make_shared<EditableContentSnapshot>();
        snapshot->notes = notes;
        snapshot->pitchCurve = pitchCurve;
        snapshot->timeGrid = timeGrid;
        contentSnapshot = snapshot;
    }

    PianoRollToolHandler::Context makeContext()
    {
        PianoRollToolHandler::Context ctx;
        ctx.getState = [this]() -> InteractionState& { return state; };
        ctx.getViewMapper = []() {
            ViewMapper mapper;
            mapper.visibleStartSeconds = 0.0;
            mapper.pixelsPerSecond = 100.0;
            mapper.contentStartX = kContentStartX;
            mapper.contentWidth = 600;
            mapper.contentHeight = 600;
            mapper.pixelsPerSemitone = 10.0f;
            mapper.verticalScrollOffset = 0.0f;
            mapper.maxMidi = 127.0f;
            return mapper;
        };
        ctx.contentOriginY = kRulerHeight;
        ctx.getCommittedNotes = [this]() -> const std::vector<Note>& { return notes; };
        ctx.getDisplayNotes = [this]() -> const std::vector<Note>& { return notes; };
        ctx.clearNoteDraft = []() {};
        ctx.parameterTargetWillChange = []() {};
        ctx.getEditableContentSnapshot = [this]() { return contentSnapshot; };
        ctx.getPianoKeyWidth = []() { return kContentStartX; };
        ctx.getContentProjection = []() {
            return ContentTimelineProjection{ 0.0, 3.0, 0.0, 3.0 };
        };
        ctx.getLineAnchorPreviewBounds = [this](const PianoRollToolHandler::PointerView& view) {
            const auto& drawing = state.drawing;
            if (!view.timeMap || drawing.pendingAnchors.empty())
                return juce::Rectangle<int>{};
            const int anchor = view.sourceToX(drawing.pendingAnchors.back().time);
            const int cursor = juce::roundToInt(drawing.currentMousePos.x);
            return juce::Rectangle<int>(std::min(anchor, cursor), kRulerHeight,
                                        std::abs(anchor - cursor) + 1, view.mapper.contentHeight);
        };
        ctx.getHandDrawPreviewBounds = [](const auto&) { return juce::Rectangle<int>{}; };
        ctx.getRetuneSpeed = []() { return 0.73f; };
        ctx.getLineSnapStrength = []() { return 0.73f; };
        ctx.getShortcutSettings = []() -> const KeyShortcutConfig::KeyShortcutSettings& {
            static const KeyShortcutConfig::KeyShortcutSettings settings;
            return settings;
        };
        ctx.getVibratoDepth = []() { return 0.2f; };
        ctx.getVibratoRate = []() { return 5.5f; };
        ctx.getAudioEditingScheme = []() {
            return AudioEditingScheme::Scheme::CorrectedF0Primary;
        };
        ctx.invalidateInteractionPreview = [this](const juce::Rectangle<int>&) { ++invalidateCount; };
        ctx.setMouseCursor = [this](const juce::MouseCursor& cursor) {
            lastCursor = cursor;
            ++cursorSetCount;
        };
        ctx.grabKeyboardFocus = []() {};
        ctx.notifyPlayheadChange = [this](double time, bool commit) {
            playheadChanges.emplace_back(time, commit);
        };
        ctx.notifyPitchCurveEdited = [this](int, int) { ++pitchCurveEditedCount; };
        ctx.editManualCorrection = [this](std::vector<ManualCorrectionOp> ops,
                                          int, int, juce::String) {
            ++editManualCorrectionCount;
            lastOps = std::move(ops);
            return ManualCorrectionEditResult{ editStatus, {} };
        };
        ctx.getPitchCurve = [this]() { return pitchCurve; };
        ctx.getF0Timeline = [this]() { return F0Timeline::forCurve(*pitchCurve); };
        ctx.getActiveContentTimeGrid = [this]() { return timeGrid; };
        return ctx;
    }
};

juce::MouseEvent makeMouseEvent(juce::Component& component, int x, int y, int numberOfClicks = 1, int extraMods = 0)
{
    const auto source = juce::Desktop::getInstance().getMainMouseSource();
    const juce::Point<float> position(static_cast<float>(x), static_cast<float>(y));
    const juce::Time now = juce::Time::getCurrentTime();
    return juce::MouseEvent(source, position, juce::ModifierKeys::leftButtonModifier | extraMods, 1.0f,
                            0.0f, 0.0f, 0.0f, 0.0f, &component, &component, now, position, now,
                            numberOfClicks, false);
}

// Optional integration test against the actual locally bundled model.
bool checkGraphVocoder(juce::Component&)
{
    const auto path = juce::SystemStats::getEnvironmentVariable("OPENTUNE_TEST_HIFIGAN", {});
    if (path.isEmpty()) return true;
#if defined(ORT_API_MANUAL_INIT)
    Ort::InitApi();
#endif
    Ort::Env env(ORT_LOGGING_LEVEL_ERROR, "GraphTest");
    Ort::SessionOptions options;
    options.SetIntraOpNumThreads(2);
#if JUCE_WINDOWS
    auto session = std::make_unique<Ort::Session>(env, path.toWideCharPointer(), options);
#else
    auto session = std::make_unique<Ort::Session>(env, path.toRawUTF8(), options);
#endif
    PCNSFHifiGANVocoder vocoder(std::move(session));
    constexpr int frames = 90, rate = 44100, hop = 512;
    const F0Timeline timeline(hop, rate, frames);
    std::vector<float> original(frames, 220.f);
    ManualPitchObject line;
    const float requested = 220.f * std::exp2(2.f / 12.f);
    line.anchors = {{0., requested}, {timeline.timeAtFrame(frames - 1), requested}};
    auto ops = planManualPitchObjectOps(line, original, timeline,
        AudioEditingScheme::Scheme::CorrectedF0Primary, 1.f);
    if (ops.size() != 1 || ops.front().f0Data.size() != frames) return false;
    const auto& target = ops.front().f0Data;
    PitchCorrectionSegment seg(0, frames, target, PitchCorrectionSegment::Source::LineAnchor);
    PitchCurveSnapshot curve(original, std::vector<float>(frames, 1.f), {seg}, hop, rate);
    if (!curve.rangeNeedsVocoder(0, frames)) return false;
    std::vector<float> input(frames * hop);
    for (int i = 0; i < static_cast<int>(input.size()); ++i)
        for (int k = 1; k <= 12; ++k)
            input[i] += static_cast<float>(0.2 * std::sin(juce::MathConstants<double>::twoPi * 220 * k * i / rate) / k);
    MelSpectrogramConfig cfg;
    cfg.nMels = vocoder.getConditioningBins();
    cfg.fMax = vocoder.getFMax();
    auto spec = computeLogMelSpectrogram(input.data(), static_cast<int>(input.size()), frames, cfg);
    if (!spec.ok()) return false;
    auto conditioning = std::move(spec).value();
    Ort::RunOptions run;
    auto audio = vocoder.synthesize(target, std::vector<float>(frames, 1.f),
        conditioning.data(), conditioning.size(), run);
    if (audio.size() != input.size()) return false;
    double best = -1.;
    int period = 0;
    for (int lag = 145; lag <= 230; ++lag) {
        double cross = 0., xx = 0., yy = 0.;
        for (int i = 5000; i < 40000; ++i) {
            const double x = audio[i], y = audio[i - lag];
            cross += x*y; xx += x*x; yy += y*y;
        }
        const double score = cross / std::sqrt(xx * yy + 1.e-15);
        if (score > best) { best = score; period = lag; }
    }
    if (period == 0) return false;
    const double hz = static_cast<double>(rate) / period;
    std::cout << "Graph HiFi-GAN: target " << requested << " Hz, measured " << hz
              << " Hz, autocorrelation " << best << std::endl;
    return best > .6 && std::abs(hz - requested) < 3.;
}

bool checkNativePitchContract(juce::Component&)
{
    constexpr int count = 100;
    const F0Timeline timeline(441, 44100., count, 3.0);
    std::vector<float> source(count);
    for (int i = 0; i < count; ++i) source[i] = 220.f + 4.f * std::sin(0.27f * i);
    const auto scheme = AudioEditingScheme::Scheme::CorrectedF0Primary;
    auto moved = source;
    for (auto& value : moved) value *= std::exp2(2.f / 12.f);
    for (const float strength : {0.f, .4f, .5f, 1.f}) {
        const float target = 261.6256f;
        ManualPitchObject line;
        line.anchors = {{timeline.timeAtFrame(0), target}, {timeline.timeAtFrame(count - 1), target}};
        const auto graph = planManualPitchObjectOps(line, source, timeline, scheme, strength, &moved);
        if (graph.size() != 1 || graph[0].baseF0Data != moved || graph[0].f0Data.size() != count) return false;
        float worstCents = 0.f;
        for (size_t i = 0; i < count; ++i) {
            const double expected = std::pow(moved[i], 1.-strength) * std::pow(target, double(strength));
            const float cents = static_cast<float>(1200. * std::log2(graph[0].f0Data[i] / expected));
            worstCents = std::max(worstCents, std::abs(cents));
        }
        if (worstCents > 0.005f) return false;
        PitchCorrectionSegment segment(0, count, graph[0].f0Data, graph[0].source);
        PitchCurveSnapshot saved(source, std::vector<float>(count, 1.f), {segment}, 441, 44100.);
        for (int i = 0; i < count; ++i) if (!saved.isVocoderFrame(i)) return false;
        std::cout << "Moved curve toward guide, strength " << strength
                  << ", max error " << worstCents << " cents, native vocoder route" << std::endl;
    }
    return true;
}

bool checkGraphGestures(juce::Component& component)
{
    InteractionHarness h;
    auto ctx = h.makeContext();
    std::optional<ScaleSnapConfig> testScale;
    ctx.getActiveScaleSnap=[&]{return testScale;};
    auto mapper = ctx.getViewMapper();
    mapper.maxMidi = 80.f;
    mapper.pixelsPerSecond = 400.0;
    ctx.getViewMapper = [mapper] { return mapper; };
    ctx.getLineSnapStrength = [] { return .4f; };
    h.originalF0.assign(101, 220.f);
    h.originalF0[50] = 0.f;
    h.originalF0[16] = 222.15f;
    h.originalF0[17] = 219.9f;
    h.pitchCurve = std::make_shared<const PitchCurveSnapshot>(
        h.originalF0, std::vector<float>(101, 1.f), std::vector<PitchCorrectionSegment>{}, 160, 16000.);
    auto publish = [&] {
        auto snap = std::make_shared<EditableContentSnapshot>(*h.contentSnapshot);
        snap->pitchCurve = h.pitchCurve;
        h.contentSnapshot = snap;
    };
    publish();
    ctx.editManualCorrection = [&](std::vector<ManualCorrectionOp> ops, int, int, juce::String) {
        ++h.editManualCorrectionCount;
        if (h.editStatus != ManualCorrectionEditStatus::Applied)
            return ManualCorrectionEditResult{h.editStatus, {}};
        auto edit = PitchCurve::fromSnapshot(h.pitchCurve);
        for (const auto& op : ops) {
            if (op.clearRange) edit->clearCorrectionRange(op.startFrame, op.endFrameExclusive);
            else edit->setManualCorrectionRange(op.startFrame, op.endFrameExclusive, op.f0Data,
                                                op.source, op.parameterSnapshot, op.baseF0Data, op.controlFrames, op.referenceF0, op.brushGapAfter);
        }
        h.lastOps = ops;
        h.pitchCurve = edit->getSnapshot();
        publish();
        return ManualCorrectionEditResult{h.editStatus, h.contentSnapshot};
    };
    PianoRollToolHandler handler(std::move(ctx));
    handler.setLineOnlyMode(true);
    auto& state = h.state.manualPitchObjects;
    auto event = [&](int frame, int dy = 0, int clicks = 1) {
        return makeMouseEvent(component, 60 + 4 * frame, kRulerHeight + 230 + dy, clicks);
    };
    auto drag = [&](int frame, int from, int to) {
        handler.mouseDown(event(frame, from));
        handler.mouseDrag(event(frame, to));
        handler.mouseUp(event(frame, to));
    };
    auto close = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    drag(1, 2, 2);
    if (state.objects.size() != 2 || h.editManualCorrectionCount != 0) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    drag(27, 0, -10);
    if (h.editManualCorrectionCount != 1 || h.lastOps.size() != 1 || h.lastOps[0].startFrame != 0
        || h.lastOps[0].endFrameExclusive != 50) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    const auto moved = h.lastOps[0].f0Data;
    for (size_t i = 0; i < moved.size(); ++i)
        if (!close(moved[i], h.originalF0[i] * std::exp2(1.f / 12.f))) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    drag(49, -10, -20);
    if (!close(h.lastOps[0].f0Data.front(), moved.front())
        || !close(h.lastOps[0].f0Data.back(), moved.back() * std::exp2(1.f / 12.f))) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    const int beforeHandle = h.editManualCorrectionCount;
    handler.mouseDown(event(75, 0, 2));
    handler.mouseUp(event(75, 0, 2));
    if (h.editManualCorrectionCount != beforeHandle || !state.objects[1].anchors[24].interactive) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    drag(75, 0, -20);
    if (h.lastOps.front().controlFrames != std::vector<int>{75}) return false;
    if (!close(h.lastOps.front().f0Data.front(), 220.f)
        || !close(h.lastOps.front().f0Data.back(), 220.f)
        || !close(h.lastOps.front().f0Data[24], 220.f * std::exp2(2.f / 12.f))
        || h.lastOps.front().f0Data[15] <= 220.f) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    auto beforeCut = h.pitchCurve;
    handler.setTool(ToolId::Scissors);
    handler.mouseDown(event(66, -12));
    handler.mouseUp(event(66, -12));
    if (state.objects.size() != 3 || h.lastOps.size() != 2) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    const auto middle = h.lastOps[0].f0Data;
    auto joined = middle;
    joined.insert(joined.end(), h.lastOps[1].f0Data.begin(), h.lastOps[1].f0Data.end());
    if (joined != beforeCut->getCorrectionSegments().back().f0Data) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    ManualPitchObjectState restored;
    rebuildManualPitchObjects(restored, h.pitchCurve.get(), F0Timeline::forCurve(*h.pitchCurve));
    if (restored.objects.size() != 3 || !restored.objects[2].anchors[9].interactive) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    handler.setTool(ToolId::Select);
    state.objects[0].selected = state.objects[2].selected = true;
    state.objects[1].selected = false;
    drag(27, -16, -26);
    if (h.lastOps.size() != 2 || h.pitchCurve->getCorrectionSegments().size() != 3
        || h.pitchCurve->getCorrectionSegments()[1].f0Data != middle) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    const auto before = state.objects[0].anchors.front().freq;
    h.editStatus = ManualCorrectionEditStatus::Failed;
    drag(27, -26, -46);
    if (state.objects[0].anchors.front().freq != before) { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    h.editStatus = ManualCorrectionEditStatus::Applied;
    const int edits = h.editManualCorrectionCount;
    handler.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey), nullptr);
    if (h.editManualCorrectionCount != edits + 1 || h.pitchCurve->getCorrectionSegments().size() != 1
        || h.pitchCurve->getCorrectionSegments().front().f0Data != middle || state.objects.size() != 3)
        { std::cerr << "Graph gesture failed at " << __LINE__ << std::endl; return false; }
    handler.setTool(ToolId::LineAnchor);
    handler.mouseDown(event(30, 0));
    handler.mouseDrag(event(60, -20));
    handler.mouseUp(event(60, -20));
    if (h.lastOps.size() != 2 || h.lastOps[0].startFrame != 30 || h.lastOps[0].endFrameExclusive != 50
        || h.lastOps[1].startFrame != 51 || h.lastOps[1].endFrameExclusive != 61
        || h.pitchCurve->getCorrectionSegments().back().endFrame != 66) return false;
    const auto created = h.lastOps[1];
    if (created.parameterSnapshot.retuneSpeed != .4f ||
        !std::equal(created.baseF0Data.begin(), created.baseF0Data.end(), middle.begin())) return false;
    for (float amount : {0.f, .5f, 1.f, .4f}) {
        if (!handler.reapplyLineAnchorStrength(amount) || h.lastOps.size() != 2) return false;
        const auto& op = h.lastOps[1];
        if (op.baseF0Data != created.baseF0Data || op.referenceF0 != created.referenceF0
            || (amount == 0.f && op.f0Data != created.baseF0Data)
            || (amount == 1.f && op.f0Data != created.referenceF0)
            || (amount == .4f && op.f0Data != created.f0Data)) return false;
    }
    handler.setTool(ToolId::Select);
    handler.keyPressed(juce::KeyPress(juce::KeyPress::upKey), nullptr);
    if (h.lastOps.size() != 2 || !close(h.lastOps[1].baseF0Data.front(),
        created.baseF0Data.front() * std::exp2(1.f/12.f))) return false;
    const auto transposed = h.lastOps[1].baseF0Data;
    handler.keyPressed(juce::KeyPress(juce::KeyPress::deleteKey), nullptr);
    if (h.lastOps.size() != 2 || h.lastOps[1].f0Data != transposed || !h.lastOps[1].referenceF0.empty()) return false;
    handler.setTool(ToolId::HandDraw);
    handler.mouseDown(event(54, -55));
    handler.mouseDrag(event(47, -38));
    handler.mouseUp(event(47, -38));
    if (h.lastOps.size() != 2 || h.lastOps[0].brushGapAfter != 1
        || h.lastOps[0].startFrame != 47 || h.lastOps[1].endFrameExclusive != 55
        || h.pitchCurve->getOriginalF0()[50] != 0.f) return false;

    // A cut, already moved passage. No generated Note blocks in this capture.
    const auto reset = [&] {
        h.originalF0.assign(101, 220.f);
        h.originalF0[50] = 0.f;
        std::vector<PitchCorrectionSegment> segs;
        for (const auto& interval : std::vector<F0FrameRange>{{0, 20}, {20, 35}, {35, 50}, {51, 101}}) {
            std::vector<float> f;
            for (int i=interval.startFrame; i<interval.endFrameExclusive; ++i)
                f.push_back((i < 20 ? 224.f : i < 35 ? 230.f : i < 50 ? 239.f : 244.f)
                            * std::exp2(float(i%3 - 1)/120.f));
            segs.emplace_back(interval.startFrame, interval.endFrameExclusive, f,
                              PitchCorrectionSegment::Source::HandDraw);
        }
        h.pitchCurve = std::make_shared<const PitchCurveSnapshot>(h.originalF0,
            std::vector<float>(101, 1.f), segs, 160, 16000.);
        publish();
        state = ManualPitchObjectState{};
        h.lastOps.clear();
    };
    reset();
    handler.setTool(ToolId::Range);
    auto range = [&](int a, int b) {
        handler.mouseDown(event(a, -46));
        handler.mouseDrag(event(b, 37));
        handler.mouseUp(event(b, 37));
    };
    using Result = PianoRollToolHandler::GraphAutoResult;
    // Legacy optimisation split continuous audio into several editable objects.
    // A partial selection should repair boundaries inside it, preserving outside values.
    const auto outside=h.pitchCurve->getCorrectionSegments();
    range(7,43);
    if (handler.applyGraphAuto(.45f,.55f)!=Result::Applied || h.lastOps.size()!=1
        || state.objects.size()!=2 || state.objects.front().anchors.size()!=50) {
        std::cerr<<"optimised curve fragmented"<<std::endl;return false;
    }
    const auto& merged=h.pitchCurve->getCorrectionSegments().front();
    if (merged.startFrame!=0 || merged.endFrame!=50
        || !std::equal(merged.f0Data.begin(),merged.f0Data.begin()+7,outside[0].f0Data.begin())
        || !std::equal(merged.f0Data.begin()+43,merged.f0Data.end(),outside[2].f0Data.begin()+8)
        || h.pitchCurve->getOriginalF0()[50]!=0.f) return false;
    handler.setTool(ToolId::Select);
    state.clearTimeSelection();
    const auto preDrag=merged.f0Data;
    const int dy=-int(std::round(120.*std::log2(preDrag[9]/220.)));
    drag(9,dy,dy-10);
    if (h.lastOps.size()!=1 || h.lastOps.front().f0Data.size()!=50
        || !close(h.lastOps.front().f0Data.back(),preDrag.back()*std::exp2(1.f/12.f))) {
        std::cerr<<"whole contour drag failed"<<std::endl; return false;
    }
    reset();
    handler.setTool(ToolId::Range);
    range(0,100);
    if (handler.applyGraphAuto(.45f,.55f)!=Result::Applied || h.lastOps.size()!=2
        || h.lastOps[0].endFrameExclusive!=50 || h.lastOps[1].startFrame!=51
        || h.lastOps[0].brushGapAfter!=1 || state.objects.size()!=2) return false;
    std::cout<<"Contour joins old fragments, whole-line drag, untouched margins and silent gap passed"<<std::endl;
    {
        // Old melody edits left 90-110 ms of original pitch at ends and between edits.
        h.originalF0.assign(101,220.f);
        h.originalF0[100]=0.f;
        h.pitchCurve=std::make_shared<const PitchCurveSnapshot>(h.originalF0,
            std::vector<float>(101,1.f),std::vector<PitchCorrectionSegment>{
            PitchCorrectionSegment(9,40,std::vector<float>(31,392.f),PitchCorrectionSegment::Source::HandDraw),
            PitchCorrectionSegment(50,89,std::vector<float>(39,392.f),PitchCorrectionSegment::Source::HandDraw)},
            160,16000.);
        publish();
        state=ManualPitchObjectState{};
        h.lastOps.clear();
        handler.setTool(ToolId::Range);
        range(0,100);
        if (handler.applyGraphAuto(.97f,.86f)!=Result::Applied) return false;
        const auto& fixed=h.pitchCurve->getCorrectionSegments();
        if (fixed.size()!=1 || fixed[0].startFrame!=0 || fixed[0].endFrame<100) return false;
        const auto& v=fixed.front().f0Data;
        float low=*(std::min_element)(v.begin(),v.begin()+100);
        std::cout<<"Contour old align gaps, lowest Hz "<<low<<std::endl;
        if (low<375.f || h.pitchCurve->getOriginalF0()[45]!=220.f) return false;
    }
    for (int root : {0,7}) {
        const auto value=PitchUtils::midiToFreq(65.8f);
        h.originalF0.assign(101,220.f);
        h.pitchCurve=std::make_shared<const PitchCurveSnapshot>(h.originalF0,
            std::vector<float>(101,1.f),std::vector<PitchCorrectionSegment>{
                PitchCorrectionSegment(0,101,std::vector<float>(101,value),PitchCorrectionSegment::Source::HandDraw)},
            160,16000.);
        publish();
        state=ManualPitchObjectState{};
        testScale=ScaleSnapConfig{root,ScaleMode::Major};
        range(8,90);
        if (handler.applyGraphAuto(.45f,.55f)!=Result::Applied || h.lastOps.size()!=1) return false;
        float now=PitchUtils::freqToMidi(h.pitchCurve->getCorrectionSegments().front().f0Data[40]);
        std::cout<<"Edited MIDI 65.8, root "<<root<<" major -> "<<now<<std::endl;
        if ((root==0 && !(now<65.8f && now>65.f)) || (root==7 && !(now>65.8f && now<66.f))) return false;
    }
    testScale.reset();
    reset();
    handler.setTool(ToolId::Scissors);
    handler.mouseDown(event(10,-3));
    handler.mouseUp(event(10,-3));
    if (!state.objects.front().cutAfter) {std::cerr<<"missing user cut"<<std::endl;return false;}
    const int cutEnd=int(state.objects.front().anchors.size());
    handler.setTool(ToolId::Range);
    range(0,49);
    if (handler.applyGraphAuto(.45f,.55f)!=Result::Applied ||
        h.lastOps.size()!=2 || h.lastOps.front().endFrameExclusive!=cutEnd) {
        std::cerr<<"optimisation lost user cut"<<std::endl;return false;
    }
    reset();
    range(27,11);
    if (state.timeRanges.size() != 1 || state.timeRanges[0].startFrame != 11
        || state.timeRanges[0].endFrameExclusive != 27) return false;
    const auto previous = h.pitchCurve;
    const int preAuto = h.editManualCorrectionCount;
    if (handler.applyGraphAuto() != Result::Applied || h.lastOps.size() != 2
        || h.editManualCorrectionCount != preAuto + 1 || h.lastOps[0].startFrame != 11
        || h.lastOps[1].endFrameExclusive != 27) return false;
    const auto& first = h.lastOps[0];
    const float offset = 1200.f * std::log2(first.f0Data[0]/previous->getCorrectionSegments()[0].f0Data[11]);
    if (std::abs(offset - .4f * 1200.f * std::log2(220.f/224.f)) > .005f) return false;
    for (const auto& op : h.lastOps) {
        if (op.source != PitchCorrectionSegment::Source::HandDraw || !op.referenceF0.empty()) return false;
        const auto& before = previous->getCorrectionSegments()[op.startFrame < 20 ? 0 : 1];
        for (int i = op.startFrame; i < op.endFrameExclusive; ++i) {
            const float a = op.f0Data[i-op.startFrame] / before.f0Data[i-before.startFrame];
            const float b = op.f0Data.front() / before.f0Data[op.startFrame-before.startFrame];
            if (std::abs(a-b) > .000001f) return false;
        }
    }
    reset();
    if (handler.restoreGraphPitch() || !h.lastOps.empty()) return false;
    range(14, 26);
    if (!handler.canEditSelection(false) || !handler.canEditSelection(true) || !handler.restoreGraphPitch()) return false;
    if (h.lastOps.size() != 1 || !h.lastOps.front().clearRange || handler.canEditSelection(false)) return false;
    const auto& kept = h.pitchCurve->getCorrectionSegments();
    if (kept.size() != 4 || kept[0].endFrame != 14 || kept[1].startFrame != 26
        || kept[0].f0Data.back() != previous->getCorrectionSegments()[0].f0Data[13]
        || kept[1].f0Data.front() != previous->getCorrectionSegments()[1].f0Data[6]) return false;
    handler.setTool(ToolId::Select);
    drag(20, 0, -10);
    if (h.lastOps.size() != 1 || h.lastOps[0].clearRange || h.lastOps[0].startFrame != 14
        || h.lastOps[0].endFrameExclusive != 26 || !close(h.lastOps[0].f0Data[6], 220.f * std::exp2(1.f/12.f)))
        return false;
    handler.setTool(ToolId::Range);
    range(20,21);
    if (!handler.restoreGraphPitch()) return false;
    handler.setTool(ToolId::Select);
    drag(20,0,10);
    if (h.lastOps.size() != 1 || h.lastOps[0].clearRange || h.lastOps[0].startFrame != 20
        || h.lastOps[0].endFrameExclusive != 21 || !close(h.lastOps[0].f0Data[0], 220.f * std::exp2(-1.f/12.f)))
        return false;
    handler.setTool(ToolId::Range);
    range(0,101);
    if (!handler.restoreGraphPitch() || !h.pitchCurve->getCorrectionSegments().empty()) return false;
    handler.setTool(ToolId::Select);
    drag(15,0,-10);
    if (h.lastOps.size()!=1 || h.lastOps[0].startFrame!=0 || h.lastOps[0].endFrameExclusive!=50
        || h.lastOps[0].clearRange) return false;
    handler.setTool(ToolId::Range);
    // Restore beyond the already edited boundary and keep the neighbouring raw tail independent.
    range(27,50);
    if (!handler.restoreGraphPitch()) return false;
    range(18,38);
    if (!handler.restoreGraphPitch()) return false;
    handler.setTool(ToolId::Select);
    drag(28,0,-10);
    if (h.lastOps.size()!=1 || h.lastOps[0].startFrame!=18 || h.lastOps[0].endFrameExclusive!=38
        || h.lastOps[0].clearRange) return false;
    handler.setTool(ToolId::Range);
    std::cout << "Re-edit after reset: range, singleton, full reset and untouched neighbour passed" << std::endl;
    std::cout << "Range restore: exact bounds and both neighbours preserved" << std::endl;
    reset();
    range(13, 29);
    if (!handler.glueSelection() || h.lastOps.size() != 1 || state.objects.size() != 3
        || h.lastOps.front().startFrame != 0 || h.lastOps.front().endFrameExclusive != 35) return false;
    auto combined = previous->getCorrectionSegments()[0].f0Data;
    const auto& second = previous->getCorrectionSegments()[1].f0Data;
    combined.insert(combined.end(), second.begin(), second.end());
    if (combined != h.lastOps.front().f0Data || !state.objects.front().selected
        || state.objects[0].anchors.size() != 35 || !state.timeRanges.empty()) return false;
    handler.mouseDown(event(10, 0, 2));
    handler.mouseUp(event(10, 0, 2));
    if (state.timeRanges.size() != 1 || state.timeRanges[0].startFrame != 0
        || state.timeRanges[0].endFrameExclusive != 101) return false;
    if (!handler.glueSelection() || state.objects.size() != 2 || h.lastOps.size() != 1
        || h.lastOps.front().endFrameExclusive != 50) return false;
    reset();
    range(50, 51);
    if (handler.applyGraphAuto() != Result::NoChange || !h.lastOps.empty()) return false;
    handler.keyPressed(juce::KeyPress(juce::KeyPress::escapeKey), nullptr);
    if (!state.timeRanges.empty() || handler.applyGraphAuto() != Result::Applied
        || h.lastOps.front().startFrame != 0 || h.lastOps.back().endFrameExclusive != 101) return false;
    for (const auto& op : h.lastOps)
        if (op.startFrame <= 50 && op.endFrameExclusive > 50) return false;
    reset();
    range(2, 9);
    const auto withMods = [&](int frame, int dy, int mods) {
        return makeMouseEvent(component, 60 + 4 * frame, kRulerHeight + 230 + dy, 1, mods);
    };
    handler.mouseDown(withMods(12, 0, juce::ModifierKeys::shiftModifier));
    handler.mouseUp(withMods(12, 0, juce::ModifierKeys::shiftModifier));
    if (state.timeRanges.size() != 1 || state.timeRanges[0].endFrameExclusive != 12) return false;
    handler.mouseDown(withMods(28, 0, juce::ModifierKeys::ctrlModifier));
    handler.mouseDrag(withMods(32, 0, juce::ModifierKeys::ctrlModifier));
    handler.mouseUp(withMods(32, 0, juce::ModifierKeys::ctrlModifier));
    if (state.timeRanges.size() != 2 || !handler.restoreGraphPitch() || h.lastOps.size() != 2) return false;
    reset();
    handler.setTool(ToolId::LineAnchor);
    handler.mouseDown(event(1,-60));
    handler.mouseDrag(event(98,-60));
    handler.mouseUp(event(98,-60));
    handler.setTool(ToolId::Select);
    const auto selectedGuides = [&] {
        return std::count_if(state.objects.begin(), state.objects.end(),
                             [](const auto& obj) { return obj.hasSelectedGuide(); });
    };
    handler.mouseDown(event(12,-25));
    handler.mouseUp(event(12,-25));
    if (selectedGuides() != 0 || handler.reapplyLineAnchorStrength(.67f)) return false;
    handler.mouseDown(event(12,-60));
    handler.mouseUp(event(12,-60));
    if (selectedGuides() != 1) return false;
    handler.mouseDown(withMods(71,-60,juce::ModifierKeys::ctrlModifier));
    handler.mouseUp(withMods(71,-60,juce::ModifierKeys::ctrlModifier));
    if (selectedGuides() != 2 || !handler.reapplyLineAnchorStrength(.67f) || h.lastOps.size()!=2) return false;
    const auto blueBefore=h.lastOps[0].referenceF0;
    handler.setTool(ToolId::Range);
    range(8, 14);
    if (handler.applyGraphAuto(.45f,.55f)!=Result::Applied || h.lastOps.size()!=1 ||
        h.lastOps[0].referenceF0!=blueBefore) {std::cerr<<"blue guide changed"<<std::endl;return false;}
    const auto& guided=h.lastOps.front();
    for (size_t k=0;k<guided.f0Data.size();++k)
        if (!close(guided.f0Data[k],pitchTowardGuide(guided.baseF0Data[k],guided.referenceF0[k],.67f))) return false;
    std::cout<<"Explicit scissors, blue guide and 67% blend survive contour optimisation"<<std::endl;
    if (selectedGuides() || handler.reapplyLineAnchorStrength(.31f)
        || !handler.restoreGraphPitch() || handler.canEditSelection(false)) return false;
    const auto& splitGuide = h.pitchCurve->getCorrectionSegments();
    if (splitGuide.size() < 4 || splitGuide[1].referenceF0.size() != 7 || splitGuide[2].referenceF0.size() != 36) return false;
    std::cout << "Guide clicks, Ctrl multi-select, Shift extend and restore inside guide passed" << std::endl;
    std::cout << "AUTO 40%, selection bounds, full clip, I-beam, lossless glue and unvoiced gaps passed" << std::endl;
    return true;
}

bool checkGraphShortcuts(juce::Component&)
{
    using namespace KeyShortcutConfig;
    InteractionHarness h;
    auto ctx = h.makeContext();
    KeyShortcutSettings shortcuts;
    for (size_t i=0; i<kShortcutCount; ++i)
        if (static_cast<size_t>(kShortcutInfos[i].id) != i) return false;
    setShortcutBinding(shortcuts, ShortcutId::ToolODScissors, KeyBinding('J', {}));
    setShortcutBinding(shortcuts, ShortcutId::ToolPan, KeyBinding('K', {}));
    ctx.getShortcutSettings = [&]() -> const KeyShortcutSettings& { return shortcuts; };
    ToolId target = ToolId::Select;
    ctx.setCurrentTool = [&](ToolId tool) { target = tool; };
    bool autoCalled = false;
    ctx.notifyAutoTuneRequested = [&] { autoCalled = true; };
    PianoRollToolHandler handler(std::move(ctx));
    handler.setLineOnlyMode(true);
    auto key = [&](int k) { return handler.keyPressed(juce::KeyPress(k), nullptr); };
    return key('J') && target == ToolId::Scissors && key('K') && target == ToolId::Pan
        && key('I') && target == ToolId::Range && key('G')
        && key(getShortcutBinding(shortcuts, ShortcutId::ToolAutoTune).bindings.front().keyCode) && autoCalled;
}

bool checkPointerHits(juce::Component& component)
{
    InteractionHarness harness;
    auto ctx = harness.makeContext();
    const auto mapper = ctx.getViewMapper();
    const auto projection = ctx.getContentProjection();
    int views = 0, projections = 0, snapshots = 0, gridReads = 0;
    ctx.getViewMapper = [&] { ++views; return mapper; };
    ctx.getContentProjection = [&] { ++projections; return projection; };
    ctx.getEditableContentSnapshot = [&] { ++snapshots; return harness.contentSnapshot; };
    ctx.getActiveContentTimeGrid = [&] { ++gridReads; return harness.timeGrid; };
    const auto revision = harness.contentSnapshot->notesRevision;
    ctx.getNotesRevision = [revision] { return revision; };
    const auto oneReadPerEvent = [&](int events) {
        return views == events && projections == events && snapshots == events && gridReads == 0;
    };

    // 同一音高、乱序且重叠。展示列表先命中窄音符，实际选择应按已提交列表
    // 的首个命中处理；反向音符的屏幕左端对应源时间右边缘。
    Note note;
    note.pitch = mapper.yToFreq(200.0f);
    note.startTime = 1.0;
    note.endTime = 1.5;
    harness.notes.assign(64, note);
    note.startTime = 0.75;
    note.endTime = 0.25;
    harness.notes.push_back(note);
    note.startTime = 0.0;
    note.endTime = 0.5;
    harness.notes.push_back(note);
    note.startTime = 0.25;
    note.endTime = 0.38;
    std::vector<Note> display{note};
    ctx.getDisplayNotes = [&]() -> const std::vector<Note>& { return display; };
    PianoRollToolHandler handler(std::move(ctx));
    const auto atEdge = makeMouseEvent(component, 85, kRulerHeight + 200);
    handler.mouseMove(atEdge);
    if (!oneReadPerEvent(1) || harness.lastCursor != juce::MouseCursor::UpDownLeftRightResizeCursor)
        return false;
    // 组件先判定 Ctrl 是否开始平移，再将同一份视图交给工具。
    const auto hitView = handler.pointerView();
    handler.mouseDown(atEdge, &hitView);
    const auto& resize = harness.state.noteResize;
    if (!oneReadPerEvent(2) || !resize.isResizing || resize.noteIndex != 64 || resize.edge != NoteResizeEdge::Right)
        return false;

    // 新事件要读取新网格。缺网格时 sourceToX 保持 timeToX(0) 的旧语义。
    harness.contentSnapshot.reset();
    handler.mouseMove(makeMouseEvent(component, kContentStartX, kRulerHeight + 200));
    return oneReadPerEvent(3) && harness.lastCursor == juce::MouseCursor::UpDownLeftRightResizeCursor;
}

bool checkPreviewViews(juce::Component& component)
{
    InteractionHarness harness;
    auto ctx = harness.makeContext();
    const auto mapper = ctx.getViewMapper();
    auto projection = ctx.getContentProjection();
    int views = 0, projections = 0, snapshots = 0, gridReads = 0;
    ctx.getViewMapper = [&] { ++views; return mapper; };
    ctx.getContentProjection = [&] { ++projections; return projection; };
    ctx.getEditableContentSnapshot = [&] { ++snapshots; return harness.contentSnapshot; };
    ctx.getActiveContentTimeGrid = [&] { ++gridReads; return harness.timeGrid; };
    const auto oneReadPerEvent = [&](int events) {
        return views == events && projections == events && snapshots == events && gridReads == 0;
    };

    juce::Rectangle<int> dirty;
    ctx.invalidateInteractionPreview = [&](const juce::Rectangle<int>& rect) { dirty = rect; };
    ctx.getHandDrawPreviewBounds = [&](const PianoRollToolHandler::PointerView& view) {
        const auto& drawing = harness.state.drawing;
        if (!drawing.isDrawingF0 || !view.timeMap)
            return juce::Rectangle<int>{};
        const int left = view.sourceToX(drawing.dirtyStartTime);
        const int right = view.sourceToX(drawing.dirtyEndTime);
        return juce::Rectangle<int>(left, kRulerHeight, right - left + 1, view.mapper.contentHeight);
    };
    bool snapped = false;
    ctx.applyAutoSnap = [&](const EditableContentSnapshot& snapshot, const std::vector<std::size_t>& targets,
                            const ScaleSnapConfig&, const juce::String&) {
        snapped = &snapshot == harness.contentSnapshot.get() && targets == std::vector<std::size_t>{0};
        return snapped;
    };
    ctx.getAudioEditingScheme = [] { return AudioEditingScheme::Scheme::NotesPrimary; };
    PianoRollToolHandler handler(std::move(ctx));
    auto& note = harness.notes.emplace_back();
    note.pitch = mapper.yToFreq(200.0f);
    note.startTime = 0.0;
    note.endTime = 0.5;
    handler.setTool(ToolId::Pitch);
    handler.mouseDoubleClick(makeMouseEvent(component, 85, kRulerHeight + 200, 2));
    if (!snapped || !oneReadPerEvent(1)) return false;

    handler.setTool(ToolId::LineAnchor);
    handler.mouseDown(makeMouseEvent(component, 64, 200));
    if (!oneReadPerEvent(2) || dirty.getX() != 64) return false;
    handler.mouseMove(makeMouseEvent(component, 80, 200));
    if (!oneReadPerEvent(3) || dirty.getRight() != 81) return false;
    handler.mouseDrag(makeMouseEvent(component, 61, 200));
    if (!oneReadPerEvent(4) || dirty.getX() != 61 || dirty.getRight() != 81) return false;
    handler.mouseDown(makeMouseEvent(component, 61, 200, 2));
    if (!oneReadPerEvent(5) || dirty.getX() != 61 || dirty.getRight() != 65
        || harness.state.drawing.isPlacingAnchors) return false;

    // 首次拖拽补采按下点。释放时投影失效，仍应提交此前已录的笔迹。
    handler.setTool(ToolId::HandDraw);
    handler.mouseDown(makeMouseEvent(component, 60, 200));
    if (!oneReadPerEvent(6)) return false;
    handler.mouseDrag(makeMouseEvent(component, 65, 180));
    if (!oneReadPerEvent(7) || !harness.state.drawing.isDrawingF0 || dirty.getX() != 60
        || dirty.getRight() != 66) return false;
    projection = {};
    handler.mouseUp(makeMouseEvent(component, 65, 160));
    return oneReadPerEvent(8) && !harness.state.drawing.isDrawingF0
        && harness.editManualCorrectionCount == 1 && !harness.lastOps.empty()
        && harness.lastOps.front().startFrame == 0 && harness.lastOps.back().endFrameExclusive == 6;
}

bool checkStudioKeys(juce::Component& component)
{
    using namespace KeyShortcutConfig;
    InteractionHarness harness;
    auto& notes = harness.notes;
    auto ctx = harness.makeContext();
    auto& state = harness.state;
    ctx.getAudioEditingScheme = [] {return AudioEditingScheme::Scheme::NotesPrimary;};
    ctx.getActiveScaleSnap = []{return ScaleSnapConfig{0, ScaleMode::Major};};
    ctx.getNotesRevision = []{return uint64_t(1);};
    ctx.getNoteDraft = [&]() -> NoteInteractionDraft& { return state.noteDraft; };
    ctx.beginNoteDraft = [&]{ state.noteDraft = {true,1,notes,notes}; };
    ctx.clearNoteDraft = [&]{ state.noteDraft.clear(); };
    ctx.setUndoDescription = [](juce::String){};
    ctx.planNoteValueEdit = [](const auto& src,const auto& request){
        ContentNoteValueEditPlan plan;
        plan.notes = src;
        for (auto& edit:request.edits) plan.notes[edit.position].pitchOffset = float(edit.pitchOffset);
        return plan;
    };
    ctx.commitNoteCorrectionDraft = [&](uint64_t, const auto& changed, const auto&){notes=changed;return true;};
    bool timing = false;
    ctx.commitTimeGrid = [&](auto after, auto before, juce::String){
        timing = before==harness.timeGrid && after && std::abs(after->tauForward(.5)-.60)<.001;
        return timing;
    };
    KeyShortcutSettings keys;
    setShortcutBinding(keys,ShortcutId::ToolPan,KeyBinding('K',{}));
    setShortcutBinding(keys,ShortcutId::ToolDyneSeparation,KeyBinding('K',{}));
    ctx.getShortcutSettings = [&]() -> const KeyShortcutSettings& {return keys;};
    ToolId tool=ToolId::Select;
    ctx.setCurrentTool = [&](ToolId t){tool=t;};
    auto freq = ctx.getViewMapper().yToFreq(200.f);
    PianoRollToolHandler handler(std::move(ctx));
    handler.setPitchGridMode(PitchGridMode::NoSnap);
    auto key = [&](int k){return handler.keyPressed(juce::KeyPress(k),nullptr);};
    notes.resize(2);
    notes[0].pitch = 261.625565f;
    notes[0].endTime = .03;
    notes[1].startTime = .03; notes[1].endTime = .06; notes[1].pitch = 220.f;
    state.noteSelection.setSingle(0,2);
    if (!key(juce::KeyPress::upKey) || std::abs(notes[0].pitchOffset-2.f)>.001f ||
        !key(juce::KeyPress::downKey) || std::abs(notes[0].pitchOffset)>.001f ||
        !key(juce::KeyPress::rightKey) || !state.noteSelection.isSelected(1) ||
        !key(juce::KeyPress::leftKey) || !state.noteSelection.isSelected(0)) return false;
    notes[0].pitchOffset=.00065f;
    if (!key(juce::KeyPress::downKey) || std::abs(notes[0].pitchOffset+1.f)>.001f) return false;
    notes[0].pitchOffset=0.f;
    notes.resize(1);
    notes[0].pitch=freq; notes[0].endTime=.5;
    handler.setTool(ToolId::Select);
    handler.mouseDown(makeMouseEvent(component,85,kRulerHeight+200));
    handler.mouseDrag(makeMouseEvent(component,95,kRulerHeight+200));
    handler.mouseUp(makeMouseEvent(component,95,kRulerHeight+200));
    return timing && key('K') && tool==ToolId::Scissors && !key('I');
}

bool checkNoteDragPreview(juce::Component& component)
{
    if (!checkPointerHits(component)) {
        std::cerr << "pointer hit semantics or per-event snapshot reads changed\n";
        return false;
    }
    if (!checkPreviewViews(component)) {
        std::cerr << "preview bounds, snap or hand-draw event reads changed\n";
        return false;
    }
    InteractionHarness harness;
    auto ctx = harness.makeContext();
    ctx.getAudioEditingScheme = [] { return AudioEditingScheme::Scheme::NotesPrimary; };
    auto& state = harness.state;
    auto& draft = state.noteDraft;
    auto& note = harness.notes.emplace_back();
    note.startTime = 0.0;
    note.endTime = 0.5;
    note.pitch = ctx.getViewMapper().yToFreq(200.0f);
    uint64_t revision = 17;
    ctx.getNotesRevision = [&] { return revision; };
    ctx.getNoteDraft = [&]() -> NoteInteractionDraft& { return draft; };
    ctx.getDisplayNotes = [&]() -> const std::vector<Note>& {
        return state.displaysNoteDraft(revision, harness.pitchCurve.get()) ? draft.workingNotes : harness.notes;
    };
    ctx.beginNoteDraft = [&] { draft = {true, revision, harness.notes, harness.notes}; };
    ctx.clearNoteDraft = [&] { draft.clear(); };
    ctx.setUndoDescription = [](juce::String) {};
    ctx.planNoteValueEdit = [](const auto& notes, const ContentNoteValueEditRequest& request) {
        ContentNoteValueEditPlan plan;
        plan.notes = notes;
        for (const auto& edit : request.edits)
            plan.notes[edit.position].pitchOffset = static_cast<float>(edit.pitchOffset);
        return plan;
    };
    int snapshotReads = 0, invalidations = 0;
    ctx.getEditableContentSnapshot = [&] { ++snapshotReads; return harness.contentSnapshot; };
    ctx.invalidateLiveNotes = [&](const auto&, const auto&, const EditableContentSnapshot* snapshot) {
        if (snapshot == harness.contentSnapshot.get()) ++invalidations;
    };
    std::shared_ptr<const PitchCurveSnapshot> planned;
    ctx.planNoteCorrection = [&](const EditableContentSnapshot& snapshot, const auto& notes,
                                 const auto& ranges, const auto& seconds) {
        auto plan = ContentEditCommands::planNoteCorrectionInRanges(
            snapshot, notes, ranges, seconds, 1.0f, {});
        planned = plan && &snapshot == harness.contentSnapshot.get() ? plan->curve : nullptr;
        return plan;
    };
    int commits = 0;
    uint64_t submittedRevision = 0;
    ctx.commitNoteCorrectionDraft = [&](uint64_t expected, const auto&, const auto&) {
        ++commits;
        if (!state.noteDrag.previewCurve)
            submittedRevision = expected;
        return expected == revision;
    };
    PianoRollToolHandler handler(std::move(ctx));
    handler.setTool(ToolId::Select);
    handler.setPitchGridMode(PitchGridMode::NoSnap);
    const auto down = makeMouseEvent(component, 85, kRulerHeight + 200);
    const auto moved = makeMouseEvent(component, 85, kRulerHeight + 180);
    handler.mouseDown(down);
    handler.mouseDrag(moved);
    if (!planned || state.noteDrag.previewCurve != planned || !draft.active
        || snapshotReads != 2 || invalidations != 1)
        return false;
    handler.mouseDrag(down);
    if (state.noteDrag.previewCurve) return false;
    handler.mouseDrag(moved);
    handler.setTool(ToolId::LineAnchor);
    if (state.noteDrag.previewCurve || draft.active || commits != 0) return false;

    handler.setTool(ToolId::Select);
    handler.mouseDown(down);
    handler.mouseDrag(moved);
    ++revision;
    handler.mouseUp(moved);
    return commits == 1 && submittedRevision == 17 && !state.noteDrag.previewCurve && !draft.active
        && snapshotReads == 7 && invalidations == 6;
}

bool checkSeekBelowRuler(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);
    const juce::Point<float> mousePosBefore = harness.state.drawing.currentMousePos;

    handler.mouseDown(makeMouseEvent(component, 200, 45));
    if (harness.playheadChanges.size() != 1
        || harness.playheadChanges[0].second
        || !nearDouble(harness.playheadChanges[0].first, 1.4)) {
        std::cerr << "extended seek band mouseDown must preview the playhead once at x->time\n";
        return false;
    }
    if (harness.state.drawing.isPlacingAnchors
        || !harness.state.drawing.pendingAnchors.empty()) {
        std::cerr << "extended seek band mouseDown must not place an anchor\n";
        return false;
    }
    if (harness.state.drawing.currentMousePos != mousePosBefore) {
        std::cerr << "seek mouseDown must not move the anchor preview cursor\n";
        return false;
    }

    handler.mouseUp(makeMouseEvent(component, 200, 45));
    if (harness.playheadChanges.size() != 2
        || !harness.playheadChanges[1].second
        || !nearDouble(harness.playheadChanges[1].first, 1.4)) {
        std::cerr << "extended seek band mouseUp must commit the playhead once\n";
        return false;
    }

    // 带内的锚点工具 hover 是普通光标，不是编辑十字。
    handler.mouseMove(makeMouseEvent(component, 200, 45));
    if (harness.lastCursor != juce::MouseCursor::NormalCursor
        || harness.cursorSetCount != 1) {
        std::cerr << "line-anchor hover inside the seek band must use NormalCursor\n";
        return false;
    }
    return true;
}

bool checkSeekInsideRuler(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    handler.mouseDown(makeMouseEvent(component, 200, 10));
    handler.mouseUp(makeMouseEvent(component, 200, 10));
    if (harness.playheadChanges.size() != 2
        || harness.playheadChanges[0].second
        || !harness.playheadChanges[1].second
        || !nearDouble(harness.playheadChanges[0].first, 1.4)
        || !nearDouble(harness.playheadChanges[1].first, 1.4)) {
        std::cerr << "ruler click must preview then commit the playhead\n";
        return false;
    }
    return !harness.state.drawing.isPlacingAnchors
        && harness.state.drawing.pendingAnchors.empty();
}

bool checkVoicedFramePlacesFirstAnchor(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    // y=50 恰好超出 ruler + 20px 的 seek 带 1px；x=64 -> 0.04s，落在 voiced 帧 4（200Hz）。
    handler.mouseDown(makeMouseEvent(component, 64, 50));
    if (!harness.state.drawing.isPlacingAnchors
        || harness.state.drawing.pendingAnchors.size() != 1) {
        std::cerr << "click just below the seek band must start the anchor chain\n";
        return false;
    }
    if (harness.editManualCorrectionCount != 0) {
        std::cerr << "first anchor must not submit a correction\n";
        return false;
    }
    if (harness.invalidateCount < 1) {
        std::cerr << "first anchor must invalidate the preview\n";
        return false;
    }

    handler.mouseMove(makeMouseEvent(component, 64, 50));
    if (harness.lastCursor != juce::MouseCursor::CrosshairCursor) {
        std::cerr << "line-anchor hover outside the seek band must use CrosshairCursor\n";
        return false;
    }
    return harness.state.drawing.pendingAnchors.size() == 1;
}

bool checkUvFramePlacesFirstAnchor(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    // x=62 -> t=0.02s -> 帧 2，originalF0 中该帧是 UV。
    handler.mouseDown(makeMouseEvent(component, 62, 200));
    if (!harness.state.drawing.isPlacingAnchors
        || harness.state.drawing.pendingAnchors.size() != 1) {
        std::cerr << "UV frame click must still start the anchor chain\n";
        return false;
    }
    if (harness.editManualCorrectionCount != 0) {
        std::cerr << "UV frame first anchor must not submit a correction\n";
        return false;
    }
    return harness.invalidateCount >= 1;
}

bool checkUvToVoicedSpanCommitsOnlyVoicedFrames(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    handler.mouseDown(makeMouseEvent(component, 62, 200));   // 帧 2（UV）
    // x=66 -> 0.06s 是六帧曲线的尾端帧 6 边界；区间 [2,6) 只提交 voiced 帧 4..5。
    handler.mouseDown(makeMouseEvent(component, 66, 200));

    if (harness.editManualCorrectionCount != 0 || harness.state.drawing.pendingAnchors.size() != 2)
        return false; // Preview the whole chain, then submit one undo step.
    handler.mouseDown(makeMouseEvent(component, 66, 200, 2));
    if (harness.editManualCorrectionCount != 1) {
        std::cerr << "UV-to-voiced span must submit the voiced sub-span once\n";
        return false;
    }
    if (harness.lastOps.size() != 1
        || harness.lastOps[0].startFrame != 4
        || harness.lastOps[0].endFrameExclusive != 6
        || harness.lastOps[0].f0Data.size() != 2) {
        std::cerr << "submitted op must cover exactly the voiced frames 4..5\n";
        return false;
    }
    if (harness.lastOps[0].source != PitchCorrectionSegment::Source::LineAnchor
        || harness.lastOps[0].parameterSnapshot.retuneSpeed != 0.73f
        || harness.lastOps[0].parameterSnapshot.vibratoDepth != 0.2f
        || harness.lastOps[0].parameterSnapshot.vibratoRate != 5.5f) {
        std::cerr << "submitted op must carry the anchor source and editor parameters\n";
        return false;
    }
    if (harness.pitchCurveEditedCount != 1) {
        std::cerr << "applied anchor correction must notify the pitch curve once\n";
        return false;
    }
    return harness.state.drawing.pendingAnchors.empty();
}

bool checkAllUvSpanOnlyAdvancesChain(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    handler.mouseDown(makeMouseEvent(component, 62, 200));   // 帧 2（UV）
    handler.mouseDown(makeMouseEvent(component, 63, 200));   // 帧 3（UV），区间 [2,3)

    if (harness.editManualCorrectionCount != 0) {
        std::cerr << "all-UV span must not submit a correction\n";
        return false;
    }
    return harness.state.drawing.pendingAnchors.size() == 2;
}

bool checkDoubleClickInBandKeepsChain(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    handler.mouseDown(makeMouseEvent(component, 62, 200));   // 起链
    if (harness.state.drawing.pendingAnchors.size() != 1) {
        std::cerr << "fixture must start with one pending anchor\n";
        return false;
    }

    handler.mouseDown(makeMouseEvent(component, 200, 45, 2));
    if (harness.playheadChanges.size() != 1 || harness.playheadChanges[0].second) {
        std::cerr << "double click inside the seek band must seek only\n";
        return false;
    }
    return harness.state.drawing.isPlacingAnchors
        && harness.state.drawing.pendingAnchors.size() == 1;
}

bool checkFailedCommitDoesNotAdvanceChain(juce::Component& component)
{
    InteractionHarness harness;
    PianoRollToolHandler handler(harness.makeContext());
    handler.setTool(ToolId::LineAnchor);

    handler.mouseDown(makeMouseEvent(component, 62, 200));   // 帧 2（UV）起锚
    harness.editStatus = ManualCorrectionEditStatus::Failed;
    handler.mouseDown(makeMouseEvent(component, 66, 200));
    handler.mouseDown(makeMouseEvent(component, 66, 200, 2));
    if (harness.editManualCorrectionCount != 1 || harness.pitchCurveEditedCount != 0
        || harness.state.drawing.pendingAnchors.size() != 2)
        return false; // Preserve the complete failed stroke for retry.
    return harness.state.drawing.isPlacingAnchors;
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    juce::Component component;

    struct TestCase
    {
        const char* name;
        bool (*run)(juce::Component&);
        const char* failure;
    };
    const TestCase cases[] = {
        { "graph vocoder", checkGraphVocoder, "Graph model integration failed" },
        { "native pitch contract", checkNativePitchContract, "OpenTune pitch or route changed" },
        { "custom graph shortcuts", checkGraphShortcuts, "custom graph shortcut failed" },
        { "graph gestures", checkGraphGestures, "Graph mode input or audio curve failed" },
        { "studio keys and timing",checkStudioKeys,"studio gesture failure" },
        { "note drag preview", checkNoteDragPreview,
          "note drag must discard stale curves and submit the original draft revision" },
        { "seek below ruler", checkSeekBelowRuler,
          "line-anchor seek below ruler check failed" },
        { "seek inside ruler", checkSeekInsideRuler,
          "line-anchor seek inside ruler check failed" },
        { "voiced first anchor", checkVoicedFramePlacesFirstAnchor,
          "line-anchor voiced first anchor check failed" },
        { "UV first anchor", checkUvFramePlacesFirstAnchor,
          "line-anchor UV first anchor check failed" },
        { "UV to voiced span", checkUvToVoicedSpanCommitsOnlyVoicedFrames,
          "line-anchor UV to voiced span check failed" },
        { "all-UV span", checkAllUvSpanOnlyAdvancesChain,
          "line-anchor all-UV span check failed" },
        { "double click in band", checkDoubleClickInBandKeepsChain,
          "line-anchor double click in seek band check failed" },
        { "failed commit", checkFailedCommitDoesNotAdvanceChain,
          "line-anchor failed commit check failed" },
    };

    for (const auto& testCase : cases) {
        std::cout << testCase.name << std::endl;
        if (!testCase.run(component)) {
            std::cerr << testCase.failure << "\n";
            return 1;
        }
    }

    std::cout << "PianoRoll line-anchor interaction tests passed\n";
    return 0;
}
