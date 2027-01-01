#include "PianoRollToolHandler.h"
#include "ChoirContour.h"
#include "PianoRollTimeMap.h"
#include "PianoRollInteractionPolicy.h"
#include "../../../Content/ContentPatchGeometry.h"
#include "../../../Utils/AudioEditingScheme.h"
#include "../../../Utils/NoteGenerator.h"
#include "../../../Utils/AppLogger.h"
#include "../../../Utils/KeyShortcutConfig.h"
#include "../../../Utils/ScissorsTopologyEdit.h"
#include "../../../Utils/PitchUtils.h"
#include "../../../Utils/TimeCoordinate.h"
#include "../../../Utils/TimeGridEdit.h"
#include "../../../Plugin/SyllableTiming.h"
#include "../../../Utils/LocalizationManager.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace OpenTune {

namespace {

// 选择只能落在活动片段内。先按投影反算源边界，避免裁切或变速时使用整份素材。
struct SelectionWindow {
    double first, last;
    int left, right;
    explicit SelectionWindow(const PianoRollToolHandler::PointerView& v)
        : first(v.timeMap ? v.timeMap->timelineToSource(v.projection.timelineStartSeconds) : 0.0),
          last(v.timeMap ? v.timeMap->timelineToSource(v.projection.timelineEndSeconds()) : 0.0),
          left(v.mapper.timeToX(v.projection.timelineStartSeconds)),
          right(v.mapper.timeToX(v.projection.timelineEndSeconds())) {}
    bool valid() const { return right > left && last > first; }
    std::optional<double> at(const PianoRollToolHandler::PointerView& v, int x) const {
        if (!valid()) return std::nullopt;
        if (x <= left) return first;
        if (x >= right) return last;
        return std::clamp(v.timeMap->xToSource(x), first, last);
    }
};

constexpr int kNoteResizeEdgeThresholdPx = 6;
constexpr float kNotePitchHitToleranceSemitones = 1.0f;
constexpr double kNoteResizeMinDuration = 0.02;

void selectNotesForEditedFrameRange(PianoRollToolHandler::Context& ctx,
                                    int startFrame,
                                    int endFrameExclusive)
{
    if (!AudioEditingScheme::shouldSelectNotesForEditedFrameRange(ctx.getAudioEditingScheme())
        || !ctx.selectNotesOverlappingFrames) {
        return;
    }

    ctx.selectNotesOverlappingFrames(startFrame, endFrameExclusive);
}

std::vector<Note>& workingDraftNotes(PianoRollToolHandler::Context& ctx)
{
    return ctx.getNoteDraft().workingNotes;
}

void resetDraftNotesToBaseline(PianoRollToolHandler::Context& ctx)
{
    ctx.getNoteDraft().workingNotes = ctx.getNoteDraft().baselineNotes;
}

// 拖拽音符的秒区（旧记录 ∪ 新记录）：N 从调用侧传入，planner 不再按写区反推。
std::vector<NoteRangeSeconds> draggedNoteSeconds(PianoRollToolHandler::Context& ctx,
                                                 const std::vector<Note>& notes)
{
    std::vector<NoteRangeSeconds> ranges;
    const auto& baseline = ctx.getNoteDraft().baselineNotes;
    for (const int index : ctx.getState().noteDrag.draggedNoteIndices) {
        if (index < 0
            || index >= static_cast<int>(notes.size())
            || index >= static_cast<int>(baseline.size())) {
            continue;
        }
        const auto& after = notes[static_cast<size_t>(index)];
        const auto& before = baseline[static_cast<size_t>(index)];
        ranges.push_back({std::min(before.startTime, after.startTime),
                          std::max(before.endTime, after.endTime)});
    }
    return ranges;
}

bool commitNoteBasedCorrection(PianoRollToolHandler::Context& ctx,
                               const std::vector<Note>& notes,
                               const std::vector<F0FrameRange>& ranges)
{
    const auto expectedNotesRevision = ctx.getNoteDraft().expectedNotesRevision;
    return ctx.commitNoteCorrectionDraft(expectedNotesRevision, notes, ranges);
}

const std::vector<Note>& committedNotes(PianoRollToolHandler::Context& ctx)
{
    return ctx.getCommittedNotes();
}

const std::vector<Note>& displayNotes(PianoRollToolHandler::Context& ctx)
{
    return ctx.getDisplayNotes();
}

const std::vector<Note>& draftBaselineNotes(const PianoRollToolHandler::Context& ctx)
{
    return ctx.getNoteDraft().baselineNotes;
}

}

// ============================================================================
// PianoRollToolHandler — 工具交互处理器实现
// ============================================================================

PianoRollToolHandler::PianoRollToolHandler(Context context)
    : ctx_(std::move(context))
{}

PianoRollToolHandler::ParameterTargetSelection PianoRollToolHandler::beginParameterTargetChange()
{
    // Input dispatch commits pending parameters before reading notes or planning edits.
    const auto& state = ctx_.getState();
    return { state.noteSelection.selectedIndices, state.frameSelection.ranges };
}

void PianoRollToolHandler::finishParameterTargetChange(const ParameterTargetSelection& before, bool forceSync)
{
    const auto& state = ctx_.getState();
    if (forceSync || before.noteIndices != state.noteSelection.selectedIndices
        || before.frameRanges != state.frameSelection.ranges) {
        if (ctx_.parameterTargetDidChange)
            ctx_.parameterTargetDidChange();
    }
}

void PianoRollToolHandler::beginMouseParameterTargetChange()
{
    if (!mouseParameterTargetBefore_.has_value()) {
        const auto& state = ctx_.getState();
        mouseParameterTargetBefore_ = {
            state.noteSelection.selectedIndices,
            state.frameSelection.ranges
        };
    }
}

void PianoRollToolHandler::finishMouseParameterTargetChange()
{
    if (!mouseParameterTargetBefore_.has_value())
        return;
    const auto before = std::move(*mouseParameterTargetBefore_);
    mouseParameterTargetBefore_.reset();
    finishParameterTargetChange(before);
}

void PianoRollToolHandler::setTool(ToolId tool)
{
    // 线模式（手动修音准线）下不进入音符方块绘制工具。
    if (lineOnlyMode_ && tool == ToolId::DrawNote)
        tool = ToolId::Select;
    if (currentTool_ != tool) {
        cancelActiveMouseGesture();
        auto& objectState = ctx_.getState().manualPitchObjects;
        if (objectState.hoveredAnchorIndex >= 0 || objectState.hoverMouseValid) {
            objectState.clearHover();
            if (ctx_.invalidateSelectionFeedback)
                ctx_.invalidateSelectionFeedback();
        }
    }
    currentTool_ = tool;
}

SourceEditRange PianoRollToolHandler::sourceEditRange(double minDurationSeconds) const
{
    const auto grid = ctx_.getActiveContentTimeGrid();
    if (!grid)
        return { 0.0, 0.0, minDurationSeconds };
    return SourceEditRange::fromTimeGrid(*grid, minDurationSeconds);
}

PianoRollToolHandler::NoteHitResult PianoRollToolHandler::hitTestNoteAt(
    const std::vector<Note>& notes,
    const juce::MouseEvent& e, const PointerView& view) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return {};

    const auto& mapper = view.mapper;
    const float mousePitch = mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const float mouseMidi = mapper.freqToMidi(mousePitch);

    for (int noteIndex = 0; noteIndex < static_cast<int>(notes.size()); ++noteIndex) {
        const auto& note = notes[static_cast<size_t>(noteIndex)];
        const float noteMidi = mapper.freqToMidi(note.getAdjustedPitch());
        if (std::abs(mouseMidi - noteMidi) > kNotePitchHitToleranceSemitones)
            continue;

        const int x1 = view.sourceToX(note.startTime);
        const int x2 = view.sourceToX(note.endTime);
        const int left = std::min(x1, x2);
        const int right = std::max(x1, x2);
        if (e.x < left || e.x > right)
            continue;

        const int width = right - left;
        // x1..x2 is an inclusive pixel range; width 13 still has no interior pixel.
        if (width <= 2 * kNoteResizeEdgeThresholdPx + 1)
            return { noteIndex, NoteResizeEdge::None };

        if (e.x - left <= kNoteResizeEdgeThresholdPx)
            return { noteIndex, x1 <= x2 ? NoteResizeEdge::Left : NoteResizeEdge::Right };
        if (right - e.x <= kNoteResizeEdgeThresholdPx)
            return { noteIndex, x1 <= x2 ? NoteResizeEdge::Right : NoteResizeEdge::Left };

        return { noteIndex, NoteResizeEdge::None };
    }

    return {};
}

void PianoRollToolHandler::mouseMove(const juce::MouseEvent& e)
// 鼠标移动处理：更新光标形状（音符边缘调整、线锚点预览）
{
    if (currentTool_==ToolId::Pitch &&
        AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()) && hitJoin(e,PointerView(ctx_))>=0) {
        ctx_.setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        return;
    }
    if (currentTool_ == ToolId::LineAnchor) {
        updateLineAnchorPreview(e);
        const bool inSeekZone = PianoRollInteractionPolicy::isTimelineSeekZone(
            e.x, e.y, ctx_.contentOriginY, ctx_.getPianoKeyWidth());
        ctx_.setMouseCursor(inSeekZone ? juce::MouseCursor::NormalCursor
                                       : juce::MouseCursor::CrosshairCursor);
        return;
    }

    if (currentTool_ == ToolId::TimeTool) {
        handleTimeToolMouseMove(e);
        return;
    }

    if (currentTool_ == ToolId::Scissors) {
        updateScissorsPreview(e);
        ctx_.setMouseCursor(juce::MouseCursor::CrosshairCursor);
        return;
    }

    if (currentTool_ == ToolId::Eq) {
        ctx_.setMouseCursor(ctx_.eqCursor);
        return;
    }

    if (currentTool_ == ToolId::Eraser) {
        updateEraserCursor(e);
        ctx_.setMouseCursor(juce::MouseCursor::CrosshairCursor);
        return;
    }

    if (currentTool_ == ToolId::AutoTune) {
        ctx_.setMouseCursor(juce::MouseCursor::PointingHandCursor);
        return;
    }

    if (currentTool_ == ToolId::Range) {
        ctx_.setMouseCursor(juce::MouseCursor::IBeamCursor);
        return;
    }
    if (currentTool_ == ToolId::Pan) {
        // 小手工具：手形光标（按下拖动时由 PianoRollComponent 切 DraggingHandCursor）
        ctx_.setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        return;
    }

    if (currentTool_ != ToolId::Select) {
        // DrawNote / HandDraw / Pitch / PitchModulation / PitchDrift / VolumeEnvelope
        ctx_.setMouseCursor(juce::MouseCursor::CrosshairCursor);
        return;
    }

    const PointerView view(ctx_);
    if (!view.projection.isValid())
    {
        ctx_.setMouseCursor(juce::MouseCursor::NormalCursor);
        return;
    }

    syncManualPitchObjects(view);
    updateManualAnchorHover(e, view);
    // AutoTune Arrow：悬停在 Line/Curve 锚点或线体上 → 对应拖动光标
    {
        int hitObject = -1, hitAnchor = -1;
        if (hitTestManualAnchor(e, view, hitObject, hitAnchor)) {
            ctx_.setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
            return;
        }
        if (hitTestManualObjectBody(e, view, hitObject)) {
            ctx_.setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
            return;
        }
        if (lineOnlyMode_) {
            ctx_.setMouseCursor(juce::MouseCursor::NormalCursor);
            return;
        }
    }

    const auto hit = hitTestNoteAt(displayNotes(ctx_), e, view);
    int f0Frame = -1;
    if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())
        && (hit.noteIndex < 0 || hit.edge == NoteResizeEdge::None)
        && hitTestF0Curve(e, view, f0Frame)) {
        ctx_.setMouseCursor(juce::MouseCursor::CrosshairCursor);
    } else if (hit.noteIndex >= 0 && hit.edge != NoteResizeEdge::None) {
        ctx_.setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    } else if (hit.noteIndex >= 0) {
        ctx_.setMouseCursor(juce::MouseCursor::UpDownLeftRightResizeCursor);
    } else {
        ctx_.setMouseCursor(juce::MouseCursor::NormalCursor);
    }
}

void PianoRollToolHandler::armTimelineSeek(const juce::MouseEvent& e, bool commit, const ViewMapper* mapper)
{
    if (!ctx_.notifyPlayheadChange)
        return;

    const double time = mapper ? mapper->xToTime(e.x) : ctx_.getViewMapper().xToTime(e.x);
    const double resolved = time >= 0.0 ? time : timelineSeekTime_;
    if (resolved < 0.0)
        return;

    timelineSeekTime_ = resolved;
    ctx_.notifyPlayheadChange(resolved, commit);
}

void PianoRollToolHandler::mouseDown(const juce::MouseEvent& e, const PointerView* hitView)
{
    if (ctx_.parameterTargetWillChange)
        ctx_.parameterTargetWillChange();
    ctx_.grabKeyboardFocus();
    ctx_.getState().emptySpaceIntent.clear();

    // Ctrl 判平移发生在参数提交前；发生实际修订时须改用提交后的快照。
    std::optional<PointerView> localView;
    const auto eventView = [&]() -> const PointerView& {
        return hitView && hitView->snapshot->notesRevision == ctx_.getNotesRevision()
            ? *hitView : localView.emplace(ctx_);
    };
    if (e.mods.isPopupMenu()) {
        if (currentTool_ == ToolId::LineAnchor && ctx_.getState().drawing.isPlacingAnchors) {
            clearLineAnchorPreview(eventView());
            return;
        }
        showToolContextMenu();
        return;
    }

    if (PianoRollInteractionPolicy::isTimelineSeekZone(
            e.x, e.y, ctx_.contentOriginY, ctx_.getPianoKeyWidth())) {
        timelineSeekActive_ = true;
        timelineSeekTime_ = -1.0;
        armTimelineSeek(e, false, hitView ? &hitView->mapper : nullptr);
        return;
    }

    dragStartPos_ = e.getPosition();
    const auto& view = eventView();
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())
        && e.mods.isLeftButtonDown() && currentTool_ != ToolId::Pan
        && view.snapshot && view.editTimeAt(e.x) && ctx_.auditionNotePitch) {
        const auto& displayed = displayNotes(ctx_);
        int index = hitTestNoteAt(displayed, e, view).noteIndex;
        if (index < 0 && currentTool_ == ToolId::Pitch)
            index = hitJoin(e, view);
        if (index >= 0 && size_t(index) < displayed.size()) {
            const auto& n = displayed[size_t(index)];
            ctx_.auditionNotePitch(n.startTime, n.endTime, n.getAdjustedPitch());
        }
    }
    if (currentTool_==ToolId::Pitch
        && AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())
        && e.getNumberOfClicks()==1 && view.snapshot && view.snapshot->pitchCurve) {
        int index=hitJoin(e,view);
        if (index>=0) {
            auto& drag=ctx_.getState().join;
            drag = {};
            drag.left=index; drag.x=e.x; drag.y=e.y;
            drag.revision=ctx_.getNotesRevision();
            drag.source=view.snapshot->pitchCurve;
            return;
        }
    }
    if (lineOnlyMode_ && currentTool_ == ToolId::Range) {
        const auto timeline = ctx_.getF0Timeline();
        const auto time = SelectionWindow(view).at(view, e.x);
        if (!time || timeline.isEmpty()) return;
        syncManualPitchObjects(view);
        auto& state = ctx_.getState().manualPitchObjects;
        for (auto& obj : state.objects) {
            obj.selected = obj.guideSelected = false;
            obj.autoRanges.clear();
        }
        state.rangeAnchor = timeline.nearestFrameBoundary(*time);
        state.rangeBase.clear();
        if (e.getNumberOfClicks() >= 2) {
            state.clearTimeSelection();
            if (!state.objects.empty())
                state.timeRanges = {{graphFrameRange(state.objects.front(), timeline).startFrame,
                                     graphFrameRange(state.objects.back(), timeline).endFrameExclusive}};
        } else {
            if (e.mods.isShiftDown() && !state.timeRanges.empty()) {
                const int left = state.timeRanges.front().startFrame;
                const int right = state.timeRanges.back().endFrameExclusive;
                state.rangeAnchor = std::abs(left-state.rangeAnchor) < std::abs(right-state.rangeAnchor) ? right : left;
            } else if (e.mods.isCtrlDown() || e.mods.isCommandDown()) state.rangeBase = state.timeRanges;
            updateTimeSelection(e);
        }
        if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        return;
    }
    if (lineOnlyMode_ && currentTool_ != ToolId::Pan)
        ctx_.getState().manualPitchObjects.clearTimeSelection();
    if (currentTool_ == ToolId::TimeTool) {
        handleTimeToolMouseDown(e, view);
        return;
    }
    if (currentTool_ == ToolId::Eraser) {
        handleEraserTool(e, view);
        return;
    }
    // AutoTune Arrow：先判 Line/Curve 锚点、线体、空区框选
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()) && e.getNumberOfClicks() == 2
        && (currentTool_ == ToolId::Select || currentTool_ == ToolId::Scissors)) return;
    if (currentTool_ == ToolId::Select && e.x >= ctx_.getPianoKeyWidth()
        && !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
        if (handleManualObjectSelectMouseDown(e, view)) {
            if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
            return;
        }
    }
    if (lineOnlyMode_ && currentTool_ == ToolId::HandDraw && e.x >= ctx_.getPianoKeyWidth()) {
        ctx_.getState().handDrawPendingDrag = false;
        handleDrawCurveTool(e, view);
        return;
    }
    if (currentTool_ == ToolId::Scissors)
        syncManualPitchObjects(view);

    int f0Frame = -1;
    if (currentTool_ != ToolId::LineAnchor && e.x >= ctx_.getPianoKeyWidth()) {
        const bool hitsDisplayNote = view.editTimeAt(e.x)
            && hitTestNoteAt(displayNotes(ctx_), e, view).noteIndex >= 0;
        int manualObject = -1;
        const bool hitsManualForScissors = currentTool_ == ToolId::Scissors
            && hitTestManualObjectBody(e, view, manualObject);
        if (!hitsDisplayNote && !hitsManualForScissors
            && (currentTool_ != ToolId::Select || !hitTestF0Curve(e, view, f0Frame))) {
            beginEmptySpaceIntent(e, view);
            return;
        }
    }

    switch (currentTool_) {
        case ToolId::AutoTune:
            handleAutoTuneTool();
            break;
        case ToolId::Select:
            handleSelectTool(e, view, f0Frame);
            break;
        case ToolId::DrawNote:
            if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()))
                handleDrawNoteMouseDown(e, view);
            break;
        case ToolId::HandDraw:
            ctx_.getState().handDrawPendingDrag = true;
            break;
        case ToolId::LineAnchor:
            lineAnchorDragging_ = false;
            lineAnchorFirstClick_ = false;
            lineAnchorDragStartPos_ = e.getPosition();
            handleLineAnchorMouseDown(e, view);
            break;
        case ToolId::Pitch:
        case ToolId::PitchModulation:
        case ToolId::PitchDrift:
            handlePitchToolMouseDown(e, view);
            break;
        case ToolId::VolumeEnvelope:
            handleVolumeEnvelopeToolMouseDown(e, view);
            break;
        case ToolId::Scissors:
            handleScissorsToolMouseDown(e);
            break;
        case ToolId::Eq:
            handleEqToolMouseDown(e, view);
            break;
        case ToolId::Eraser:
        case ToolId::TimeTool:
            break;
    }
}

int PianoRollToolHandler::hitJoin(const juce::MouseEvent& e,const PointerView& view) const
{
    const auto& notes=ctx_.getCommittedNotes();
    if (!view.timeMap || notes.size()<2 || e.x<ctx_.getPianoKeyWidth()) return -1;
    auto at=view.xToSource(e.x);
    if (!at) return -1;
    auto first=std::lower_bound(notes.begin(),notes.end(),*at-.24,[](const auto& n,double t){return n.endTime<t;});
    for (auto a=first;a!=notes.end() && a+1!=notes.end() && a->endTime<=*at+.24;++a) {
        const auto& b=*(a+1);
        if (b.startTime-a->endTime>.22 || a->getAdjustedPitch()<=0 || b.getAdjustedPitch()<=0) continue;
        const float x=.5f*(view.sourceToX(a->endTime)+view.sourceToX(b.startTime));
        const float y=ctx_.contentOriginY+.5f*(view.mapper.freqToY(a->getAdjustedPitch())+
                                               view.mapper.freqToY(b.getAdjustedPitch()));
        if (std::abs(e.x-x)<=5 && std::abs(e.y-y)<=6) return static_cast<int>(a-notes.begin());
    }
    return -1;
}

void PianoRollToolHandler::updateJoin(const juce::MouseEvent& e,bool commit)
{
    auto& drag=ctx_.getState().join;
    const auto snap=ctx_.getEditableContentSnapshot();
    const auto& notes=committedNotes(ctx_);
    const auto tl=ctx_.getF0Timeline();
    auto repaint=[&] { if (ctx_.invalidateLiveNotes) ctx_.invalidateLiveNotes(notes,notes,snap.get()); };
    if (!snap || tl.isEmpty() || drag.left<0 || drag.left+1>=int(notes.size()) ||
        snap->pitchCurve!=drag.source || ctx_.getNotesRevision()!=drag.revision) {
        drag={}; repaint(); return;
    }
    const auto& left=notes[drag.left];
    const auto& right=notes[drag.left+1];
    drag.amount=std::clamp((drag.y-e.y)/90.f,-1.f,1.f);
    if (std::abs(drag.amount)<.02f) {
        drag.preview.reset();
        if (commit) drag={};
        repaint(); return;
    }
    const auto leftEnd=tl.nearestFrameBoundary(left.endTime);
    const auto rightStart=tl.nearestFrameBoundary(right.startTime);
    const int start=tl.nearestFrameBoundary(left.endTime-std::min(.14,.42*left.getDuration()));
    const int end=tl.nearestFrameBoundary(right.startTime+std::min(.14,.42*right.getDuration()));
    if (start>=leftEnd || end<=rightStart || leftEnd>rightStart) { drag={}; repaint(); return; }
    std::vector<float> hz(end-start);
    snap->forEachEffectiveF0Span(start,end,[&](int i,const float* v,int size,float gain){
        for(int j=0;j<size;++j) hz[i+j-start]=v[j]*gain;
    });
    const float mid=std::sqrt(left.getAdjustedPitch()*right.getAdjustedPitch());
    std::vector<ManualCorrectionOp> ops;
    auto curve=PitchCurve::fromSnapshot(drag.source);
    auto side=[&](int lo,int hi){
        auto pieces=clipSegmentsToFrameRange(drag.source->getCorrectionSegments(),lo,hi);
        int first=lo;
        for (size_t index=0;index<=pieces.size() && first<hi;++index) {
            const auto* part=index<pieces.size()?&pieces[index]:nullptr;
            if (!part || part->startFrame>first) {
                ManualCorrectionOp empty;
                empty.startFrame=first;
                empty.endFrameExclusive=part?part->startFrame:hi;
                ops.push_back(std::move(empty));
            }
            if (part) {
                ManualCorrectionOp op;
                op.startFrame=part->startFrame;
                op.endFrameExclusive=part->endFrame;
                if (isManualCorrectionSource(part->source)) {
                    op.source=part->source; op.referenceF0=part->referenceF0;
                    op.baseF0Data=part->baseF0Data; op.controlFrames=part->controlFrames;
                    op.parameterSnapshot=part->parameterSnapshot; op.brushGapAfter=part->brushGapAfter;
                }
                ops.push_back(std::move(op));
                first=part->endFrame;
            }
        }
    };
    side(start,leftEnd);
    side(rightStart,end);
    for (auto& op:ops) {
        for (int i=op.startFrame; i<op.endFrameExclusive; ++i) {
            const bool before=i<leftEnd;
            float u=before ? float(i-start+1)/(leftEnd-start) : float(end-i)/(end-rightStart);
            const float w=u*u*(3.f-2.f*u)*std::abs(drag.amount);
            const float target=drag.amount>0.f?mid:(before?left:right).getAdjustedPitch();
            float v=hz[i-start];
            float factor=v>0.f?std::pow(target/v,w):1.f;
            op.f0Data.push_back(v*factor);
            if (op.baseF0Data.size()>size_t(i-op.startFrame)) op.baseF0Data[i-op.startFrame]*=factor;
        }
        curve->setManualCorrectionRange(op.startFrame,op.endFrameExclusive,op.f0Data,op.source,
            op.parameterSnapshot,op.baseF0Data,op.controlFrames,op.referenceF0,op.brushGapAfter);
    }
    drag.preview=curve->getSnapshot();
    if (commit) {
        drag={};
        if (ctx_.editManualCorrection) ctx_.editManualCorrection(std::move(ops),start,end-1,
            juce::String::fromUTF8(LocalizationManager::getInstance().resolveLanguage()==Language::English?"Note transition":"音符过渡"));
    }
    repaint();
}

void PianoRollToolHandler::mouseDrag(const juce::MouseEvent& e)
{
    if (ctx_.getState().join.left>=0) { updateJoin(e,false); return; }
    if (lineOnlyMode_ && currentTool_ == ToolId::Range && !timelineSeekActive_) {
        updateTimeSelection(e);
        return;
    }
    if (timelineSeekActive_) {
        armTimelineSeek(e, false);
        return;
    }

    // AutoTune Arrow 对象拖拽/框选进行中
    if (currentTool_ == ToolId::Select) {
        const auto& manualState = ctx_.getState().manualPitchObjects;
        if (manualState.draggingAnchor) {
            dragManualObjectAnchor(e, PointerView(ctx_));
            return;
        }
        if (manualState.draggingBody) {
            dragManualObjectBody(e, PointerView(ctx_));
            return;
        }
        if (manualState.boxSelecting) {
            updateManualBoxSelect(e);
            return;
        }
    }

    // 空区拖拽→框选：超过阈值直接启动框选（消除 EmptySpaceMouseIntent 平行路径）
    if (ctx_.getState().emptySpaceIntent.active) {
        const auto& intent = ctx_.getState().emptySpaceIntent;
        const int dx = e.x - intent.mouseDownPos.x;
        const int dy = e.y - intent.mouseDownPos.y;
        const int threshold = PianoRollInteractionPolicy::kDragThresholdPx;
        if (dx * dx + dy * dy > threshold * threshold) {
            const auto tool = intent.tool;
            const auto mouseDownPos = intent.mouseDownPos;
            ctx_.getState().emptySpaceIntent.clear();

            const PointerView view(ctx_);
            if (tool == ToolId::Select || tool == ToolId::Eq
                || tool == ToolId::Pitch || tool == ToolId::PitchModulation
                || tool == ToolId::PitchDrift) {
                beginAreaSelection(e.withNewPosition(mouseDownPos.toFloat()), view);
                handleSelectDrag(e, view);
                return;
            }
            auto startEvent = e.withNewPosition(mouseDownPos.toFloat());
            if (tool == ToolId::DrawNote
                && !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
                handleDrawNoteMouseDown(startEvent, view);
                handleDrawNoteDrag(e, view);
            } else if (tool == ToolId::HandDraw) {
                handleDrawCurveTool(startEvent, view);
                handleDrawCurveTool(e, view);
            }
            return;
        }
        return; // 仍在死区，消费事件
    }

    // 框选进行中（含 Pitch 工具空区拖拽启动的框选），统一走 Select drag 处理，
    // 确保框选终点持续跟随鼠标。
    if (ctx_.getState().selection.isSelectingArea) {
        handleSelectDrag(e, PointerView(ctx_));
        return;
    }

    switch (currentTool_) {
        case ToolId::Select:
            if (lineMove_.active)
                dragLineMove(e, PointerView(ctx_));
            else
                handleSelectDrag(e, PointerView(ctx_));
            break;
        case ToolId::DrawNote:
            if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()))
                handleDrawNoteDrag(e, PointerView(ctx_));
            break;
        case ToolId::HandDraw:
            if (ctx_.getState().handDrawPendingDrag) {
                int dx = e.x - dragStartPos_.x;
                int dy = e.y - dragStartPos_.y;
                int threshold = PianoRollInteractionPolicy::kDragThresholdPx;
                if (dx * dx + dy * dy > threshold * threshold) {
                    ctx_.getState().handDrawPendingDrag = false;
                    const PointerView view(ctx_);
                    handleDrawCurveTool(e.withNewPosition(dragStartPos_.toFloat()), view);
                    handleDrawCurveTool(e, view);
                }
            } else if (ctx_.getState().drawing.isDrawingF0) {
                handleDrawCurveTool(e, PointerView(ctx_));
            }
            break;
        case ToolId::Eraser:
            handleEraserTool(e, PointerView(ctx_));
            break;
        case ToolId::LineAnchor:
        {
            // AutoTune 线工具式：按住拖动 → 松开即从上一锚点拉一条吸附直线
            if (!lineAnchorDragging_) {
                const int dx = e.x - lineAnchorDragStartPos_.x;
                const int dy = e.y - lineAnchorDragStartPos_.y;
                const int threshold = PianoRollInteractionPolicy::kDragThresholdPx;
                if (dx * dx + dy * dy > threshold * threshold)
                    lineAnchorDragging_ = true;
            }
            updateLineAnchorPreview(e);
            break;
        }
        case ToolId::TimeTool:
            handleTimeToolMouseDrag(e);
            break;
        case ToolId::Pitch:
        case ToolId::PitchModulation:
        case ToolId::PitchDrift:
            dragNotePitch(e, PointerView(ctx_));
            break;
        case ToolId::VolumeEnvelope:
            handleVolumeEnvelopeToolDrag(e);
            break;
        case ToolId::Scissors:
            updateScissorsPreview(e);
            break;
        case ToolId::Eq:
            handleEqToolMouseDrag(e);
            break;
        default:
            break;
    }
}

void PianoRollToolHandler::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (ctx_.parameterTargetWillChange)
        ctx_.parameterTargetWillChange();
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()) &&
        (currentTool_ == ToolId::Select || currentTool_ == ToolId::Scissors)) {
        const PointerView view(ctx_);
        auto time = view.editTimeAt(e.x);
        if (!time || e.mods.isPopupMenu()) return;
        float midi = view.mapper.yToMidi(static_cast<float>(e.y - ctx_.contentOriginY));
        for (const auto& note : committedNotes(ctx_)) {
            if (*time < note.startTime || *time > note.endTime) continue;
            float delta = midi - view.mapper.freqToMidi(note.getAdjustedPitch());
            if (delta > 1.6f || delta < -0.8f) continue;
            if (currentTool_ == ToolId::Scissors || delta > 0.65f) handleScissorsToolUp(e);
            else handlePitchToolDoubleClick(e);
            return;
        }
    } else if (currentTool_ == ToolId::TimeTool) {
        handleTimeToolMouseDoubleClick(e);
    } else if ((currentTool_ == ToolId::Pitch || currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift)
               && AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
        handlePitchToolDoubleClick(e);
    } else if (currentTool_ == ToolId::VolumeEnvelope
               && AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
        handleVolumeEnvelopeToolDoubleClick(e);
    }
    // Scissors 合并检测已移至 handleScissorsToolUp，通过自定义时间/距离检测
    // （800ms / 30px），不依赖 JUCE mouseDoubleClick 回调。
    // Other tools: no-op (could be extended later for note resize / etc.)
}

