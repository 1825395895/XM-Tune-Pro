#pragma once



#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <tuple>
#include <vector>

#include "Content/ContentKey.h"
#include "PluginProcessor.h"
#include <set>
#include "Utils/AppPreferences.h"
#include "Utils/CursorTheme.h"
#include "Utils/ContentTimelineProjection.h"
#include "Utils/PitchShiftSettings.h"
#include "Utils/LocalizationManager.h"
#include "UI/ToolIds.h"
#include "UI/ParameterPanel.h"
#include "UI/PianoRollComponent.h"
#include "UI/MenuBarComponent.h"
#include "UI/TransportBarComponent.h"
#include "UI/TopBarComponent.h"
#include "Utils/TimelineDisplayMode.h"
#include "UI/OpenTuneLookAndFeel.h"
#include "UI/OpenTuneTooltipWindow.h"
#include "UI/AuroraLookAndFeel.h"
#include "UI/PressFeedback.h"
#include "UI/UIColors.h"
#include "UI/TimelineOverviewComponent.h"
#include "Editor/OnboardingOverlayComponent.h"
#include "Editor/AutoRenderOverlayComponent.h"
#include "../Editor/RenderBadgeComponent.h"

namespace OpenTune::PluginUI {

class OpenTuneAudioProcessorEditor : public juce::AudioProcessorEditor,
                                     public TimelineOverviewComponent::Listener,
                                     public ParameterPanel::Listener,
                                     public MenuBarComponent::Listener,
                                     public TransportBarComponent::Listener,
                                     public PianoRollComponent::Listener,
                                     public LanguageChangeListener,
                                     private juce::ListBoxModel,
                                     private juce::Timer
{
public:
    explicit OpenTuneAudioProcessorEditor(OpenTuneAudioProcessor& processor);
    ~OpenTuneAudioProcessorEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void mouseDown(const juce::MouseEvent& e) override;
    bool keyPressed(const juce::KeyPress& key) override;

    void parameterChanged(AudioEditingScheme::ParameterId id, float value) override;
    void noteSplitChanged(float value) override;
    // Accessibility: say what a knob change did, when it came from the keyboard.
    void announceParameterEdit(AudioEditingScheme::ParameterId id,
                               const AudioEditingScheme::ParameterEditResult& result);
    void toolSelected(int toolId) override;

    void importAudioRequested() override;
    void exportAudioRequested(MenuBarComponent::ExportType exportType) override;
    void openProjectRequested() override;
    void saveProjectRequested() override;
    void saveProjectAsRequested() override;
    void openRecentProjectRequested(const juce::File& file) override;
    void clearRecentProjectsRequested() override;
    void preferencesRequested() override;
    void helpRequested() override;
    void aboutRequested() override;
    void showWaveformToggled(bool shouldShow) override;
    void showPianoKeyboardToggled(bool shouldShow) override;
    void scaleAssistToggled(bool enabled) override;
    void pitchCenterLineToggled(bool enabled) override;
    void lineOnlyModeToggled(bool enabled) override;
    void snapToNoteToggled(bool enabled) override;
    void guideDefaultChanged(float strength) override;
    void noteNameModeChanged(NoteNameMode noteNameMode) override;
    void showUnvoicedFramesToggled(bool shouldShow) override;
    void themeChanged(ThemeId themeId) override;
    void undoRequested() override;
    void redoRequested() override;
    void mouseTrailThemeChanged(MouseTrailConfig::TrailTheme theme) override;
    void cursorStyleChanged(CursorStyleId style) override;
    void onboardingRequested() override;
    void languageChanged(Language newLanguage) override;
    void playRequested() override;
    void pauseRequested() override;
    void stopRequested() override;
    void loopToggled(bool enabled) override;
    void bpmChanged(double newBpm) override;
    void timeSignatureChanged(int numerator, int denominator) override;
    void scaleChanged(int rootNote, int scaleType) override;
    void viewToggled(bool workspaceView) override;
    void recordRequested() override;
    void externalEditRequested() override;
    void timelineDisplayModeChanged(TimelineDisplayMode mode) override;

    void playheadPositionChangeRequested(double timeSeconds) override;
    bool pointerShortcutRequested(KeyShortcutConfig::ShortcutId id) override;
    void autoTuneRequested() override;
    void pitchShiftRequested() override;
    void pitchCurveEdited(int startFrame, int endFrame) override;
    void currentToolChanged(ToolId tool) override;
    void parameterTargetWillChange(PianoRollComponent::Listener::ParameterTargetChangePolicy policy) override;
    void parameterTargetDidChange() override;

private:
    friend struct StudioEditorTest;
    struct PianoRollContentSync
    {
        std::vector<TimelineContentPlacement> placements;
        ContentKey activeContentKey;
        std::optional<PianoRollPlacementIdentity> activePlacementIdentity;
        double timelineViewStartSeconds = 0.0;
        double timelineViewEndSeconds = 0.0;
        bool isRegularVst3Capture = false;
        /** 本拍投影切换了活动内容（placement identity 变化）：ActiveContent 位的同拍来源。 */
        bool presentedIdentityChanged = false;

        std::shared_ptr<const EditableContentSnapshot> activeSnapshot;

        bool hasPlacements() const noexcept
        {
            return !placements.empty();
        }

        bool hasActiveContent() const noexcept
        {
            return activeContentKey.isValid();
        }
    };

    void timerCallback() override;
    // 编辑器自有离散状态置脏（与 processor 侧 EditorDiscrete 同一形状，心跳合并消费）：
    // 活动内容切换（事件路径）。
    void markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete state) noexcept
    {
        editorLocalDiscreteDirty_.fetch_or(static_cast<std::uint32_t>(state),
                                           std::memory_order_relaxed);
    }
    // 离散消费点。
    void updateRenderBadgeFromDiscreteState();
    void updateCapturePresentationFromDiscreteState();