void PianoRollToolHandler::mouseUp(const juce::MouseEvent& e)
{
    if (ctx_.getState().join.left>=0) { updateJoin(e,true); finishMouseParameterTargetChange(); return; }
    if (timelineSeekActive_) {
        timelineSeekActive_ = false;
        if (!e.mods.isPopupMenu())
            armTimelineSeek(e, true);
        return;
    }

    if (lineOnlyMode_ && currentTool_ == ToolId::Range) {
        auto& state = ctx_.getState().manualPitchObjects;
        updateTimeSelection(e);
        state.rangeAnchor = -1;
        state.rangeBase.clear();
        if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
        return;
    }
    // AutoTune Arrow：完成 Line/Curve 拖拽或框选
    if (currentTool_ == ToolId::Select) {
        const auto& manualState = ctx_.getState().manualPitchObjects;
        if (manualState.draggingAnchor) {
            finishManualObjectAnchorDrag(e, PointerView(ctx_));
            finishMouseParameterTargetChange();
            return;
        }
        if (manualState.draggingBody) {
            finishManualObjectBodyDrag(e, PointerView(ctx_));
            finishMouseParameterTargetChange();
            return;
        }
        if (manualState.boxSelecting) {
            finishManualBoxSelect(e);
            if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
            finishMouseParameterTargetChange();
            return;
        }
        if (lineOnlyMode_) return;
    }

    if (e.mods.isPopupMenu())
    {
        finishMouseParameterTargetChange();
        return;
    }

    // 空区点击/拖拽完成（消除 EmptySpaceMouseIntent 平行路径）
    if (ctx_.getState().emptySpaceIntent.active) {
        const auto& intent = ctx_.getState().emptySpaceIntent;
        const int dx = e.x - intent.mouseDownPos.x;
        const int dy = e.y - intent.mouseDownPos.y;
        const int threshold = PianoRollInteractionPolicy::kDragThresholdPx;

        if (dx * dx + dy * dy > threshold * threshold) {
            // 拖拽完成：根据工具类型调用对应 up 处理
            const auto tool = intent.tool;
            ctx_.getState().emptySpaceIntent.clear();

            if (tool == ToolId::Select || tool == ToolId::Eq
                || tool == ToolId::Pitch || tool == ToolId::PitchModulation
                || tool == ToolId::PitchDrift) {
                handleSelectUp(e);
            } else if (tool == ToolId::HandDraw) {
                handleDrawCurveUp(e);
            } else if (tool == ToolId::DrawNote
                && !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
                handleDrawNoteUp(e);
            }
            finishMouseParameterTargetChange();
            return;
        }

        // 纯单击空白：取消当前选中 + 清除框选残留状态 + 移动播放头
        beginMouseParameterTargetChange();
        deselectAllNotes();
        ctx_.getState().frameSelection.clear();
        auto& sel = ctx_.getState().selection;
        sel.isSelectingArea = false;
        sel.isSelectingF0 = false;
        sel.f0SelectionAnchorFrame = -1;
        sel.f0SelectionCurrentFrame = -1;
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        finishMouseParameterTargetChange();

        if (intent.mouseDownTime >= 0.0 && ctx_.notifyPlayheadChange) {
            ctx_.notifyPlayheadChange(intent.mouseDownTime, true);
        }

        ctx_.getState().emptySpaceIntent.clear();
        return;
    }

    // 框选完成时（含 Pitch 工具空区拖拽启动的框选），统一走 Select up 处理提交选择。
    if (ctx_.getState().selection.isSelectingArea) {
        handleSelectUp(e);
        finishMouseParameterTargetChange();
        return;
    }

    switch (currentTool_) {
        case ToolId::Select:
            if (lineMove_.active) {
                finishLineMove(e, PointerView(ctx_));
                break;
            }
            handleSelectUp(e);
            break;
        case ToolId::HandDraw:
            handleDrawCurveUp(e);
            break;
        case ToolId::Eraser:
            handleEraserUp();
            break;
        case ToolId::DrawNote:
            // OpenDyne（NotesPrimary）：DrawNote 新建音符路径不进入。
            if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) {
                handleDrawNoteUp(e);
            }
            break;
        case ToolId::TimeTool:
            handleTimeToolMouseUp(e);
            break;
        case ToolId::Pitch:
        case ToolId::PitchModulation:
        case ToolId::PitchDrift:
            handlePitchToolMouseUp(e);
            break;
        case ToolId::VolumeEnvelope:
            handleVolumeEnvelopeToolUp(e);
            break;
        case ToolId::Scissors:
            if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) handleScissorsToolUp(e);
            else ctx_.getState().scissorsPreviewTime = -1.0;
            break;
        case ToolId::Eq:
            handleEqToolMouseUp();
            break;
        case ToolId::LineAnchor:
            finishLineAnchorDrag(e, PointerView(ctx_));
            break;
        default:
            break;
    }
    finishMouseParameterTargetChange();
}

bool PianoRollToolHandler::keyPressed(const juce::KeyPress& key,
                                      const KeyShortcutConfig::KeyBinding* pointerShortcut)
{
    if (ctx_.parameterTargetWillChange)
        ctx_.parameterTargetWillChange();
    if (lineOnlyMode_ && pointerShortcut == nullptr && key == juce::KeyPress::escapeKey
        && !ctx_.getState().manualPitchObjects.timeRanges.empty()) {
        ctx_.getState().manualPitchObjects.clearTimeSelection();
        if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        return true;
    }
    if (lineOnlyMode_ && currentTool_ == ToolId::Select && pointerShortcut == nullptr) {
        auto& state = ctx_.getState().manualPitchObjects;
        if (key == juce::KeyPress::escapeKey) {
            if (state.draggingBody || state.draggingAnchor || state.boxSelecting)
                cancelActiveMouseGesture();
            else
                for (auto& obj : state.objects) obj.selected = false;
            if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return true;
        }
        const bool up = key.getKeyCode() == juce::KeyPress::upKey;
        const bool down = key.getKeyCode() == juce::KeyPress::downKey;
        if ((up || down) && !key.getModifiers().isCommandDown()) {
            const PointerView view(ctx_);
            syncManualPitchObjects(view);
            if (state.draggingBody || state.draggingAnchor) return true;
            auto backup = state.objects;
            std::vector<int> ids;
            const float step = key.getModifiers().isShiftDown() ? 0.01f : 1.f;
            const float ratio = std::exp2((up ? step : -step) / 12.f);
            for (auto& obj : state.objects) {
                if (!obj.selected) continue;
                ids.push_back(obj.id);
                for (auto& a : obj.anchors) {
                    if (obj.strengthAuthored) {
                        a.baseline = std::clamp(a.baseline * ratio, 20.f, 2000.f);
                        a.reference = std::clamp(a.reference * ratio, 20.f, 2000.f);
                        a.freq = pitchTowardGuide(a.baseline, a.reference, obj.parameters.retuneSpeed);
                    } else a.freq = std::clamp(a.freq * ratio, 20.f, 2000.f);
                }
            }
            if (!ids.empty() && !commitManualObjectEdit(ids, false, LOC_RAW("Move pitch"), view))
                state.objects = std::move(backup);
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return true;
        }
    }
    const bool accessibilityMode = ctx_.accessibilityModeEnabled
        && ctx_.accessibilityModeEnabled();
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()) && handleNoteArrowKeyPreAccessibility(key)) return true;
    if (accessibilityMode ? handleNoteArrowKey(key)
                          : handleNoteArrowKeyPreAccessibility(key))
        return true;

    const auto& shortcutSettings = ctx_.getShortcutSettings();
    const auto matches = [&](KeyShortcutConfig::ShortcutId id) {
        return pointerShortcut != nullptr
            ? KeyShortcutConfig::matchesShortcut(shortcutSettings, id, *pointerShortcut)
            : KeyShortcutConfig::matchesShortcut(shortcutSettings, id, key);
    };

    // AutoTune Line Tool 绘制中：Esc/回车结束，Backspace/Delete 退掉最后一个锚点
    {
        auto& drawing = ctx_.getState().drawing;
        if (currentTool_ == ToolId::LineAnchor && drawing.isPlacingAnchors) {
            if (key == juce::KeyPress::escapeKey || key == juce::KeyPress::returnKey) {
                finishPendingLineObject(PointerView(ctx_));
                return true;
            }
            if (key == juce::KeyPress::backspaceKey || key == juce::KeyPress::deleteKey) {
                const PointerView view(ctx_);
                const auto dirtyBefore = ctx_.getLineAnchorPreviewBounds(view);
                if (drawing.pendingAnchors.size() > 1) {
                    drawing.pendingAnchors.pop_back();
                    if (ctx_.invalidateInteractionPreview)
                        ctx_.invalidateInteractionPreview(dirtyBefore);
                } else {
                    clearLineAnchorPreview(view);
                }
                return true;
            }
        }
    }

    // OpenDyne（NotesPrimary）工具切换：通过 KeyShortcutConfig 可配置
    const bool isOpenDyne = AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());
    if (isOpenDyne) {
        if (matches(KeyShortcutConfig::ShortcutId::ToolODSelect)) {
            switchToolFromKeyboard(ToolId::Select);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolODPitch)) {
            switchToolFromKeyboard(ToolId::Pitch);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolODPitchModulation)) {
            switchToolFromKeyboard(ToolId::PitchModulation);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolODPitchDrift)) {
            switchToolFromKeyboard(ToolId::PitchDrift);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolODVolumeEnvelope)) {
            switchToolFromKeyboard(ToolId::VolumeEnvelope);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolDynePan)) {
            switchToolFromKeyboard(ToolId::Pan);
            return true;
        }
        if (matches(KeyShortcutConfig::ShortcutId::ToolDyneSeparation)) {
            switchToolFromKeyboard(ToolId::Scissors);
            return true;
        }
    } else if (matches(KeyShortcutConfig::ShortcutId::ToolODScissors)) {
        // OpenTune 也支持剪刀工具（默认 F6 / Mac 6）
        switchToolFromKeyboard(ToolId::Scissors);
        return true;
    }

    if (lineOnlyMode_ && matches(KeyShortcutConfig::ShortcutId::ToolRange)) {
        switchToolFromKeyboard(ToolId::Range);
        return true;
    }
    if (lineOnlyMode_ && matches(KeyShortcutConfig::ShortcutId::ToolGlue)) {
        if (glueSelection()) switchToolFromKeyboard(ToolId::Select);
        return true;
    }
    if (matches(KeyShortcutConfig::ShortcutId::SelectAll)) {
        if (lineOnlyMode_ && !isOpenDyne) {
            syncManualPitchObjects(PointerView(ctx_));
            auto& graph = ctx_.getState().manualPitchObjects;
            graph.clearTimeSelection();
            if (!graph.objects.empty()) {
                const auto tl = ctx_.getF0Timeline();
                graph.timeRanges = {{graphFrameRange(graph.objects.front(), tl).startFrame,
                                     graphFrameRange(graph.objects.back(), tl).endFrameExclusive}};
            }
            for (auto& obj : graph.objects) {
                obj.selected = currentTool_ != ToolId::Range;
                obj.guideSelected = false;
                obj.autoRanges.clear();
            }
            if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return true;
        }
        const auto& notes = committedNotes(ctx_);
        const auto contentSnapshot = ctx_.getEditableContentSnapshot();
        bool hasNotes = !notes.empty();
        bool hasCurve = contentSnapshot != nullptr
            && contentSnapshot->pitchCurve != nullptr
            && !contentSnapshot->pitchCurve->isEmpty();
        
        if (!hasNotes && !hasCurve) {
            notifyKeyboardNote(KeyboardNoteEvent::NoNotes, notes, -1);
            return true;
        }

        const auto before = beginParameterTargetChange();
        if (hasNotes)
            selectAllNotes(notes);
        if (hasCurve && !isOpenDyne) {
            const int frameCount = static_cast<int>(contentSnapshot->pitchCurve->size());
            ctx_.getState().frameSelection.clear();
            ctx_.getState().frameSelection.addRange(0, frameCount);
        }
        finishParameterTargetChange(before);

        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        // Accessibility: without this, selecting all from the keyboard gives no feedback.
        notifyKeyboardNote((hasNotes || hasCurve) ? KeyboardNoteEvent::AllSelected
                                                  : KeyboardNoteEvent::NoNotes, notes, -1);
        return true;
    }

    // ==== Tool switching (via configurable shortcuts) ====
    // OpenTune（PitchPrimary）工具切换走可配置快捷键；OpenDyne（NotesPrimary）用固定 F1/F2/F4/F6，
    // DrawNote/LineAnchor 只在 OpenTune 分支生效，绝不穿透到 OpenDyne。
    // HandDraw 两种模式共用（OpenDyne 下自由绘制音高曲线）。
    // ToolTimeTool/ToolAutoTune 与通用 SelectAll/Delete/CancelSelection 两 scheme 共用。
    if (!isOpenDyne) {
        if (matches(KeyShortcutConfig::ShortcutId::ToolDrawNote)) {
            switchToolFromKeyboard(lineOnlyMode_?ToolId::Eraser:ToolId::DrawNote);
            return true;
        }

        if (matches(KeyShortcutConfig::ShortcutId::ToolSelect)) {
            switchToolFromKeyboard(ToolId::Select);
            return true;
        }

        if (matches(KeyShortcutConfig::ShortcutId::ToolLineAnchor)) {
            switchToolFromKeyboard(ToolId::LineAnchor);
            return true;
        }
    }

    // EQ 工具两种模式共用（ShortcutId::Eq 可配置，默认 E）
    if (!isOpenDyne && !lineOnlyMode_ && matches(KeyShortcutConfig::ShortcutId::Eq)) {
        switchToolFromKeyboard(ToolId::Eq);
        return true;
    }

    // HandDraw 两种模式共用
    if (!isOpenDyne && matches(KeyShortcutConfig::ShortcutId::ToolHandDraw)) {
        switchToolFromKeyboard(ToolId::HandDraw);
        return true;
    }

    // 小手（平移）工具两种模式共用，默认 P
    if (!isOpenDyne && matches(KeyShortcutConfig::ShortcutId::ToolPan)) {
        switchToolFromKeyboard(ToolId::Pan);
        return true;
    }

    if (isOpenDyne && matches(KeyShortcutConfig::ShortcutId::ToolTimeTool)) {
        switchToolFromKeyboard(ToolId::TimeTool);
        return true;
    }

    if (!isOpenDyne && matches(KeyShortcutConfig::ShortcutId::ToolAutoTune)) {
        ctx_.notifyAutoTuneRequested();
        return true;
    }
    // ==== End tool switching ====

    if (ctx_.transportShortcutsEnabled) {
        if (matches(KeyShortcutConfig::ShortcutId::PlayPause)) {
            ctx_.notifyPlayPauseToggle();
            return true;
        }

        if (matches(KeyShortcutConfig::ShortcutId::Stop)) {
            ctx_.notifyStopPlayback();
            return true;
        }
    }

    if (matches(KeyShortcutConfig::ShortcutId::Delete)) {
        auto& graph = ctx_.getState().manualPitchObjects;
        if (lineOnlyMode_ && !graph.timeRanges.empty()) {
            restoreGraphPitch();
            return true;
        }
        if (currentTool_ == ToolId::TimeTool) {
            handleTimeToolDeleteSelected();
            return true;
        }
        // AutoTune Arrow：有选中的 Line/Curve 对象时 Delete 删除对象及其修正
        if (!isOpenDyne && (currentTool_ == ToolId::Select || lineOnlyMode_)) {
            PointerView view(ctx_);
            syncManualPitchObjects(view);
            auto& manualState = ctx_.getState().manualPitchObjects;
            std::vector<int> selectedIds;
            for (const auto& object : manualState.objects)
                if (object.selected) selectedIds.push_back(object.id);
            if (!selectedIds.empty() || lineOnlyMode_) {
                clearSelectedGraphCorrections(view);
                return true;
            }
        }
        handleDeleteKey();
        return true;
    }

    if (matches(KeyShortcutConfig::ShortcutId::CancelSelection))
        return ctx_.notifyEscapeKey == nullptr || ctx_.notifyEscapeKey();

    return false;
}

bool PianoRollToolHandler::handleNoteArrowKeyPreAccessibility(const juce::KeyPress& key)
{
    if (key.getModifiers().isAnyModifierKeyDown())
        return false;

    const int keyCode = key.getKeyCode();
    if (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey) {
        moveSelectedNotesPitchByKeyboard(keyCode == juce::KeyPress::upKey ? 1 : -1);
        return true;
    }
    if (keyCode != juce::KeyPress::leftKey && keyCode != juce::KeyPress::rightKey)
        return false;

    const auto& notes = committedNotes(ctx_);
    const auto selectedIndices = collectSelectedNoteIndices(notes);
    if (selectedIndices.empty())
        return true;

    const bool moveRight = keyCode == juce::KeyPress::rightKey;
    double boundaryTime = notes[static_cast<size_t>(selectedIndices.front())].startTime;
    for (int index : selectedIndices) {
        const double startTime = notes[static_cast<size_t>(index)].startTime;
        boundaryTime = moveRight ? std::max(boundaryTime, startTime)
                                 : std::min(boundaryTime, startTime);
    }

    int adjacentIndex = -1;
    for (int index = 0; index < static_cast<int>(notes.size()); ++index) {
        const double startTime = notes[static_cast<size_t>(index)].startTime;
        if (moveRight && startTime > boundaryTime
            && (adjacentIndex < 0 || startTime < notes[static_cast<size_t>(adjacentIndex)].startTime)) {
            adjacentIndex = index;
        } else if (!moveRight && startTime < boundaryTime
                   && (adjacentIndex < 0 || startTime > notes[static_cast<size_t>(adjacentIndex)].startTime)) {
            adjacentIndex = index;
        }
    }

    if (adjacentIndex >= 0) {
        const auto before = beginParameterTargetChange();
        ctx_.getState().noteSelection.setSingle(adjacentIndex, static_cast<int>(notes.size()));
        notifyKeyboardNote(KeyboardNoteEvent::Selected, notes, adjacentIndex);
        if (ctx_.invalidateSelectionFeedback)
            ctx_.invalidateSelectionFeedback();
        finishParameterTargetChange(before);
    }
    return true;
}

bool PianoRollToolHandler::handleNoteArrowKey(const juce::KeyPress& key)
{
    const auto mods = key.getModifiers();
    const int keyCode = key.getKeyCode();
    const bool plain = !mods.isAnyModifierKeyDown();
    const bool shiftOnly = mods.isShiftDown() && !mods.isCtrlDown() && !mods.isAltDown() && !mods.isCommandDown();
    const bool altOnly = mods.isAltDown() && !mods.isShiftDown() && !mods.isCtrlDown() && !mods.isCommandDown();
    // Values change with Ctrl+Up/Down (as in Melodyne), Ctrl+Shift for a fine step, so a plain
    // arrow pressed while exploring changes nothing. Ctrl+Alt+Up/Down stays the vertical zoom.
    const bool ctrlOnly = (mods.isCtrlDown() || mods.isCommandDown()) && !mods.isShiftDown() && !mods.isAltDown();
    const bool ctrlShift = (mods.isCtrlDown() || mods.isCommandDown()) && mods.isShiftDown() && !mods.isAltDown();
    const bool upOrDown = keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey;
    const bool isInfoKey = keyCode == 'I' || keyCode == 'i';
    const bool isResetKey = keyCode == 'R' || keyCode == 'r';
    const bool isSplitKey = keyCode == 'X' || keyCode == 'x';
    const bool isMergeKey = keyCode == 'J' || keyCode == 'j';
    const bool isHomeOrEnd = keyCode == juce::KeyPress::homeKey || keyCode == juce::KeyPress::endKey;
    const bool openDyne = AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());

    // OpenDyne uses Enter for the selected note's default action; EQ opens from Enter in both schemes.
    if (plain && keyCode == juce::KeyPress::returnKey
        && (openDyne || currentTool_ == ToolId::Eq))
        return applyNoteDefaultActionByKeyboard();

    // Extra mouse-free keys (Ctrl/Alt+Up/Down, Home, End, I, R, X, J) do not override a binding
    // the user assigned to something else in the shortcut settings.
    const bool leftOrRight = keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey;
    // Ctrl+Left/Right move the end of the note, Ctrl+Shift+Left/Right its start.
    const bool resizeKey = leftOrRight && mods.isCtrlDown() && !mods.isAltDown();
    const bool extraKey = ((altOnly || ctrlOnly || ctrlShift) && upOrDown) || (shiftOnly && leftOrRight) || resizeKey
        || (shiftOnly && (isSplitKey || isInfoKey))
        || (plain && (isInfoKey || isResetKey || isSplitKey || isMergeKey || isHomeOrEnd));
    if (extraKey
        && KeyShortcutConfig::findShortcutForBinding(ctx_.getShortcutSettings(),
                                                     KeyShortcutConfig::KeyBinding(keyCode, mods),
                                                     openDyne ? KeyShortcutConfig::kPianoRollOpenDyneScope
                                                              : KeyShortcutConfig::kPianoRollOpenTuneScope)
               != KeyShortcutConfig::ShortcutId::Count)
        return false;

    if (upOrDown && (plain || altOnly || ctrlOnly || ctrlShift)) {
        const int direction = keyCode == juce::KeyPress::upKey ? 1 : -1;
        const bool modDrift = openDyne && (currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift);
        const bool volume = openDyne && currentTool_ == ToolId::VolumeEnvelope;
        // A plain arrow, or Alt where there are no semitones, only says which keys edit.
        if (plain || (altOnly && (modDrift || volume))) {
            notifyKeyboardNote(KeyboardNoteEvent::ArrowHint, committedNotes(ctx_), -1);
            return true;
        }
        // Like mouse dragging: the arrows change whatever the current tool edits.
        if (modDrift)
            adjustSelectedNotesModDriftByKeyboard(direction, ctrlShift);   // 5%, fine 1%
        else if (volume)
            adjustSelectedNotesVolumeByKeyboard(direction, ctrlShift);     // 1 dB, fine 0.1 dB
        else if (altOnly)
            // Alt: a semitone even when the key/scale grid would skip notes outside the scale.
            moveSelectedNotesPitchByKeyboard(direction, false, false, true);
        else
            // Ctrl: next step of the pitch grid; Ctrl+Shift: 1 cent without the grid.
            moveSelectedNotesPitchByKeyboard(direction, ctrlShift);
        return true;
    }
    if (resizeKey) {
        resizeSelectedNoteByKeyboard(mods.isShiftDown(), keyCode == juce::KeyPress::rightKey ? 1 : -1);
        return true;
    }
    if (shiftOnly && isSplitKey) {
        splitSelectedNoteByKeyboard(true);
        return true;
    }
    if (shiftOnly && isInfoKey) {
        notifyKeyboardNote(KeyboardNoteEvent::PositionInfo, committedNotes(ctx_), -1);
        return true;
    }
    // Shift+Left/Right extend the selection, like Shift+click on a note.
    if (shiftOnly && leftOrRight) {
        extendSelectionByKeyboard(keyCode == juce::KeyPress::rightKey);
        return true;
    }
    if (!plain)
        return false;

    if (isSplitKey) {
        splitSelectedNoteByKeyboard();
        return true;
    }
    if (isMergeKey) {
        if(coralSelectionCount()>1)coralMerge(); else mergeSelectedNoteWithNext();
        return true;
    }

    const auto& notes = committedNotes(ctx_);
    const int noteCount = static_cast<int>(notes.size());

    if (isInfoKey) {
        const auto selected = collectSelectedNoteIndices(notes);
        if (noteCount == 0)
            notifyKeyboardNote(KeyboardNoteEvent::NoNotes, notes, -1);
        else if (selected.empty())
            notifyKeyboardNote(KeyboardNoteEvent::NoSelection, notes, -1);
        else
            notifyKeyboardNote(KeyboardNoteEvent::Info, notes, selected.front());
        return true;
    }

    // R: back to the sung pitch. Ctrl+Z only goes back step by step, so after many edits
    // there was no quick way to return one note to how it was sung.
    if (isResetKey) {
        moveSelectedNotesPitchByKeyboard(0, false, true);
        return true;
    }

    if (!isHomeOrEnd && keyCode != juce::KeyPress::leftKey && keyCode != juce::KeyPress::rightKey)
        return false;

    if (noteCount == 0) {
        notifyKeyboardNote(KeyboardNoteEvent::NoNotes, notes, -1);
        return true;
    }

    // First / last note by start time; array order is not treated as time order.
    const auto edgeNote = [&notes, noteCount](bool last) {
        int edge = 0;
        for (int index = 1; index < noteCount; ++index) {
            const double startTime = notes[static_cast<size_t>(index)].startTime;
            const double edgeTime = notes[static_cast<size_t>(edge)].startTime;
            if (last ? startTime > edgeTime : startTime < edgeTime)
                edge = index;
        }
        return edge;
    };

    if (isHomeOrEnd) {
        selectNoteFromKeyboard(notes, edgeNote(keyCode == juce::KeyPress::endKey));
        return true;
    }

    const auto selectedIndices = collectSelectedNoteIndices(notes);
    // The place in the song moved since the last arrow (playback paused somewhere else, or the
    // edit cursor was moved in REAPER): start from there, as without a selection. Unknown
    // positions (during playback) are not remembered, so a pause after them still counts.
    const auto cursor = ctx_.getEditCursorSourceTime ? ctx_.getEditCursorSourceTime() : std::nullopt;
    // Nothing remembered yet (the window was just opened): follow the cursor too.
    const bool cursorMoved = cursor && (!lastArrowCursor_ || std::abs(*cursor - *lastArrowCursor_) > 1.0e-6);
    if (cursor)
        lastArrowCursor_ = cursor;
    // The note at the cursor is already the selected one: move on to its neighbour as usual,
    // otherwise the arrow would only repeat the same note and seem to do nothing.
    const auto cursorIsInSelection = [&] {
        for (int index : selectedIndices) {
            const auto& note = notes[static_cast<size_t>(index)];
            if (note.startTime <= *cursor && *cursor < note.endTime)
                return true;
        }
        return false;
    };
    if (selectedIndices.empty() || (cursorMoved && !cursorIsInSelection())) {
        // Start from REAPER's edit cursor when it is known, so the user lands where they are
        // in the song: Right takes the note under the cursor or the next one, Left the note
        // under the cursor or the previous one. Past the last or before the first note, the
        // nearest note. Without a cursor: the first note.
        if (cursor) {
            const bool right = keyCode == juce::KeyPress::rightKey;
            int target = -1;
            for (int index = 0; index < noteCount; ++index) {
                const auto& note = notes[static_cast<size_t>(index)];
                const bool candidate = right ? note.endTime > *cursor : note.startTime < *cursor;
                if (!candidate)
                    continue;
                const double startTime = note.startTime;
                if (target < 0 || (right ? startTime < notes[static_cast<size_t>(target)].startTime
                                         : startTime > notes[static_cast<size_t>(target)].startTime))
                    target = index;
            }
            selectNoteFromKeyboard(notes, target >= 0 ? target : edgeNote(right));
            return true;
        }
        // Without a selection the arrows used to do nothing, and there was no mouse-free way to select.
        selectNoteFromKeyboard(notes, edgeNote(false));
        return true;
    }

    const bool moveRight = keyCode == juce::KeyPress::rightKey;
    // All notes selected (Ctrl+A): the selection has no neighbours, so the arrows would be silent.
    // Right goes to the first note, Left to the last one.
    if (noteCount > 1 && static_cast<int>(selectedIndices.size()) == noteCount) {
        selectNoteFromKeyboard(notes, edgeNote(!moveRight));
        return true;
    }

    double boundaryTime = notes[static_cast<size_t>(selectedIndices.front())].startTime;
    for (int index : selectedIndices) {
        const double startTime = notes[static_cast<size_t>(index)].startTime;
        boundaryTime = moveRight ? std::max(boundaryTime, startTime)
                                 : std::min(boundaryTime, startTime);
    }

    int adjacentIndex = -1;
    for (int index = 0; index < static_cast<int>(notes.size()); ++index) {
        const double startTime = notes[static_cast<size_t>(index)].startTime;
        if (moveRight && startTime > boundaryTime
            && (adjacentIndex < 0 || startTime < notes[static_cast<size_t>(adjacentIndex)].startTime)) {
            adjacentIndex = index;
        } else if (!moveRight && startTime < boundaryTime
                   && (adjacentIndex < 0 || startTime > notes[static_cast<size_t>(adjacentIndex)].startTime)) {
            adjacentIndex = index;
        }
    }

    // Stay silent at the ends of the list.
    if (adjacentIndex >= 0)
        selectNoteFromKeyboard(notes, adjacentIndex);
    return true;
}

// Keyboard version of dragging a note edge with the Select tool (handleSelectDrag/Up):
// 10 ms per press, the same minimum length and the same rule for the touching neighbour,
// which yields its boundary but keeps its own minimum length.
void PianoRollToolHandler::resizeSelectedNoteByKeyboard(bool startEdge, int direction)
{
    const auto& notes = committedNotes(ctx_);
    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty()) {
        notifyKeyboardNote(notes.empty() ? KeyboardNoteEvent::NoNotes : KeyboardNoteEvent::NoSelection, notes, -1);
        return;
    }
    if (selected.size() != 1) {
        notifyKeyboardNote(KeyboardNoteEvent::SingleNoteNeeded, notes, -1);
        return;
    }

    constexpr double step = 0.01;
    const int idx = selected.front();
    const auto beforeNotes = notes;
    const auto& old = beforeNotes[static_cast<size_t>(idx)];
    const auto editRange = sourceEditRange();
    const auto edge = startEdge ? NoteResizeEdge::Left : NoteResizeEdge::Right;
    const double clampedTime = juce::jlimit(editRange.startSeconds, editRange.endSeconds,
                                            (startEdge ? old.startTime : old.endTime) + direction * step);

    // The same planner as the mouse: minimum length, the neighbour yields down to its own minimum.
    const auto plan = planNoteResizeEdit(beforeNotes, idx, edge, clampedTime, kNoteResizeMinDuration);
    const auto& changed = plan.afterNotes[static_cast<size_t>(idx)];
    // Limit reached (minimum length, neighbour or clip edge): stay silent, as at list ends.
    if (changed.startTime == old.startTime && changed.endTime == old.endTime)
        return;

    // Same transaction as a mouse resize (revision check, one undo step).
    const auto expectedRevision = ctx_.getNotesRevision ? ctx_.getNotesRevision() : 0;
    const bool committed = ctx_.commitNoteResize
        && ctx_.commitNoteResize(expectedRevision, idx, edge, clampedTime, kNoteResizeMinDuration,
                                 LOC_RAW("Resize note"));
    if (!committed) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return;
    }
    if (ctx_.invalidateLiveNotes)
        ctx_.invalidateLiveNotes(beforeNotes, committedNotes(ctx_), ctx_.getEditableContentSnapshot().get());
    notifyKeyboardNote(KeyboardNoteEvent::NoteResized, committedNotes(ctx_), idx);
}

// Shift+Left/Right, as in Windows lists: the anchor stays, the other end moves one note.
// Moving back towards the anchor shrinks the range.
void PianoRollToolHandler::extendSelectionByKeyboard(bool moveRight)
{
    const auto& notes = committedNotes(ctx_);
    const int noteCount = static_cast<int>(notes.size());
    if (noteCount == 0) {
        notifyKeyboardNote(KeyboardNoteEvent::NoNotes, notes, -1);
        return;
    }

    // Time order: array order is not treated as time order.
    std::vector<int> order(static_cast<size_t>(noteCount));
    for (int i = 0; i < noteCount; ++i)
        order[static_cast<size_t>(i)] = i;
    std::stable_sort(order.begin(), order.end(), [&notes](int a, int b) {
        return notes[static_cast<size_t>(a)].startTime < notes[static_cast<size_t>(b)].startTime;
    });
    std::vector<int> position(static_cast<size_t>(noteCount));
    for (int i = 0; i < noteCount; ++i)
        position[static_cast<size_t>(order[static_cast<size_t>(i)])] = i;
    const auto posOf = [&position](int index) { return position[static_cast<size_t>(index)]; };

    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty()) {
        const int first = order[static_cast<size_t>(moveRight ? 0 : noteCount - 1)];
        keyboardRangeAnchor_ = keyboardRangeActive_ = first;
        const auto before = beginParameterTargetChange();
        ctx_.getState().noteSelection.setSingle(first, noteCount);
        if (ctx_.invalidateSelectionFeedback)
            ctx_.invalidateSelectionFeedback();
        notifyKeyboardNote(KeyboardNoteEvent::Selected, notes, first);
        finishParameterTargetChange(before);
        return;
    }

    // Keep the anchor only while the selection is still exactly the range made with Shift;
    // after a click, an edit or plain arrows start again from the current selection.
    bool rangeStillValid = keyboardRangeAnchor_ >= 0 && keyboardRangeAnchor_ < noteCount
                        && keyboardRangeActive_ >= 0 && keyboardRangeActive_ < noteCount;
    if (rangeStillValid) {
        const int lo = std::min(posOf(keyboardRangeAnchor_), posOf(keyboardRangeActive_));
        const int hi = std::max(posOf(keyboardRangeAnchor_), posOf(keyboardRangeActive_));
        rangeStillValid = static_cast<int>(selected.size()) == hi - lo + 1;
        for (int index : selected)
            rangeStillValid = rangeStillValid && posOf(index) >= lo && posOf(index) <= hi;
    }
    if (!rangeStillValid) {
        int minPos = noteCount, maxPos = -1;
        for (int index : selected) {
            minPos = std::min(minPos, posOf(index));
            maxPos = std::max(maxPos, posOf(index));
        }
        keyboardRangeAnchor_ = order[static_cast<size_t>(moveRight ? minPos : maxPos)];
        keyboardRangeActive_ = order[static_cast<size_t>(moveRight ? maxPos : minPos)];
    }

    // Stay silent at the ends of the list.
    const int next = posOf(keyboardRangeActive_) + (moveRight ? 1 : -1);
    if (next < 0 || next >= noteCount)
        return;
    keyboardRangeActive_ = order[static_cast<size_t>(next)];

    const int lo = std::min(posOf(keyboardRangeAnchor_), next);
    const int hi = std::max(posOf(keyboardRangeAnchor_), next);
    std::vector<int> range;
    for (int p = lo; p <= hi; ++p)
        range.push_back(order[static_cast<size_t>(p)]);
    const auto before = beginParameterTargetChange();
    ctx_.getState().noteSelection.setFromIndices(std::move(range), noteCount);
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
    finishParameterTargetChange(before);
    notifyKeyboardNote(KeyboardNoteEvent::RangeSelected, notes, keyboardRangeActive_);
}