    // 心跳每拍只按连续 position 从缓存选活动 segment（F1：稳态零离散查询）。
    void refreshCaptureProjectionCache();
    // Host transport metadata (BPM / time signature) UI application; called
    // from the heartbeat when the processor's RT-safe generation counter moved.
    void syncHostTransportMetadata();
    uint32_t lastHostMetadataGeneration_ = 0;
    // Onboarding is started on demand from state-change hooks (visibility,
    // resize, F0 overlay release) instead of polling in the heartbeat.
    void maybeStartOnboarding();
    // §7.3：心跳对比 Processor uiZoom（唯一真相），不同则重设 transform 与 resize limits。
    void applyUiZoomIfNeeded();
    void overviewNavigateRequested(double visibleStartSeconds,
                                   double pixelsPerSecond) override;
    void syncSharedAppPreferences();
    void applyThemeToEditor(ThemeId themeId);
    ContentKey resolveCurrentContentKey();
    PianoRollContentSync resolveCurrentContentSync();
    void syncPresentedContentRevisions(ContentKey key, const EditableContentSnapshot* snapshot);
    void showOriginalF0Failures(std::deque<OriginalF0FailureEvent> events);
    void syncParameterPanelFromSelection(bool forceClipParameterProjection = false);
    PianoRollContentSync syncContentProjectionToPianoRoll();
    void rememberPresentedPianoRollViewport();
    void showPreferencesDialog();
    bool handleEditorShortcut(const juce::KeyPress& key);

    OpenTuneAudioProcessor& processorRef_;

    std::shared_ptr<ContentEditCommands> contentCommands_;

    std::shared_ptr<ContentEditCommands> getContentCommandsShared() const { return contentCommands_; }

    AppPreferences& appPreferences_;

    std::shared_ptr<LocalizationManager::LanguageState> languageState_;
    LocalizationManager::ScopedLanguageBinding languageBinding_;
    ThemeId appliedThemeId_ = ThemeId::Aurora;
    Language appliedLanguage_ = Language::Chinese;

    OpenTuneLookAndFeel openTuneLookAndFeel_;
    AuroraLookAndFeel auroraLookAndFeel_;

    // 唯一 content root，承载全部主 UI；editor 本体绝不 transform（§7.3）。
    juce::Component contentRoot_;
    PressFeedback pressFeedback_;
    // 当前已应用值，int 百分比（默认 100）；唯一真相在 Processor（构造读取、心跳同步，§7.3）。
    int appliedUiZoomPercent_ = 100;
    juce::Point<int> lastSavedEditorSize_;
    bool editorSizePersistenceEnabled_ = false;

    MenuBarComponent menuBar_;
    TransportBarComponent transportBar_;
    TopBarComponent topBar_;
    ParameterPanel parameterPanel_;
    PianoRollComponent pianoRoll_;
    struct CoralWorkspace;
    std::shared_ptr<CoralWorkspace> coral_;
    juce::TextButton graphMode_{juce::String::fromUTF8("OpenTune  音准线")}, dyneMode_{juce::String::fromUTF8("OpenDyne  音块")};
    juce::ComboBox linkGroup_;
    using BackgroundId = std::pair<uint64_t,uint64_t>;
    struct StudioClip {
        juce::String name;
        std::shared_ptr<Vst3EditLink> peer;
        ContentKey key;
        ContentTimelineProjection projection{};
        uint64_t sequence=0;
        int hostOrder=0;
        bool armed=false,processing=false;
        BackgroundId id() const;
        BackgroundId track() const {return sequence ? BackgroundId{id().first,sequence}:id();}

    };
    std::vector<StudioClip> studioClips_;
    struct EdgeButton : juce::Button {
        EdgeButton():juce::Button("Tracks"){}
        void paintButton(juce::Graphics&,bool,bool) override;
    } edge_;
    struct TrackRow;
    struct StudioDesk;
    void layoutStudioExtras(juce::Rectangle<int>&);
    std::shared_ptr<StudioDesk> desk_;
    std::vector<BackgroundId> trackOrder_;
    std::set<BackgroundId> shownTracks_;
    int insertAt_=-1;
    juce::Component* refreshComponentForRow(int,bool,juce::Component*) override;
    bool currentTrack(BackgroundId id) const {
        return selectedRow_>=0 && size_t(selectedRow_)<studioClips_.size() && studioClips_[selectedRow_].track()==id;
    }
    void moveTrack(BackgroundId,int);
    void focusAt(double);
    juce::ListBox rows_;
    juce::Slider even_, legato_, pitchAmount_, timeAmount_;
    juce::Label evenLabel_, legatoLabel_, resultLabel_, tracksLabel_;
    // Cache only the edited layers, never the source audio. External edits invalidate each layer independently.
    struct ChoirBaseline {
        ContentKey key;
        BackgroundId reference{};
        std::shared_ptr<const PitchCurveSnapshot> pitch;
        std::weak_ptr<const PitchCurveSnapshot> appliedPitch;
        std::shared_ptr<const TimeGridSnapshot> timing;
        std::weak_ptr<const TimeGridSnapshot> appliedTiming;
        std::vector<std::tuple<double,double,double,double>> spans;
        uint64_t audioRevision=0;
    };
    std::map<BackgroundId,ChoirBaseline> choirBaselines_;
    juce::TextButton contour_, rhythm_, melody_, allTargets_, recordBank_;
    void toggleCaptureBank(std::optional<BackgroundId>);
    struct BatchRender {
        std::shared_ptr<Vst3EditLink> peer;
        ContentKey key;
        int group=0;
        bool timing=false;
        double fraction=0;
        uint64_t revision=0, timingRevision=0;
    };
    std::vector<BatchRender> batchRenders_;
    enum class BadgePhase { Hidden, Working, AwaitingQueue, Acknowledged, Terminal };
    BadgePhase badgePhase_=BadgePhase::Hidden;
    juce::String lastRenderFailure_;
    uint64_t badgeEpoch_=0, badgeRevision_=0, badgeTimingRevision_=0;
    double badgeFraction_=0;
    ContentKey badgeKey_{};
    double lastHeartbeatMs_=0;
    int selectedRow_=-1;
    std::set<BackgroundId> targets_;
    std::optional<BackgroundId> leader_;
    bool aligning_=false;
    int getNumRows() override;
    const StudioClip* rowAt(int) const;
    void paintListBoxItem(int,juce::Graphics&,int,int,bool) override;
    void listBoxItemClicked(int,const juce::MouseEvent&) override;
    void initChoir();
    void layoutChoir(juce::Rectangle<int>&,juce::Rectangle<int>);
    void updateChoir();
    void alignTracks(bool melody);
    void syncRows();
    std::map<ContentKey, std::shared_ptr<const EditableContentSnapshot>> referenceClips_;
    std::shared_ptr<Vst3EditLink> activePeer_;
    ContentKey pinnedClip_;
    unsigned studioTicks_ = 0;
    bool switchingClip_ = false;
    juce::int64 lastObservedProjectScale_ = 0;
    int studioGroup() const { return processorRef_.editLink->group.load(); }
    void setStudioTarget(const StudioClip&);
    void rebuildStudioList(std::vector<StudioClip> clips, int selected);
    void applyClipGain(float delta);
    void initStudioBar();
    TimelineOverviewComponent overviewStrip_;
    AutoRenderOverlayComponent autoRenderOverlay_;
    RenderBadgeComponent renderBadge_;
    std::unique_ptr<OnboardingOverlayComponent> onboardingOverlay_;
    OpenTuneTooltipWindow tooltipWindow_{ &contentRoot_, 460 };