void PianoRollToolHandler::selectNoteFromKeyboard(const std::vector<Note>& notes, int index)
{
    const auto before = beginParameterTargetChange();
    ctx_.getState().noteSelection.setSingle(index, static_cast<int>(notes.size()));
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
    notifyKeyboardNote(KeyboardNoteEvent::Selected, notes, index);
    finishParameterTargetChange(before);
}

void PianoRollToolHandler::notifyKeyboardNote(KeyboardNoteEvent event, const std::vector<Note>& notes, int index)
{
    // The viewport follows navigation even when spoken feedback is disabled.
    if (ctx_.notifyKeyboardNote)
        ctx_.notifyKeyboardNote(event, notes, index);
}

// X: split the selected note where its sung pitch changes the most - usually where two sung
// notes were merged into one. Without a clear pitch change the note is split in half.
// Shift+X splits at REAPER's edit cursor instead, when it is inside the note (the cursor
// is read from REAPER while stopped, see ReaperHostBridge). The split itself uses the
// scissors planner (planScissorsSplit).
void PianoRollToolHandler::splitSelectedNoteByKeyboard(bool atEditCursor)
{
    const auto beforeNotes = committedNotes(ctx_);
    if (beforeNotes.empty()) {
        notifyKeyboardNote(KeyboardNoteEvent::NoNotes, beforeNotes, -1);
        return;
    }
    const auto selected = collectSelectedNoteIndices(beforeNotes);
    if (selected.empty()) {
        notifyKeyboardNote(KeyboardNoteEvent::NoSelection, beforeNotes, -1);
        return;
    }

    const int index = selected.front();
    const Note& original = beforeNotes[static_cast<size_t>(index)];

    // Parts shorter than 20 ms are useless.
    static constexpr double kMinPartSeconds = 0.02;
    if (original.getDuration() < 2.0 * kMinPartSeconds) {
        notifyKeyboardNote(KeyboardNoteEvent::NoteTooShort, beforeNotes, index);
        return;
    }

    double splitTime = 0.5 * (original.startTime + original.endTime);
    bool foundPitchChange = false;
    const auto f0tl = ctx_.getF0Timeline();
    const auto curve = ctx_.getPitchCurve ? ctx_.getPitchCurve() : nullptr;
    if (atEditCursor) {
        const auto cursor = ctx_.getEditCursorSourceTime ? ctx_.getEditCursorSourceTime() : std::nullopt;
        if (!cursor) {
            notifyKeyboardNote(KeyboardNoteEvent::CursorUnknown, beforeNotes, index);
            return;
        }
        if (*cursor <= original.startTime + kMinPartSeconds || *cursor >= original.endTime - kMinPartSeconds) {
            notifyKeyboardNote(KeyboardNoteEvent::CursorOutsideNote, beforeNotes, index);
            return;
        }
        splitTime = *cursor;
    } else if (curve && !curve->isEmpty() && !f0tl.isEmpty()) {
        const auto& originalF0 = curve->getOriginalF0();
        const auto range = f0tl.rangeForTimes(original.startTime, original.endTime);
        const int frameCount = static_cast<int>(originalF0.size());
        // Mean sung pitch (MIDI) of the voiced frames in [from, to) inside the note.
        const auto meanMidi = [&](int from, int to) -> std::optional<float> {
            float sum = 0.0f;
            int count = 0;
            for (int frame = std::max(from, range.startFrame);
                 frame < std::min({ to, range.endFrameExclusive, frameCount }); ++frame) {
                const float hz = originalF0[static_cast<size_t>(frame)];
                if (hz > 0.0f) {
                    sum += PitchUtils::freqToMidi(hz);
                    ++count;
                }
            }
            if (count < 2)
                return std::nullopt;
            return sum / static_cast<float>(count);
        };

        // Compare the mean pitch just before and just after each frame (~45 ms each side
        // at the usual hop) and pick the frame with the largest jump.
        constexpr int kWindowFrames = 4;
        float bestJump = 0.0f;
        int bestFrame = -1;
        for (int frame = range.startFrame + 1; frame < range.endFrameExclusive; ++frame) {
            const double time = f0tl.timeAtFrame(frame);
            if (time <= original.startTime + kMinPartSeconds || time >= original.endTime - kMinPartSeconds)
                continue;
            const auto before = meanMidi(frame - kWindowFrames, frame);
            const auto after = meanMidi(frame, frame + kWindowFrames);
            if (!before || !after)
                continue;
            const float jump = std::abs(*after - *before);
            if (jump > bestJump) {
                bestJump = jump;
                bestFrame = frame;
            }
        }
        // Less than half a semitone is vibrato or drift, not a second note.
        if (bestFrame >= 0 && bestJump >= 0.5f) {
            splitTime = f0tl.timeAtFrame(bestFrame);
            foundPitchChange = true;
        }
    }

    // The parts and their pitch centres come from the scissors planner, applied to the
    // selected note only (the scissors cut every note under the line).
    const auto snapshot = ctx_.getEditableContentSnapshot();
    const auto plan = planScissorsSplit({ original }, splitTime, loadEffectiveF0(snapshot.get(), f0tl), f0tl);
    if (plan.cutCount == 0 || plan.afterNotes.size() != 2) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, beforeNotes, -1);
        return;
    }

    std::vector<Note> newNotes;
    newNotes.reserve(beforeNotes.size() + 1);
    for (int i = 0; i < static_cast<int>(beforeNotes.size()); ++i) {
        if (i == index)
            newNotes.insert(newNotes.end(), plan.afterNotes.begin(), plan.afterNotes.end());
        else
            newNotes.push_back(beforeNotes[static_cast<size_t>(i)]);
    }

    // Same transaction as the scissors: revision check, notes replaced, one undo step.
    const auto before = beginParameterTargetChange();
    if (!ctx_.commitScissorsNotes || !ctx_.commitScissorsNotes(newNotes, LOC_RAW("Split note"))) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return;
    }

    // Select the left part so Right arrow leads straight to the right part.
    ctx_.getState().noteSelection.setSingle(index, static_cast<int>(newNotes.size()));
    finishParameterTargetChange(before, true);
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
    notifyKeyboardNote(atEditCursor       ? KeyboardNoteEvent::SplitAtCursor
                       : foundPitchChange ? KeyboardNoteEvent::Split
                                          : KeyboardNoteEvent::SplitInHalf,
                       newNotes, index);
}

// J: merge the selected note with the next one if they touch. Same as double-clicking
// the boundary with the scissors (handleScissorsToolUp).
void PianoRollToolHandler::mergeSelectedNoteWithNext()
{
    const auto beforeNotes = committedNotes(ctx_);
    if (beforeNotes.empty()) {
        notifyKeyboardNote(KeyboardNoteEvent::NoNotes, beforeNotes, -1);
        return;
    }
    const auto selected = collectSelectedNoteIndices(beforeNotes);
    if (selected.empty()) {
        notifyKeyboardNote(KeyboardNoteEvent::NoSelection, beforeNotes, -1);
        return;
    }

    const int index = selected.front();
    const Note& left = beforeNotes[static_cast<size_t>(index)];
    int nextIndex = -1;
    for (int i = 0; i < static_cast<int>(beforeNotes.size()); ++i) {
        const double startTime = beforeNotes[static_cast<size_t>(i)].startTime;
        if (startTime > left.startTime
            && (nextIndex < 0 || startTime < beforeNotes[static_cast<size_t>(nextIndex)].startTime))
            nextIndex = i;
    }

    // "Touching" means a gap of at most 20 ms; notes across a pause are not merged, as with the mouse.
    constexpr double kTouchToleranceSeconds = 0.02;
    if (nextIndex < 0
        || beforeNotes[static_cast<size_t>(nextIndex)].startTime - left.endTime > kTouchToleranceSeconds) {
        notifyKeyboardNote(KeyboardNoteEvent::NoAdjacentNote, beforeNotes, index);
        return;
    }

    const Note& right = beforeNotes[static_cast<size_t>(nextIndex)];
    // The scissors planner merges at a boundary. The gap may be up to the touch tolerance,
    // so the boundary is its middle and the planner's tolerance covers both note edges.
    const double boundary = 0.5 * (left.endTime + right.startTime);
    const double tolerance = 0.5 * std::abs(right.startTime - left.endTime) + 1.0e-6;
    const auto snapshot = ctx_.getEditableContentSnapshot();
    const auto f0tl = ctx_.getF0Timeline();
    const auto plan = planScissorsMerge({ left, right }, boundary, tolerance,
                                        loadEffectiveF0(snapshot.get(), f0tl), f0tl);
    if (plan.mergeCount == 0 || plan.afterNotes.size() != 1) {
        notifyKeyboardNote(KeyboardNoteEvent::NoAdjacentNote, beforeNotes, index);
        return;
    }

    std::vector<Note> newNotes;
    newNotes.reserve(beforeNotes.size());
    int mergedIndex = -1;
    for (int i = 0; i < static_cast<int>(beforeNotes.size()); ++i) {
        if (i == nextIndex)
            continue;
        if (i == index) {
            mergedIndex = static_cast<int>(newNotes.size());
            newNotes.push_back(plan.afterNotes.front());
        } else {
            newNotes.push_back(beforeNotes[static_cast<size_t>(i)]);
        }
    }

    // Same transaction as the scissors: revision check, notes replaced, one undo step.
    const auto before = beginParameterTargetChange();
    if (!ctx_.commitScissorsNotes || !ctx_.commitScissorsNotes(newNotes, LOC_RAW("Merge notes"))) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return;
    }

    ctx_.getState().noteSelection.setSingle(mergedIndex, static_cast<int>(newNotes.size()));
    finishParameterTargetChange(before, true);
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
    notifyKeyboardNote(KeyboardNoteEvent::Merged, newNotes, mergedIndex);
}

// Shared commit path for keyboard note edits: the same commitNoteBasedCorrection
// as the mouse, over the range of the changed notes.
bool PianoRollToolHandler::commitKeyboardNoteEdit(const std::vector<Note>& work,
                                                  const std::vector<int>& changedIndices,
                                                  const juce::String& undoDescription)
{
    const auto f0tl = ctx_.getF0Timeline();
    std::vector<F0FrameRange> ranges;
    ranges.reserve(changedIndices.size());
    for (int index : changedIndices) {
        const auto& note = work[static_cast<size_t>(index)];
        // 音符派生的写区一律用帧体（两端 exclusiveFrameAt）：不覆盖音符起点之前的帧。
        const auto range = noteFrameBody(note, f0tl);
        if (!range.isEmpty())
            ranges.push_back(range);
    }

    const auto contentSnapshot = ctx_.getEditableContentSnapshot();
    if (ranges.empty() || contentSnapshot == nullptr || contentSnapshot->pitchCurve == nullptr) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return false;
    }

    ctx_.beginNoteDraft();
    ctx_.getNoteDraft().workingNotes = work;
    ctx_.setUndoDescription(undoDescription);
    const bool committed = commitNoteBasedCorrection(ctx_, work, ranges);
    ctx_.clearNoteDraft();
    if (!committed) {
        ctx_.setUndoDescription({});
        // Every caller is a keyboard edit, so the failure is said here once.
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
    }
    return committed;
}

// Up/Down with the Pitch Modulation or Pitch Drift tool: 5% steps, 1% with Alt.
// Values and their meaning match mouse dragging (dragNotePitch).
void PianoRollToolHandler::adjustSelectedNotesModDriftByKeyboard(int direction, bool fine)
{
    const auto& notes = committedNotes(ctx_);
    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty()) {
        notifyKeyboardNote(notes.empty() ? KeyboardNoteEvent::NoNotes : KeyboardNoteEvent::NoSelection,
                           notes, -1);
        return;
    }

    const bool modulation = currentTool_ == ToolId::PitchModulation;
    const auto event = modulation ? KeyboardNoteEvent::ModulationChanged : KeyboardNoteEvent::DriftChanged;
    const float step = static_cast<float>(direction) * (fine ? 0.01f : 0.05f);

    ContentNoteValueEditRequest request;
    for (int index : selected) {
        const auto& note = notes[static_cast<size_t>(index)];
        ContentNoteValueEdit edit;
        edit.kind = ContentNoteValueEdit::Kind::Parameters;
        edit.position = static_cast<std::size_t>(index);
        if (modulation) {
            // A negative value means "follow the global Retune Speed knob".
            const float effective = note.retuneSpeed >= 0.0f ? note.retuneSpeed : ctx_.getRetuneSpeed();
            const float target = juce::jlimit(0.0f, 1.0f, effective + step);
            if (std::abs(target - effective) <= 0.001f)
                continue;
            edit.retuneSpeed = target;
        } else {
            // Drift is not clamped to +/-100%, as with the mouse (Melodyne allows 224%, -112%, etc.).
            // Up increases the number that the screen reader announces.
            edit.pitchDriftScale = note.pitchDriftScale + step;
        }
        request.edits.push_back(std::move(edit));
    }

    if (request.edits.empty()) {
        // At the end of the range (0% or 100% modulation) just announce the current value.
        notifyKeyboardNote(event, notes, selected.front());
        return;
    }
    auto plan = ctx_.planNoteValueEdit(notes, request);
    auto work = std::move(plan.notes);
    std::vector<int> changed;
    changed.reserve(plan.changedPositions.size());
    for (const auto position : plan.changedPositions)
        changed.push_back(static_cast<int>(position));
    if (commitKeyboardNoteEdit(work, changed,
                               modulation ? LOC_RAW("Modulation depth") : LOC_RAW("Drift correction")))
        notifyKeyboardNote(event, work, changed.front());
}

// Enter: like double-clicking a note (handlePitchToolDoubleClick) but for the selected notes.
// Returns false when nothing is selected so Enter keeps working as "Stop".
bool PianoRollToolHandler::applyNoteDefaultActionByKeyboard()
{
    const auto& notes = committedNotes(ctx_);
    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty())
        return false;

    // EQ: a click on a note opens the EQ window, so Enter does the same instead of snapping the pitch.
    if (currentTool_ == ToolId::Eq) {
        const int anchor = ctx_.getState().noteSelection.anchorIndex;
        const bool anchorSelected = std::find(selected.begin(), selected.end(), anchor) != selected.end();
        if (ctx_.openEqFromKeyboard)
            ctx_.openEqFromKeyboard(anchorSelected ? anchor : selected.front());
        return true;
    }

    // Volume Envelope: the double-click resets the note to 0 dB.
    if (currentTool_ == ToolId::VolumeEnvelope) {
        resetSelectedNotesVolumeByKeyboard();
        return true;
    }

    if (currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift) {
        const bool modulation = currentTool_ == ToolId::PitchModulation;
        ContentNoteValueEditRequest request;
        for (int index : selected) {
            const auto& note = notes[static_cast<size_t>(index)];
            ContentNoteValueEdit edit;
            edit.kind = ContentNoteValueEdit::Kind::Parameters;
            edit.position = static_cast<std::size_t>(index);
            const float current = modulation ? note.retuneSpeed : note.pitchDriftScale;
            const double target = current > 0.5f ? 0.0 : 1.0;
            if (modulation)
                edit.retuneSpeed = target;
            else
                edit.pitchDriftScale = target;
            request.edits.push_back(std::move(edit));
        }
        auto plan = ctx_.planNoteValueEdit(notes, request);
        auto work = std::move(plan.notes);
        std::vector<int> changed;
        changed.reserve(plan.changedPositions.size());
        for (const auto position : plan.changedPositions)
            changed.push_back(static_cast<int>(position));
        const auto event = modulation ? KeyboardNoteEvent::ModulationChanged : KeyboardNoteEvent::DriftChanged;
        if (commitKeyboardNoteEdit(work, changed,
                                   modulation ? LOC_RAW("Modulation depth") : LOC_RAW("Drift correction")))
            notifyKeyboardNote(event, work, changed.front());
        return true;
    }

    // Other tools: snap the note to the pitch grid (Pitch Snap). As with the double-click,
    // snapping starts from the note's base pitch, ignoring the current offset.
    if (pitchGridMode_ == PitchGridMode::NoSnap) {
        notifyKeyboardNote(KeyboardNoteEvent::PitchMoved, notes, selected.front());
        return true;
    }
    const auto activeScale = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;
    const ScaleSnapConfig snap = pitchGridMode_ == PitchGridMode::KeyScale
        ? activeScale.value_or(ScaleSnapConfig{})
        : ScaleSnapConfig{};
    std::vector<std::size_t> targets;
    targets.reserve(selected.size());
    for (const int index : selected)
        targets.push_back(static_cast<std::size_t>(index));
    const auto snapshot = ctx_.getEditableContentSnapshot();
    if (ctx_.applyAutoSnap && snapshot && ctx_.applyAutoSnap(*snapshot, targets, snap, LOC_RAW("Pitch snap")))
        notifyKeyboardNote(KeyboardNoteEvent::PitchMoved, committedNotes(ctx_), selected.front());
    else
        notifyKeyboardNote(KeyboardNoteEvent::PitchMoved, notes, selected.front());
    return true;
}

void PianoRollToolHandler::switchToolFromKeyboard(ToolId tool)
{
    ctx_.setCurrentTool(tool);
    if (ctx_.notifyToolChangedFromKeyboard)
        ctx_.notifyToolChangedFromKeyboard(tool);
}

void PianoRollToolHandler::moveSelectedNotesPitchByKeyboard(int direction, bool fineCents, bool resetToSung,
                                                             bool semitoneIgnoringScale)
{
    const auto& notes = committedNotes(ctx_);
    const auto selectedIndices = collectSelectedNoteIndices(notes);
    if (selectedIndices.empty()) {
        notifyKeyboardNote(notes.empty() ? KeyboardNoteEvent::NoNotes : KeyboardNoteEvent::NoSelection,
                           notes, -1);
        return;
    }

    const bool openDyne = AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());
    const bool standardPitch = !openDyne
        && ctx_.shouldSnapWholeNoteMoveToStandardPitch
        && ctx_.shouldSnapWholeNoteMoveToStandardPitch();
    const bool scaleSnapEnabled = openDyne || !standardPitch;
    const auto scaleSnap = ctx_.getActiveScaleSnap
        ? ctx_.getActiveScaleSnap().value_or(ScaleSnapConfig{})
        : ScaleSnapConfig{};

    ContentNoteValueEditRequest valueRequest;
    const auto f0tl = ctx_.getF0Timeline();
    std::vector<F0FrameRange> ranges;
    std::vector<std::pair<int, float>> changedOffsets;
    for (int noteIndex : selectedIndices) {
        const auto& note = notes[static_cast<size_t>(noteIndex)];
        const float baseMidi = PitchUtils::freqToMidi(note.pitch);
        const float initialOffset = note.pitchOffset;
        const float currentMidi = baseMidi + initialOffset;
        float targetMidi = currentMidi;
        if (resetToSung) {
            // originalPitch is the sung pitch; notes without it have nothing to return to.
            if (note.originalPitch > 0.0f)
                targetMidi = PitchUtils::freqToMidi(note.originalPitch);
        } else if (fineCents) {
            targetMidi += static_cast<float>(direction) * 0.01f;
        } else if (semitoneIgnoringScale) {
            // To the next whole semitone, whatever the grid mode.
            targetMidi = direction > 0
                ? std::floor(currentMidi + 0.01f) + 1.0f
                : std::ceil(currentMidi - 0.01f) - 1.0f;
        } else if (scaleSnapEnabled) {
            const float firstCandidate = direction > 0
                ? std::floor(currentMidi + 0.01f) + 1.0f
                : std::ceil(currentMidi - 0.01f) - 1.0f;
            for (int distance = 0; distance < 12; ++distance) {
                const float candidate = firstCandidate + static_cast<float>(direction * distance);
                if (std::abs(scaleSnap.quantizeMidiToActiveScale(candidate) - candidate) <= 0.001f) {
                    targetMidi = candidate;
                    break;
                }
            }
        } else {
            targetMidi = direction > 0
                ? std::floor(currentMidi + 0.01f) + 1.0f
                : std::ceil(currentMidi - 0.01f) - 1.0f;
        }
        const float finalOffset = targetMidi - baseMidi;
        if (std::abs(finalOffset - initialOffset) <= 0.001f)
            continue;

        ContentNoteValueEdit edit;
        edit.kind = ContentNoteValueEdit::Kind::SetPitchOffset;
        edit.position = static_cast<std::size_t>(noteIndex);
        edit.pitchOffset = finalOffset;
        valueRequest.edits.push_back(std::move(edit));
        changedOffsets.emplace_back(noteIndex, initialOffset);
        // 音符派生的写区一律用帧体（两端 exclusiveFrameAt）。
        const auto range = noteFrameBody(note, f0tl);
        if (!range.isEmpty())
            ranges.push_back(range);
    }
    if (changedOffsets.empty()) {
        // Resetting a note that is already at its sung pitch: still say the pitch, so R is not silent.
        if (resetToSung)
            notifyKeyboardNote(KeyboardNoteEvent::PitchMoved, notes, selectedIndices.front());
        return;
    }

    const auto contentSnapshot = ctx_.getEditableContentSnapshot();
    if (ranges.empty() || contentSnapshot == nullptr || contentSnapshot->pitchCurve == nullptr) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, notes, -1);
        return;
    }

    auto valuePlan = ctx_.planNoteValueEdit(notes, valueRequest);
    auto workingNotes = std::move(valuePlan.notes);

    ctx_.beginNoteDraft();
    ctx_.getNoteDraft().workingNotes = workingNotes;
    ctx_.setUndoDescription(LOC_RAW("Move note"));
    const bool committed = commitNoteBasedCorrection(ctx_, workingNotes, ranges);
    ctx_.clearNoteDraft();
    if (!committed) {
        ctx_.setUndoDescription({});
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return;
    }

    // workingNotes rather than committedNotes: it is guaranteed to hold the new pitch.
    notifyKeyboardNote(KeyboardNoteEvent::PitchMoved, workingNotes, changedOffsets.front().first);
}

bool PianoRollToolHandler::hitTestF0Curve(const juce::MouseEvent& e, const PointerView& view, int& frameIndex) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return false;

    frameIndex = -1;
    if (e.x < ctx_.getPianoKeyWidth()) return false;
    const auto sourceTime = view.editTimeAt(e.x);
    const auto& contentSnapshot = view.snapshot;
    if (!sourceTime || !contentSnapshot->pitchCurve || contentSnapshot->pitchCurve->isEmpty())
        return false;

    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty()) return false;
    const auto& curveSnapshot = *contentSnapshot->pitchCurve;

    const int frameCount = static_cast<int>(curveSnapshot.size());
    const int centerFrame = juce::jlimit(0, frameCount - 1, f0tl.frameAtOrBefore(*sourceTime));
    const int startFrame = std::max(0, centerFrame - 2);
    const int endFrameExclusive = std::min(frameCount, centerFrame + 3);
    const auto& originalF0 = curveSnapshot.getOriginalF0();

    constexpr float kHitTolerancePx = 7.0f;
    float bestDistanceSquared = kHitTolerancePx * kHitTolerancePx;
    int bestFrame = -1;

    const auto& viewMapper = view.mapper;

    auto testCandidate = [&](int frame, float frequency) {
        const SelectionWindow window(view);
        if (f0tl.timeAtFrame(frame)<window.first || f0tl.timeAtFrame(frame)>=window.last) return;
        if (frequency <= 0.0f) {
            return;
        }

        const int x = view.sourceToX(f0tl.timeAtFrame(frame));
        const float y = viewMapper.freqToY(frequency);
        const float dx = static_cast<float>(e.x - x);
        const float contentY = static_cast<float>(e.y - ctx_.contentOriginY);
        const float dy = contentY - y;
        const float distanceSquared = dx * dx + dy * dy;
        if (distanceSquared <= bestDistanceSquared) {
            bestDistanceSquared = distanceSquared;
            bestFrame = frame;
        }
    };

    contentSnapshot->forEachEffectiveF0Span(startFrame, endFrameExclusive,
        [&](int spanStart, const float* data, int length, float gain) {
            for (int i = 0; i < length; ++i) {
                const int frame = spanStart + i;
                testCandidate(frame, originalF0[static_cast<size_t>(frame)]);
                testCandidate(frame, data[i] * gain);
            }
        });

    frameIndex = bestFrame;
    return bestFrame >= 0;
}

void PianoRollToolHandler::updateF0SelectionDrag(const juce::MouseEvent& e, const PointerView& view)
{
    auto& selection = ctx_.getState().selection;
    if (!selection.isSelectingF0 || selection.f0SelectionAnchorFrame < 0) {
        return;
    }

    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty()) {
        selection.isSelectingF0 = false;
        selection.f0SelectionAnchorFrame = -1;
        selection.f0SelectionCurrentFrame = -1;
        return;
    }

    const auto sourceTime = SelectionWindow(view).at(view, e.x);
    if (!sourceTime)
        return;

    const int frame = juce::jlimit(0, f0tl.endFrameExclusive() - 1, f0tl.frameAtOrBefore(*sourceTime));
    selection.f0SelectionCurrentFrame = frame;

    // 拖拽中：收集锚点到当前位置之间所有有效 F0 帧
    const double anchorTime = f0tl.timeAtFrame(selection.f0SelectionAnchorFrame);
    const double currentTime = f0tl.timeAtFrame(frame);
    const double t0 = std::min(anchorTime, currentTime);
    const double t1 = std::max(anchorTime, currentTime);
    ctx_.getState().frameSelection.clear();
    collectF0StretchesInRange(view, f0tl, t0, t1, ctx_.getState().frameSelection);

    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::beginEmptySpaceIntent(const juce::MouseEvent& e, const PointerView& view)
{
    auto& intent = ctx_.getState().emptySpaceIntent;
    intent.active = true;
    intent.tool = currentTool_;
    intent.mouseDownPos = e.getPosition();
    intent.mouseDownTime = view.mapper.xToTime(e.x);
}

void PianoRollToolHandler::resetTransientInteraction() noexcept
{
    ctx_.getState().resetTransient();
    timelineSeekActive_ = false;
    timelineSeekTime_ = -1.0;
    pendingEqPrimaryIndex_ = -1;
    keyboardRangeAnchor_ = -1;
    keyboardRangeActive_ = -1;
    lastDrawFrame_ = -1;
    lastDrawF0_ = 0.0f;
    volumeDragBaselineEnvelope_.clear();
    volumeDragSelectedIndices_.clear();
    volumeDragExpectedNotesRevision_ = 0;
    dragStartPos_ = {};
    lineTilt_ = {};
    lineMove_ = {};
    lineAnchorDragging_ = false;
    lineAnchorDragStartPos_ = {};
}

void PianoRollToolHandler::cancelActiveMouseGesture()
{
    if (timelineSeekActive_) {
        timelineSeekActive_ = false;
        if (timelineSeekTime_ >= 0.0 && ctx_.notifyPlayheadChange)
            ctx_.notifyPlayheadChange(timelineSeekTime_, true);
    }

    resetTransientInteraction();
    ctx_.clearNoteDraft();
    finishMouseParameterTargetChange();
}

void PianoRollToolHandler::handleDeleteKey()
// 删除键处理：删除选中的音符，并回收失去载体的修正段；无选中则不删除
{
    const auto& notes = committedNotes(ctx_);
    const auto selectedIndices = collectSelectedNoteIndices(notes);
    if (selectedIndices.empty()) {
        // Otherwise Delete did nothing and said nothing.
        notifyKeyboardNote(notes.empty() ? KeyboardNoteEvent::NoNotes : KeyboardNoteEvent::NoSelection,
                           notes, -1);
        return;
    }

    const auto before = beginParameterTargetChange();
    auto result = ctx_.deleteSelectedPianoRollNotes(
        selectedIndices, ctx_.getNotesRevision(), LOC_RAW("Delete note"));
    if (result.status != SelectedNoteDeleteStatus::Applied) {
        // Delete also sits on Backspace and "1": a press that did nothing must be heard too.
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        if (result.status != SelectedNoteDeleteStatus::StaleRevision)
            finishParameterTargetChange(before);
        return;
    }

    if (ctx_.invalidateLiveNotes)
        ctx_.invalidateLiveNotes(result.beforeNotes, result.contentSnapshot->notes, result.contentSnapshot.get());

    // Accessibility: keep the place in the note list. The note after the removed ones
    // (or the last note) becomes selected, so the arrows go on from here.
    const bool accessibilityMode = ctx_.accessibilityModeEnabled
        && ctx_.accessibilityModeEnabled();
    const auto& afterNotes = committedNotes(ctx_);
    if (accessibilityMode && !afterNotes.empty()) {
        const int firstRemoved = *std::min_element(selectedIndices.begin(), selectedIndices.end());
        const int neighbour = juce::jmin(firstRemoved, static_cast<int>(afterNotes.size()) - 1);
        ctx_.getState().noteSelection.setSingle(neighbour, static_cast<int>(afterNotes.size()));
        if (ctx_.invalidateSelectionFeedback)
            ctx_.invalidateSelectionFeedback();
    }
    finishParameterTargetChange(before, true);
    // Delete also sits on Backspace and "1", so an accidental press must be heard.
    notifyKeyboardNote(KeyboardNoteEvent::Removed, afterNotes, static_cast<int>(selectedIndices.size()));
}

void PianoRollToolHandler::handleSelectTool(const juce::MouseEvent& e, const PointerView& view, int f0Frame)
// 选择工具鼠标按下处理：检测音符边缘调整、音符选中/取消选中、框选区域开始
{
    const auto& notes = committedNotes(ctx_);
    ctx_.getState().noteResize.clear();
    if (!view.editTimeAt(e.x)) return;

    // 线模式（AutoTune 手动式）：先判每条音高线两端的推动点 → 拖动端点倾斜该线
    if (lineOnlyMode_) {
        int handleNote = -1;
        bool handleIsStart = false;
        if (hitTestLineEndHandle(e, view, handleNote, handleIsStart)) {
            ctx_.getState().noteDrag.draggedNoteIndices.clear();
            ctx_.getState().noteDrag.previewCurve.reset();
            ctx_.getState().frameSelection.clear();
            ctx_.getState().noteSelection.setSingle(handleNote, static_cast<int>(notes.size()));
            beginLineTilt(notes, handleNote, handleIsStart, view);
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return;
        }
        int lineNote = -1;
        if (hitTestLineModeCurve(e, view, lineNote)) {
            ctx_.getState().noteDrag.draggedNoteIndices.clear();
            ctx_.getState().noteDrag.previewCurve.reset();
            ctx_.getState().frameSelection.clear();
            ctx_.getState().noteSelection.setSingle(lineNote, static_cast<int>(notes.size()));
            beginLineMoveDrag(notes, lineNote, e, view);
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return;
        }
    }

    const NoteHitResult hit = lineOnlyMode_ ? NoteHitResult{} : hitTestNoteAt(notes, e, view);
    const int clickedNoteIndex = hit.noteIndex >= 0 && hit.edge == NoteResizeEdge::None
        ? hit.noteIndex
        : -1;

    bool isCtrlDown = e.mods.isCtrlDown() || e.mods.isCommandDown();

    bool isShiftDown = e.mods.isShiftDown();

    if (hit.noteIndex >= 0)
        beginMouseParameterTargetChange();

    if (hit.noteIndex >= 0 && hit.edge != NoteResizeEdge::None) {
        ctx_.getState().noteResize.isResizing = true;
        ctx_.getState().noteResize.isDirty = false;
        ctx_.getState().noteResize.noteIndex = hit.noteIndex;
        ctx_.getState().noteResize.edge = hit.edge;
        ctx_.getState().noteResize.expectedNotesRevision = ctx_.getNotesRevision();

        auto& noteSelection = ctx_.getState().noteSelection;
        const int noteCount = static_cast<int>(notes.size());
        if (!noteSelection.isSelected(hit.noteIndex) && !isCtrlDown && !isShiftDown) {
            noteSelection.setSingle(hit.noteIndex, noteCount);
            ctx_.getState().frameSelection.clear();   // 纯点击替换全部选择
        } else {
            noteSelection.add(hit.noteIndex, noteCount);
        }

        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        finishMouseParameterTargetChange();
        return;
    }

    if (clickedNoteIndex >= 0) {
        auto& noteSelection = ctx_.getState().noteSelection;
        const int noteCount = static_cast<int>(notes.size());
        if (isCtrlDown) {
            noteSelection.toggle(clickedNoteIndex, noteCount);
        } else if (isShiftDown) {
            int lastSelectedIndex = findLastSelectedNoteIndex(notes);
            if (lastSelectedIndex >= 0 && lastSelectedIndex != clickedNoteIndex) {
                selectNotesBetween(notes, lastSelectedIndex, clickedNoteIndex);
            } else {
                noteSelection.add(clickedNoteIndex, noteCount);
            }
        } else if (!noteSelection.isSelected(clickedNoteIndex)) {
            noteSelection.setSingle(clickedNoteIndex, noteCount);
            ctx_.getState().frameSelection.clear();   // 纯点击替换全部选择
        }

        finishMouseParameterTargetChange();
        if (noteSelection.isSelected(clickedNoteIndex)) {
            // OpenDyne Main/Select 与普通模式一致：允许对选中音符进行 pitch 拖拽。
            beginNotePitchDrag(notes, clickedNoteIndex);
        } else {
            // Note was not selected - start selection area or clear
            if (!isCtrlDown) {
                ctx_.getState().noteDrag.draggedNoteIndices.clear();
                ctx_.getState().noteDrag.previewCurve.reset();
            }
        }

        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    } else {
        if (f0Frame >= 0 || hitTestF0Curve(e, view, f0Frame)) {
            int segStart = 0, segEnd = 0;
            if (findF0ContiguousStretch(*view.snapshot, f0Frame, segStart, segEnd)) {
                auto& sel = ctx_.getState().selection;
                auto& fs = ctx_.getState().frameSelection;
                beginMouseParameterTargetChange();
                if (isCtrlDown) {
                    // Ctrl：复选追加该段，不进入拖拽
                    fs.addRange(segStart, segEnd);
                } else {
                    ctx_.getState().noteSelection.clear();
                    ctx_.getState().noteDrag.clear();
                    ctx_.getState().noteResize.clear();
                    fs.clear();
                    fs.addRange(segStart, segEnd);
                    // 接通拖拽状态机：后续拖拽经 updateF0SelectionDrag 扩展选择
                    sel.isSelectingArea = false;
                    sel.isSelectingF0 = true;
                    sel.f0SelectionAnchorFrame = f0Frame;
                    sel.f0SelectionCurrentFrame = f0Frame;
                }
                if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            }
            return;
        }
        beginAreaSelection(e, view);
    }
}

void PianoRollToolHandler::beginAreaSelection(const juce::MouseEvent& e, const PointerView& view)
{
    if (e.mods.isCtrlDown() || e.mods.isCommandDown()) {
        ctx_.clearNoteDraft();
        return;
    }

    const auto sourceTime = SelectionWindow(view).at(view, e.x);
    if (!sourceTime)
        return;

    beginMouseParameterTargetChange();
    deselectAllNotes();
    ctx_.getState().frameSelection.clear();
    ctx_.getState().noteDrag.draggedNoteIndices.clear();
    ctx_.getState().noteDrag.previewCurve.reset();
    ctx_.getState().noteResize.clear();

    if (e.x >= ctx_.getPianoKeyWidth()) {
        ctx_.getState().selection.isSelectingArea = true;
        ctx_.getState().selection.selectionStartTime = std::max(0.0, *sourceTime);
        ctx_.getState().selection.selectionEndTime = ctx_.getState().selection.selectionStartTime;
        float midiVal = juce::jlimit(ctx_.getMinMidi(), ctx_.getMaxMidi(),
            view.mapper.freqToMidi(view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY))));
        ctx_.getState().selection.selectionStartMidi = midiVal;
        ctx_.getState().selection.selectionEndMidi = midiVal;
    } else {
        ctx_.getState().selection.isSelectingArea = false;
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

// ============================================================================
// 线模式（AutoTune 手动式）：音高线两端推动点 → 拖动端点让音高线倾斜
// ============================================================================

namespace {
constexpr float kLineHandleHitRadiusPx = 7.0f;
}

std::vector<float> PianoRollToolHandler::loadLineModeEffectiveF0() const
{
    const auto snapshot = ctx_.getEditableContentSnapshot ? ctx_.getEditableContentSnapshot() : nullptr;
    const auto f0tl = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    return loadEffectiveF0(snapshot.get(), f0tl);
}

namespace {
float lineEndpointF0At(const std::vector<float>& effective, int frame, float fallback)
{
    if (frame >= 0 && frame < static_cast<int>(effective.size())) {
        const float f0 = effective[static_cast<size_t>(frame)];
        if (f0 > 0.0f)
            return f0;
    }
    return fallback;
}
}

bool PianoRollToolHandler::hitTestLineEndHandle(const juce::MouseEvent& e,
                                                const PointerView& view,
                                                int& noteIndex, bool& isStart) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return false;

    if (!view.projection.isValid())
        return false;
    const auto& notes = ctx_.getCommittedNotes();
    const auto f0tl = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    const auto effective = loadLineModeEffectiveF0();
    int bestIndex = -1;
    bool bestIsStart = false;
    double bestDistSq = static_cast<double>(kLineHandleHitRadiusPx) * kLineHandleHitRadiusPx;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        const auto& note = notes[static_cast<size_t>(i)];
        const float fallbackPitch = note.getAdjustedPitch();
        if (fallbackPitch <= 0.0f)
            continue;
        // 端点推动点落在真实音高线（生效 F0）的首尾，而不是音符方块音高上。
        float startF0 = fallbackPitch;
        float endF0 = fallbackPitch;
        const auto range = noteFrameBody(note, f0tl);
        if (!range.isEmpty()) {
            startF0 = lineEndpointF0At(effective, range.startFrame, fallbackPitch);
            endF0 = lineEndpointF0At(effective, range.endFrameExclusive - 1, fallbackPitch);
        }
        const float startY = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(startF0);
        const float endY = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(endF0);
        const int x1 = view.sourceToX(note.startTime);
        const int x2 = view.sourceToX(note.endTime);
        const auto tryPoint = [&](int px, float py, bool startFlag) {
            const double dx = static_cast<double>(e.x - px);
            const double dy = static_cast<double>(e.y) - static_cast<double>(py);
            const double d2 = dx * dx + dy * dy;
            if (d2 <= bestDistSq) {
                bestDistSq = d2;
                bestIndex = i;
                bestIsStart = startFlag;
            }
        };
        tryPoint(x1, startY, true);
        tryPoint(x2, endY, false);
    }
    if (bestIndex < 0)
        return false;
    noteIndex = bestIndex;
    isStart = bestIsStart;
    return true;
}

bool PianoRollToolHandler::hitTestLineModeCurve(const juce::MouseEvent& e,
                                                const PointerView& view,
                                                int& noteIndex) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return false;

    if (!view.projection.isValid() || !view.editTimeAt(e.x))
        return false;
    const double clickTime = *view.editTimeAt(e.x);
    const auto& notes = ctx_.getCommittedNotes();
    const auto f0tl = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    if (f0tl.isEmpty())
        return false;
    const auto effective = loadLineModeEffectiveF0();
    if (effective.empty())
        return false;

    constexpr double kBodyHitRadiusPx = 8.0;
    const int clickFrame = f0tl.frameAtOrBefore(clickTime);
    int bestIndex = -1;
    double bestDist = kBodyHitRadiusPx;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        const auto& note = notes[static_cast<size_t>(i)];
        if (clickTime < note.startTime || clickTime > note.endTime)
            continue;
        const auto range = noteFrameBody(note, f0tl);
        if (range.isEmpty())
            continue;
        const int frame = juce::jlimit(range.startFrame, range.endFrameExclusive - 1, clickFrame);
        const float f0 = lineEndpointF0At(effective, frame, 0.0f);
        if (f0 <= 0.0f)
            continue;
        const float lineY = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(f0);
        const double dist = std::abs(static_cast<double>(e.y) - static_cast<double>(lineY));
        if (dist <= bestDist) {
            bestDist = dist;
            bestIndex = i;
        }
    }
    if (bestIndex < 0)
        return false;
    noteIndex = bestIndex;
    return true;
}

void PianoRollToolHandler::beginLineMoveDrag(const std::vector<Note>& notes, int noteIndex,
                                             const juce::MouseEvent& e, const PointerView& view)
{
    lineMove_ = {};
    if (noteIndex < 0 || noteIndex >= static_cast<int>(notes.size()))
        return;
    const auto& note = notes[static_cast<size_t>(noteIndex)];
    const auto f0tl = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    const auto range = noteFrameBody(note, f0tl);
    if (range.isEmpty())
        return;

    const auto effective = loadLineModeEffectiveF0();
    const float fallbackPitch = note.getAdjustedPitch();
    lineMove_.active = true;
    lineMove_.noteIndex = noteIndex;
    lineMove_.startFrame = range.startFrame;
    lineMove_.endFrameExclusive = range.endFrameExclusive;
    lineMove_.startMouseY = static_cast<float>(e.y);
    lineMove_.baseF0.assign(static_cast<size_t>(range.endFrameExclusive - range.startFrame), fallbackPitch);
    for (int frame = range.startFrame; frame < range.endFrameExclusive; ++frame) {
        const float f0 = lineEndpointF0At(effective, frame, 0.0f);
        if (f0 > 0.0f)
            lineMove_.baseF0[static_cast<size_t>(frame - range.startFrame)] = f0;
    }
    ctx_.setMouseCursor(juce::MouseCursor::UpDownLeftRightResizeCursor);
    juce::ignoreUnused(view);
}

void PianoRollToolHandler::dragLineMove(const juce::MouseEvent& e, const PointerView& view)
{
    if (!lineMove_.active)
        return;
    const float startFreq = view.mapper.yToFreq(static_cast<float>(lineMove_.startMouseY) - ctx_.contentOriginY);
    const float curFreq = view.mapper.yToFreq(static_cast<float>(e.y) - ctx_.contentOriginY);
    if (startFreq > 0.0f && curFreq > 0.0f) {
        const float delta = 12.0f * std::log2(curFreq / startFreq);
        if (std::abs(delta - lineMove_.deltaSemitones) > 1e-4f) {
            lineMove_.deltaSemitones = delta;
            lineMove_.dirty = true;
        }
    }
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::finishLineMove(const juce::MouseEvent& e, const PointerView& view)
{
    dragLineMove(e, view);
    const LineMoveDrag drag = lineMove_;
    lineMove_ = {};
    if (drag.active && drag.dirty && drag.endFrameExclusive > drag.startFrame
        && view.snapshot != nullptr && view.snapshot->pitchCurve != nullptr
        && ctx_.editManualCorrection) {
        const auto& originalF0 = view.snapshot->pitchCurve->getOriginalF0();
        const float ratio = std::pow(2.0f, drag.deltaSemitones / 12.0f);
        PitchCorrectionSegment::ParameterSnapshot snapshot;
        snapshot.retuneSpeed = ctx_.getRetuneSpeed();
        snapshot.vibratoDepth = ctx_.getVibratoDepth();
        snapshot.vibratoRate = ctx_.getVibratoRate();
        auto ops = planManualCorrectionOps(
            ctx_.getAudioEditingScheme(),
            originalF0,
            { drag.startFrame, drag.endFrameExclusive },
            [&](int frame) {
                const int idx = frame - drag.startFrame;
                if (idx < 0 || idx >= static_cast<int>(drag.baseF0.size()))
                    return 0.0f;
                const float base = drag.baseF0[static_cast<size_t>(idx)];
                return base > 0.0f ? base * ratio : 0.0f;
            },
            PitchCorrectionSegment::Source::HandDraw,
            snapshot);
        if (!ops.empty()) {
            const int editedStartFrame = ops.front().startFrame;
            const int editedEndFrameExclusive = ops.back().endFrameExclusive;
            const auto edit = ctx_.editManualCorrection(
                std::move(ops), editedStartFrame, editedEndFrameExclusive - 1,
                LOC_RAW("Move pitch line"));
            if (edit.status == ManualCorrectionEditStatus::Applied)
                ctx_.notifyPitchCurveEdited(editedStartFrame, editedEndFrameExclusive - 1);
        }
    }
    finishMouseParameterTargetChange();
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

float PianoRollToolHandler::snapLineAnchorFreq(float clickFreq, bool shiftDown) const
{
    // Shift temporarily reverses the Line tool snap preference.
    const bool snap = ctx_.shouldSnapLineAnchorToNote && ctx_.shouldSnapLineAnchorToNote();
    const auto scale = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;
    return std::clamp(snap != shiftDown
        ? snapFrequencyToActiveScaleHz(clickFreq, scale ? &*scale : nullptr)
        : clickFreq, 20.0f, 2000.0f);
}

float PianoRollToolHandler::currentLineAnchorStrength() const
{
    return ctx_.getLineSnapStrength
        ? juce::jlimit(0.0f, 1.0f, ctx_.getLineSnapStrength())
        : 0.4f;
}

void PianoRollToolHandler::beginLineTilt(const std::vector<Note>& notes, int noteIndex,
                                         bool isStart, const PointerView& view)
{
    lineTilt_ = {};
    if (noteIndex < 0 || noteIndex >= static_cast<int>(notes.size()) || view.snapshot == nullptr)
        return;
    const auto& note = notes[static_cast<size_t>(noteIndex)];
    const auto f0tl = ctx_.getF0Timeline();
    const auto range = noteFrameBody(note, f0tl);
    if (range.isEmpty())
        return;

    // 基线：当前生效的目标音高曲线（手工段优先，其次音符修正）；取不到就退回音符音高
    const auto effective = loadEffectiveF0(view.snapshot.get(), f0tl);
    const auto f0At = [&](int frame, float fallback) {
        if (frame >= 0 && frame < static_cast<int>(effective.size())
            && effective[static_cast<size_t>(frame)] > 0.0f)
            return effective[static_cast<size_t>(frame)];
        return fallback;
    };
    const float notePitch = note.getAdjustedPitch();
    lineTilt_.active = true;
    lineTilt_.noteIndex = noteIndex;
    lineTilt_.draggingStart = isStart;
    lineTilt_.startFrame = range.startFrame;
    lineTilt_.endFrameExclusive = range.endFrameExclusive;
    lineTilt_.noteStartTime = note.startTime;
    lineTilt_.noteEndTime = note.endTime;
    lineTilt_.startF0 = f0At(range.startFrame, notePitch);
    lineTilt_.endF0 = f0At(range.endFrameExclusive - 1, notePitch);
    lineTilt_.dragF0 = isStart ? lineTilt_.startF0 : lineTilt_.endF0;
    lineTilt_.dirty = false;
    ctx_.setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
}

void PianoRollToolHandler::dragLineTilt(const juce::MouseEvent& e, const PointerView& view)
{
    if (!lineTilt_.active)
        return;
    const float hz = std::clamp(
        view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY)),
        20.0f, 4000.0f);
    if (std::abs(hz - lineTilt_.dragF0) > 1e-4f) {
        lineTilt_.dragF0 = hz;
        lineTilt_.dirty = true;
    }
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::finishLineTilt(const juce::MouseEvent& e, const PointerView& view)
{
    juce::ignoreUnused(e);
    const LineTiltDrag tilt = lineTilt_;
    lineTilt_ = {};
    if (!tilt.active)
        return;

    if (tilt.dirty && view.snapshot != nullptr && view.snapshot->pitchCurve != nullptr
        && ctx_.editManualCorrection) {
        const auto& originalF0 = view.snapshot->pitchCurve->getOriginalF0();
        const float fromF0 = tilt.draggingStart ? tilt.dragF0 : tilt.startF0;
        const float toF0 = tilt.draggingStart ? tilt.endF0 : tilt.dragF0;
        PitchCorrectionSegment::ParameterSnapshot snapshot;
        snapshot.retuneSpeed = ctx_.getRetuneSpeed();
        snapshot.vibratoDepth = ctx_.getVibratoDepth();
        snapshot.vibratoRate = ctx_.getVibratoRate();
        const double span = static_cast<double>(tilt.endFrameExclusive - 1 - tilt.startFrame);
        auto ops = planManualCorrectionOps(
            ctx_.getAudioEditingScheme(),
            originalF0,
            { tilt.startFrame, tilt.endFrameExclusive },
            [&](int frame) {
                const float t = span > 0.0
                    ? static_cast<float>(static_cast<double>(frame - tilt.startFrame) / span)
                    : 0.0f;
                return interpolateLogF0(fromF0, toF0, std::clamp(t, 0.0f, 1.0f));
            },
            PitchCorrectionSegment::Source::HandDraw,
            snapshot);
        if (!ops.empty()) {
            const int editedStartFrame = ops.front().startFrame;
            const int editedEndFrameExclusive = ops.back().endFrameExclusive;
            const auto edit = ctx_.editManualCorrection(
                std::move(ops), editedStartFrame, editedEndFrameExclusive - 1,
                LOC_RAW("Tilt pitch line"));
            if (edit.status == ManualCorrectionEditStatus::Applied)
                ctx_.notifyPitchCurveEdited(editedStartFrame, editedEndFrameExclusive - 1);
        }
    }
    finishMouseParameterTargetChange();
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::handleDrawCurveTool(const juce::MouseEvent& e, const PointerView& view)
// 手绘曲线工具处理：将鼠标位置转换为F0值，在帧间进行对数插值，记录脏区
{
    const auto& contentSnapshot = view.snapshot;
    if (contentSnapshot == nullptr || contentSnapshot->pitchCurve == nullptr) {
        return;
    }

    const auto dirtyBefore = ctx_.getHandDrawPreviewBounds(view);

    const auto sourceTime = view.xToSource(e.x);
    if (!sourceTime)
        return;

    const auto editRange = view.editRange();
    const double curveTime = juce::jlimit(editRange.startSeconds,
                                           editRange.endSeconds,
                                           *sourceTime);

    float targetF0 = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    if (lineOnlyMode_) targetF0 = std::clamp(targetF0, 20.0f, 2000.0f);

    const auto& originalF0 = contentSnapshot->pitchCurve->getOriginalF0();
    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty()) return;
    const int frameIndex = juce::jlimit(0, f0tl.endFrameExclusive() - 1, lineOnlyMode_ ? f0tl.nearestFrameBoundary(curveTime) : f0tl.frameAtOrBefore(curveTime));

    const auto scheme = ctx_.getAudioEditingScheme();

    auto& drawing = ctx_.getState().drawing;
    if (!drawing.isDrawingF0) {
        drawing.isDrawingF0 = true;
        drawing.dirtyStartTime = -1.0;
        drawing.dirtyEndTime = -1.0;
        drawing.handDrawStartFrame = -1;
        drawing.handDrawEndFrameExclusive = -1;
        lastDrawFrame_ = frameIndex;
        lastDrawF0_ = targetF0;

        auto& handDrawBuffer = drawing.handDrawBuffer;
        handDrawBuffer.clear();
        handDrawBuffer.resize(originalF0.size(), -1.0f);
    }

    auto& handDrawBuffer = drawing.handDrawBuffer;

    const auto stroke = planManualCorrectionStroke(
        scheme,
        originalF0,
        { lastDrawFrame_, lastDrawF0_ },
        { frameIndex, targetF0 });
    if (!stroke.actualRange.isEmpty()) {
        drawing.handDrawStartFrame = drawing.handDrawStartFrame < 0
            ? stroke.actualRange.startFrame
            : std::min(drawing.handDrawStartFrame, stroke.actualRange.startFrame);
        drawing.handDrawEndFrameExclusive = std::max(
            drawing.handDrawEndFrameExclusive, stroke.actualRange.endFrameExclusive);

        for (const auto& op : stroke.ops) {
            for (std::size_t offset = 0; offset < op.f0Data.size(); ++offset) {
                const int frame = op.startFrame + static_cast<int>(offset);
                handDrawBuffer[static_cast<std::size_t>(frame)] = op.f0Data[offset];
                const double frameTime = f0tl.timeAtFrame(frame);
                const double dirtyStart = drawing.dirtyStartTime;
                const double dirtyEnd = drawing.dirtyEndTime;
                drawing.dirtyStartTime = dirtyStart < 0.0 ? frameTime : std::min(dirtyStart, frameTime);
                drawing.dirtyEndTime = dirtyEnd < 0.0 ? frameTime : std::max(dirtyEnd, frameTime);
            }
        }
    }

    lastDrawFrame_ = frameIndex;
    lastDrawF0_ = targetF0;
    if (ctx_.invalidateInteractionPreview)
        ctx_.invalidateInteractionPreview(dirtyBefore.getUnion(ctx_.getHandDrawPreviewBounds(view)));
}

namespace {

bool eraserTouchesRectangle(const juce::Point<float>& point,
                            const juce::Rectangle<float>& rectangle,
                            float radius) noexcept
{
    const float closestX = juce::jlimit(rectangle.getX(), rectangle.getRight(), point.x);
    const float closestY = juce::jlimit(rectangle.getY(), rectangle.getBottom(), point.y);
    const float dx = point.x - closestX;
    const float dy = point.y - closestY;
    return dx * dx + dy * dy <= radius * radius;
}

}

void PianoRollToolHandler::updateEraserCursor(const juce::MouseEvent& e)
{
    auto& eraser = ctx_.getState().eraser;
    eraser.cursorPosition = { static_cast<float>(e.x),
                               static_cast<float>(e.y - ctx_.contentOriginY) };
    eraser.hasCursor = e.x >= ctx_.getPianoKeyWidth() && e.y >= ctx_.contentOriginY;
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::handleEraserTool(const juce::MouseEvent& e, const PointerView& view)
{
    auto& eraser = ctx_.getState().eraser;
    if (!eraser.isErasing) {
        eraser.clear();
        eraser.isErasing = true;
        eraser.expectedNotesRevision = ctx_.getNotesRevision();
    }

    updateEraserCursor(e);
    if (!eraser.hasCursor)
        return;

    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty())
        return;
    const auto leftSourceTime = view.xToSource(
        e.x - static_cast<int>(std::ceil(kEraserBrushRadiusPx)));
    const auto rightSourceTime = view.xToSource(
        e.x + static_cast<int>(std::ceil(kEraserBrushRadiusPx)));
    if (!leftSourceTime || !rightSourceTime)
        return;

    const auto editRange = view.editRange();
    const double startTime = juce::jlimit(editRange.startSeconds,
                                          editRange.endSeconds,
                                          std::min(*leftSourceTime, *rightSourceTime));
    const double endTime = juce::jlimit(editRange.startSeconds,
                                        editRange.endSeconds,
                                        std::max(*leftSourceTime, *rightSourceTime));
    const auto brushRange = f0tl.nonEmptyRangeForTimes(startTime, endTime);
    if (!brushRange.isEmpty()) {
        if (eraser.startFrame < 0) {
            eraser.startFrame = brushRange.startFrame;
            eraser.endFrameExclusive = brushRange.endFrameExclusive;
        } else {
            eraser.startFrame = std::min(eraser.startFrame, brushRange.startFrame);
            eraser.endFrameExclusive = std::max(eraser.endFrameExclusive,
                                                 brushRange.endFrameExclusive);
        }
    }

    if (lineOnlyMode_) return;
    const auto& notes = ctx_.getCommittedNotes();
    const auto& mapper = view.mapper;
    const auto point = eraser.cursorPosition;
    for (int noteIndex = 0; noteIndex < static_cast<int>(notes.size()); ++noteIndex) {
        if (std::find(eraser.noteIndices.begin(), eraser.noteIndices.end(), noteIndex)
            != eraser.noteIndices.end()) {
            continue;
        }

        const auto& note = notes[static_cast<size_t>(noteIndex)];
        const float adjustedPitch = note.getAdjustedPitch();
        if (adjustedPitch <= 0.0f)
            continue;

        const int x1 = view.sourceToX(note.startTime);
        const int x2 = view.sourceToX(note.endTime);
        const float noteHeight = std::max(1.0f, mapper.pixelsPerSemitone);
        const float noteY = mapper.freqToY(adjustedPitch) - noteHeight * 0.5f;
        const juce::Rectangle<float> noteBounds(
            static_cast<float>(std::min(x1, x2)), noteY,
            static_cast<float>(std::max(1, std::abs(x2 - x1))), noteHeight);
        if (!eraserTouchesRectangle(point, noteBounds, kEraserBrushRadiusPx))
            continue;

        eraser.noteIndices.push_back(noteIndex);
    }
}

void PianoRollToolHandler::handleEraserUp()
{
    auto& eraser = ctx_.getState().eraser;
    eraser.isErasing = false;

    const auto clearFeedbackState = [&]() {
        eraser.startFrame = -1;
        eraser.endFrameExclusive = -1;
        eraser.noteIndices.clear();
        if (ctx_.invalidateSelectionFeedback)
            ctx_.invalidateSelectionFeedback();
    };

    if (eraser.startFrame < 0 || eraser.endFrameExclusive <= eraser.startFrame) {
        clearFeedbackState();
        return;
    }

    if (!ctx_.editEraserStroke) {
        clearFeedbackState();
        return;
    }

    const auto before = beginParameterTargetChange();
    const auto result = ctx_.editEraserStroke(
        F0FrameRange{ eraser.startFrame, eraser.endFrameExclusive },
        eraser.noteIndices,
        eraser.expectedNotesRevision,
        LOC_RAW("Eraser"));
    if (result.status == EraserStrokeEditStatus::Applied) {
        if (ctx_.invalidateLiveNotes)
            ctx_.invalidateLiveNotes(result.beforeNotes, ctx_.getCommittedNotes(), result.contentSnapshot.get());
        ctx_.notifyPitchCurveEdited(result.affectedRange.startFrame,
                                    result.affectedRange.endFrameExclusive - 1);
    }
    if (result.status != EraserStrokeEditStatus::StaleRevision)
        finishParameterTargetChange(before, result.status == EraserStrokeEditStatus::Applied);

    clearFeedbackState();
}

void PianoRollToolHandler::handleDrawNoteMouseDown(const juce::MouseEvent& e, const PointerView& view)
// 绘制音符工具鼠标按下处理：检测是否点击已有音符进行选择，设置待拖拽状态
{
    if (!view.projection.isValid())
        return;

    // Clicking an existing note changes only the editor-local selection model.
    const auto& committedNotes = ctx_.getCommittedNotes();
    float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    float mouseMidi = view.mapper.freqToMidi(clickedPitch);

    int existingNoteIndex = -1;
    for (int noteIndex = 0; noteIndex < static_cast<int>(committedNotes.size()); ++noteIndex) {
        const auto& note = committedNotes[static_cast<size_t>(noteIndex)];
        int x1 = view.sourceToX(note.startTime);
        int x2 = view.sourceToX(note.endTime);
        float noteMidi = view.mapper.freqToMidi(note.getAdjustedPitch());
        
        if (e.x >= x1 && e.x <= x2 && std::abs(mouseMidi - noteMidi) < 1.0f) {
            existingNoteIndex = noteIndex;
            break;
        }
    }
    
    if (existingNoteIndex >= 0) {
        bool isCtrlDown = e.mods.isCtrlDown() || e.mods.isCommandDown();
        beginMouseParameterTargetChange();
        auto& noteSelection = ctx_.getState().noteSelection;
        const int noteCount = static_cast<int>(committedNotes.size());
        if (isCtrlDown) {
            noteSelection.toggle(existingNoteIndex, noteCount);
        } else {
            if (!noteSelection.isSelected(existingNoteIndex)) {
                noteSelection.setSingle(existingNoteIndex, noteCount);
                ctx_.getState().frameSelection.clear();
            }
        }
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        finishMouseParameterTargetChange();
    }
    
    ctx_.getState().drawNoteToolPendingDrag = true;
    ctx_.getState().drawNoteToolMouseDownPos = e.getPosition();
}

void PianoRollToolHandler::handleDrawNoteTool(const juce::MouseEvent& e, const PointerView& view)
// 绘制音符工具处理：更新 DrawingState 预览状态（不创建 noteDraft），overlay 负责渲染
{
    const auto currentTime = view.xToSource(e.x);
    if (!currentTime)
        return;

    const auto editRange = view.editRange();
    const double clampedTime = juce::jlimit(editRange.startSeconds,
                                             editRange.endSeconds,
                                             *currentTime);

    float targetF0 = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    if (lineOnlyMode_) targetF0 = std::clamp(targetF0, 20.0f, 2000.0f);
    // DrawNote 是 OpenTune（CorrectedF0Primary）专属工具：绘制音符允许全部半音
    // （chromatic），直接半音量化，不读活动调式/顶栏 scale。
    int roundedMidi = static_cast<int>(std::lround(PitchUtils::freqToMidi(targetF0)));
    float snappedF0 = PitchUtils::midiToFreq(static_cast<float>(roundedMidi));

    // Compute before bounds from current drawing state
    juce::Rectangle<int> beforeBounds;
    {
        const auto& dr = ctx_.getState().drawing;
        if (dr.isDrawingNote && dr.drawingNotePitch > 0.0f) {
            const auto& vm = view.mapper;
            int sx1 = view.sourceToX(dr.drawingNoteStartTime);
            int sx2 = view.sourceToX(dr.drawingNoteEndTime);
            if (sx1 > sx2) std::swap(sx1, sx2);
            float ps = vm.midiToY(vm.freqToMidi(dr.drawingNotePitch)) - vm.midiToY(vm.freqToMidi(dr.drawingNotePitch) + 1.0f);
            float y = ctx_.contentOriginY + vm.freqToY(dr.drawingNotePitch) - ps * 0.5f;
            beforeBounds = juce::Rectangle<int>(sx1, static_cast<int>(y), std::max(1, sx2 - sx1), static_cast<int>(std::ceil(ps))).expanded(2);
        }
    }

    if (!ctx_.getState().drawing.isDrawingNote) {
        // First drag frame: initialize drawing state
        ctx_.getState().drawing.isDrawingNote = true;
        ctx_.getState().drawing.drawingNoteStartTime = clampedTime;
        ctx_.getState().drawing.drawingNoteEndTime = clampedTime;
        ctx_.getState().drawing.drawingNotePitch = snappedF0;
    } else {
        // Subsequent drag frames: update end time
        ctx_.getState().drawing.drawingNoteEndTime = clampedTime;
    }

    // Compute after bounds and invalidate
    if (ctx_.invalidateInteractionPreview) {
        const auto& dr = ctx_.getState().drawing;
        if (dr.isDrawingNote && dr.drawingNotePitch > 0.0f) {
            const auto& vm = view.mapper;
            int sx1 = view.sourceToX(dr.drawingNoteStartTime);
            int sx2 = view.sourceToX(dr.drawingNoteEndTime);
            if (sx1 > sx2) std::swap(sx1, sx2);
            float ps = vm.midiToY(vm.freqToMidi(dr.drawingNotePitch)) - vm.midiToY(vm.freqToMidi(dr.drawingNotePitch) + 1.0f);
            float y = ctx_.contentOriginY + vm.freqToY(dr.drawingNotePitch) - ps * 0.5f;
            juce::Rectangle<int> afterBounds(sx1, static_cast<int>(y), std::max(1, sx2 - sx1), static_cast<int>(std::ceil(ps)));
            ctx_.invalidateInteractionPreview(beforeBounds.getUnion(afterBounds.expanded(2)));
        }
    }
}

void PianoRollToolHandler::handleAutoTuneTool()
// 自动音调工具处理：触发自动音调生成请求
{
    ctx_.notifyAutoTuneRequested();
}

// Pin neighbouring syllables and move selected onsets/releases in output time.
// The source notes and F0 samples stay in the original coordinate system.
static std::shared_ptr<const TimeGridSnapshot> planBlobTiming(
    std::shared_ptr<const TimeGridSnapshot> grid, const std::vector<Note>& notes,
    const std::vector<int>& selected, double delta)
{
    if (!grid || selected.empty() || std::abs(delta)<0.0001) return {};
    std::vector<double> moving, fixed;
    auto pin = [&](double time) {
        if (auto inserted = planTimeGridInsert(grid,grid->tauForward(time)); inserted.snapshot)
            grid = inserted.snapshot;
    };
    for (int i : selected) {
        if (i<0 || i>=static_cast<int>(notes.size())) return {};
        auto& note=notes[static_cast<size_t>(i)];
        moving.push_back(note.startTime);
        moving.push_back(note.endTime);
        if (i>0) fixed.push_back(notes[i-1].startTime);
        if (i+1<static_cast<int>(notes.size())) fixed.push_back(notes[i+1].endTime);
    }
    for (auto s : moving) pin(s);
    for (auto s : fixed) pin(s);
    std::vector<TimeGridHandleMove> moves;
    for (auto& handle : grid->handles()) {
        if (handle.isEndpoint()) continue;
        for (auto index : selected) {
            const auto& note=notes[index];
            if (handle.source_seconds>=note.startTime-0.045 && handle.source_seconds<=note.endTime+0.045) {
                moves.push_back({handle.id,handle.output_seconds+delta});
                break;
            }
        }
    }
    return planTimeGridMoves(grid,moves);
}

void PianoRollToolHandler::handleSelectDrag(const juce::MouseEvent& e, const PointerView& view)
// 选择工具拖拽处理：线端点倾斜、框选区域、音符边缘调整、音符拖拽移动
{
    if (lineTilt_.active) {
        dragLineTilt(e, view);
        return;
    }

    if (ctx_.getState().selection.isSelectingArea) {
        // §8.5 — selection box bounds compared against note.startTime (source time).
        const auto currentTime = SelectionWindow(view).at(view, e.x);
        if (!currentTime)
            return;

        const auto editRange = view.editRange();
        const double clampedTime = juce::jlimit(editRange.startSeconds,
                                                 editRange.endSeconds,
                                                 *currentTime);

        ctx_.getState().selection.selectionEndTime = std::max(0.0, clampedTime);

        float currentMidi = juce::jlimit(ctx_.getMinMidi(), ctx_.getMaxMidi(),
            view.mapper.freqToMidi(
                view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY))));
        ctx_.getState().selection.selectionEndMidi = currentMidi;

        double selStartTime = std::min(ctx_.getState().selection.selectionStartTime, ctx_.getState().selection.selectionEndTime);
        double selEndTime = std::max(ctx_.getState().selection.selectionStartTime, ctx_.getState().selection.selectionEndTime);
        float selMinMidi = std::min(ctx_.getState().selection.selectionStartMidi, ctx_.getState().selection.selectionEndMidi);
        float selMaxMidi = std::max(ctx_.getState().selection.selectionStartMidi, ctx_.getState().selection.selectionEndMidi);

        const auto& notes = displayNotes(ctx_);
        std::vector<int> selectedIndices;
        selectedIndices.reserve(notes.size());
        for (int noteIndex = 0; noteIndex < static_cast<int>(notes.size()); ++noteIndex) {
            const auto& note = notes[static_cast<size_t>(noteIndex)];
            float noteMidi = view.mapper.freqToMidi(note.getAdjustedPitch());
            bool timeOverlap = selEndTime > selStartTime && (note.endTime > selStartTime && note.startTime < selEndTime);
            bool pitchOverlap = (noteMidi >= selMinMidi - 0.5f && noteMidi <= selMaxMidi + 0.5f);
            if (timeOverlap && pitchOverlap) {
                selectedIndices.push_back(noteIndex);
            }
        }
        ctx_.getState().noteSelection.setFromIndices(std::move(selectedIndices),
                                                     static_cast<int>(notes.size()));
        // 显式 F0 选择 = 框选时间范围内所有有效帧；音符派生范围由
        // collectSelectedFrameRanges 在消费时按需合并，不在此存储。
        ctx_.getState().frameSelection.clear();
        collectF0StretchesInRange(view, ctx_.getF0Timeline(), selStartTime, selEndTime, ctx_.getState().frameSelection);
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        return;
    }

    if (ctx_.getState().selection.isSelectingF0) {
        updateF0SelectionDrag(e, view);
        return;
    }

    if (ctx_.getState().noteResize.isResizing && ctx_.getState().noteResize.noteIndex >= 0) {
        const auto beforeNotes = displayNotes(ctx_);
        if (!ctx_.getState().noteResize.isDirty) {
            ctx_.getState().noteResize.isDirty = true;
        }
        if (!ctx_.getNoteDraft().active) {
            ctx_.beginNoteDraft();
        }

        auto& draft = ctx_.getNoteDraft();
        if (ctx_.getState().noteResize.noteIndex >= static_cast<int>(draft.baselineNotes.size())) {
            return;
        }

        // §8.5 — Note resize edge writes startTime/endTime in SOURCE time.
        const auto currentTime = view.xToSource(e.x);
        if (!currentTime)
            return;

        const auto editRange = view.editRange();
        const double clampedTime = juce::jlimit(editRange.startSeconds,
                                                 editRange.endSeconds,
                                                 *currentTime);

        const int resizeIdx = static_cast<int>(ctx_.getState().noteResize.noteIndex);
        const auto plan = planNoteResizeEdit(draft.baselineNotes,
                                             resizeIdx,
                                             ctx_.getState().noteResize.edge,
                                             clampedTime,
                                             kNoteResizeMinDuration);
        draft.workingNotes = plan.afterNotes;
        ctx_.getState().noteResize.clampedTime = clampedTime;
        auto& notes = draft.workingNotes;
        if (ctx_.invalidateLiveNotes) ctx_.invalidateLiveNotes(beforeNotes, notes, view.snapshot.get());
        return;
    }

    if (!ctx_.getState().noteDrag.draggedNoteIndices.empty()) {
        auto& state = ctx_.getState();
        if (currentTool_==ToolId::Select && AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())
            && !state.noteDrag.isDraggingNotes && view.snapshot && ctx_.commitTimeGrid) {
            auto& tt = state.timeTool;
            const int dx = std::abs(e.x-dragStartPos_.x), dy=std::abs(e.y-dragStartPos_.y);
            if (!tt.isDraggingHandle && dx<4 && dy<4) return;
            if (tt.isDraggingHandle || dx>dy) {
                if (!tt.isDraggingHandle) {
                    tt.isDraggingHandle=true;
                    tt.dragOriginalSnapshot=view.snapshot->timeGrid;
                }
                auto projection = ctx_.getContentProjection();
                if (!projection.isValid()) return;
                double delta = projection.projectTimelineTimeToContent(view.mapper.xToTime(e.x))
                    - projection.projectTimelineTimeToContent(view.mapper.xToTime(dragStartPos_.x));
                tt.dragWorkingSnapshot = planBlobTiming(tt.dragOriginalSnapshot,committedNotes(ctx_),
                    state.noteDrag.draggedNoteIndices,delta);
                if (ctx_.repaintTimeGridHandles) ctx_.repaintTimeGridHandles();
                return;
            }
        }
        dragNotePitch(e, view);
        return;
    }
}