    bool suppressScaleChangedCallback_ = false;
    // content detectedKey 的上次观察基线（content→UI 回显专用，与 UI 显示值分离：
    // 仅由 syncContentProjectionToPianoRoll 写入，手动设置未持久化时不被轮询回读覆盖）
    ContentKey lastResolvedScaleContentKey_{};
    int lastResolvedScaleRootNote_ = 0;
    int lastResolvedScaleType_ = 1;  // 1=Major
    double lastSyncedBpm_ = 120.0;
    int lastSyncedTimeSigNum_ = 4;
    int lastSyncedTimeSigDenom_ = 4;
    TimelineDisplayMode timelineDisplayMode_ = TimelineDisplayMode::Time;

    bool showingSingleNoteParams_{false};
    // Content whose analysis is shown in the Read progress overlay.
    ContentKey originalF0OverlayTargetContentKey_;
    // Accessibility: "Rendering done" is spoken only for renders at least this long.
    static constexpr juce::uint32 kRenderDoneSpeechMinMs = 1000;
    bool renderBadgeWasShown_ = false;
    int lastExternalEditAppliedCount_ = -1;
    double renderStartedMs_ = 0.0;
    // 编辑器自有离散位（与 processor 的 editorDiscreteDirty_ 同一消费形状）。
    std::atomic<std::uint32_t> editorLocalDiscreteDirty_{0};

    std::vector<TimelineContentPlacement> capturePlacements_;
    std::vector<std::shared_ptr<const EditableContentSnapshot>> capturePlacementSnapshots_;
    uint64_t captureActiveDisplaySegmentId_{0};
    double captureTimelineViewEndSeconds_{0.0};
    bool hasCaptureSession_{false};
    // 显示模式偏好 owner 代际：哨兵值让首拍读一次当前偏好。
    std::uint32_t lastSeenDisplayModeGeneration_{~0u};
    // Revisions last presented for the active content.
    ContentKey lastRevisionObservedContentKey_;
    std::optional<PianoRollPlacementIdentity> presentedPlacementIdentity_;
    uint64_t lastPianoRollNotesRevision_{0};
    uint64_t lastPianoRollTimeGridRevision_{0};
    uint64_t lastPianoRollPitchRevision_{0};
    // 30Hz 心跳的 edited content 缓存：仅 content identity、snapshot 指针、buffer
    // 或 sample rate 变化时才重建可变曲线并调用 setEditedContent，稳态 tick 不产生新曲线。
    ContentKey lastPianoRollContentKey_{};
    std::shared_ptr<const PitchCurveSnapshot> lastPianoRollCurve_;
    std::shared_ptr<const juce::AudioBuffer<float>> lastPianoRollBuffer_;
    int lastPianoRollSampleRate_{0};
    PitchShiftSettings lastPitchShiftIndicatorSettings_;

    // First-insert auto Read: run once for this view.

    static constexpr int TOP_BAR_HEIGHT = 88;
    static constexpr int PARAMETER_PANEL_WIDTH = 240;
    static constexpr int OVERVIEW_STRIP_HEIGHT = 60;
    static constexpr int kHeartbeatHz = 30;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenTuneAudioProcessorEditor)
};

} // namespace OpenTune::PluginUI