void PianoRollToolHandler::handleDrawNoteDrag(const juce::MouseEvent& e, const PointerView& view)
{
    auto& state = ctx_.getState();
    if (state.drawNoteToolPendingDrag) {
        int dx = e.x - state.drawNoteToolMouseDownPos.x;
        int dy = e.y - state.drawNoteToolMouseDownPos.y;
        int threshold = PianoRollInteractionPolicy::kDragThresholdPx;
        if (dx * dx + dy * dy > threshold * threshold) {
            state.drawNoteToolPendingDrag = false;
            juce::Point<int> downPos = state.drawNoteToolMouseDownPos;
            juce::MouseEvent startEvent = e.withNewPosition(downPos.toFloat());
            handleDrawNoteTool(startEvent, view);
        }
    } else if (state.drawing.isDrawingNote) {
        handleDrawNoteTool(e, view);
    }
}

void PianoRollToolHandler::handleSelectUp(const juce::MouseEvent& e)
// 选择工具鼠标释放处理：完成线端点倾斜/音符拖动/调整/框选，提交音高修正
{
    auto& gesture = ctx_.getState();
    if (gesture.timeTool.isDraggingHandle && currentTool_==ToolId::Select) {
        auto before=gesture.timeTool.dragOriginalSnapshot, after=gesture.timeTool.dragWorkingSnapshot;
        gesture.timeTool.clear();
        gesture.noteDrag.clear();
        ctx_.clearNoteDraft();
        if (before && after && ctx_.getActiveContentTimeGrid && before==ctx_.getActiveContentTimeGrid() && ctx_.commitTimeGrid)
            ctx_.commitTimeGrid(after,before,LOC_RAW("Move note"));
        if (ctx_.repaintTimeGridHandles) ctx_.repaintTimeGridHandles();
        return;
    }
    if (lineTilt_.active) {
        finishLineTilt(e, PointerView(ctx_));
        return;
    }

    bool suppressFinalNoteDraftCommit = false;

    // 只要 mouseDown 落在音符上（draggedNoteIndices 非空）就进入 endNotePitchDrag：
    // 无实际拖拽的点击也在其内部走统一终止路径（noteDrag.clear + draft 清理）。
    if (!ctx_.getState().noteDrag.draggedNoteIndices.empty()) {
        suppressFinalNoteDraftCommit = endNotePitchDrag(e);
    }

    auto notes = std::vector<Note>(displayNotes(ctx_));
    const auto f0tl = ctx_.getF0Timeline();

    bool resizeMoved = false;
    const int resizeIdx = static_cast<int>(ctx_.getState().noteResize.noteIndex);
    if (ctx_.getState().noteResize.isResizing
        && resizeIdx >= 0
        && ctx_.getState().noteResize.isDirty
        && resizeIdx < static_cast<int>(notes.size())) {
        const auto& baselineTarget = draftBaselineNotes(ctx_)[static_cast<size_t>(resizeIdx)];
        const auto& resizedNote = notes[static_cast<size_t>(resizeIdx)];
        // Note::dirty 是历史编辑保留的渲染标记，不是本次 resize 的临时集合；
        // 以 baseline 与当前边界对比判定 resize 目标是否实际移动。
        resizeMoved = baselineTarget.startTime != resizedNote.startTime
            || baselineTarget.endTime != resizedNote.endTime;
    }

    notes.erase(
        std::remove_if(notes.begin(), notes.end(), [](const Note& n) {
            return n.startTime >= n.endTime;
        }),
        notes.end());

    if (ctx_.getState().noteResize.isResizing && resizeMoved) {
        const auto& resize = ctx_.getState().noteResize;

        ctx_.getNoteDraft().workingNotes = notes;
        ctx_.setUndoDescription(LOC_RAW("Resize note"));
        suppressFinalNoteDraftCommit = true;

        ctx_.commitNoteResize(resize.expectedNotesRevision,
                              resizeIdx,
                              resize.edge,
                              resize.clampedTime,
                              kNoteResizeMinDuration,
                              LOC_RAW("Resize note"));
    }

    if (ctx_.getNoteDraft().active && !suppressFinalNoteDraftCommit) {
        ctx_.getNoteDraft().workingNotes = notes;
        ctx_.setUndoDescription(LOC_RAW("Edit note"));
        ctx_.commitNoteCorrectionDraft(ctx_.getNoteDraft().expectedNotesRevision, notes, {});
    }

    ctx_.getState().noteResize.clear();

    if (ctx_.getState().selection.isSelectingArea) {
        ctx_.getState().selection.isSelectingArea = false;
        // frameSelection 已在拖拽中构建（框内显式 F0），音符派生范围由
        // collectSelectedFrameRanges 消费时按需合并，此处不再重建。
        // EQ 工具：框选完成且 selection 非空时，以 anchor 音符打开 EQ 弹窗一次。
        // 纯点击不进入此处（由 handleEqToolMouseUp 消费 pending 主音符）。
        if (currentTool_ == ToolId::Eq && !ctx_.getState().noteSelection.empty()) {
            ctx_.openEqPreview(ctx_.getState().noteSelection.anchorIndex);
        }
    }

    ctx_.getState().selection.isSelectingF0 = false;
    ctx_.getState().selection.f0SelectionAnchorFrame = -1;
    ctx_.getState().selection.f0SelectionCurrentFrame = -1;
    // note drag 终止状态由 endNotePitchDrag 唯一清理（noteDrag.clear），不再局部写
    ctx_.clearNoteDraft();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

// ============================================================================
// OpenDyne（NotesPrimary）工具
//
// 唯一 pitch-drag 内部流程：OpenTune Select 与 OpenDyne Pitch Tool 共用。
// OpenTune 的整体移动吸附由偏好决定；OpenDyne 由 Pitch Grid 三态决定。
// ============================================================================

void PianoRollToolHandler::beginNotePitchDrag(const std::vector<Note>& notes, int anchorNoteIndex)
{
    auto& state = ctx_.getState();
    state.noteDrag.draggedNoteIndices = collectSelectedNoteIndices(notes);
    state.noteDrag.anchorNoteIndex = anchorNoteIndex;
    state.noteDrag.lastAuditionTargetHz = (anchorNoteIndex >= 0 && anchorNoteIndex < (int)notes.size())
        ? notes[(size_t)anchorNoteIndex].getAdjustedPitch()
        : 0.0f;
    state.noteDrag.previewCurve.reset();
}

std::vector<F0FrameRange> PianoRollToolHandler::noteDragEditRanges(const std::vector<Note>& notes) const
{
    auto& state = ctx_.getState();
    const auto& baselineNotes = draftBaselineNotes(ctx_);
    const auto f0tl = ctx_.getF0Timeline();

    std::vector<F0FrameRange> ranges;
    for (int noteIndex : state.noteDrag.draggedNoteIndices) {
        if (noteIndex < 0
            || noteIndex >= static_cast<int>(notes.size())
            || noteIndex >= static_cast<int>(baselineNotes.size())) {
            continue;
        }
        const auto& note = notes[static_cast<size_t>(noteIndex)];
        const auto& baseline = baselineNotes[static_cast<size_t>(noteIndex)];

        bool changed = false;
        if (currentTool_ == ToolId::PitchModulation) {
            // 两侧 effective：raw retuneSpeed >=0 取自身，否则都回退全局
            // retuneSpeed；禁止用 raw -1 与 target 直接对比。
            const float baselineEffective = baseline.retuneSpeed >= 0.0f
                ? baseline.retuneSpeed
                : ctx_.getRetuneSpeed();
            const float currentEffective = note.retuneSpeed >= 0.0f
                ? note.retuneSpeed
                : ctx_.getRetuneSpeed();
            changed = std::abs(currentEffective - baselineEffective) > 0.001f;
        } else if (currentTool_ == ToolId::PitchDrift) {
            changed = std::abs(note.pitchDriftScale - baseline.pitchDriftScale) > 0.001f;
        } else {
            changed = std::abs(note.pitchOffset - baseline.pitchOffset) > 0.001f;
        }
        if (!changed)
            continue;

        // 音符派生的写区一律用帧体（两端 exclusiveFrameAt）。
        const auto range = noteFrameBody(note, f0tl);
        if (!range.isEmpty())
            ranges.push_back(range);
    }

    return ranges;
}

void PianoRollToolHandler::updateNoteBasedCorrectionPreview(const std::vector<Note>& notes,
                                                            const PointerView& view)
{
    auto& preview = ctx_.getState().noteDrag.previewCurve;
    preview.reset();

    const auto ranges = noteDragEditRanges(notes);
    if (ranges.empty() || !ctx_.planNoteCorrection || !view.snapshot)
        return;

    if (auto plan = ctx_.planNoteCorrection(*view.snapshot, notes, ranges, draggedNoteSeconds(ctx_, notes)))
        preview = std::move(plan->curve);
}

void PianoRollToolHandler::dragNotePitch(const juce::MouseEvent& e, const PointerView& view, bool finalSample)
{
    auto& state = ctx_.getState();

    // PitchModulation / PitchDrift：垂直拖拽直接修改标量参数
    if (currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift) {
        if (!ctx_.getNoteDraft().active)
            ctx_.beginNoteDraft();

        // 设置 Modulation/Drift 拖拽预览状态（必须在 invalidateLiveNotes 之前，
        // 组件侧据此扩展 dirty 区域，否则 F0 预览曲线超出 note 高度的部分残留）
        state.isModDriftDragging = true;
        state.modDriftTool = currentTool_;

        auto& notes = workingDraftNotes(ctx_);
        resetDraftNotesToBaseline(ctx_);

        const float deltaY = static_cast<float>(e.y - dragStartPos_.y);
        // 1 半音像素高度 ≈ 25% 参数变化（与 VolumeEnvelope 的 12dB/半音对齐视觉）
        const float paramDelta = deltaY * (e.mods.isShiftDown() ? .002f : .009f);

        ContentNoteValueEditRequest valueRequest;
        for (int noteIndex : state.noteDrag.draggedNoteIndices) {
            // 相对变化：每个 note 以 baseline 为唯一输入起点（Melodyne 行为）
            const auto& baseline = draftBaselineNotes(ctx_)[static_cast<size_t>(noteIndex)];
            ContentNoteValueEdit edit;
            edit.kind = ContentNoteValueEdit::Kind::Parameters;
            edit.position = static_cast<std::size_t>(noteIndex);
            if (currentTool_ == ToolId::PitchModulation) {
                // baseline 有效值：raw >=0 取自身，否则回退全局 retuneSpeed
                const float baselineEffective = baseline.retuneSpeed >= 0.0f
                    ? baseline.retuneSpeed
                    : ctx_.getRetuneSpeed();
                const float target = juce::jlimit(0.0f, 1.0f, baselineEffective + paramDelta);
                state.modDriftPreviewValue = 1.f-target;
                // 仅实际变化才写字段；否则保持 baseline raw（尤其 -1 = 跟随全局）
                if (std::abs(target - baselineEffective) > 0.001f) {
                    edit.retuneSpeed = target;
                    valueRequest.edits.push_back(std::move(edit));
                }
            } else {
                // 允许超出±100%（Melodyne支持224%、-112%等），DSP端不做钳位
                // 方向翻转：向上拖拽减小pitchDriftScale，向下拖拽增大
                const float target = std::clamp(baseline.pitchDriftScale-paramDelta,0.f,2.f);
                state.modDriftPreviewValue = target;
                if (std::abs(target - baseline.pitchDriftScale) > 0.001f) {
                    edit.pitchDriftScale = target;
                    valueRequest.edits.push_back(std::move(edit));
                }
            }
        }
        notes = ctx_.planNoteValueEdit(draftBaselineNotes(ctx_), valueRequest).notes;

        // 预览：以拖拽后的 retuneSpeed/pitchDriftScale 经唯一
        // updateNoteBasedCorrectionPreview（内部走权威 applyCorrectionToRange）
        // 构建 noteDrag.previewCurve，与 mouseUp 提交链完全一致。
        updateNoteBasedCorrectionPreview(notes, view);

        if (ctx_.invalidateLiveNotes) {
            const auto beforeNotes = std::vector<Note>(displayNotes(ctx_));
            ctx_.invalidateLiveNotes(beforeNotes, notes, view.snapshot.get());
        }

        if (ctx_.invalidateInteractionPreview) {
            ctx_.invalidateInteractionPreview(juce::Rectangle<int>());
        }
        return;
    }

    if (state.noteDrag.draggedNoteIndices.empty()) {
        return;
    }

    const bool openDyne = AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());
    const bool noteBody = openDyne && !lineOnlyMode_;
    auto& segment = state.noteDrag.pitchSegment;
    // A mouse-up can arrive after Alt-up, without any further drag event.
    const bool altBypass = e.mods.isAltDown()
        || (noteBody && finalSample && segment.free);
    const bool first = !state.noteDrag.isDraggingNotes;
    if (noteBody && e.y == (first ? dragStartPos_.y : segment.lastY))
        return;

    const auto beforeNotes = std::vector<Note>(displayNotes(ctx_));
    if (!ctx_.getNoteDraft().active)
        ctx_.beginNoteDraft();
    auto& notes = workingDraftNotes(ctx_);
    state.noteDrag.isDraggingNotes = true;

    const auto& mapper = view.mapper;
    float deltaSemitones = 0.0f;
    if (noteBody) {
        if (first) {
            segment.originY = dragStartPos_.y;
        } else if (segment.free != altBypass) {
            // 每个音块沿用上一帧预览的浮点偏移，原始草稿仍供撤销和提交比较。
            segment.originY = segment.lastY;
            segment.offsets.clear();
            for (int index : state.noteDrag.draggedNoteIndices)
                segment.offsets.push_back(notes[static_cast<size_t>(index)].pitchOffset);
        }
        segment.lastY = e.y;
        segment.free = altBypass;
    }
    if (noteBody && (altBypass || !segment.offsets.empty()) && mapper.pixelsPerSemitone > 0.f) {
        deltaSemitones = static_cast<float>(segment.originY - e.y) / mapper.pixelsPerSemitone;
    } else {
        const float startF0 = mapper.yToFreq(static_cast<float>(dragStartPos_.y - ctx_.contentOriginY));
        const float currentF0 = mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
        if (startF0 > 0.0f && currentF0 > 0.0f)
            deltaSemitones = 12.0f * std::log2(currentF0 / startF0);
    }

    const bool snapWholeMoveToStandardPitch = !openDyne
        && !altBypass
        && ctx_.shouldSnapWholeNoteMoveToStandardPitch
        && ctx_.shouldSnapWholeNoteMoveToStandardPitch();
    resetDraftNotesToBaseline(ctx_);
    float wholeMoveDeltaSemitones = deltaSemitones;
    if (snapWholeMoveToStandardPitch) {
        const auto& baselineNotes = draftBaselineNotes(ctx_);
        const auto& anchor = baselineNotes[static_cast<size_t>(state.noteDrag.anchorNoteIndex)];
        const float anchorMidi = PitchUtils::freqToMidi(anchor.pitch) + anchor.pitchOffset;
        wholeMoveDeltaSemitones = std::round(anchorMidi + deltaSemitones) - anchorMidi;
    }

    // 循环不变量：拖拽期间活动调式不变，量化配置只取一次
    const auto scaleSnap = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;

    ContentNoteValueEditRequest valueRequest;
    for (size_t i = 0; i < state.noteDrag.draggedNoteIndices.size(); ++i) {
        const int noteIndex = state.noteDrag.draggedNoteIndices[i];
        const auto& note = notes[static_cast<size_t>(noteIndex)];
        const float initialOffset = draftBaselineNotes(ctx_)[static_cast<size_t>(noteIndex)].pitchOffset;
        const float origin = segment.offsets.empty() ? initialOffset : segment.offsets[i];
        // 连续基准 MIDI（不提前取整）：SNAP 目标全程保持连续语义
        const float baseMidi = PitchUtils::freqToMidi(note.pitch);
        const float targetMidi = baseMidi + origin + wholeMoveDeltaSemitones;
        // OpenTune 恒量化到活动调式；OpenDyne 按 Pitch Grid 三态，KeyScale 与 OpenTune 同源量化。
        float snappedMidi = targetMidi;
        if (!altBypass && !snapWholeMoveToStandardPitch) {
            if (!openDyne || pitchGridMode_ == PitchGridMode::KeyScale) {
                snappedMidi = scaleSnap.value_or(ScaleSnapConfig{}).quantizeMidiToActiveScale(targetMidi);
            } else if (pitchGridMode_ == PitchGridMode::Chromatic) {
                snappedMidi = std::round(targetMidi);  // 吸附到最近半音
            }
            // NoSnap：自由模式，保留连续 cents
        }
        // pitchOffset = snappedMidi - baseMidi ⇒ getAdjustedPitch() 精确等于目标 MIDI 频率；
        // 仅实际变化才写 pitchOffset/dirty，否则保留 baseline
        const float finalOffset = noteBody && altBypass ? origin + deltaSemitones : snappedMidi - baseMidi;
        if (std::abs(finalOffset - initialOffset) > 0.001f) {
            ContentNoteValueEdit edit;
            edit.kind = ContentNoteValueEdit::Kind::SetPitchOffset;
            edit.position = static_cast<std::size_t>(noteIndex);
            edit.pitchOffset = finalOffset;
            valueRequest.edits.push_back(std::move(edit));
        }
    }
    notes = ctx_.planNoteValueEdit(draftBaselineNotes(ctx_), valueRequest).notes;

    updateNoteBasedCorrectionPreview(notes, view);
    if (ctx_.invalidateLiveNotes) ctx_.invalidateLiveNotes(beforeNotes, notes, view.snapshot.get());

    if (!finalSample && ctx_.auditionNotePitch) {
        const int anchorIndex = state.noteDrag.anchorNoteIndex;
        if (anchorIndex >= 0 && anchorIndex < (int)notes.size()) {
            const auto& anchor = notes[(size_t)anchorIndex];
            const float targetHz = anchor.getAdjustedPitch();
            if (targetHz > 0.0f) {
                if (targetHz != state.noteDrag.lastAuditionTargetHz) {
                    state.noteDrag.lastAuditionTargetHz = targetHz;
                    ctx_.auditionNotePitch(anchor.startTime, anchor.endTime, targetHz);
                }
            } else {
                state.noteDrag.lastAuditionTargetHz = 0.0f;
            }
        }
    }
}

bool PianoRollToolHandler::endNotePitchDrag(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState();

    if (ctx_.stopNotePitchAudition)
        ctx_.stopNotePitchAudition();
    state.noteDrag.lastAuditionTargetHz = 0.0f;

    const bool modDrift = currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift;
    if (!modDrift && state.noteDrag.draggedNoteIndices.empty())
        return false;

    if (modDrift ? state.isModDriftDragging : state.noteDrag.isDraggingNotes) {
        // 音块无纵向位移时直接提交最后一次预览，避免先松 Alt 重新吸附。
        const PointerView view(ctx_);
        dragNotePitch(e, view, true);
        const auto baselineNotes = draftBaselineNotes(ctx_);
        // 显示可能已切回新快照；提交仍以原草稿和它的 revision 为准。
        const auto notes = workingDraftNotes(ctx_);
        const auto editRanges = noteDragEditRanges(notes);
        state.noteDrag.previewCurve.reset();

        bool committed = false;
        if (!editRanges.empty() && view.snapshot && view.snapshot->pitchCurve) {
            ctx_.setUndoDescription(currentTool_ == ToolId::PitchModulation ? LOC_RAW("Modulation depth")
                : currentTool_ == ToolId::PitchDrift ? LOC_RAW("Drift correction") : LOC_RAW("Move note"));
            committed = commitNoteBasedCorrection(ctx_, notes, editRanges);
        }

        // 先清草稿，再按拖拽中的全高范围擦除未提交的预览。
        ctx_.clearNoteDraft();
        if (!committed && ctx_.invalidateLiveNotes)
            ctx_.invalidateLiveNotes(baselineNotes, notes, view.snapshot.get());
    } else {
        ctx_.clearNoteDraft();
    }
    state.noteDrag.clear();
    state.isModDriftDragging = false;
    return true;
}

void PianoRollToolHandler::handlePitchToolMouseDown(const juce::MouseEvent& e, const PointerView& view)
{
    if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()))
        return;

    const auto& notes = committedNotes(ctx_);
    const auto sourceTime = view.editTimeAt(e.x);
    if (!sourceTime)
        return;

    const float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const int clickedNoteIndex = findNoteIndexAt(notes, *sourceTime, clickedPitch, 1.0f, view.mapper);
    if (clickedNoteIndex < 0)
        return;

    beginMouseParameterTargetChange();
    auto& noteSelection = ctx_.getState().noteSelection;
    const int noteCount = static_cast<int>(notes.size());
    if (noteSelection.isSelected(clickedNoteIndex)) {
        // 点击已选中音符：保留多选，准备批量拖拽
    } else {
        // 点击未选中音符或全选状态：单选该音符
        noteSelection.setSingle(clickedNoteIndex, noteCount);
        ctx_.getState().frameSelection.clear();
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    finishMouseParameterTargetChange();

    if (!noteSelection.isSelected(clickedNoteIndex))
        return;

    // PitchModulation / PitchDrift：记录拖拽起点，初始化选中音符索引
    if (currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift) {
        dragStartPos_ = e.position.toInt();
        beginNotePitchDrag(notes, clickedNoteIndex);
        return;
    }

    // Pitch Tool (F2×1)：启动 pitch drag
    beginNotePitchDrag(notes, clickedNoteIndex);
}

void PianoRollToolHandler::handlePitchToolMouseUp(const juce::MouseEvent& e)
{
    // 终止状态只有 endNotePitchDrag 一个所有者（含 noteDrag.clear 与 draft 清理）
    endNotePitchDrag(e);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::handlePitchToolDoubleClick(const juce::MouseEvent& e)
{
    const PointerView view(ctx_);
    const auto& notes = committedNotes(ctx_);
    const auto sourceTime = view.editTimeAt(e.x);
    if (!sourceTime)
        return;

    const float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const int clickedNoteIndex = findNoteIndexAt(notes, *sourceTime, clickedPitch, 1.0f, view.mapper);
    if (clickedNoteIndex < 0)
        return;

    // PitchModulation / PitchDrift 双击：切换 100% ↔ 0%
    if (currentTool_ == ToolId::PitchModulation || currentTool_ == ToolId::PitchDrift) {
        const auto& note = notes[static_cast<size_t>(clickedNoteIndex)];
        float currentVal = (currentTool_ == ToolId::PitchModulation)
            ? note.retuneSpeed
            : note.pitchDriftScale;
        float newVal = (currentVal > 0.5f) ? 0.0f : 1.0f;

        ctx_.beginNoteDraft();
        ContentNoteValueEdit edit;
        edit.kind = ContentNoteValueEdit::Kind::Parameters;
        edit.position = static_cast<std::size_t>(clickedNoteIndex);
        if (currentTool_ == ToolId::PitchModulation)
            edit.retuneSpeed = newVal;
        else
            edit.pitchDriftScale = newVal;
        ContentNoteValueEditRequest request;
        request.edits.push_back(std::move(edit));
        auto work = ctx_.planNoteValueEdit(notes, request).notes;
        ctx_.getNoteDraft().workingNotes = work;
        ctx_.setUndoDescription(currentTool_ == ToolId::PitchModulation
            ? LOC_RAW("Modulation depth")
            : LOC_RAW("Drift correction"));

        const auto f0tl = ctx_.getF0Timeline();
        // 音符派生的写区一律用帧体（两端 exclusiveFrameAt）。
        const F0FrameRange noteRange = noteFrameBody(note, f0tl);
        if (view.snapshot->pitchCurve != nullptr && !noteRange.isEmpty()) {
            commitNoteBasedCorrection(ctx_, work, {noteRange});
        } else {
            ctx_.clearNoteDraft();
        }
        return;
    }

    // Pitch Tool (F2×1) 双击：按 Pitch Grid 模式吸附（与拖拽吸附同一三态语义）
    // NoSnap：不吸附；Chromatic：吸附到最近半音；KeyScale：吸附到活动音阶（无配置时按半音）
    const auto activeScale = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;
    const ScaleSnapConfig snap = pitchGridMode_ == PitchGridMode::KeyScale
        ? activeScale.value_or(ScaleSnapConfig{})
        : ScaleSnapConfig{};
    // Double click must keep the box selection, including Ctrl+A. Quantize
    // each displayed note independently without resetting its other parameters.
    auto targets = collectSelectedNoteIndices(notes);
    if (!ctx_.getState().noteSelection.isSelected(clickedNoteIndex)) targets = {clickedNoteIndex};
    if (ctx_.applyAutoSnap) {
        std::vector<size_t> positions(targets.begin(),targets.end());
        ctx_.applyAutoSnap(*view.snapshot,positions,snap,LOC_RAW("Pitch snap"));
    }
}

void PianoRollToolHandler::handleVolumeEnvelopeToolMouseDown(const juce::MouseEvent& e, const PointerView& view)
{
    if (!AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme()))
        return;

    const auto& notes = committedNotes(ctx_);
    const auto sourceTime = view.editTimeAt(e.x);
    if (!sourceTime)
        return;

    const float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const int clickedNoteIndex = findNoteIndexAt(notes, *sourceTime, clickedPitch, 1.0f, view.mapper);
    if (clickedNoteIndex < 0)
        return;

    beginMouseParameterTargetChange();
    auto& state = ctx_.getState();
    if (!state.noteSelection.isSelected(clickedNoteIndex)) {
        state.noteSelection.setSingle(clickedNoteIndex, static_cast<int>(notes.size()));
        state.frameSelection.clear();
    }

    state.isVolumeDragging = true;
    volumeDragBaselineEnvelope_ = view.snapshot->volumeEnvelope;
    const auto& focus = notes[static_cast<size_t>(clickedNoteIndex)];
    state.volumePreviewPosition=e.getPosition();
    state.volumePreviewStartDb = noteRegionGainDb(volumeDragBaselineEnvelope_,focus);
    state.volumePreviewDeltaDb = 0.f;
    volumeDragSelectedIndices_ = collectSelectedNoteIndices(notes);
    volumeDragExpectedNotesRevision_ = ctx_.getNotesRevision();
    state.volumePreviewEnvelope = volumeDragBaselineEnvelope_;
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

AutomationLane PianoRollToolHandler::buildVolumeEnvelopeDragPreview(const std::vector<Note>& notes,
                                                                     float deltaGainDb)
{
    // 预览与 mouseUp 事务共用同一纯函数：基准恒为拖拽起始 baseline，
    // 重叠选中音符按选择顺序 setRegionGain，保证预览 == 最终提交结果。
    return applyVolumeEnvelopeRegionDelta(
        volumeDragBaselineEnvelope_, notes, volumeDragSelectedIndices_, deltaGainDb);
}

void PianoRollToolHandler::handleVolumeEnvelopeToolDrag(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState();
    if (!state.isVolumeDragging)
        return;

    const float dbPerPixel = e.mods.isShiftDown() ? 0.015f : 0.06f;
    const float deltaGainDb = static_cast<float>(dragStartPos_.y - e.y) * dbPerPixel;
    state.volumePreviewPosition=e.getPosition();
    state.volumePreviewDeltaDb = deltaGainDb;  // 新增：存储 dB 偏移
    const auto& notes = committedNotes(ctx_);
    state.volumePreviewEnvelope = buildVolumeEnvelopeDragPreview(notes, deltaGainDb);
    // blob 大小变化绘制在 content surface，需触发 rasterizeContent 重绘
    if (ctx_.invalidateLiveNotes) ctx_.invalidateLiveNotes(notes, notes, ctx_.getEditableContentSnapshot().get());
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::handleVolumeEnvelopeToolUp(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState();
    if (!state.isVolumeDragging)
        return;

    const float dbPerPixel = e.mods.isShiftDown() ? 0.015f : 0.06f;
    const float deltaGainDb = static_cast<float>(dragStartPos_.y - e.y) * dbPerPixel;

    const auto selectedIndices = std::move(volumeDragSelectedIndices_);
    state.volumePreviewEnvelope.clear();
    state.volumePreviewDeltaDb = 0.0f;
    if (std::abs(deltaGainDb) < 0.001f) {
        const auto& notes = committedNotes(ctx_);
        if (ctx_.invalidateLiveNotes)
            ctx_.invalidateLiveNotes(notes, notes, ctx_.getEditableContentSnapshot().get());
        state.isVolumeDragging = false;
        return;
    }

    state.isVolumeDragging = false;
    if (ctx_.editVolumeEnvelopeRegions)
        ctx_.editVolumeEnvelopeRegions(selectedIndices, volumeDragExpectedNotesRevision_,
                                       deltaGainDb, LOC(kToolVolumeEnvelope));
}

void PianoRollToolHandler::handleVolumeEnvelopeToolDoubleClick(const juce::MouseEvent& e)
{
    const PointerView view(ctx_);
    const auto sourceTime = view.xToSource(e.x);
    if (!sourceTime)
        return;

    const auto& notes = committedNotes(ctx_);
    const float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const int noteIndex = findNoteIndexAt(notes, *sourceTime, clickedPitch, 1.0f, view.mapper);
    if (noteIndex < 0)
        return;

    auto& state = ctx_.getState();
    state.isVolumeDragging = false;
    volumeDragSelectedIndices_.clear();
    state.volumePreviewEnvelope.clear();
    const auto before = beginParameterTargetChange();
    state.noteSelection.setSingle(noteIndex, static_cast<int>(notes.size()));
    state.frameSelection.clear();
    if (ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();

    if (ctx_.resetVolumeEnvelopeRegion)
        ctx_.resetVolumeEnvelopeRegion(noteIndex, ctx_.getNotesRevision(),
                                       LOC(kToolVolumeEnvelope));
    finishParameterTargetChange(before);
}

// Keyboard version of the Volume Envelope drag: every selected note keeps its own level
// and gets the same step, exactly like buildVolumeEnvelopeDragPreview.
void PianoRollToolHandler::adjustSelectedNotesVolumeByKeyboard(int direction, bool fine)
{
    const auto& notes = committedNotes(ctx_);
    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty()) {
        notifyKeyboardNote(notes.empty() ? KeyboardNoteEvent::NoNotes : KeyboardNoteEvent::NoSelection, notes, -1);
        return;
    }
    if (!ctx_.editVolumeEnvelopeRegions)
        return;

    // Same transaction as the mouse drag: every selected note keeps its own level and
    // gets the same step (1 dB, Alt 0.1 dB).
    const float step = static_cast<float>(direction) * (fine ? 0.1f : 1.0f);
    const auto result = ctx_.editVolumeEnvelopeRegions(selected, ctx_.getNotesRevision(), step,
                                                       LOC(kToolVolumeEnvelope));
    if (result.status == VolumeEnvelopeRegionEditStatus::StaleRevision
        || result.status == VolumeEnvelopeRegionEditStatus::Failed) {
        notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
        return;
    }
    // NoChange: at the limit; stay silent, as at list ends.
    if (result.status != VolumeEnvelopeRegionEditStatus::Applied)
        return;
    notifyKeyboardNote(KeyboardNoteEvent::VolumeChanged, committedNotes(ctx_), selected.front());
}

// Enter with the Volume Envelope tool, like its double-click: back to 0 dB.
void PianoRollToolHandler::resetSelectedNotesVolumeByKeyboard()
{
    const auto& notes = committedNotes(ctx_);
    const auto selected = collectSelectedNoteIndices(notes);
    if (selected.empty() || !ctx_.resetVolumeEnvelopeRegion)
        return;

    // The double-click resets one note; the keyboard resets each selected note the same way.
    // A note already at 0 dB gives NoChange and nothing is committed, but the level is still said.
    for (int index : selected) {
        const auto result = ctx_.resetVolumeEnvelopeRegion(index, ctx_.getNotesRevision(), LOC(kToolVolumeEnvelope));
        // After a failure the other indices may point at different notes: stop here.
        if (result.status == VolumeEnvelopeRegionEditStatus::StaleRevision
            || result.status == VolumeEnvelopeRegionEditStatus::Failed) {
            notifyKeyboardNote(KeyboardNoteEvent::EditFailed, committedNotes(ctx_), -1);
            return;
        }
    }
    notifyKeyboardNote(KeyboardNoteEvent::VolumeChanged, committedNotes(ctx_), selected.front());
}

void PianoRollToolHandler::updateScissorsPreview(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState();
    double newPreview = -1.0;
    const PointerView view(ctx_);
    syncManualPitchObjects(view);
    int manualObject = -1;
    const bool onManualObject = hitTestManualObjectBody(e, view, manualObject);
    if (const auto sourceTime = view.editTimeAt(e.x)) {
        // 分离线容差：鼠标在音符边界 ±kScissorsSeparatorTolerancePx 像素内
        // 不显示竖虚线，提示用户"此处可双击合并"。
        const auto tPlus = view.xToSource(e.x + kScissorsSeparatorTolerancePx);
        const double tolerance =
            tPlus ? std::abs(*tPlus - *sourceTime) : TimeCoordinate::kSecondsPerRenderSample;
        if (onManualObject) {
            newPreview = *sourceTime;
        } else {
            for (const auto& note : committedNotes(ctx_)) {
                // 音符内部且远离两端边界 → 显示切割线
                if (note.startTime + tolerance < *sourceTime
                    && *sourceTime < note.endTime - tolerance) {
                    newPreview = *sourceTime;
                    break;
                }
            }
        }
    }
    if (state.scissorsPreviewTime != newPreview) {
        state.scissorsPreviewTime = newPreview;
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    }
}

void PianoRollToolHandler::handleScissorsToolMouseDown(const juce::MouseEvent& e)
{
    // 切点以 mouseUp 时刻为准提交；此处只清除旧预览。
    ctx_.getState().scissorsPreviewTime = -1.0;
}

void PianoRollToolHandler::handleScissorsToolUp(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState();
    state.scissorsPreviewTime = -1.0;

    const PointerView view(ctx_);
    syncManualPitchObjects(view);
    const auto sourceTime = view.editTimeAt(e.x);
    if (!sourceTime)
        return;

    // AutoTune Scissors：优先切 Line / Curve 修正对象（切完成为两条独立对象）
    const bool dyne = AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());
    if (!dyne && trySplitManualObjectAt(e, view)) {
        if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
        scissorsLastClickTime_ = {};
        scissorsLastClickPos_ = {};
        return;
    }

    if (lineOnlyMode_) return;
    const double splitTime = *sourceTime;
    const auto tPlus = view.xToSource(e.x + kScissorsSeparatorTolerancePx);
    const double tolerance =
        tPlus ? std::abs(*tPlus - splitTime) : TimeCoordinate::kSecondsPerRenderSample;
    const auto beforeNotes = committedNotes(ctx_);

    // === 自定义双击合并检测（800ms / 30px） ===
    // 不依赖 JUCE mouseDoubleClick 回调，在每次 mouseUp 时独立检测，
    // 解决操作系统双击时间（~500ms）过短导致合并难以触发的问题。
    const auto now = std::chrono::steady_clock::now();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - scissorsLastClickTime_).count();
    const int dx = std::abs(e.x - scissorsLastClickPos_.x);
    const int dy = std::abs(e.y - scissorsLastClickPos_.y);
    const bool isSecondClick = dyne || (scissorsLastClickTime_.time_since_epoch().count() > 0)
                            && (elapsedMs < kScissorsDoubleClickMs)
                            && (dx <= kScissorsDoubleClickMaxDistPx)
                            && (dy <= kScissorsDoubleClickMaxDistPx);

    // 分离线区域单击无效；双击仍由合并规划器判定相邻音符。
    const bool onSeparator = std::any_of(beforeNotes.begin(), beforeNotes.end(), [&](const Note& note) {
        return std::abs(note.endTime - splitTime) < tolerance
            || std::abs(note.startTime - splitTime) < tolerance;
    });
    if (onSeparator && !isSecondClick) {
        scissorsLastClickTime_ = now;
        scissorsLastClickPos_ = e.getPosition();
        return;
    }

    // 双击未合并时仍按原切割规则处理，两种规划共享本次事件的 effective F0。
    const auto f0tl = ctx_.getF0Timeline();
    const auto effectiveF0 = loadEffectiveF0(view.snapshot.get(), f0tl);
    if (isSecondClick) {
        const auto merge = planScissorsMerge(beforeNotes, splitTime, tolerance, effectiveF0, f0tl);
        if (merge.mergeCount > 0) {
            const auto before = beginParameterTargetChange();
            if (ctx_.commitScissorsNotes(merge.afterNotes, LOC_RAW("Merge notes"))) {
                finishParameterTargetChange(before, true);
                if (ctx_.invalidateSelectionFeedback)
                    ctx_.invalidateSelectionFeedback();
                scissorsLastClickTime_ = {};
                scissorsLastClickPos_ = {};
                return;
            }
        }
        if (onSeparator) {
            scissorsLastClickTime_ = now;
            scissorsLastClickPos_ = e.getPosition();
            return;
        }
    }

    // 严格内部切割：切点时间竖线穿过的所有音符一律切割，与选中状态无关。
    const auto plan = planScissorsSplit(beforeNotes, splitTime, effectiveF0, f0tl);
    if (plan.cutCount == 0) {
        // 无音符可切割，记录本次点击供后续合并检测
        scissorsLastClickTime_ = now;
        scissorsLastClickPos_ = e.getPosition();
        return;
    }

    // 提交事务前交接旧参数目标；提交可能重排 notes 并清除旧选择。
    const auto before = beginParameterTargetChange();
    if (!ctx_.commitScissorsNotes(plan.afterNotes, LOC_RAW("Split note"))) {
        return;
    }

    // 记录本次点击的时间和位置，用于自定义双击合并检测
    scissorsLastClickTime_ = now;
    scissorsLastClickPos_ = e.getPosition();

    // 选中切割后的右侧段（最后一个被切割 note 的右段），避免下次拖拽同时移动两侧。
    if (plan.lastRightIndex >= 0
        && plan.lastRightIndex < static_cast<int>(plan.afterNotes.size())) {
        state.noteSelection.setSingle(plan.lastRightIndex,
                                      static_cast<int>(plan.afterNotes.size()));
    }
    finishParameterTargetChange(before, true);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();

    // 不切换工具 —— 保持 Scissors，与 Melodyne 一致。
}

std::vector<float> PianoRollToolHandler::loadEffectiveF0(const EditableContentSnapshot* contentSnapshot,
                                                          const F0Timeline& f0tl)
{
    if (!contentSnapshot || f0tl.isEmpty())
        return {};

    std::vector<float> effectiveF0(static_cast<size_t>(f0tl.endFrameExclusive()), 0.0f);
    contentSnapshot->forEachEffectiveF0Span(0, f0tl.endFrameExclusive(),
        [&](int frameIndex, const float* data, int length, float gain) {
            if (data == nullptr || frameIndex < 0)
                return;
            for (int i = 0; i < length; ++i) {
                const int idx = frameIndex + i;
                if (idx < static_cast<int>(effectiveF0.size()))
                    effectiveF0[static_cast<size_t>(idx)] = data[i] * gain;
            }
        });
    return effectiveF0;
}

void PianoRollToolHandler::handleDrawCurveUp(const juce::MouseEvent& e)
// 手绘曲线工具鼠标释放处理：将绘制的 F0 数据提交到音高修正链
{
    if (ctx_.getState().handDrawPendingDrag) {
        ctx_.getState().handDrawPendingDrag = false;
        return;
    }

    if (!ctx_.getState().drawing.isDrawingF0) {
        return;
    }
    const PointerView view(ctx_);
    const auto dirtyBefore = ctx_.getHandDrawPreviewBounds(view);
    handleDrawCurveTool(e, view);

    const auto& contentSnapshot = view.snapshot;
    auto& drawing = ctx_.getState().drawing;
    auto& handDrawBuffer = drawing.handDrawBuffer;
    if (contentSnapshot != nullptr && contentSnapshot->pitchCurve != nullptr
        && drawing.handDrawStartFrame >= 0
        && drawing.handDrawEndFrameExclusive > drawing.handDrawStartFrame
        && !handDrawBuffer.empty()) {
        const auto& originalF0 = contentSnapshot->pitchCurve->getOriginalF0();
        PitchCorrectionSegment::ParameterSnapshot snapshot;
        snapshot.retuneSpeed = ctx_.getRetuneSpeed();
        snapshot.vibratoDepth = ctx_.getVibratoDepth();
        snapshot.vibratoRate = ctx_.getVibratoRate();
        auto ops = planManualCorrectionOps(
            ctx_.getAudioEditingScheme(),
            originalF0,
            { drawing.handDrawStartFrame, drawing.handDrawEndFrameExclusive },
            [&](int frame) {
                if (lineOnlyMode_ && (frame < 0 || static_cast<size_t>(frame) >= originalF0.size()
                    || !validGraphF0(originalF0[static_cast<size_t>(frame)]))) return -1.0f;
                return frame >= 0 && frame < static_cast<int>(handDrawBuffer.size())
                    ? handDrawBuffer[static_cast<std::size_t>(frame)]
                    : -1.0f;
            },
            PitchCorrectionSegment::Source::HandDraw,
            snapshot);

        if (lineOnlyMode_) {
            // A stroke may cross an F0 dropout. Keep the visual connection with the
            // preceding piece, without sending synthetic pitch into the voice model.
            for (size_t i = 1; i < ops.size(); ++i) {
                const int left = ops[i-1].endFrameExclusive, right = ops[i].startFrame;
                if (right > left && ctx_.getF0Timeline().timeAtFrame(right)
                    - ctx_.getF0Timeline().timeAtFrame(left) <= 0.080001)
                    ops[i-1].brushGapAfter = right - left;
            }
        }
        if (!ops.empty()) {
            const int editedStartFrame = ops.front().startFrame;
            const int editedEndFrameExclusive = ops.back().endFrameExclusive;
            const auto edit = ctx_.editManualCorrection(
                std::move(ops), editedStartFrame, editedEndFrameExclusive - 1,
                LOC_RAW("Hand-drawn curve"));
            if (edit.status == ManualCorrectionEditStatus::Applied) {
                ctx_.notifyPitchCurveEdited(editedStartFrame, editedEndFrameExclusive - 1);
                if (!lineOnlyMode_) selectNotesForEditedFrameRange(ctx_, editedStartFrame, editedEndFrameExclusive);
                if (lineOnlyMode_ && edit.contentSnapshot && edit.contentSnapshot->pitchCurve) {
                    auto& state = ctx_.getState().manualPitchObjects;
                    const auto* curve = edit.contentSnapshot->pitchCurve.get();
                    const auto timeline = F0Timeline::forCurve(*curve);
                    OpenTune::syncManualPitchObjects(state, curve, timeline);
                    for (auto& obj : state.objects) {
                        const auto range = graphFrameRange(obj, timeline);
                        obj.selected = range.startFrame >= editedStartFrame && range.endFrameExclusive <= editedEndFrameExclusive;
                        obj.guideSelected = false;
                        obj.autoRanges.clear();
                    }
                    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
                }
            }
        }
    }


    drawing.isDrawingF0 = false;
    drawing.dirtyStartTime = -1.0;
    drawing.dirtyEndTime = -1.0;
    drawing.handDrawBuffer.clear();
    drawing.handDrawStartFrame = -1;
    drawing.handDrawEndFrameExclusive = -1;
    if (ctx_.invalidateInteractionPreview) ctx_.invalidateInteractionPreview(dirtyBefore.getUnion(ctx_.getHandDrawPreviewBounds(view)));
}

void PianoRollToolHandler::handleDrawNoteUp(const juce::MouseEvent& e)
// 绘制音符工具鼠标释放处理：完成音符绘制，分割重叠音符，应用最小时间
{
    auto& drawing = ctx_.getState().drawing;
    if (ctx_.getState().drawNoteToolPendingDrag) {
        // Capture stale preview bounds before clearing state
        juce::Rectangle<int> staleBounds;
        if (drawing.isDrawingNote && drawing.drawingNotePitch > 0.0f) {
            const PointerView view(ctx_);
            const auto& vm = view.mapper;
            int sx1 = view.sourceToX(drawing.drawingNoteStartTime);
            int sx2 = view.sourceToX(drawing.drawingNoteEndTime);
            if (sx1 > sx2) std::swap(sx1, sx2);
            float ps = vm.midiToY(vm.freqToMidi(drawing.drawingNotePitch)) - vm.midiToY(vm.freqToMidi(drawing.drawingNotePitch) + 1.0f);
            float y = ctx_.contentOriginY + vm.freqToY(drawing.drawingNotePitch) - ps * 0.5f;
            staleBounds = juce::Rectangle<int>(sx1, static_cast<int>(y), std::max(1, sx2 - sx1), static_cast<int>(std::ceil(ps))).expanded(2);
        }
        ctx_.getState().drawNoteToolPendingDrag = false;
        if (ctx_.invalidateInteractionPreview && !staleBounds.isEmpty())
            ctx_.invalidateInteractionPreview(staleBounds);
        return;
    }

    if (!drawing.isDrawingNote) {
        return;
    }

    drawing.isDrawingNote = false;

    const PointerView view(ctx_);
    // §8.5 — DrawNote release writes endTime in SOURCE time.
    const auto releaseTime = view.xToSource(e.x);
    if (!releaseTime)
        return;

    drawing.drawingNoteEndTime = *releaseTime;

    double startTime = drawing.drawingNoteStartTime;
    double endTime = *releaseTime;
    view.editRange(0.02).normalizeForCommit(startTime, endTime);

    // 提交规范化后的 source-time 音符范围。
    const DrawNoteEditInput input{
        startTime,
        endTime,
        drawing.drawingNotePitch,
        ctx_.getRetuneSpeed(),
        ctx_.getVibratoDepth(),
        ctx_.getVibratoRate()
    };
    const auto beforeNotes = std::vector<Note>(committedNotes(ctx_));
    const auto before = beginParameterTargetChange();
    const auto result = ctx_.commitDrawNote(
        input, ctx_.getNotesRevision(), LOC_RAW("Draw note"));

    int selectedNoteIndex = -1;
    if (result.status == DrawNoteCommitStatus::Applied && result.contentSnapshot != nullptr) {
        const double midTime = (startTime + endTime) / 2.0;
        selectedNoteIndex = findNoteIndexAt(
            result.contentSnapshot->notes, midTime, result.insertedNote.getAdjustedPitch(), 1.0f, view.mapper);
    }
    ctx_.applyDrawNoteResult(result, beforeNotes, selectedNoteIndex);
    if (result.status == DrawNoteCommitStatus::Applied)
        finishParameterTargetChange(before, true);
}

void PianoRollToolHandler::showToolContextMenu()
{
    ctx_.showToolSelectionMenu();
}

// ============================================================================
// AutoTune 手动式 Line / Curve 对象层（Arrow / Scissors / Line 工具）
// ============================================================================

void PianoRollToolHandler::markManualObjectsSyncedFromCurrentContent()
{
    // 本工具自己提交后：对象层（锚点、选中、剪刀切出来的对象）是权威状态，
    // 只把同步签名更新到最新内容快照，绝不再从修正段反推重建——
    // 反推会把整条线按音符/segment 重新拆碎，并丢掉剪刀切开的对象边界。
    auto& state = ctx_.getState().manualPitchObjects;
    const auto snapshot = ctx_.getEditableContentSnapshot
        ? ctx_.getEditableContentSnapshot() : nullptr;
    const PitchCurveSnapshot* curve = snapshot ? snapshot->pitchCurve.get() : nullptr;
    markManualPitchObjectsSynced(state, curve);
}

void PianoRollToolHandler::syncManualPitchObjects(const PointerView& view)
{
    if (!view.snapshot)
        return;
    auto& state = ctx_.getState().manualPitchObjects;
    const F0Timeline timeline = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    OpenTune::syncManualPitchObjects(state, view.snapshot->pitchCurve.get(), timeline);
}

namespace {
// Selection is represented as half-open source frame ranges. An empty selection
// means "all" for AUTO only. Glue never touches the entire clip implicitly.
std::vector<F0FrameRange> graphSelection(const ManualPitchObjectState& state, const F0Timeline& timeline)
{
    if (!state.timeRanges.empty()) return state.timeRanges;
    std::vector<F0FrameRange> ranges;
    for (const auto& obj : state.objects) {
        if (!obj.selected) continue;
        const auto span = graphFrameRange(obj, timeline);
        if (obj.autoRanges.empty()) ranges.push_back(span);
        else for (const auto& range : obj.autoRanges)
            ranges.push_back({std::max(span.startFrame, range.startFrame),
                              std::min(span.endFrameExclusive, range.endFrameExclusive)});
    }
    return mergeFrameRanges(std::move(ranges));
}

// Write a single editable curve across adjacent notes, including old optimisation
// fragments. Original silence stays silent. Never splice two independent blue guides.
std::vector<ManualCorrectionOp> contourEdits(const ManualPitchObjectState& state,
    const F0Timeline& tl,const PitchCurveSnapshot& curve,const std::vector<F0FrameRange>& ranges,
    const std::vector<float>& heard,const std::vector<float>& output)
{
    std::vector<ManualCorrectionOp> ops;
    size_t r=0;
    bool canJoin=false,changed=false;
    int lastSelectedEnd=-1;
    for (const auto& obj:state.objects) {
        const auto span=graphFrameRange(obj,tl);
        while (r<ranges.size() && ranges[r].endFrameExclusive<=span.startFrame) ++r;
        if (r==ranges.size()) break;
        if (ranges[r].startFrame>=span.endFrameExclusive) {canJoin=false;continue;}
        // Re-emit a partially selected manual object whole. The unselected samples
        // and their existing control points stay exactly where they were.
        for (size_t j=r;j<ranges.size() && ranges[j].startFrame<span.endFrameExclusive;++j) {
            int first=std::max(span.startFrame,ranges[j].startFrame);
            int last=std::min(span.endFrameExclusive,ranges[j].endFrameExclusive);
            if (last<=first) continue;
            if (obj.manual) {
                first=span.startFrame;
                last=span.endFrameExclusive;
            }
            const bool extend=canJoin && !obj.strengthAuthored && !ops.empty() &&
                ops.back().endFrameExclusive==first && ranges[j].startFrame<first;
            if (!extend) {
                // Use the brush's visual link for very short detector dropouts.
                // A rest or an erased region must remain a real gap.
                if (canJoin && lastSelectedEnd>=ranges[j].startFrame && !ops.empty()) {
                    auto& prior=ops.back();
                    int gap=first-prior.endFrameExclusive;
                    if (gap>0 && gap*tl.secondsPerFrame()<=.025 && prior.brushGapAfter==0 &&
                        std::none_of(curve.getErasedRanges().begin(),curve.getErasedRanges().end(),
                            [&](const auto& cut){return cut.startFrame<first && cut.endFrameExclusive>prior.endFrameExclusive;})) {
                        prior.brushGapAfter=gap;
                        changed=true;
                    }
                }
                auto& added=ops.emplace_back();
                added.startFrame=first;
                added.parameterSnapshot=obj.parameters;
                if (obj.strengthAuthored) added.source=PitchCorrectionSegment::Source::LineAnchor;
            } else changed=true;
            auto& op=ops.back();
            op.endFrameExclusive=last;
            op.brushGapAfter=last==span.endFrameExclusive ? obj.brushGapAfter:0;
            for (int i=first;i<last;++i) {
                const auto& p=obj.anchors[size_t(i-span.startFrame)];
                float value=output[i],base=value;
                if (obj.strengthAuthored) {
                    // A reference remains straight. Adjust the underlying curve in
                    // log pitch, respecting the user's existing blend and 100% lock.
                    float mix=std::clamp(obj.parameters.retuneSpeed,0.f,1.f);
                    base=p.baseline;
                    value=heard[i];
                    if (output[i]!=heard[i] && mix<1.f) {
                        float shift=std::log2(output[i]/heard[i])/std::max(.15f,1.f-mix);
                        base=std::clamp(base*std::exp2(shift),20.f,2000.f);
                        value=pitchTowardGuide(base,p.reference,mix);
                    }
                    op.referenceF0.push_back(p.reference);
                }
                if (!validGraphF0(value)) return {};
                changed|=value!=heard[i];
                op.f0Data.push_back(value);
                op.baseF0Data.push_back(base);
                if (p.interactive) op.controlFrames.push_back(i);
            }
            canJoin=!obj.strengthAuthored && !obj.cutAfter && last==span.endFrameExclusive;
            lastSelectedEnd=last;
            if (obj.manual) break;
        }
    }
    if (!changed) ops.clear();
    return ops;
}
}

#include "CoralNoteActions.inc"

bool PianoRollToolHandler::hasContourRange() const
{
    const auto& s=ctx_.getState().manualPitchObjects;
    return lineOnlyMode_ && s.rangeAnchor<0 && !s.timeRanges.empty() && !s.objects.empty()
        && !s.draggingBody && !s.draggingAnchor;
}

PianoRollToolHandler::GraphAutoResult PianoRollToolHandler::applyGraphAuto(float flat, float join)
{
    if (!lineOnlyMode_ || !ctx_.editManualCorrection) return GraphAutoResult::Failed;
    const PointerView view(ctx_);
    const auto snap = view.snapshot;
    const auto tl = ctx_.getF0Timeline();
    if (!snap || !snap->pitchCurve || tl.isEmpty()) return GraphAutoResult::Failed;
    syncManualPitchObjects(view);
    auto& state = ctx_.getState().manualPitchObjects;
    if (state.draggingBody || state.draggingAnchor || state.rangeAnchor >= 0) return GraphAutoResult::NoChange;
    const auto& curve = *snap->pitchCurve;
    const int count = tl.endFrameExclusive();
    const bool smooth = flat>=0.f;
    if (smooth && ((flat<=0.f && join<=0.f) || !hasContourRange())) return GraphAutoResult::NoChange;
    auto ranges = graphSelection(state, tl);
    if (ranges.empty()) {
        if (std::any_of(state.objects.begin(), state.objects.end(), [](const auto& obj){return obj.selected;}))
            return GraphAutoResult::NoChange;
        ranges.push_back({0, count});
    }
    const auto effective = loadEffectiveF0(snap.get(), tl);
    const auto scale = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;
    // Respect recognised boundaries. Fill uncovered passages from the effective
    // pitch track without replacing notes, topology, or the raw detector data.
    std::vector<int> owner(static_cast<size_t>(count), -1);
    int next = 0;
    const auto assign = [&](const std::vector<Note>& notes) {
        for (const auto& note : notes) {
            if (!note.isVoiced) continue;
            const auto span = noteFrameBody(note, tl);
            for (int i = std::max(0, span.startFrame); i < std::min(count, span.endFrameExclusive); ++i)
                if (owner[i] < 0) owner[i] = next;
            ++next;
        }
    };
    assign(snap->notes);
    if (std::find(owner.begin(), owner.end(), -1) != owner.end()) {
        NoteGeneratorParams params;
        params.policy.tailExtendMs = 0;
        params.policy.minDurationMs = 0;
        PitchCurveSnapshot current(effective, {}, {}, curve.getHopSize(), curve.getSampleRate(),
                                   0, {}, curve.getOriginSeconds());
        assign(NoteGenerator::generate(current, 0, count, params, smooth));
    }
    std::vector<ManualCorrectionOp> ops;
    if (smooth) {
        auto softened=effective;
        std::vector<bool> handDrawn(size_t(count),false);
        for (const auto& segment:curve.getCorrectionSegments()) {
            if (segment.source!=PitchCorrectionSegment::Source::HandDraw) continue;
            int l=std::max(0,segment.startFrame),r=std::min(count,segment.endFrame);
            if (l<r) std::fill(handDrawn.begin()+l,handDrawn.begin()+r,true);
        }
        auto activeScale=scale.value_or(ScaleSnapConfig{});
        std::vector<bool> hardCut(size_t(count),false);
        for (const auto& obj:state.objects) if (obj.cutAfter) {
            const int edge=graphFrameRange(obj,tl).endFrameExclusive;
            if (edge>0 && edge<count) hardCut[edge]=true;
        }
        for (auto range:ranges) {
            const int stop=std::min(count,range.endFrameExclusive);
            for (int a=std::max(0,range.startFrame);a<stop;) {
                if (!validGraphF0(effective[a])) {++a;continue;}
                int b=a+1;
                while (b<stop && !hardCut[b] && validGraphF0(effective[b])) ++b;
                softenContour(effective,owner,a,b,tl.secondsPerFrame(),flat,join,softened,activeScale,&handDrawn);
                a=b;
            }
        }
        ops=contourEdits(state,tl,curve,ranges,effective,softened);
    } else {
        size_t index = 0;
        std::vector<float> pitches;
        for (const auto& obj : state.objects) {
            const auto span = graphFrameRange(obj, tl);
            while (index < ranges.size() && ranges[index].endFrameExclusive <= span.startFrame) ++index;
            for (auto r = index; r < ranges.size() && ranges[r].startFrame < span.endFrameExclusive; ++r) {
                int begin = std::max(span.startFrame, ranges[r].startFrame);
                const int stop = std::min(span.endFrameExclusive, ranges[r].endFrameExclusive);
                while (begin < stop) {
                    if (!validGraphF0(effective[begin])) { ++begin; continue; }
                    int end = begin + 1;
                    while (end < stop && owner[end] == owner[begin] && validGraphF0(effective[end])) ++end;
                    pitches.assign(effective.begin() + begin, effective.begin() + end);
                    const auto mid = pitches.begin() + pitches.size()/2;
                    std::nth_element(pitches.begin(), mid, pitches.end());
                    float centre = *mid;
                    if (pitches.size() % 2 == 0) centre = std::sqrt(centre * *std::max_element(pitches.begin(), mid));
                    const float target = snapFrequencyToActiveScaleHz(centre, scale ? &*scale : nullptr);
                    // One constant shift per note preserves the original interval
                    // between any two samples, including vibrato and scoops.
                    float ratio = pitchTowardGuide(centre, target, .4f) / centre;
                    for (int i = begin; i < end; ++i) {
                        const auto& p = obj.anchors[i - span.startFrame];
                        for (float f : {effective[i], p.baseline, p.reference})
                            if (validGraphF0(f)) ratio = std::clamp(ratio, 20.f/f, 2000.f/f);
                    }
                    if (std::abs(ratio - 1.f) > 1.e-6f) {
                        ManualCorrectionOp op;
                        op.startFrame = begin;
                        op.endFrameExclusive = end;
                        op.parameterSnapshot = obj.parameters;
                        if (obj.strengthAuthored) op.source = PitchCorrectionSegment::Source::LineAnchor;
                        if (end == span.endFrameExclusive) op.brushGapAfter = obj.brushGapAfter;
                        for (int i = begin; i < end; ++i) {
                            const auto& p = obj.anchors[i - span.startFrame];
                            op.f0Data.push_back(effective[i] * ratio);
                            op.baseF0Data.push_back((obj.strengthAuthored ? p.baseline : effective[i]) * ratio);
                            if (obj.strengthAuthored) op.referenceF0.push_back(p.reference * ratio);
                            if (p.interactive && i > begin && i < end-1) op.controlFrames.push_back(i);
                        }
                        ops.push_back(std::move(op));
                    }
                    begin = end;
                }
            }
        }
    }
    if (ops.empty()) return GraphAutoResult::NoChange;
    const int first = ops.front().startFrame, last = ops.back().endFrameExclusive - 1;
    auto result = ctx_.editManualCorrection(std::move(ops), first, last, smooth ? juce::String::fromUTF8(LocalizationManager::getInstance().resolveLanguage()==Language::English?"Optimize pitch":"优化音准线") : LOC_RAW("AUTO 40%"));
    if (result.status != ManualCorrectionEditStatus::Applied) return GraphAutoResult::Failed;
    syncManualPitchObjects(PointerView(ctx_));
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(first, last);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return GraphAutoResult::Applied;
}

bool PianoRollToolHandler::canEditSelection(bool glue) const
{
    if (!lineOnlyMode_ || !ctx_.getF0Timeline) return false;
    const auto& state = ctx_.getState().manualPitchObjects;
    if (state.objects.empty()) return false;
    const auto tl = ctx_.getF0Timeline();
    if (tl.isEmpty()) return false;
    const auto ranges = graphSelection(state, tl);
    size_t index = 0;
    int lastEnd = -1;
    for (const auto& obj : state.objects) {
        const auto span = graphFrameRange(obj, tl);
        while (index < ranges.size() && ranges[index].endFrameExclusive <= span.startFrame) ++index;
        if (index == ranges.size()) break;
        const int start = ranges[index].startFrame;
        if (glue ? (lastEnd == span.startFrame && start < lastEnd)
                 : (obj.corrected && start < span.endFrameExclusive)) return true;
        lastEnd = span.endFrameExclusive;
    }
    return false;
}

bool PianoRollToolHandler::restoreGraphPitch()
{
    if (!lineOnlyMode_ || !ctx_.editManualCorrection) return false;
    const PointerView view(ctx_);
    if (!view.snapshot || !view.snapshot->pitchCurve) return false;
    syncManualPitchObjects(view);
    if (!canEditSelection(false)) return false;
    auto& graph = ctx_.getState().manualPitchObjects;
    const auto ranges = graphSelection(graph, ctx_.getF0Timeline());
    if (ranges.empty()) return false;
    std::vector<ManualCorrectionOp> ops;
    for (const auto& range : ranges) {
        ManualCorrectionOp op;
        op.startFrame = range.startFrame;
        op.endFrameExclusive = range.endFrameExclusive;
        op.clearRange = true;
        ops.push_back(std::move(op));
    }
    const int a = ranges.front().startFrame, b = ranges.back().endFrameExclusive - 1;
    const auto result = ctx_.editManualCorrection(std::move(ops), a, b, LOC(kRestorePitch));
    if (result.status != ManualCorrectionEditStatus::Applied) return false;
    for (auto& obj : graph.objects) obj.selected = obj.guideSelected = false;
    const auto updated = result.contentSnapshot ? result.contentSnapshot : ctx_.getEditableContentSnapshot();
    if (updated && updated->pitchCurve) {
        const auto* curve = updated->pitchCurve.get();
        graph.clearDrag();
        graph.clearBoxSelect();
        rebuildManualPitchObjects(graph, curve, F0Timeline::forCurve(*curve), ranges);
        markManualPitchObjectsSynced(graph, curve);
    }
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(a, b);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

bool PianoRollToolHandler::glueSelection()
{
    if (!lineOnlyMode_ || !ctx_.editManualCorrection) return false;
    const PointerView view(ctx_);
    const auto tl = ctx_.getF0Timeline();
    if (!view.snapshot || !view.snapshot->pitchCurve || tl.isEmpty()) return false;
    syncManualPitchObjects(view);
    auto& state = ctx_.getState().manualPitchObjects;
    const auto ranges = graphSelection(state, tl);
    if (ranges.empty() || state.draggingAnchor || state.draggingBody) return false;
    const auto effective = loadEffectiveF0(view.snapshot.get(), tl);
    std::vector<ManualCorrectionOp> ops;
    std::vector<F0FrameRange> joined;
    // Merge complete neighbouring pieces only when the selection straddles
    // their shared boundary. Never fill unvoiced frames or average a seam.
    size_t range = 0;
    size_t first = 0;
    for (size_t i = 1; i <= state.objects.size(); ++i) {
        const auto left = graphFrameRange(state.objects[i-1], tl);
        const int cut = left.endFrameExclusive;
        while (range < ranges.size() && ranges[range].endFrameExclusive <= cut) ++range;
        if (i < state.objects.size() && range < ranges.size() && ranges[range].startFrame < cut
            && graphFrameRange(state.objects[i], tl).startFrame == cut) continue;
        if (i - first > 1) {
            ManualCorrectionOp op;
            op.startFrame = graphFrameRange(state.objects[first], tl).startFrame;
            op.endFrameExclusive = cut;
            op.source = PitchCorrectionSegment::Source::HandDraw;
            op.f0Data.assign(effective.begin()+op.startFrame, effective.begin()+cut);
            if (!std::all_of(op.f0Data.begin(), op.f0Data.end(), validGraphF0)) return false;
            op.baseF0Data = op.f0Data;
            op.brushGapAfter = state.objects[i-1].brushGapAfter;
            for (size_t k = first; k < i; ++k) {
                if (state.objects[k].strengthAuthored) continue;
                for (const auto& p : state.objects[k].anchors)
                    if (p.interactive) op.controlFrames.push_back(tl.nearestFrameBoundary(p.time));
            }
            joined.push_back({op.startFrame, cut});
            ops.push_back(std::move(op));
        }
        first = i;
    }
    if (ops.empty()) return false;
    const int a = joined.front().startFrame, b = joined.back().endFrameExclusive - 1;
    auto result = ctx_.editManualCorrection(std::move(ops), a, b, LOC_RAW("Glue pitch curves"));
    if (result.status != ManualCorrectionEditStatus::Applied) return false;
    state.clearTimeSelection();
    syncManualPitchObjects(PointerView(ctx_));
    size_t j = 0;
    for (auto& obj : state.objects) {
        const auto span = graphFrameRange(obj, tl);
        while (j < joined.size() && joined[j].endFrameExclusive <= span.startFrame) ++j;
        obj.selected = j < joined.size() && span.startFrame == joined[j].startFrame
                       && span.endFrameExclusive == joined[j].endFrameExclusive;
        obj.guideSelected = false;
        obj.autoRanges.clear();
    }
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(a,b);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

bool PianoRollToolHandler::reapplyLineAnchorStrength(float strength)
{
    if (!ctx_.editManualCorrection)
        return false;
    const auto snapshot = ctx_.getEditableContentSnapshot
        ? ctx_.getEditableContentSnapshot() : nullptr;
    if (!snapshot || !snapshot->pitchCurve)
        return false;
    const auto& originalF0 = snapshot->pitchCurve->getOriginalF0();
    const F0Timeline f0tl = ctx_.getF0Timeline ? ctx_.getF0Timeline() : F0Timeline{};
    if (originalF0.empty() || f0tl.isEmpty())
        return false;

    auto& objectState = ctx_.getState().manualPitchObjects;
    OpenTune::syncManualPitchObjects(objectState, snapshot->pitchCurve.get(), f0tl);
    if (objectState.objects.empty() || objectState.draggingBody || objectState.draggingAnchor)
        return false;

    strength = std::clamp(strength, 0.f, 1.f);
    std::vector<ManualCorrectionOp> ops;
    int dirtyStart = std::numeric_limits<int>::max();
    int dirtyEndExclusive = 0;
    for (const auto& object : objectState.objects) {
        if (!object.hasSelectedGuide() || object.kind != ManualPitchObject::Kind::Line
            || object.anchors.empty())
            continue;
        // Applying preferences during load must not rewrite existing curves.
        if (std::abs(object.parameters.retuneSpeed - strength) < 1.0e-4f)
            continue;
        auto objectOps = planManualPitchObjectOps(
            object, originalF0, f0tl, ctx_.getAudioEditingScheme(), strength);
        for (auto& op : objectOps) {
            if (op.endFrameExclusive <= op.startFrame)
                continue;
            dirtyStart = std::min(dirtyStart, op.startFrame);
            dirtyEndExclusive = std::max(dirtyEndExclusive, op.endFrameExclusive);
            ops.push_back(std::move(op));
        }
    }
    if (ops.empty() || dirtyStart >= dirtyEndExclusive)
        return false;

    const auto edit = ctx_.editManualCorrection(
        std::move(ops), dirtyStart, dirtyEndExclusive - 1, LOC_RAW("Anchor strength"));
    if (edit.status != ManualCorrectionEditStatus::Applied)
        return false;
    // 对象层是权威状态：记住新的力度并更新同步签名，不重建。
    for (auto& object : objectState.objects) {
        if (object.hasSelectedGuide() && object.kind == ManualPitchObject::Kind::Line) {
            object.parameters.retuneSpeed = strength;
            for (auto& a : object.anchors)
                a.freq = pitchTowardGuide(a.baseline, a.reference, strength);
        }
    }
    markManualObjectsSyncedFromCurrentContent();
    if (ctx_.notifyPitchCurveEdited)
        ctx_.notifyPitchCurveEdited(dirtyStart, dirtyEndExclusive - 1);
    return true;
}

namespace {
// 幽灵锚点命中半径：显示与点击共用同一个“鼠标附近最近的一个锚点”，
// 相邻锚点很密时也不会同时亮起两个，始终只返回距离最近的那一个。
constexpr double kManualAnchorHitRadiusPx = 7.0;
constexpr double kManualObjectBodyHitRadiusPx = 10.0;
}

bool PianoRollToolHandler::hitTestManualAnchor(const juce::MouseEvent& e,
                                               const PointerView& view,
                                               int& objectId, int& anchorIndex) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return false;

    const auto& state = ctx_.getState().manualPitchObjects;
    double bestDistSq = kManualAnchorHitRadiusPx * kManualAnchorHitRadiusPx;
    int bestObject = -1;
    int bestAnchor = -1;
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) return false;
    for (const auto& object : state.objects) {
        if ((!lineOnlyMode_ && !object.manual)
            || object.anchors.size() < 2) continue;
        const int x0 = view.sourceToX(object.anchors.front().time), x1 = view.sourceToX(object.anchors.back().time);
        if (e.x < x0 - 8 || e.x > x1 + 8) continue;
        const double radius = std::clamp((x1 - x0) * 0.24, 2.0, kManualAnchorHitRadiusPx);
        for (int i = 0; i < static_cast<int>(object.anchors.size()); ++i) {
            if (!isInteractiveManualAnchor(object, i))
                continue;   // 自动重建的中间形状点不显示、不可抓：每条线只抓两端（和手放的锚点）
            const auto& anchor = object.anchors[static_cast<size_t>(i)];
            const float x = static_cast<float>(view.sourceToX(anchor.time));
            const float y = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(anchor.handlePitch());
            const double dx = static_cast<double>(e.x) - x;
            const double dy = static_cast<double>(e.y) - y;
            const double d2 = dx * dx + dy * dy;
            if (d2 < bestDistSq && d2 <= radius * radius) {
                bestDistSq = d2;
                bestObject = object.id;
                bestAnchor = i;
            }
        }
    }
    if (bestObject < 0)
        return false;
    objectId = bestObject;
    anchorIndex = bestAnchor;
    return true;
}

void PianoRollToolHandler::updateManualAnchorHover(const juce::MouseEvent& e,
                                                   const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    int bestObject = -1;
    int bestAnchor = -1;
    hitTestManualAnchor(e, view, bestObject, bestAnchor);
    const bool changed = bestObject != state.hoveredAnchorObjectId
        || bestAnchor != state.hoveredAnchorIndex;
    if (bestObject > 0) {
        state.hoverMousePos = e.getPosition().toFloat();
        state.hoverMouseValid = true;
        state.hoveredAnchorObjectId = bestObject;
        state.hoveredAnchorIndex = bestAnchor;
    } else if (state.hoveredAnchorIndex >= 0 || state.hoverMouseValid) {
        state.clearHover();
    }
    if (bestObject > 0 && state.hoverMouseValid)
        state.hoverMousePos = e.getPosition().toFloat();
    if (changed && ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
}

bool PianoRollToolHandler::hitTestManualObjectBody(const juce::MouseEvent& e,
                                                   const PointerView& view,
                                                   int& objectId, double* hitTime,
                                                   float* hitFreq, bool* hitGuide) const
{
    if (e.x < view.mapper.timeToX(view.projection.timelineStartSeconds)
        || e.x >= view.mapper.timeToX(view.projection.timelineEndSeconds())) return false;

    const auto& state = ctx_.getState().manualPitchObjects;
    constexpr double kBodyHitRadiusPx = kManualObjectBodyHitRadiusPx;
    double bestDist = kBodyHitRadiusPx;
    int bestObject = -1;
    double bestTime = 0.0;
    float bestFreq = 0.0f;
    if (AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme())) return false;
    for (const auto& object : state.objects) {
        if (!lineOnlyMode_ && !object.manual) continue;
        if (!object.anchors.empty() && (e.x < view.sourceToX(object.anchors.front().time) - 2
            || e.x > view.sourceToX(object.anchors.back().time) + 2)) continue;
        if (object.anchors.size() == 1) {
            const auto& sample = object.anchors.front();
            const double d = std::hypot(double(e.x - view.sourceToX(sample.time)),
                double(e.y - ctx_.contentOriginY) - view.mapper.freqToY(sample.freq));
            if (d < bestDist) {
                bestDist = d;
                bestObject = object.id;
                bestTime = sample.time;
                bestFreq = sample.freq;
                if (hitGuide) *hitGuide = false;
            }
            continue;
        }
        for (size_t i = 0; i + 1 < object.anchors.size(); ++i) {
            const auto& a = object.anchors[i];
            const auto& b = object.anchors[i + 1];
            const float ax = static_cast<float>(view.sourceToX(a.time));
            if (ax > e.x + kBodyHitRadiusPx) break;
            if (view.sourceToX(b.time) < e.x - kBodyHitRadiusPx) continue;
            const auto test = [&](float fa, float fb, bool guide) {
                const float ay = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(fa);
                const float bx = static_cast<float>(view.sourceToX(b.time));
                const float by = static_cast<float>(ctx_.contentOriginY) + view.mapper.freqToY(fb);
                const float vx = bx - ax;
                const float vy = by - ay;
                const float wx = static_cast<float>(e.x) - ax;
                const float wy = static_cast<float>(e.y) - ay;
                const float len2 = vx * vx + vy * vy;
                const float t = len2 > 1.0e-6f
                    ? std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f)
                    : 0.0f;
                const float px = ax + vx * t;
                const float py = ay + vy * t;
                const double dx = static_cast<double>(e.x) - px;
                const double dy = static_cast<double>(e.y) - py;
                const double dist = std::sqrt(dx * dx + dy * dy);
                if (dist < bestDist || (guide && dist == bestDist)) {
                    bestDist = dist;
                    if (hitGuide) *hitGuide = guide;
                    bestObject = object.id;
                    bestTime = a.time + (b.time - a.time) * t;
                    bestFreq = interpolateLogF0(fa, fb, t);
                }
            };
            test(a.freq, b.freq, false);
            if (object.strengthAuthored) test(a.reference, b.reference, true);
        }
    }
    if (bestObject < 0)
        return false;
    objectId = bestObject;
    if (hitTime) *hitTime = bestTime;
    if (hitFreq) *hitFreq = bestFreq;
    return true;
}

bool PianoRollToolHandler::commitManualObjectEdit(const std::vector<int>& objectIds,
                                                  bool preserveOutput,
                                                  const juce::String& description,
                                                  const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!view.snapshot || !view.snapshot->pitchCurve || objectIds.empty())
        return false;
    const auto& originalF0 = view.snapshot->pitchCurve->getOriginalF0();
    const F0Timeline f0tl = ctx_.getF0Timeline();
    if (originalF0.empty() || f0tl.isEmpty())
        return false;

    int dirtyStart = std::numeric_limits<int>::max();
    int dirtyEndExclusive = 0;
    // All graph edits are vertical. Each op replaces just its own half-open
    // interval, never the bounding box around a disjoint selection.
    std::vector<ManualCorrectionOp> ops;
    for (int id : objectIds) {
        const auto* obj = findManualPitchObject(state, id);
        if (!obj) return false;
        const float speed = obj->strengthAuthored ? obj->parameters.retuneSpeed : currentLineAnchorStrength();
        auto pieces = planManualPitchObjectOps(*obj, originalF0, f0tl, ctx_.getAudioEditingScheme(), speed);
        if (pieces.empty()) return false;
        for (auto& op : pieces) {
            if (preserveOutput) {
                for (const auto& seg : view.snapshot->pitchCurve->getCorrectionSegments()) {
                    const int a = std::max(op.startFrame, seg.startFrame);
                    const int b = std::min(op.endFrameExclusive, seg.endFrame);
                    if (a < b && static_cast<size_t>(b - seg.startFrame) <= seg.f0Data.size())
                        std::copy_n(seg.f0Data.begin() + (a - seg.startFrame), b - a,
                                    op.f0Data.begin() + (a - op.startFrame));
                }
            }
            dirtyStart = std::min(dirtyStart, op.startFrame);
            dirtyEndExclusive = std::max(dirtyEndExclusive, op.endFrameExclusive);
            ops.push_back(std::move(op));
        }
    }
    if (ops.empty() || !ctx_.editManualCorrection) return false;
    const auto edit = ctx_.editManualCorrection(std::move(ops), dirtyStart, dirtyEndExclusive - 1, description);
    if (edit.status != ManualCorrectionEditStatus::Applied) return false;
    for (int id : objectIds) {
        if (auto* obj = findManualPitchObject(state, id)) {
            obj->corrected = true;
            obj->manual = true;
            if (!obj->strengthAuthored && obj->kind == ManualPitchObject::Kind::Line) {
                obj->strengthAuthored = true;
                obj->parameters.retuneSpeed = currentLineAnchorStrength();
            }
        }
    }
    markManualObjectsSyncedFromCurrentContent();
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited)
        ctx_.notifyPitchCurveEdited(dirtyStart, dirtyEndExclusive - 1);
    return true;
}

bool PianoRollToolHandler::clearSelectedGraphCorrections(const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    const auto timeline = ctx_.getF0Timeline();
    std::vector<ManualCorrectionOp> ops;
    for (const auto& obj : state.objects) {
        if (!obj.selected || !obj.corrected) continue;
        ManualCorrectionOp op;
        if (!manualObjectFrameBounds(obj, timeline, op.startFrame, op.endFrameExclusive)) continue;
        if (obj.strengthAuthored) {
            // Remove the guide layer only. A second delete can reset the moved curve.
            for (const auto& a : obj.anchors) op.f0Data.push_back(a.baseline);
            op.baseF0Data = op.f0Data;
            op.brushGapAfter = obj.brushGapAfter;
            op.clearRange = std::equal(op.f0Data.begin(), op.f0Data.end(),
                view.snapshot->pitchCurve->getOriginalF0().begin() + op.startFrame);
        } else op.clearRange = true;
        ops.push_back(std::move(op));
    }
    if (ops.empty() || !ctx_.editManualCorrection || !view.snapshot) return false;
    const int a = ops.front().startFrame, b = ops.back().endFrameExclusive;
    const auto edit = ctx_.editManualCorrection(std::move(ops), a, b - 1, LOC_RAW("Reset pitch"));
    if (edit.status != ManualCorrectionEditStatus::Applied) return false;
    for (auto& obj : state.objects) obj.selected = false;
    syncManualPitchObjects(PointerView(ctx_));
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(a, b - 1);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

bool PianoRollToolHandler::setGraphHandle(int id, double time, bool enabled, const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    auto* obj = findManualPitchObject(state, id);
    if (!obj) return false;
    const auto timeline = ctx_.getF0Timeline();
    const int index = timeline.nearestFrameBoundary(time) - timeline.nearestFrameBoundary(obj->anchors.front().time);
    if (index <= 0 || index + 1 >= static_cast<int>(obj->anchors.size())) return false;
    auto& anchor = obj->anchors[static_cast<size_t>(index)];
    if (anchor.interactive == enabled) return false;
    const auto saved = obj->anchors;
    anchor.interactive = enabled;
    const bool straighten = obj->strengthAuthored && !enabled;
    if (straighten) {
        int left = index - 1, right = index + 1;
        while (!isInteractiveManualAnchor(*obj, left)) --left;
        while (!isInteractiveManualAnchor(*obj, right)) ++right;
        for (int j = left + 1; j < right; ++j) {
            auto& a = obj->anchors[static_cast<size_t>(j)];
            a.reference = interpolateLogF0(saved[left].reference, saved[right].reference,
                                             float(j - left) / float(right - left));
            a.freq = pitchTowardGuide(a.baseline, a.reference, obj->parameters.retuneSpeed);
        }
    }
    if (obj->manual && !commitManualObjectEdit({id}, !straighten, LOC_RAW("Edit pitch handle"), view)) {
        obj->anchors = saved;
        return false;
    }
    for (auto& item : state.objects) item.selected = item.id == id;
    obj->guideSelected = obj->strengthAuthored;
    obj->autoRanges.clear();
    state.clearHover();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

bool PianoRollToolHandler::handleManualObjectSelectMouseDown(const juce::MouseEvent& e,
                                                             const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    syncManualPitchObjects(view);
    const bool cmdOrCtrl = e.mods.isCommandDown() || e.mods.isCtrlDown();
    const bool allowBox = lineOnlyMode_ && !AudioEditingScheme::usesNotesPrimaryScheme(ctx_.getAudioEditingScheme());

    int anchorObject = -1, anchorIndex = -1;
    const bool hitAnchor = hitTestManualAnchor(e, view, anchorObject, anchorIndex);
    int bodyObject = -1;
    double bodyTime = 0.0;
    float bodyFreq = 0.0f;
    bool guide = false;
    const bool hitBody = hitTestManualObjectBody(e, view, bodyObject, &bodyTime, &bodyFreq, &guide);

    if (e.getNumberOfClicks() >= 2) {
        if (hitAnchor) {
            if (const auto* obj = findManualPitchObject(state, anchorObject))
                setGraphHandle(anchorObject, obj->anchors[static_cast<size_t>(anchorIndex)].time, false, view);
            return true;
        }
        if (hitBody) {
            setGraphHandle(bodyObject, bodyTime, true, view);
            return true;
        }
    }

    if (hitAnchor) {
        if (auto* object = findManualPitchObject(state, anchorObject)) {
            if (!cmdOrCtrl) {
                for (auto& item : state.objects)
                    item.selected = (item.id == anchorObject);
            } else if (!object->selected) {
                object->selected = true;
            }
            state.clearDrag();
            object->guideSelected = object->strengthAuthored;
            object->autoRanges.clear();
            state.draggingAnchor = true;
            state.dragObjectId = anchorObject;
            state.dragAnchorIndex = anchorIndex;
            state.dragBaseline = state.objects;
            const float mouseFreq = view.mapper.yToFreq(
                static_cast<float>(e.y - ctx_.contentOriginY));
            state.dragStartMouseFreq = std::max(20.0f, mouseFreq);
            state.dragDirty = false;
            if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
            return true;
        }
    }

    if (hitBody) {
        auto* object = findManualPitchObject(state, bodyObject);
        if (!object)
            return false;
        if (!cmdOrCtrl && (!guide || !object->hasSelectedGuide())) {
            for (auto& item : state.objects) item.guideSelected = false;
        }
        object->autoRanges.clear();
        if (cmdOrCtrl) {
            object->selected = !object->selected || (guide && !object->guideSelected);
            if (!object->selected) {
                if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
                return true;
            }
        } else if (!object->selected) {
            for (auto& item : state.objects)
                item.selected = (item.id == bodyObject);
        }
        state.clearDrag();
        object->guideSelected = guide;
        state.draggingBody = true;
        state.dragObjectId = bodyObject;
        state.dragGuide = guide;
        state.dragBaseline = state.objects;
        const float mouseFreq = view.mapper.yToFreq(
            static_cast<float>(e.y - ctx_.contentOriginY));
        state.dragStartMouseFreq = std::max(20.0f, mouseFreq);
        state.dragDeltaSemitones = 0.0f;
        state.dragDirty = false;
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        return true;
    }

    if (allowBox) {
        if (!cmdOrCtrl) {
            for (auto& item : state.objects)
                item.selected = false;
        }
        state.clearDrag();
        state.boxSelecting = true;
        state.boxAdditive = cmdOrCtrl;
        state.boxStart = e.getPosition();
        state.boxCurrent = e.getPosition();
        if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
        return true;
    }

    // 非线模式：点空白只取消对象选择，让后续原有音符/F0 交互继续。
    bool anyChanged = false;
    for (auto& item : state.objects) {
        if (item.selected) {
            item.selected = false;
            anyChanged = true;
        }
    }
    if (anyChanged && ctx_.invalidateSelectionFeedback)
        ctx_.invalidateSelectionFeedback();
    return false;
}

void PianoRollToolHandler::dragManualObjectBody(const juce::MouseEvent& e,
                                                const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.draggingBody)
        return;
    const float curFreq = std::max(20.0f, view.mapper.yToFreq(
        static_cast<float>(e.y - ctx_.contentOriginY)));
    float deltaSemitones = 0.0f;
    if (state.dragStartMouseFreq > 0.0f && curFreq > 0.0f)
        deltaSemitones = 12.0f * std::log2(curFreq / state.dragStartMouseFreq);

    float ratio = std::pow(2.0f, deltaSemitones / 12.0f);
    for (const auto& obj : state.dragBaseline) {
        if (!obj.selected) continue;
        for (const auto& anchor : obj.anchors) {
            for (float f : {anchor.freq, anchor.baseline, anchor.reference})
                if (validGraphF0(f)) ratio = std::clamp(ratio, 20.0f / f, 2000.0f / f);
        }
    }
    deltaSemitones = 12.0f * std::log2(std::max(ratio, 1.0e-6f));

    const bool changed = std::abs(deltaSemitones - state.dragDeltaSemitones) > 1.0e-4f;
    if (!changed)
        return;
    state.dragDeltaSemitones = deltaSemitones;
    state.dragDirty = std::abs(deltaSemitones) > 1.0e-4f;

    for (size_t i = 0; i < state.objects.size(); ++i) {
        auto& obj = state.objects[i];
        if (!obj.selected) continue;
        const auto& base = state.dragBaseline[i];
        for (size_t k = 0; k < obj.anchors.size(); ++k)
            {
                auto& p = obj.anchors[k];
                p.freq = base.anchors[k].freq * ratio;
                p.baseline = base.anchors[k].baseline * ratio;
                p.reference = base.anchors[k].reference * ratio;
                if (state.dragGuide && obj.strengthAuthored) {
                    p.baseline = base.anchors[k].baseline;
                    p.freq = pitchTowardGuide(p.baseline, p.reference, obj.parameters.retuneSpeed);
                }
            }
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::finishManualObjectBodyDrag(const juce::MouseEvent& e,
                                                      const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.draggingBody)
        return;
    dragManualObjectBody(e, view);
    std::vector<int> selectedIds;
    for (const auto& obj : state.objects)
        if (obj.selected) selectedIds.push_back(obj.id);
    const bool dirty = state.dragDirty;
    if (dirty && !selectedIds.empty()) {
        if (!commitManualObjectEdit(selectedIds, false, LOC_RAW("Move line/curve"), view))
            state.objects = state.dragBaseline;
    } else {
        state.objects = state.dragBaseline;
    }
    state.clearDrag();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::dragManualObjectAnchor(const juce::MouseEvent& e,
                                                  const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.draggingAnchor)
        return;
    const ManualPitchObject* baselineObject = nullptr;
    for (const auto& item : state.dragBaseline) {
        if (item.id == state.dragObjectId) {
            baselineObject = &item;
            break;
        }
    }
    if (!baselineObject || state.dragAnchorIndex < 0
        || state.dragAnchorIndex >= static_cast<int>(baselineObject->anchors.size()))
        return;

    const int idx = state.dragAnchorIndex;
    const int count = static_cast<int>(baselineObject->anchors.size());
    const auto& baseAnchors = baselineObject->anchors;
    auto* object = findManualPitchObject(state, state.dragObjectId);
    if (!object || count < 2 || state.dragStartMouseFreq <= 0.0f) return;
    const float mouse = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const float base = baseAnchors[static_cast<size_t>(idx)].handlePitch();
    // Preserve the grab offset. A click near a handle must never retune it.
    float target = base * (mouse / state.dragStartMouseFreq);
    if (e.y == dragStartPos_.y) target = base;
    else if (e.mods.isShiftDown()) {
        const auto scale = ctx_.getActiveScaleSnap ? ctx_.getActiveScaleSnap() : std::nullopt;
        target = snapFrequencyToActiveScaleHz(target, scale ? &*scale : nullptr);
    }
    const float delta = 12.0f * std::log2(std::clamp(target, 20.0f, 2000.0f) / base);
    if (std::abs(state.dragDeltaSemitones - delta) < 1e-5f) return;
    state.dragDeltaSemitones = delta;
    state.dragDirty = std::abs(delta) > 1e-5f;
    // Explicit neighbouring handles pin the rest of the curve. Without any,
    // dragging either endpoint pivots around the opposite endpoint.
    int left = idx, right = idx;
    if (left > 0) do { --left; } while (!isInteractiveManualAnchor(*baselineObject, left));
    if (right + 1 < count) do { ++right; } while (!isInteractiveManualAnchor(*baselineObject, right));
    for (int i = left; i <= right; ++i) {
        const float weight = i == idx ? 1.f : i < idx
            ? static_cast<float>(i - left) / (idx - left)
            : static_cast<float>(right - i) / (right - idx);
        const auto k = static_cast<size_t>(i);
        auto& anchor = object->anchors[k];
        const float shifted = std::clamp(baseAnchors[k].handlePitch() * std::exp2(delta * weight / 12.f), 20.f, 2000.f);
        if (object->strengthAuthored) {
            anchor.reference = shifted;
            anchor.freq = pitchTowardGuide(anchor.baseline, shifted, object->parameters.retuneSpeed);
        } else anchor.freq = shifted;
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::finishManualObjectAnchorDrag(const juce::MouseEvent& e,
                                                        const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.draggingAnchor)
        return;
    dragManualObjectAnchor(e, view);
    const bool dirty = state.dragDirty;
    const int objectId = state.dragObjectId;
    if (dirty) {
        if (!commitManualObjectEdit({ objectId }, false, LOC_RAW("Move anchor"), view))
            state.objects = state.dragBaseline;
    } else {
        state.objects = state.dragBaseline;
    }
    state.clearDrag();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::updateTimeSelection(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (state.rangeAnchor < 0) return;
    const PointerView view(ctx_);
    const auto time = SelectionWindow(view).at(view, e.x);
    const auto timeline = ctx_.getF0Timeline();
    if (!time || timeline.isEmpty()) return;
    const int edge = timeline.nearestFrameBoundary(*time);
    state.timeRanges = state.rangeBase;
    if (edge != state.rangeAnchor) {
        state.timeRanges.push_back({std::min(edge, state.rangeAnchor), std::max(edge, state.rangeAnchor)});
        state.timeRanges = mergeFrameRanges(std::move(state.timeRanges));
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::updateManualBoxSelect(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.boxSelecting)
        return;
    state.boxCurrent = e.getPosition();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

void PianoRollToolHandler::finishManualBoxSelect(const juce::MouseEvent& e)
{
    auto& state = ctx_.getState().manualPitchObjects;
    if (!state.boxSelecting)
        return;
    state.boxCurrent = e.getPosition();
    const auto rect = juce::Rectangle<int>::leftTopRightBottom(
        std::min(state.boxStart.x, state.boxCurrent.x),
        std::min(state.boxStart.y, state.boxCurrent.y),
        std::max(state.boxStart.x, state.boxCurrent.x),
        std::max(state.boxStart.y, state.boxCurrent.y));
    const PointerView view(ctx_);
    const SelectionWindow window(view);
    if (rect.getWidth() > 2 || rect.getHeight() > 2) {
        for (auto& object : state.objects) {
            if (!state.boxAdditive || !object.selected) {
                object.selected = false;
                object.guideSelected = false;
                object.autoRanges.clear();
            }
            if (object.selected && object.autoRanges.empty()) continue;
            const auto timeline = ctx_.getF0Timeline();
            int first = -1, last = -1;
            bool hit = false;
            for (const auto& anchor : object.anchors) {
                const int x = view.sourceToX(anchor.time);
                if (!window.valid() || x < window.left || x >= window.right
                    || anchor.time < window.first || anchor.time >= window.last) continue;
                if (x < rect.getX()) continue;
                if (x > rect.getRight()) break;
                const auto inBox = [&](float freq) {
                    const int y = ctx_.contentOriginY + juce::roundToInt(view.mapper.freqToY(freq));
                    return y >= rect.getY() && y <= rect.getBottom();
                };
                if (!inBox(anchor.freq) && !(object.strengthAuthored && inBox(anchor.reference))) continue;
                last = timeline.nearestFrameBoundary(anchor.time);
                if (!hit) first = last;
                hit = true;
            }
            if (hit) {
                object.selected = true;
                object.autoRanges.push_back({first, last + 1});
                object.autoRanges = mergeFrameRanges(std::move(object.autoRanges));
            }
        }
    }
    state.clearBoxSelect();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
}

bool PianoRollToolHandler::trySplitManualObjectAt(const juce::MouseEvent& e,
                                                  const PointerView& view)
{
    auto& state = ctx_.getState().manualPitchObjects;
    syncManualPitchObjects(view);
    if (state.objects.empty())
        return false;
    int bodyObject = -1;
    double hitTime = 0.0;
    float hitFreq = 0.0f;
    if (!hitTestManualObjectBody(e, view, bodyObject, &hitTime, &hitFreq))
        return false;
    auto* object = findManualPitchObject(state, bodyObject);
    if (!object || object->anchors.size() < 2)
        return false;

    // Split between consecutive analysis frames without duplicating a sample.
    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty()) return false;
    const int cutFrame = f0tl.nearestFrameBoundary(hitTime);
    const int offset = cutFrame - f0tl.nearestFrameBoundary(object->anchors.front().time);
    if (offset < 2 || offset + 2 > static_cast<int>(object->anchors.size())) return false;
    auto backup = state.objects;
    const auto pos = static_cast<size_t>(object - state.objects.data());
    auto right = *object;
    right.id = state.nextId++;
    right.anchors.erase(right.anchors.begin(), right.anchors.begin() + offset);
    object->brushGapAfter = 0;
    object->cutAfter = true;
    object->anchors.resize(static_cast<size_t>(offset));
    const int leftId = object->id, rightId = right.id;
    for (auto& item : state.objects) item.selected = false;
    right.selected = true;
    right.guideSelected = false;
    right.autoRanges.clear();
    state.objects.insert(state.objects.begin() + pos + 1, std::move(right));
    if (state.objects[pos].manual && !commitManualObjectEdit({leftId, rightId}, true, LOC_RAW("Split pitch curve"), view)) {
        state.objects = std::move(backup);
        return false;
    }
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    state.clearHover();
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

bool PianoRollToolHandler::finishPendingLineObject(const PointerView& view)
{
    auto& drawing = ctx_.getState().drawing;
    auto& state = ctx_.getState().manualPitchObjects;
    const auto dirtyBefore = ctx_.getLineAnchorPreviewBounds(view);
    if (!drawing.isPlacingAnchors || drawing.pendingAnchors.size() < 2) {
        drawing.isPlacingAnchors = false;
        drawing.pendingAnchors.clear();
        if (ctx_.invalidateInteractionPreview)
            ctx_.invalidateInteractionPreview(dirtyBefore);
        return false;
    }
    std::vector<ManualPitchAnchor> inserted;
    inserted.reserve(drawing.pendingAnchors.size());
    for (const auto& anchor : drawing.pendingAnchors) {
        ManualPitchAnchor manualAnchor{ anchor.time, anchor.freq };
        manualAnchor.interactive = true;   // 用户亲手放下的点可抓
        inserted.push_back(manualAnchor);
    }
    std::sort(inserted.begin(), inserted.end(),
              [](const ManualPitchAnchor& a, const ManualPitchAnchor& b) {
                  return a.time < b.time;
              });

    drawing.isPlacingAnchors = false;
    drawing.pendingAnchors.clear();

    if (!view.snapshot || !view.snapshot->pitchCurve
        || inserted.size() < 2 || inserted.back().time - inserted.front().time < 1.0e-7) {
        if (ctx_.invalidateInteractionPreview)
            ctx_.invalidateInteractionPreview(dirtyBefore);
        return false;
    }

    // 对象层是权威状态：整个流程失败时恢复。
    ManualPitchObject line;
    line.parameters.vibratoDepth = ctx_.getVibratoDepth();
    line.parameters.vibratoRate = ctx_.getVibratoRate();
    const auto timeline = ctx_.getF0Timeline();
    if (timeline.isEmpty()) return false;
    for (auto a : inserted) {
        a.time = timeline.timeAtFrame(timeline.nearestFrameBoundary(a.time));
        if (!line.anchors.empty() && a.time == line.anchors.back().time)
            line.anchors.back() = a;
        else
            line.anchors.push_back(a);
    }
    if (line.anchors.size() < 2) return false;
    const auto effective = loadEffectiveF0(view.snapshot.get(), timeline);
    auto ops = planManualPitchObjectOps(line, view.snapshot->pitchCurve->getOriginalF0(),
        timeline, ctx_.getAudioEditingScheme(), currentLineAnchorStrength(), &effective);
    if (ctx_.invalidateInteractionPreview) ctx_.invalidateInteractionPreview(dirtyBefore);
    if (ops.empty() || !ctx_.editManualCorrection) return false;
    const int a = ops.front().startFrame, b = ops.back().endFrameExclusive;
    const auto result = ctx_.editManualCorrection(std::move(ops), a, b - 1, LOC_RAW("Line correction"));
    if (result.status != ManualCorrectionEditStatus::Applied) {
        for (const auto& p : inserted) drawing.pendingAnchors.push_back({p.time, p.freq});
        drawing.isPlacingAnchors = true;
        return false;
    }
    syncManualPitchObjects(PointerView(ctx_));
    for (auto& obj : state.objects) {
        obj.selected = obj.anchors.front().time >= timeline.timeAtFrame(a)
            && obj.anchors.back().time < timeline.timeAtFrame(b) && obj.strengthAuthored;
        obj.guideSelected = obj.selected;
        obj.autoRanges.clear();
    }
    if (ctx_.parameterTargetDidChange) ctx_.parameterTargetDidChange();
    if (ctx_.notifyPitchCurveEdited) ctx_.notifyPitchCurveEdited(a, b - 1);
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();
    return true;
}

void PianoRollToolHandler::handleLineAnchorMouseDown(const juce::MouseEvent& e, const PointerView& view)
// AutoTune Line Tool：多次点击连续落锚点，形成一整条 Line 折线对象。
// 双击 / 原地重点 / Esc 结束；Backspace 删除最后一个锚点。
{
    const auto clickTime = view.editTimeAt(e.x);
    if (!clickTime)
        return;
    const float clickFreq = std::max(
        20.0f,
        static_cast<float>(view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY))));
    if (!view.snapshot || !view.snapshot->pitchCurve) return;
    const auto& originalF0 = view.snapshot->pitchCurve->getOriginalF0();
    if (originalF0.empty()) return;
    const auto f0tl = ctx_.getF0Timeline();
    if (f0tl.isEmpty()) return;

    auto& drawing = ctx_.getState().drawing;
    drawing.lineAnchorShiftInvertSnap = e.mods.isShiftDown();
    drawing.lineAnchorAltHorizontal = e.mods.isAltDown();

    if (e.getNumberOfClicks() >= 2 && drawing.isPlacingAnchors) {
        finishPendingLineObject(view);
        return;
    }
    if (!drawing.isPlacingAnchors) {
        const float anchorFreq = snapLineAnchorFreq(clickFreq, e.mods.isShiftDown());
        drawing.isPlacingAnchors = true;
        drawing.pendingAnchors.clear();
        drawing.pendingAnchors.push_back(LineAnchor{ *clickTime, anchorFreq });
        drawing.currentMousePos = e.position;
        lineAnchorFirstClick_ = true;
        if (ctx_.invalidateInteractionPreview)
            ctx_.invalidateInteractionPreview(ctx_.getLineAnchorPreviewBounds(view));
        return;
    }

    // 鼠标还在最后一个锚点附近：忽略重复落点（双击由上面的双重点击分支结束整条线）
    if (f0tl.nearestFrameBoundary(*clickTime) == f0tl.nearestFrameBoundary(drawing.pendingAnchors.back().time))
        return;
    const bool hasPrevAnchor = !drawing.pendingAnchors.empty();
    float anchorFreq = snapLineAnchorFreq(clickFreq, e.mods.isShiftDown());
    if (hasPrevAnchor && e.mods.isAltDown())
        anchorFreq = drawing.pendingAnchors.back().freq;
    drawing.pendingAnchors.push_back(LineAnchor{ *clickTime, anchorFreq });
    drawing.currentMousePos = e.position;
    if (ctx_.invalidateInteractionPreview)
        ctx_.invalidateInteractionPreview(ctx_.getLineAnchorPreviewBounds(view));
}

void PianoRollToolHandler::finishLineAnchorDrag(const juce::MouseEvent& e, const PointerView& view)
{
    // AutoTune Line Tool 是逐次点击落点：mouseDown 已处理落点/结束，mouseUp 不提交。
    if (lineAnchorDragging_ && lineAnchorFirstClick_) {
        auto& drawing = ctx_.getState().drawing;
        if (drawing.pendingAnchors.size() == 1 && view.editTimeAt(e.x)) {
            const auto first = drawing.pendingAnchors.front();
            const float freq = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
            drawing.pendingAnchors.push_back({*view.editTimeAt(e.x), e.mods.isAltDown()
                ? first.freq : snapLineAnchorFreq(freq, e.mods.isShiftDown())});
            finishPendingLineObject(view);
        }
    }
    lineAnchorDragging_ = false;
    lineAnchorFirstClick_ = false;
}

void PianoRollToolHandler::updateLineAnchorPreview(const juce::MouseEvent& e)
{
    auto& drawing = ctx_.getState().drawing;
    if (!drawing.isPlacingAnchors) return;
    const PointerView view(ctx_);
    const auto dirtyBefore = ctx_.getLineAnchorPreviewBounds(view);
    drawing.currentMousePos = e.position;
    drawing.lineAnchorShiftInvertSnap = e.mods.isShiftDown();
    drawing.lineAnchorAltHorizontal = e.mods.isAltDown();
    if (ctx_.invalidateInteractionPreview)
        ctx_.invalidateInteractionPreview(dirtyBefore.getUnion(ctx_.getLineAnchorPreviewBounds(view)));
}

void PianoRollToolHandler::clearLineAnchorPreview(const PointerView& view)
{
    const auto dirtyBefore = ctx_.getLineAnchorPreviewBounds(view);
    ctx_.getState().drawing.isPlacingAnchors = false;
    ctx_.getState().drawing.pendingAnchors.clear();
    if (ctx_.invalidateInteractionPreview)
        ctx_.invalidateInteractionPreview(dirtyBefore.getUnion(ctx_.getLineAnchorPreviewBounds(view)));
}

int PianoRollToolHandler::findNoteIndexAt(const std::vector<Note>& notes,
                                          double time,
                                          float targetPitchHz,
                                          float pitchToleranceSemitones,
                                          const ViewMapper& mapper)
{
    const float targetMidi = mapper.freqToMidi(targetPitchHz);
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        const auto& note = notes[static_cast<size_t>(i)];
        if (time >= note.startTime && time < note.endTime) {
            const float adjustedPitch = note.getAdjustedPitch();
            const float noteMidi = mapper.freqToMidi(adjustedPitch);
            if (std::abs(noteMidi - targetMidi) <= pitchToleranceSemitones) {
                return i;
            }
        }
    }
    return -1;
}

std::vector<int> PianoRollToolHandler::collectSelectedNoteIndices(const std::vector<Note>& notes)
{
    auto& selection = ctx_.getState().noteSelection;
    selection.trimToNoteCount(static_cast<int>(notes.size()));
    return selection.selectedIndices;
}

void PianoRollToolHandler::deselectAllNotes()
{
    ctx_.getState().noteSelection.clear();
}

void PianoRollToolHandler::selectAllNotes(const std::vector<Note>& notes)
{
    ctx_.getState().noteSelection.selectAll(static_cast<int>(notes.size()));
}

int PianoRollToolHandler::findLastSelectedNoteIndex(const std::vector<Note>& notes)
{
    const auto selectedIndices = collectSelectedNoteIndices(notes);
    if (selectedIndices.empty()) {
        return -1;
    }

    int lastSelectedIndex = selectedIndices.front();
    for (int index : selectedIndices) {
        if (notes[static_cast<size_t>(index)].startTime > notes[static_cast<size_t>(lastSelectedIndex)].startTime) {
            lastSelectedIndex = index;
        }
    }
    return lastSelectedIndex;
}

void PianoRollToolHandler::selectNotesBetween(const std::vector<Note>& notes, int startIndex, int endIndex)
{
    ctx_.getState().noteSelection.selectRange(startIndex, endIndex, notes);
}

// ============================================================================
// F0 选择：帧段收集与连续段查找
//
// 有效性判定统一为 effective F0（data * gain > 0），与 hitTestF0Curve 一致。
// ============================================================================

void PianoRollToolHandler::collectF0StretchesInRange(const PointerView& view, const F0Timeline& f0tl,
                                                     double startTime, double endTime, FrameSelection& out)
{
    if (f0tl.isEmpty()) return;
    const SelectionWindow window(view);
    if (!window.valid()) return;
    startTime = std::max(window.first, startTime);
    endTime = std::min(window.last, endTime);
    if (endTime <= startTime) return;
    // 与 F0Timeline::rangeForTimes 一致的端点语义
    collectF0StretchesInFrames(*view.snapshot, std::max(f0tl.exclusiveFrameAt(window.first), f0tl.frameAtOrBefore(startTime)),
                               f0tl.exclusiveFrameAt(endTime), out);
}

void PianoRollToolHandler::collectF0StretchesInFrames(const EditableContentSnapshot& contentSnapshot,
                                                      int startFrame, int endFrameExclusive, FrameSelection& out)
{
    if (endFrameExclusive <= startFrame) return;

    contentSnapshot.forEachEffectiveF0Span(startFrame, endFrameExclusive,
        [&](int spanStart, const float* data, int length, float gain) {
            for (int i = 0; i < length; ++i) {
                if (data[i] * gain > 0.0f)
                    out.addRange(spanStart + i, spanStart + i + 1);
            }
        });
}

FrameSelection PianoRollToolHandler::collectSelectedFrameRanges(const EditableContentSnapshot* committed) const
{
    // 音符派生 + 显式帧选择合并的唯一出口（原 buildFrameSelectionForNotes 并入此处）；
    // F0 时间轴从传入 committed 快照自身构造，不混用 ctx_ 成员来源
    FrameSelection result;
    const auto& selectedIndices = ctx_.getState().noteSelection.selectedIndices;
    if (committed != nullptr && !selectedIndices.empty()
        && committed->pitchCurve != nullptr && committed->pitchCurve->size() > 0) {
        const F0Timeline f0tl = F0Timeline::forCurve(*committed->pitchCurve);
        if (!f0tl.isEmpty()) {
            constexpr int kGapMarginFrames = 10;   // 音符前后间隙上下文（帧）
            const auto& notes = committed->notes;
            for (int idx : selectedIndices) {
                if (idx < 0 || idx >= static_cast<int>(notes.size())) continue;
                const auto& note = notes[static_cast<size_t>(idx)];
                const auto range = f0tl.rangeForTimesWithMargin(note.startTime, note.endTime, kGapMarginFrames);
                collectF0StretchesInFrames(*committed, range.startFrame, range.endFrameExclusive, result);
            }
        }
    }
    result.merge(ctx_.getState().frameSelection);
    return result;
}

bool PianoRollToolHandler::findF0ContiguousStretch(const EditableContentSnapshot& contentSnapshot,
                                                   int frame, int& outStart, int& outEndExclusive)
{
    if (!contentSnapshot.pitchCurve || contentSnapshot.pitchCurve->isEmpty())
        return false;

    const int n = static_cast<int>(contentSnapshot.pitchCurve->size());
    if (frame < 0 || frame >= n) return false;

    // 一次遍历构建有效帧掩码，再向两侧扩展
    std::vector<char> effective(static_cast<size_t>(n), 0);
    contentSnapshot.forEachEffectiveF0Span(0, n,
        [&](int spanStart, const float* data, int length, float gain) {
            for (int i = 0; i < length; ++i) {
                const size_t f = static_cast<size_t>(spanStart + i);
                if (f < effective.size() && data[i] * gain > 0.0f)
                    effective[f] = 1;
            }
        });

    if (!effective[static_cast<size_t>(frame)]) return false;   // 中心帧必须有效

    outStart = frame;
    outEndExclusive = frame + 1;
    while (outStart > 0 && effective[static_cast<size_t>(outStart - 1)]) --outStart;
    while (outEndExclusive < n && effective[static_cast<size_t>(outEndExclusive)]) ++outEndExclusive;
    return true;
}

// ============================================================================
// vocal-time-stretch §8.4 — Time tool handlers
// ============================================================================

uint64_t PianoRollToolHandler::hitTestTimeGridHandle(const juce::MouseEvent& e, const PointerView& view)
{
    if (!view.timeMap) return 0;
    const auto* snap = view.timeMap->timeGrid;
    const auto& projection = view.projection;
    const auto& mapper = view.mapper;

    constexpr int kHitToleranceX = 5;  // pixels

    // Use uint64_t throughout; handle ids are stable opaque values.
    uint64_t closestId = 0;
    int closestDistance = std::numeric_limits<int>::max();
    for (const auto& h : snap->handles()) {
        if (h.isEndpoint()) continue;   // endpoints not selectable

        // output_seconds → timeline via projectContentTimeToTimeline → screen X via timeToX.
        // Uses the same active projection as drawTimeGridHandles for consistent hit-testing.
        const int handleX = mapper.timeToX(
            projection.projectContentTimeToTimeline(h.output_seconds));
        const int dx = std::abs(e.x - handleX);
        if (dx <= kHitToleranceX && dx < closestDistance) {
            closestId = h.id;
            closestDistance = dx;
        }
    }
    return closestId;
}

void PianoRollToolHandler::handleTimeToolMouseMove(const juce::MouseEvent& e)
{
    auto& tt = ctx_.getState().timeTool;
    const uint64_t prevHovered = tt.hoveredHandleId;
    const uint64_t hovered = hitTestTimeGridHandle(e, PointerView(ctx_));
    tt.hoveredHandleId = hovered;
    ctx_.setMouseCursor(hovered != 0 ? juce::MouseCursor::LeftRightResizeCursor
                                     : juce::MouseCursor::NormalCursor);
    if (prevHovered != hovered && ctx_.repaintTimeGridHandles)
        ctx_.repaintTimeGridHandles();
}

void PianoRollToolHandler::handleTimeToolMouseDown(const juce::MouseEvent& e, const PointerView& view)
{
    auto& tt = ctx_.getState().timeTool;
    const auto snap = view.snapshot ? view.snapshot->timeGrid : nullptr;
    const auto& mapper = view.mapper;
    const uint64_t hitId = hitTestTimeGridHandle(e, view);

    if (hitId == 0) {
        // Clicked empty space — seek playhead + clear selection.
        // §8.4: TimeTool 下主区空白点击现在也会重定位播放头，
        // 与标尺区点击行为一致，消除"点击无响应"的用户困惑。
        // §8.4 (bugfix): playhead seek must use TIMELINE time
        // (host-absolute), NOT content-local time.  As a general
        // rule, everything that's "seek/play/pause/transport" operates in
        // timeline time; everything that's "edit handle/grid" operates in
        // content-local output time.
        const double timelineTime = mapper.xToTime(e.x);
        if (timelineTime >= 0.0 && ctx_.notifyPlayheadChange) {
            ctx_.notifyPlayheadChange(timelineTime, true);
        }
        if (!e.mods.isShiftDown()) {
            if ((tt.selectedHandleId != 0 || !tt.additionalSelectedIds.empty())
                && ctx_.repaintTimeGridHandles) {
                ctx_.repaintTimeGridHandles();
            }
            tt.selectedHandleId = 0;
            tt.additionalSelectedIds.clear();
        }
        tt.isDraggingHandle = false;
        return;
    }

    // Found a handle — select + arm drag.
    const TimeHandle* hitHandle = nullptr;
    for (const auto& h : snap->handles()) {
        if (h.id == hitId) { hitHandle = &h; break; }
    }
    if (hitHandle == nullptr || hitHandle->isEndpoint()) return;

    // ⚡️ §8.4 — Shift+click toggles in additionalSelectedIds
    // (multi-select).  Bare click replaces the selection.
    if (e.mods.isShiftDown()) {
        if (tt.selectedHandleId == 0) {
            tt.selectedHandleId = hitId;
        } else if (hitId == tt.selectedHandleId) {
            // No-op: clicking primary selection again with Shift is
            // typically a no-op in DAW conventions (would otherwise demote
            // primary to secondary which is confusing).
        } else {
            // Toggle in additionalSelectedIds
            auto it = std::find(tt.additionalSelectedIds.begin(),
                                 tt.additionalSelectedIds.end(), hitId);
            if (it != tt.additionalSelectedIds.end()) {
                tt.additionalSelectedIds.erase(it);
            } else {
                tt.additionalSelectedIds.push_back(hitId);
            }
        }
    } else {
        tt.selectedHandleId = hitId;
        tt.additionalSelectedIds.clear();
    }

    // §8.4: 命中 handle 后先进入 pending 状态，
    // mouseDrag 越过阈值后才转为真正拖拽，防止轻微抖动触发 undo。
    tt.dragPending = true;
    tt.isDraggingHandle = false;
    tt.draggedHandleId = hitId;
    tt.dragSnapDisabled = e.mods.isAltDown();   // Alt disables clamp
    tt.dragOriginalSnapshot = snap;
    tt.dragWorkingSnapshot = snap;   // identity at drag start
    tt.dragStartOutputSeconds = hitHandle->output_seconds;
    tt.dragStartPixel = e.getPosition();

    if (ctx_.repaintTimeGridHandles) ctx_.repaintTimeGridHandles();
}

void PianoRollToolHandler::handleTimeToolMouseDrag(const juce::MouseEvent& e)
{
    auto& tt = ctx_.getState().timeTool;

    // §8.4: 检查 dragPending 阈值，
    // Time handles only move horizontally; use X-axis-only threshold so
    // vertical jitter does not start a drag that produces an identical output.
    if (tt.dragPending) {
        const int dx = std::abs(e.x - tt.dragStartPixel.x);
        constexpr int kHandleDragThreshold = 6;
        if (dx <= kHandleDragThreshold) {
            return;   // 尚未越过阈值，保持 pending
        }
        tt.dragPending = false;
        tt.isDraggingHandle = true;
    }

    if (!tt.isDraggingHandle || tt.dragOriginalSnapshot == nullptr) return;

    // pixel → timeline time → content-local output time
    const double timelineTime = ctx_.getViewMapper().xToTime(e.x);
    const auto projection = ctx_.getContentProjection();
    if (!projection.isValid()) return;
    const double newOutputTime = projection.projectTimelineTimeToContent(timelineTime);
    if (newOutputTime < 0.0) return;

    // A single release pin follows the same local limits as the note
    // edge. Preserve ordinary group, interior and free-handle dragging.
    if (tt.additionalSelectedIds.empty() && ctx_.getEditableContentSnapshot) {
        auto snapshot=ctx_.getEditableContentSnapshot();
        const auto& base=tt.dragOriginalSnapshot;
        if(snapshot && snapshot->timeGrid==base) {
            const auto& list=committedNotes(ctx_);
            auto map=[&](double x){return projection.projectContentTimeToTimeline(base->tauForward(x));};
            for(const auto& h:base->handles())if(h.id==tt.draggedHandleId){
                for(const auto& n:list)if(std::abs(n.endTime-h.source_seconds)<.010) {
                    std::vector<Syllable::Span> notes;
                    for(const auto& note:list)notes.push_back({map(note.startTime),map(note.endTime)});
                    const double end=map(h.source_seconds);
                    auto result=Syllable::plan(*snapshot,projection,base,
                        {{{map(n.startTime),end},0.,timelineTime-end}},notes,false,h.id);
                    if(auto next=result.render()){
                        tt.dragWorkingSnapshot=next;
                        if(ctx_.repaintTimeGridHandles)ctx_.repaintTimeGridHandles();
                    }
                    return;
                }
            }
        }
    }
    bool validationRejected = false;
    auto newSnap = planTimeGridDrag(
        tt.dragOriginalSnapshot,
        tt.draggedHandleId,
        tt.dragStartOutputSeconds,
        newOutputTime,
        tt.selectedHandleId,
        tt.additionalSelectedIds,
        tt.dragSnapDisabled,
        validationRejected);
    if (newSnap == nullptr) {
        if (validationRejected)
            AppLogger::warn("[TimeTool] makeFromHandles failed during drag (validation)");
        return;
    }

    tt.dragWorkingSnapshot = newSnap;
    if (ctx_.repaintTimeGridHandles) ctx_.repaintTimeGridHandles();
}

void PianoRollToolHandler::handleTimeToolMouseUp(const juce::MouseEvent& e)
{
    auto& tt = ctx_.getState().timeTool;

    // §8.4: 如果从未越过拖动阈值，仅保留 selection 不提交，
    if (tt.dragPending) {
        tt.dragPending = false;
        tt.dragOriginalSnapshot.reset();
        tt.dragWorkingSnapshot.reset();
        return;
    }

    if (!tt.isDraggingHandle) return;

    if (tt.dragWorkingSnapshot && ctx_.showTimingHint) {
        auto projection=ctx_.getContentProjection();
        if (projection.isValid()) {
            double target=projection.projectTimelineTimeToContent(ctx_.getViewMapper().xToTime(e.x));
            const auto& points=tt.dragWorkingSnapshot->handles();
            auto hit=std::find_if(points.begin(),points.end(),[&](const auto& h){return h.id==tt.draggedHandleId;});
            if(hit!=points.end() && target>hit->output_seconds+.012) {
                bool pin=std::any_of(hit+1,points.end(),[&](const auto& h){
                    return h.kind==HandleKind::UserAdded && h.output_seconds<target+.031;
                });
                const bool english=LocalizationManager::getInstance().resolveLanguage()==Language::English;
                ctx_.showTimingHint(juce::String::fromUTF8(pin?
                    (english?"Move the next pin first":"请先移动后面的定点"):
                    target>=projection.contentStartSeconds+projection.contentDurationSeconds-.031?
                    (english?"Extend the clip for more room":"尾部空间不足，请延长片段"):
                    (english?"Choose a closer end":"间距或伸缩受限，请缩短目标")));
            }
        }
    }
    if (tt.dragWorkingSnapshot != nullptr
        && tt.dragWorkingSnapshot != tt.dragOriginalSnapshot
        && ctx_.commitTimeGrid) {
        ctx_.commitTimeGrid(tt.dragWorkingSnapshot,
                            tt.dragOriginalSnapshot,
                            LOC_RAW("Drag time handle"));
    }

    tt.isDraggingHandle = false;
    tt.draggedHandleId = 0;
    tt.dragOriginalSnapshot.reset();
    tt.dragWorkingSnapshot.reset();
}

// ============================================================================
// §8.4 — Double-click to pin the nearest landmark or insert a manual pin.
// Alt-double-click retains its existing delete behavior.
// ============================================================================
void PianoRollToolHandler::handleTimeToolMouseDoubleClick(const juce::MouseEvent& e)
{
    if (!ctx_.getActiveContentTimeGrid || !ctx_.commitTimeGrid) return;
    auto snap = ctx_.getActiveContentTimeGrid();
    if (snap == nullptr) return;

    const double timelineTime = ctx_.getViewMapper().xToTime(e.x);
    const auto projection = ctx_.getContentProjection();
    if (!projection.isValid()) return;
    const double clickedTime = projection.projectTimelineTimeToContent(timelineTime);
    if (e.mods.isAltDown() && e.mods.isLeftButtonDown()) {
        auto& tt=ctx_.getState().timeTool;
        const auto hit=hitTestTimeGridHandle(e,PointerView(ctx_));
        if (!hit) return;
        tt.clear();
        tt.selectedHandleId=hit;
        handleTimeToolDeleteSelected();
        if (ctx_.repaintTimeGridHandles) ctx_.repaintTimeGridHandles();
        return;
    }
    auto hint = [this](const char* zh, const char* en) {
        if (ctx_.showTimingHint)
            ctx_.showTimingHint(juce::String::fromUTF8(
                LocalizationManager::getInstance().resolveLanguage() == Language::English ? en : zh));
    };
    auto id = hitTestTimeGridHandle(e, PointerView(ctx_));
    std::shared_ptr<const TimeGridSnapshot> after;
    if (id) {
        after = planTimeGridPin(snap, id);
        if (after == snap) {
            hint("此点已锁定", "Already pinned");
            return;
        }
        if (!after) {
            hint("间距不足，请换个点", "Too close. Choose another point");
            return;
        }
    } else {
        auto insert = planTimeGridInsert(snap, clickedTime);
        if (insert.status == TimeGridInsertStatus::SourceSpacing ||
            insert.status == TimeGridInsertStatus::OutputSpacing) {
            hint("间距不足，请双击已有点", "Too close. Double-click an existing point");
            return;
        }
        if (insert.status != TimeGridInsertStatus::Inserted) {
            hint("请在片段内部定点", "Choose a position inside the clip");
            return;
        }
        id = insert.insertedHandleId;
        after = insert.snapshot;
    }
    if (!ctx_.commitTimeGrid(after, snap, LOC_RAW("Insert time handle"))) {
        hint("未定点，请选择可编辑的目标轨", "Pin failed. Choose an editable target");
        return;
    }
    ctx_.getState().timeTool.selectedHandleId = id;
    hint("已锁定节奏点", "Timing point pinned");
}

// ============================================================================
// §8.4 — Delete key removes selected handle (non-endpoint only)
//
// Returns true when a handle was deleted (caller should not fall through to
// note-delete logic).  Returns false when nothing was selected or the only
// selected handle is an endpoint.
// ============================================================================
bool PianoRollToolHandler::handleTimeToolDeleteSelected()
{
    if (!ctx_.getActiveContentTimeGrid || !ctx_.commitTimeGrid) return false;
    auto& tt = ctx_.getState().timeTool;
    if (tt.selectedHandleId == 0) return false;

    auto snap = ctx_.getActiveContentTimeGrid();
    if (snap == nullptr) return false;

    auto deletion = planTimeGridDelete(snap, tt.selectedHandleId);
    if (deletion.status != TimeGridDeleteStatus::Deleted) {
        if (deletion.status == TimeGridDeleteStatus::NotFound
            || deletion.status == TimeGridDeleteStatus::Endpoint)
            AppLogger::log("[TimeTool] delete rejected: cannot delete endpoint or unknown handle");
        else if (deletion.status == TimeGridDeleteStatus::ValidationRejected)
            AppLogger::warn("[TimeTool] delete: makeFromHandles validation failed");
        return false;
    }

    if (!ctx_.commitTimeGrid(deletion.snapshot, snap, LOC_RAW("Delete time handle"))) return false;

    tt.selectedHandleId = 0;
    tt.hoveredHandleId  = 0;
    // commitTimeGrid already triggers cache dirty internally.
    return true;
}

// ============================================================================
// EQ Tool Handlers
// ============================================================================

void PianoRollToolHandler::handleEqToolMouseDown(const juce::MouseEvent& e, const PointerView& view)
{
    const auto& notes = committedNotes(ctx_);
    const auto sourceTime = view.editTimeAt(e.x);
    if (!sourceTime)
        return;

    const float clickedPitch = view.mapper.yToFreq(static_cast<float>(e.y - ctx_.contentOriginY));
    const int clickedNoteIndex = findNoteIndexAt(notes, *sourceTime, clickedPitch, 1.0f, view.mapper);
    if (clickedNoteIndex < 0)
        return;

    beginMouseParameterTargetChange();
    auto& noteSelection = ctx_.getState().noteSelection;
    const int noteCount = static_cast<int>(notes.size());
    if (noteSelection.isSelected(clickedNoteIndex)) {
        // 命中已选音符：保留组选中，并把该音符设为 anchor（add 内部维护 anchorIndex）
        noteSelection.add(clickedNoteIndex, noteCount);
    } else {
        noteSelection.setSingle(clickedNoteIndex, noteCount);
        ctx_.getState().frameSelection.clear();
    }
    if (ctx_.invalidateSelectionFeedback) ctx_.invalidateSelectionFeedback();

    // 记录 pending 主音符：不立即开弹窗，纯点击 mouseUp 时消费一次
    pendingEqPrimaryIndex_ = clickedNoteIndex;
}

void PianoRollToolHandler::handleEqToolMouseDrag(const juce::MouseEvent& e)
{
    // 仅音符点击手势进入，空区拖拽由 mouseDrag 直接处理。
    if (pendingEqPrimaryIndex_ < 0)
        return;

    const int dx = e.x - dragStartPos_.x;
    const int dy = e.y - dragStartPos_.y;
    const int threshold = PianoRollInteractionPolicy::kDragThresholdPx;
    if (dx * dx + dy * dy <= threshold * threshold)
        return;

    // 超过拖拽阈值：清 pending，从 dragStartPos_ 起严格框选
    pendingEqPrimaryIndex_ = -1;
    const PointerView view(ctx_);
    const auto startEvent = e.withNewPosition(dragStartPos_.toFloat());
    beginAreaSelection(startEvent, view);
    handleSelectDrag(e, view);
}

void PianoRollToolHandler::handleEqToolMouseUp()
{
    // 框选路径由 handleSelectUp 完成（isSelectingArea 时 mouseUp 先于 switch 返回），
    // 此处只处理纯点击：消费 pending 主音符打开 EQ 弹窗一次。
    if (pendingEqPrimaryIndex_ >= 0) {
        const int primaryIndex = pendingEqPrimaryIndex_;
        pendingEqPrimaryIndex_ = -1;
        ctx_.openEqPreview(primaryIndex);
    }
}

} // namespace OpenTune
