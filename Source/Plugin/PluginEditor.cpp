#include "PluginEditor.h"
#include "../Utils/RenderTrace.h"
#include "Standalone/UI/FlatControls.h"
#include "ChoirAlignment.h"
#include "Content/DynePitchProjection.h"
#include "SyllableTiming.h"
#include "Standalone/UI/PianoRoll/PianoRollToolHandler.h"

#include <algorithm>
#include <cmath>

#include "Editor/ConfirmDialogContent.h"
#include "Editor/AboutDialogContent.h"
#include "Editor/Preferences/SharedPreferencePages.h"
#include "Editor/Preferences/TabbedPreferencesDialog.h"
#include "Editor/PitchShiftDialogContent.h"
#include "Plugin/Capture/CaptureSession.h"
#include "Utils/AppLogger.h"
#include "Utils/LocalizationManager.h"
#include "Utils/EditorUiSync.h"
#include "Utils/KeyShortcutConfig.h"
#include "Utils/ParameterPanelSync.h"
#include "Utils/PitchShiftEditAction.h"
#include "Utils/PitchShiftSettings.h"
#include "Utils/ScaleUiMapping.h"
#include "Utils/TimeCoordinate.h"
#include "UI/UiAssets.h"
#include "Utils/ScreenReaderAnnouncer.h"
#include "Utils/ContextMenuKey.h"

#include "Content/ContentKey.h"

namespace OpenTune::PluginUI {
static juce::String choirText(const char*);

namespace {

#if JucePlugin_Build_AU
constexpr const char* kHostPluginFormatName = "Audio Unit";
#else
constexpr const char* kHostPluginFormatName = "VST3";
#endif

// 100% 基线窗口尺寸（§4.4）：min 660×500，max 固定 3000×2000；默认值由 AppPreferences 提供。
// VST3 外层窗口归宿主，不按 display.userArea 夹紧（§5.2）。
constexpr int kBaseMinWidth = 660;
constexpr int kBaseMinHeight = 500;
constexpr int kMaxWindowWidth = 3000;
constexpr int kMaxWindowHeight = 2000;

void showHostManagedMessage(juce::Component* parent, const juce::String& title, const juce::String& detail)
{
    AppLogger::log(juce::String(kHostPluginFormatName) + "Editor: " + title + " requested, delegated to host DAW");
#if JucePlugin_Build_AU
    const auto prefix = "In " + juce::String(kHostPluginFormatName)
        + " mode this action is managed by your DAW.\n\n";
#else
    const auto prefix = LOC(kHostManagedActionPrefix);
#endif
    OpenTune::ConfirmDialogContent::showMessage(parent,
                                                title,
                                                prefix + detail);
}

ContentTimelineProjection makeCaptureSegmentProjection(const Capture::SegmentInfo& segment)
{
    ContentTimelineProjection projection;
    projection.timelineStartSeconds = segment.T_start;
    projection.timelineDurationSeconds = segment.durationSeconds;
    projection.contentDurationSeconds = segment.durationSeconds;
    return projection;
}

TimelineContentPlacement makePlacement(ContentKey contentKey,
                                                const ContentTimelineProjection& projection,
                                                juce::Colour displayColour)
{
    TimelineContentPlacement placement;
    placement.contentKey = contentKey;
    placement.projection = projection;
    placement.displayColour = displayColour;
    return placement;
}

ContentKey chooseActiveCaptureContentKey(const std::vector<TimelineContentPlacement>& placements,
                                      uint64_t activeDisplaySegmentId,
                                      double hostTimeSeconds)
{
    // 活跃片段选择规则：先逆序遍历放置，取第一个覆盖 hostTimeSeconds 的放置（后加入者优先），
    // 再回退到 objectId 等于当前显示片段 id 的放置。数据来自离散缓存，稳态不触碰会话锁。
    for (auto it = placements.rbegin(); it != placements.rend(); ++it) {
        const auto& projection = it->projection;
        if (hostTimeSeconds >= projection.timelineStartSeconds
            && hostTimeSeconds < projection.timelineStartSeconds + projection.timelineDurationSeconds)
            return it->contentKey;
    }
    for (const auto& placement : placements) {
        if (placement.contentKey.objectId == activeDisplaySegmentId)
            return placement.contentKey;
    }
    return {};
}


} // anonymous namespace

#include "CoralWorkspace.inc"
#include "StudioGroups.inc"
void OpenTuneAudioProcessorEditor::layoutStudioExtras(juce::Rectangle<int>& area){
    if(desk_)desk_->layout(area);
}

// =========================================================================
// 构造函数 & 析构函数
// =========================================================================

OpenTuneAudioProcessorEditor::OpenTuneAudioProcessorEditor(OpenTuneAudioProcessor& processor)
    : AudioProcessorEditor(&processor)
    , processorRef_(processor)
    , appPreferences_(processor.getAppPreferences())
    , languageState_(std::make_shared<LocalizationManager::LanguageState>(
          LocalizationManager::LanguageState{ appPreferences_.getState().shared.language }))
    , languageBinding_(languageState_)
    , menuBar_(processor, MenuBarComponent::Profile::Plugin)
    , topBar_(menuBar_, transportBar_)
    , pianoRoll_(processor.getPlayHeadState(), processor.getUndoManager(),
                 [this](SpectrumArray& spectrum, SpectrumArray& peaks) {
                     processorRef_.copyOutputSpectrum(spectrum, peaks);
                 },
                 false)
    , overviewStrip_(pianoRoll_.getWaveformMipmapCache())
{
    // 构造顺序固定：limits → resizable → global default size（§4.4）。
    // uiZoom 唯一真相在 Processor：构造读取一次，之后由心跳同步（§7.3）；
    // 默认尺寸不随 uiZoom 换算，min 按 uiZoom 取整、max 固定（§5.2）。
    appliedUiZoomPercent_ = processorRef_.getUiZoomPercent();
    const float uiZoomScale = static_cast<float>(appliedUiZoomPercent_) / 100.0f;
    const int minimumWidth = static_cast<int>(std::ceil(kBaseMinWidth * uiZoomScale));
    const int minimumHeight = static_cast<int>(std::ceil(kBaseMinHeight * uiZoomScale));
    setResizeLimits(minimumWidth,
                    minimumHeight,
                    kMaxWindowWidth, kMaxWindowHeight);
    setResizable(true, true);
    const auto defaultEditorSize = appPreferences_.getDefaultPluginEditorSize();
    setSize(juce::jlimit(minimumWidth, kMaxWindowWidth, defaultEditorSize.width),
            juce::jlimit(minimumHeight, kMaxWindowHeight, defaultEditorSize.height));
    lastSavedEditorSize_ = { getWidth(), getHeight() };

    UIColors::applyTheme(appPreferences_.getState().shared.theme);

    menuBar_.addListener(this);

    // Undo/Redo 菜单项实时反映撤销栈状态
    menuBar_.canUndoQuery = [this]() { auto writer = pianoRoll_.editTarget(); return writer && writer->getUndoManager().canUndo(); };
    menuBar_.canRedoQuery = [this]() { auto writer = pianoRoll_.editTarget(); return writer && writer->getUndoManager().canRedo(); };
    menuBar_.noteGenerationContext = [this] {
        return std::make_pair(pianoRoll_.editedContentKey(), pianoRoll_.getCurrentAutoTuneParams());
    };
    LocalizationManager::getInstance().addListener(this);

    transportBar_.addListener(this);


    transportBar_.setLayoutProfile(TransportBarComponent::LayoutProfile::PluginCapture);

    // External Edit 按钮只在实例以 Capture Session 形式运行时可用；

    transportBar_.setExternalEditAvailable(false);


    // Sync initial transport state from processor
    transportBar_.setPlaying(processorRef_.isPlaying());
    transportBar_.setLoopEnabled(processorRef_.isLoopEnabled());
    transportBar_.setPositionSeconds(processorRef_.getPosition());
    transportBar_.setBpm(processorRef_.getBpm());

    // Piano key audition
    pianoRoll_.setPianoKeyAudition(&processorRef_.getPianoKeyAudition());
    pianoRoll_.setNoteAudition(&processorRef_.getNoteAudition());
    pianoRoll_.setRenderCacheProvider([this](ContentKey key) { return processorRef_.getReadableRenderCache(key); });

    // Menu popup callbacks — MenuBarComponent stays hidden, provides menu content
    // via TransportBar icon buttons (File/Edit/View)
    menuBar_.setVisible(false);
    pressFeedback_.watch(contentRoot_);
    // 构造期 setSize() 触发的首次布局里 menuBar_ 还可见，TopBar 给菜单条留了 25px，
    // 宿主里菜单条隐藏后这段高度没还回去，运输栏按钮上下被裁。这里立刻按隐藏后的状态重排。
    topBar_.resized();

    // 宿主里点插件任意位置都要把键盘焦点收进插件（修音区），否则快捷键会漏给 Cubase。
    addMouseListener(this, true);

    // Accessibility: when a menu closes, Esc included, focus goes back to its button; it used
    // to be lost and NVDA said nothing. A dialog opened from the menu takes focus after this.
    const auto showTransportMenu = [this](int menuIndex, juce::Component& button) {
        const auto safeEditor = juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(this);
        const juce::Component::SafePointer<juce::Component> safeButton(&button);
        auto menuNames = menuBar_.getMenuBarNames();
        auto menu = menuBar_.getMenuForIndex(menuIndex, menuIndex < menuNames.size() ? menuNames[menuIndex]
                                                                                    : juce::String());
        // Accessibility: open with the first item highlighted, so the first Enter works
        // (user test: NVDA read "Options" on open, but Enter did nothing until an arrow key).
        auto options = juce::PopupMenu::Options()
                           .withTargetComponent(&button)
                           .withParentComponent(&contentRoot_);
        if (const int firstId = a11y::firstSelectableItemId(menu); firstId != 0)
            options = options.withInitiallySelectedItem(firstId);
        menu.showMenuAsync(options,
                           [safeEditor, safeButton, menuIndex](int result) {
                               if (safeEditor == nullptr)
                                   return;
                               // The menu lives inside contentRoot_ and is deleted after this
                               // callback, taking focus with it, so a focus grab here was lost
                               // (user test: silence after Esc). Do it a moment later.
                               juce::Timer::callAfterDelay(100, [safeEditor, safeButton, cancelled = result == 0] {
                                   if (safeEditor == nullptr || safeButton == nullptr || !safeButton->isShowing())
                                       return;
                                   auto* focused = juce::Component::getCurrentlyFocusedComponent();
                                   if (focused == safeButton.getComponent()) {
                                       // Focus never left the button: there is no focus event, so name it.
                                       if (cancelled)
                                           a11y::announce(*safeButton, safeButton->getTitle().isNotEmpty()
                                                                           ? safeButton->getTitle()
                                                                           : safeButton->getName());
                                       return;
                                   }
                                   // A dialog opened from the menu has focus now: leave it there.
                                   if (focused != nullptr && focused != safeEditor.getComponent()
                                       && focused != &safeEditor->contentRoot_)
                                       return;
                                   safeButton->grabKeyboardFocus();
                               });
                               if (result != 0)
                                   safeEditor->menuBar_.menuItemSelected(result, menuIndex);
                           });
    };

    transportBar_.onFileMenuRequested = [this, showTransportMenu]() {
        showTransportMenu(0, transportBar_.getFileButton());
    };

    transportBar_.onEditMenuRequested = [this, showTransportMenu]() {
        showTransportMenu(1, transportBar_.getEditButton());
    };

    transportBar_.onViewMenuRequested = [this, showTransportMenu]() {
        showTransportMenu(2, transportBar_.getViewButton());
    };

    // Accessibility: the plugin has no track panel and cannot hide the parameter panel, so the
    // Tracks and Props toggles do nothing here. They stay on screen as in the original, but leave
    // the Tab order and the screen reader tree, where they read as working "pressed" buttons.
    topBar_.setSidePanelTogglesAccessible(false);

    // The plugin's piano roll has no use for Esc: REAPER gets it and closes the FX window.
    pianoRoll_.setEscapePassesToHost(true);

    // content root 是 editor 的唯一直接子组件，承载全部主 UI（§7.3）。
    addAndMakeVisible(contentRoot_);
    contentRoot_.addAndMakeVisible(topBar_);
    contentRoot_.addAndMakeVisible(parameterPanel_);
    parameterPanel_.addListener(this);
    parameterPanel_.onGuidePreview = [this](float value) { pianoRoll_.previewGuideStrength(value); };
    parameterPanel_.onPitchGridModeChanged = [this](PitchGridMode mode) {
        if (auto* handler = pianoRoll_.getToolHandler())
            handler->setPitchGridMode(mode);
    };

    contentRoot_.addAndMakeVisible(pianoRoll_);
    pianoRoll_.addListener(this);

    overviewStrip_.addListener(this);
    contentRoot_.addAndMakeVisible(overviewStrip_);

    contentRoot_.addAndMakeVisible(autoRenderOverlay_);
    autoRenderOverlay_.setVisible(false);
    contentRoot_.addAndMakeVisible(renderBadge_);
    renderBadge_.setAlwaysOnTop(false);
    renderBadge_.setVisible(false);

    contentCommands_ = processorRef_.getContentCommands();
    pianoRoll_.setProcessor(&processorRef_);
    menuBar_.linkedNoteGeneration = [this](bool commit) {
        auto target = pianoRoll_.editTarget();
        const auto key = pianoRoll_.editedContentKey();
        if (!target || !key.isValid()) return false;
        if (commit) return target->getContentCommands()->generateNotesOnly(key,pianoRoll_.getCurrentAutoTuneParams());
        auto snapshot = target->getContentSnapshot(key);
        return snapshot && ContentEditCommands::canGenerateNotesOnly(*snapshot);
    };
    initStudioBar();
    initChoir();
    coral_=std::make_shared<CoralWorkspace>(*this);
    desk_=std::make_shared<StudioDesk>(*this);
    pianoRoll_.setContentCommands(contentCommands_);
    pianoRoll_.setReadContentSnapshot([this](ContentKey key) {
        if (auto it = referenceClips_.find(key); it != referenceClips_.end()) return it->second;
        if (auto target = pianoRoll_.editTarget()) return target->getContentSnapshot(key);
        return std::shared_ptr<const EditableContentSnapshot>{};
    });
    // EQ popup「以后不再提示」偏好直接注入（无中转层）
    pianoRoll_.setAppPreferences(&appPreferences_);
    pianoRoll_.setShortcutSettings(appPreferences_.getState().shared.shortcuts);

    applyThemeToEditor(appPreferences_.getState().shared.theme);

    onboardingOverlay_ = std::make_unique<OnboardingOverlayComponent>(
        appPreferences_, contentRoot_, topBar_, transportBar_, parameterPanel_, pianoRoll_,
        overviewStrip_, OnboardingOverlayComponent::Environment::Capture,
        [this](AudioEditingScheme::Scheme scheme) {
            ProcessingPreferencePatch patch;
            patch.audioEditingScheme = scheme;
            applyProcessingPreferencePatch(appPreferences_, patch,
                processorRef_.getProcessingPreferenceRuntimeOperations(),
                [this] { syncSharedAppPreferences(); });
        },
        [this](bool) { resized(); },
        [this] { pianoRoll_.grabKeyboardFocus(); });
    contentRoot_.addChildComponent(*onboardingOverlay_);

    // Upstream 59387696 dropped the per-tick preference sync and left no call here, so a
    // new editor stayed in the default scheme: OpenDyne users got the classic mode, F1-F6
    // went to the host and Read Audio made no notes (user test). Apply the saved state once.
    syncSharedAppPreferences();
    // 首帧投影缓存：构造函数内的选择参数同步需要非空的 placements（心跳首拍之前）。
    refreshCaptureProjectionCache();
    syncParameterPanelFromSelection(true);

    startTimerHz(kHeartbeatHz);
    // Host transport metadata (BPM/time signature): applied on demand from the
    // heartbeat when the processor's RT-safe generation counter moves; also
    // synced once here for the initial state.
    syncHostTransportMetadata();

    // 首帧离散初值收敛：渲染徽标、capture 呈现与宿主循环态各置一次本地消费位；
    // 显示模式偏好由代际哨兵在首拍读一次；外部编辑计数取一次基线。
    // 此后心跳只在 owner 置位/代际变化时读一次。
    markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::RenderWork);
    markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::Capture);
    markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::LoopState);
    lastExternalEditAppliedCount_ = processorRef_.getExternalEditAppliedCount();

    const auto f0Type = appPreferences_.getState().shared.f0ModelType;
    juce::String f0InitializationError;
    if (!processorRef_.setF0ModelType(f0Type, &f0InitializationError)) {
        appPreferences_.setF0ModelType(F0ModelType::FCPE);
        ConfirmDialogContent::showDiagnostic(
            &contentRoot_, LOC_RAW("OriginalF0 model initialization failed"), f0InitializationError,
            AppLogger::makeDiagnosticText("OriginalF0 model initialization", f0InitializationError));
    }

    grabKeyboardFocus();

    // Accessibility: focus the piano roll right away so arrow keys work without Tab.
    // Deferred because the editor is not on screen yet in the constructor. The first-run
    // onboarding manages focus itself.
    juce::Component::SafePointer<OpenTuneAudioProcessorEditor> safeThis(this);
    juce::Timer::callAfterDelay(150, [safeThis] {
        if (safeThis == nullptr)
            return;
        if (safeThis->onboardingOverlay_ != nullptr && safeThis->onboardingOverlay_->isActive())
            return;
        if (safeThis->pianoRoll_.isShowing())
            safeThis->pianoRoll_.grabKeyboardFocus();
    });
}

OpenTuneAudioProcessorEditor::~OpenTuneAudioProcessorEditor()
{
    OpenTune::RenderTrace::flush();
    desk_.reset();
    coral_.reset();
    rows_.setModel(nullptr);

    onboardingOverlay_.reset();
    // Save current viewport state before teardown — unconditionally,
    // because the host removes the editor from the hierarchy before
    // destruction, making isShowing() false while state objects still exist.
    rememberPresentedPianoRollViewport();
    setLookAndFeel(nullptr);
    stopTimer();
    parameterPanel_.commitPendingEdits();
    overviewStrip_.removeListener(this);
    removeMouseListener(this);
    LocalizationManager::getInstance().removeListener(this);
    menuBar_.removeListener(this);
    transportBar_.removeListener(this);
    parameterPanel_.onGuidePreview = {};
    parameterPanel_.removeListener(this);
    pianoRoll_.removeListener(this);
}

// =========================================================================
// rememberPresentedPianoRollViewport
// =========================================================================

void OpenTuneAudioProcessorEditor::rememberPresentedPianoRollViewport()
{
    if (!presentedPlacementIdentity_.has_value())
        return;
    const auto vs = pianoRoll_.viewportState();
    PianoRollViewportPrimitive prim;
    prim.cameraStartSeconds = vs.camera.visibleStartSeconds;
    prim.cameraPixelsPerSecond = vs.camera.pixelsPerSecond;
    prim.pixelsPerSemitone = vs.pixelsPerSemitone;
    prim.verticalScrollOffset = vs.verticalScrollOffset;
    processorRef_.rememberPianoRollViewport(*presentedPlacementIdentity_, prim);
}

// =========================================================================
// paint / resized
// =========================================================================

void OpenTuneAudioProcessorEditor::paint(juce::Graphics& g)
{
    g.fillAll(UIColors::backgroundDark);
    if (coral_) {
        juce::Graphics::ScopedSaveState save(g);
        g.addTransform(contentRoot_.getTransform());
        coral_->drawShell(g);
    }
}

void OpenTuneAudioProcessorEditor::resized()
{
    const juce::Point<int> editorSize(getWidth(), getHeight());
    if (editorSizePersistenceEnabled_
        && (editorSize.x != lastSavedEditorSize_.x || editorSize.y != lastSavedEditorSize_.y)) {
        appPreferences_.setDefaultPluginEditorSize({ editorSize.x, editorSize.y });
        lastSavedEditorSize_ = editorSize;
    }

    // 外层 editor 绝不 transform；content root 按外窗尺寸/uiZoom 得到逻辑尺寸并整体缩放（§7.3）。
    float uiZoomScale = static_cast<float>(appliedUiZoomPercent_) / 100.0f;
    if (getWidth()>0 && getHeight()>0)
        uiZoomScale=std::min({uiZoomScale,getWidth()/920.f,getHeight()/534.f});
    contentRoot_.setBounds(0, 0,
                           static_cast<int>(std::ceil(getWidth() / uiZoomScale)),
                           static_cast<int>(std::ceil(getHeight() / uiZoomScale)));
    contentRoot_.setTransform(juce::AffineTransform::scale(uiZoomScale));

    auto bounds = contentRoot_.getLocalBounds();
    if(!coral_ || bounds.isEmpty())return;
    topBar_.setVisible(false);parameterPanel_.setVisible(false);
    overviewStrip_.setVisible(false);
    coral_->layout(bounds);

    pianoRoll_.setBounds(bounds);
    pianoRoll_.setZoomControlsArea({});
    repaint();

    autoRenderOverlay_.setBounds(pianoRoll_.getBounds());
    if (onboardingOverlay_ == nullptr || !onboardingOverlay_->isActive())
        autoRenderOverlay_.toFront(false);

    renderBadge_.setBounds(coral_->progress);
    if (onboardingOverlay_ == nullptr || !onboardingOverlay_->isActive())
        renderBadge_.toFront(false);
    coral_->arrangeSheet();

    if (onboardingOverlay_ != nullptr)
    {
        onboardingOverlay_->updateLayout();
        if (onboardingOverlay_->isActive())
            onboardingOverlay_->toFront(false);
    }
}

void OpenTuneAudioProcessorEditor::mouseDown(const juce::MouseEvent& e)
{
    juce::Component::mouseDown(e);


    // 按钮上，修音区快捷键收不到。点击插件内任意控件后都把焦点交回 pianoRoll_；
    // 只有文本输入 / BPM 输入 / 下拉框这类自己要用键盘的控件除外。
    if (auto* target = e.eventComponent) {
        for (auto* c = target; c != nullptr && c != this; c = c->getParentComponent()) {
            if (dynamic_cast<juce::TextEditor*>(c) != nullptr
                || dynamic_cast<juce::ComboBox*>(c) != nullptr
                || dynamic_cast<BpmValueField*>(c) != nullptr)
                return;
        }
    }

    juce::Component::SafePointer<OpenTuneAudioProcessorEditor> safeThis(this);
    juce::MessageManager::callAsync([safeThis] {
        if (safeThis == nullptr || !safeThis->isShowing())
            return;
        if (safeThis->onboardingOverlay_ != nullptr && safeThis->onboardingOverlay_->isActive())
            return;
        if(safeThis->coral_ && safeThis->coral_->options && safeThis->coral_->options->isVisible())return;
        if(safeThis->coral_ && safeThis->coral_->picker && safeThis->coral_->picker->isVisible())return;
        if(safeThis->coral_ && safeThis->coral_->sheet && safeThis->coral_->sheet->isVisible())return;
        if (auto* focused = juce::Component::getCurrentlyFocusedComponent()) {
            // 另一个顶层窗口（弹出菜单、偏好设置等）有自己的焦点，别抢
            if (focused->getPeer() != safeThis->getPeer())
                return;
            if (dynamic_cast<juce::TextEditor*>(focused) != nullptr)
                return;
        }
        if (safeThis->pianoRoll_.isShowing())
            safeThis->pianoRoll_.grabKeyboardFocus();
    });
}

void OpenTuneAudioProcessorEditor::visibilityChanged()
{
    if (!editorSizePersistenceEnabled_ && isShowing()) {
        lastSavedEditorSize_ = { getWidth(), getHeight() };
        editorSizePersistenceEnabled_ = true;
    }
}

// =========================================================================
// syncSharedAppPreferences
// =========================================================================

void OpenTuneAudioProcessorEditor::syncSharedAppPreferences()
{
    const auto preferencesState = appPreferences_.getState();
    const auto& sharedPreferences = preferencesState.shared;
    const auto& visualPreferences = sharedPreferences.pianoRollVisualPreferences;

    // EQ popup「以后不再提示」偏好直接注入（无中转层）
    pianoRoll_.setAppPreferences(&appPreferences_);
    pianoRoll_.applyAccessibilityMode();

    if (!appPreferences_.getNoteTransposePreviewEnabled())
        processorRef_.stopNotePitchAudition();

    languageState_->language = sharedPreferences.language;

    if (appliedLanguage_ != sharedPreferences.language) {
        appliedLanguage_ = sharedPreferences.language;
        LocalizationManager::getInstance().bindLanguageState(languageState_);
        LocalizationManager::getInstance().notifyLanguageChanged(sharedPreferences.language);
    }

    if (appliedThemeId_ != sharedPreferences.theme)
        applyThemeToEditor(sharedPreferences.theme);

    const bool wasOpenDyne = pianoRoll_.isOpenDyne();
    pianoRoll_.setAudioEditingScheme(sharedPreferences.audioEditingScheme);
    if (!wasOpenDyne && pianoRoll_.isOpenDyne() && processorRef_.getCaptureSession() != nullptr)
        processorRef_.initializeLocalNoteTopology(pianoRoll_.editedContentKey(), pianoRoll_.getCurrentAutoTuneParams());
    pianoRoll_.setZoomSensitivity(sharedPreferences.zoomSensitivity);
    pianoRoll_.setNoteNameMode(visualPreferences.noteNameMode);
    pianoRoll_.setShowWaveform(sharedPreferences.waveformVisible);
    pianoRoll_.setShowUnvoicedFrames(visualPreferences.showUnvoicedFrames);
    pianoRoll_.setBackgroundBrightness(visualPreferences.backgroundBrightness);
    pianoRoll_.setCorrectedF0Colour(UIColors::correctedF0);
    pianoRoll_.setOriginalF0Colour(UIColors::textSecondary);
    pianoRoll_.setGridStyle(sharedPreferences.gridStyle);
    pianoRoll_.setShowPianoKeyboard(visualPreferences.showPianoKeyboard);
    pianoRoll_.setScaleAssistEnabled(visualPreferences.scaleAssistEnabled);
    menuBar_.setShowPianoKeyboard(visualPreferences.showPianoKeyboard);
    menuBar_.setScaleAssistEnabled(visualPreferences.scaleAssistEnabled);
    pianoRoll_.setPitchCenterLineEnabled(visualPreferences.pitchCenterLineEnabled);
    menuBar_.setPitchCenterLineEnabled(visualPreferences.pitchCenterLineEnabled);
    pianoRoll_.setLineOnlyModeEnabled(visualPreferences.lineOnlyModeEnabled);
    menuBar_.setLineOnlyModeEnabled(visualPreferences.lineOnlyModeEnabled);
    parameterPanel_.setLineOnlyModeEnabled(visualPreferences.lineOnlyModeEnabled);
    pianoRoll_.setSnapToNoteEnabled(visualPreferences.snapToNoteEnabled);
    menuBar_.setSnapToNoteEnabled(visualPreferences.snapToNoteEnabled);
    pianoRoll_.setLineSnapStrength(visualPreferences.lineSnapStrength);
    menuBar_.setGuideDefault(visualPreferences.lineSnapStrength);
    parameterPanel_.setGuideAvailable(pianoRoll_.canAdjustGuide());
    parameterPanel_.setGraphActionsAvailable(pianoRoll_.canRestorePitch(), pianoRoll_.canGluePitch());
    parameterPanel_.setRetuneSpeed(pianoRoll_.getLineSnapStrength() * 100.0f);
    pianoRoll_.setShortcutSettings(sharedPreferences.shortcuts);
    menuBar_.setNoteNameMode(visualPreferences.noteNameMode);
    menuBar_.setShowUnvoicedFrames(visualPreferences.showUnvoicedFrames);

    pianoRoll_.setExperimentalFeaturesEnabled(false);
    parameterPanel_.setExperimentalFeaturesEnabled(false);
    parameterPanel_.setOpenDyneMode(pianoRoll_.isOpenDyne());
    menuBar_.setNotesMode(pianoRoll_.isOpenDyne());
    if (pianoRoll_.isOpenDyne()) syncParameterPanelFromSelection(true);
    parameterPanel_.setActiveTool(static_cast<int>(pianoRoll_.getCurrentTool()));
    if (wasOpenDyne!=pianoRoll_.isOpenDyne()) {
        refreshCaptureProjectionCache();
        syncContentProjectionToPianoRoll();
        resized();
    }
}

// =========================================================================
// timerCallback
// =========================================================================

void OpenTuneAudioProcessorEditor::applyUiZoomIfNeeded()
{
    const auto zoomDecision = resolveEditorUiZoomDecision(processorRef_.getUiZoomPercent(),
                                                          appliedUiZoomPercent_,
                                                          kBaseMinWidth,
                                                          kBaseMinHeight);
    if (!zoomDecision.changed)
        return;

    appliedUiZoomPercent_ = zoomDecision.appliedPercent;

    // 保持当前外层窗口尺寸（宿主所有）；仅当新 min 不满足时由 constrainer 扩大（§7.1/§7.3）。
    setResizeLimits(zoomDecision.minWidth,
                    zoomDecision.minHeight,
                    kMaxWindowWidth, kMaxWindowHeight);

    resized();
    repaint();
}

void OpenTuneAudioProcessorEditor::maybeStartOnboarding()
{
    if (onboardingOverlay_ == nullptr || onboardingOverlay_->isActive())
        return;
    if (appPreferences_.getState().shared.onboardingShown)
        return;
    if (!isShowing() || getPeer() == nullptr || getWidth() <= 0 || getHeight() <= 0)
        return;
    if (juce::ModalComponentManager::getInstance()->getNumModalComponents() != 0)
        return;
    if (originalF0OverlayTargetContentKey_.isValid())
        return;
    onboardingRequested();
}

// ============================================================================
// 心跳职责清单（唯一展示消费点；周期 = 构造处 startTimerHz(kHeartbeatHz)，未改动）
//
// 触发源：JUCE Timer。
//
//   [连续呈现 / 已批准退休职责 —— 保持原节拍]
//   - applyUiZoomIfNeeded()：UI zoom
//   - getHostTransportMetadataGeneration()：host transport metadata generation acquire
//   - getTimelineDisplayModeGeneration()：显示模式偏好代际（原子读，非产品查询；变化才读模式）
//   - maybeStartOnboarding()：宿主模态关闭没有 owner 事件（原节拍保留的兜底触发）

//   - 活动 segment 选择：每拍用连续 position 从捕获投影缓存选择（原节拍），缓存本身只在离散位刷新
//   - transportBar_.setPositionSeconds() 位置、transportBar_.isPlaying() 设备边沿同步
//
//   [离散产品状态 —— 只在 owner 置位后读一次；稳态零查询]
//   唯一消费：dirty = processorRef_.consumeEditorDiscreteDirty()
//                    | editorLocalDiscreteDirty_.exchange(0)
//   同拍并入：syncContentProjectionToPianoRoll() 返回的 presentedIdentityChanged 在本拍
//   OR 进同一 dirty（ActiveContent 位），徽标/修订同步不再等下一次心跳。
//   位表（OpenTuneAudioProcessor::EditorDiscrete）：
//     RenderWork    processor：job 完成 / 每 chunk 结算 / 失败终态 / 内容 revision
//                   → updateRenderBadgeFromDiscreteState()，并刷新捕获投影缓存
//     Capture       processor：CaptureSession 存在性 / 全局状态 / 片段集合发布 / Failed 迁移
//                   → updateCapturePresentationFromDiscreteState()，并刷新捕获投影缓存
//     ExternalEdit  processor：外部编辑应用完成 → 读一次计数并播报
//     LoopState     processor：宿主 transport 循环态（音频线程 release 置位）→ 循环按钮同步
//     ActiveContent 本地：活动内容切换（事件路径置位）→ 徽标 + snapshot/revision + 缓存刷新

//   [已合并删除] 每拍 getGlobalState()/getExternalEditAppliedCount()/isLoopEnabled()/
//   getTimelineDisplayMode()/listEditedSegments()/逐 placement getContentSnapshot() 离散查询。
// ============================================================================
void OpenTuneAudioProcessorEditor::timerCallback()
{
    if (OpenTune::RenderTrace::enabled.load(std::memory_order_relaxed)) {
        const auto now=juce::Time::getMillisecondCounterHiRes();
        if (lastHeartbeatMs_>0 && now-lastHeartbeatMs_>50.)
            OpenTune::RenderTrace::mark("ui.gap",uint64_t((now-lastHeartbeatMs_)*1000));
        lastHeartbeatMs_=now;
    }
    // 本拍消费掩码：顶部各取一次（processor 位 release 发布 → acquire 消费；编辑器本地位）；
    // 本拍中段由投影切换置出的 ActiveContent 同拍 OR 进同一掩码。
    std::uint32_t dirty = processorRef_.consumeEditorDiscreteDirty()
        | editorLocalDiscreteDirty_.exchange(0, std::memory_order_relaxed);
    const auto hasDirty = [&dirty](OpenTuneAudioProcessor::EditorDiscrete bit) {
        return (dirty & static_cast<std::uint32_t>(bit)) != 0;
    };
    using EditorDiscrete = OpenTuneAudioProcessor::EditorDiscrete;

    applyUiZoomIfNeeded();

    // Host transport metadata (BPM/time signature): one acquire load.
    // The audio thread bumps the generation counter on change (RT-safe, no
    // message posting); UI refresh happens only when it moved. Acquire pairs
    // with the release bump so the metadata stores are visible.
    const uint32_t generation = processorRef_.getHostTransportMetadataGeneration();
    if (generation != lastHostMetadataGeneration_) {
        lastHostMetadataGeneration_ = generation;
        syncHostTransportMetadata();
    }

    // Cheap predicate re-check: host may close modals without any editor-side
    // hook (visibility/resized), so keep this as a fallback trigger. 宿主模态
    // 状态没有 owner 事件可置位，因此按原节拍保留（职责清单保留项）。
    maybeStartOnboarding();

    // Heartbeat ticks first — match Standalone pattern: overview/camera
    // state is stable before any content projection runs.

    // WaveformMipmapCache even before the PianoRoll is showing.
    updateChoir();
    if(coral_)coral_->refresh();
    if(desk_)desk_->tick();
    if (hasCaptureSession_ && ++studioTicks_ % 8 == 0) {
        if (activePeer_ && !pianoRoll_.editTarget()) setStudioTarget({});
        dirty |= static_cast<std::uint32_t>(EditorDiscrete::ActiveContent);
    }
    pianoRoll_.onHeartbeatTick();


    if (hasDirty(EditorDiscrete::Capture) || hasDirty(EditorDiscrete::RenderWork)
        || hasDirty(EditorDiscrete::ActiveContent))
        refreshCaptureProjectionCache();

    // 离散：Capture（session 存在性 / 全局状态 / 片段集合）→ 外部编辑可用性、录制按钮、tint。
    if (hasDirty(EditorDiscrete::Capture))
        updateCapturePresentationFromDiscreteState();

    if (hasCaptureSession_ && (hasDirty(EditorDiscrete::Capture) || hasDirty(EditorDiscrete::RenderWork)
        || hasDirty(EditorDiscrete::ActiveContent) || pianoRoll_.isShowing())) {
        // 每拍只做缓存 + position 的活动 segment 选择（原节拍）；快照来自缓存。
        const auto sync = syncContentProjectionToPianoRoll();
        if (sync.presentedIdentityChanged)
            dirty |= static_cast<std::uint32_t>(EditorDiscrete::ActiveContent);
        // 离散：活动内容 revision（owner 事件置位后才读；与徽标共用同一缓存快照）。
        if (hasDirty(EditorDiscrete::Capture) || hasDirty(EditorDiscrete::RenderWork)
            || hasDirty(EditorDiscrete::ActiveContent)) {
            syncPresentedContentRevisions(sync.activeContentKey, sync.activeSnapshot.get());
        }
        if (pianoRoll_.isShowing()) {
            std::vector<double> overviewSampleRates;
            overviewSampleRates.reserve(capturePlacementSnapshots_.size());
            for (const auto& snapshot : capturePlacementSnapshots_)
                overviewSampleRates.push_back(snapshot != nullptr ? snapshot->audioSampleRate : 0.0);
            overviewStrip_.onHeartbeatTickRegular(sync.placements,
                                                  sync.timelineViewStartSeconds,
                                                  sync.timelineViewEndSeconds,
                                                  pianoRoll_.timelineCamera(),
                                                  pianoRoll_.timelinePolicyViewportWidth(),
                                                  std::move(overviewSampleRates));
        }
        showOriginalF0Failures(processorRef_.takeOriginalF0FailureEvents());
    } else if (pianoRoll_.isShowing()) {
        overviewStrip_.onHeartbeatTick(pianoRoll_.editedContentKey(),
                                      pianoRoll_.activeContentProjection(),
                                      pianoRoll_.timelineCamera(),
                                      pianoRoll_.timelinePolicyViewportWidth(),
                                      lastPianoRollSampleRate_);
    }

    // 离散：渲染徽标（活动内容 chunk stats）与无障碍播报。
    if (renderBadgeWasShown_ || !batchRenders_.empty() || hasDirty(EditorDiscrete::RenderWork) || hasDirty(EditorDiscrete::ActiveContent))
        updateRenderBadgeFromDiscreteState();

    // 离散：外部编辑应用完成 → 播报一次（count 只在置位后读）。
    if (hasDirty(EditorDiscrete::ExternalEdit)) {
        // Accessibility: the notes change without any other sign; say so. The check itself
        // lives in the processor now, so watch its counter (-1: first tick, nothing to say yet).
        const int externalEditApplied = processorRef_.getExternalEditAppliedCount();
        if (lastExternalEditAppliedCount_ >= 0 && externalEditApplied != lastExternalEditAppliedCount_)
            a11y::announce(pianoRoll_, LOC_RAW("External edit applied"), a11y::SpeechQueue::keepAll);
        lastExternalEditAppliedCount_ = externalEditApplied;
    }

    // Playhead position: TransportBar gets presented position via processorRef_.getPosition()
    // which maps to the shared PlayHeadState projection. PianoRoll reads presented position
    // directly from PlayHeadState in its VBlank callback.
    const double positionSeconds = processorRef_.getPosition();
    transportBar_.setPositionSeconds(positionSeconds);

    // Playing state sync: TransportBar reflects canonical state from the processor.
    if (transportBar_.isPlaying() != processorRef_.isPlaying()) {
        transportBar_.setPlaying(processorRef_.isPlaying());
    }

    // 离散：宿主循环态（音频线程 release 置位，acquire 消费）→ 循环值只读一次再比较/设置。
    if (hasDirty(EditorDiscrete::LoopState)) {
        const bool loopEnabled = processorRef_.isLoopEnabled();
        if (transportBar_.isLoopEnabled() != loopEnabled)
            transportBar_.setLoopEnabled(loopEnabled);
    }

    // 显示模式偏好：owner 代际自增（原子读，不算产品查询）；变化时才读一次模式。
    const std::uint32_t displayModeGeneration = appPreferences_.getTimelineDisplayModeGeneration();
    if (displayModeGeneration != lastSeenDisplayModeGeneration_) {
        lastSeenDisplayModeGeneration_ = displayModeGeneration;
        const auto prefMode = appPreferences_.getTimelineDisplayMode();
        if (prefMode != timelineDisplayMode_) {
            timelineDisplayMode_ = prefMode;
            transportBar_.setTimelineDisplayMode(timelineDisplayMode_);
            pianoRoll_.setTimelineDisplayMode(timelineDisplayMode_);
        }
    }
}

void OpenTuneAudioProcessorEditor::updateRenderBadgeFromDiscreteState()
{
    const auto tr=[this](const char* cn,const char* en) {
        return juce::String::fromUTF8(appliedLanguage_==Language::English?en:cn);
    };
    const auto activeKey=pianoRoll_.editedContentKey();
    const bool batch=!batchRenders_.empty();
    bool busy=aligning_,failed=false,applying=false,retry=false;
    bool computing=false;
    double sum=0.;
    if (batch) {
        for (auto& job : batchRenders_) {
            Vst3EditLink::Lease target(&processorRef_,job.peer,job.group,std::try_to_lock);
            if (target.contended()) {retry=true; continue;}
            if (!target) {failed=true; continue;}
            const auto state=target->observeRender(job.key,job.timing);
            if (state.retry) {retry=true; continue;}
            if (job.revision!=state.revision || job.timingRevision!=state.timingRevision) {
                job.revision=state.revision;
                job.timingRevision=state.timingRevision;
                job.fraction=0;
                badgeFraction_=0;
                ++badgeEpoch_;
                badgePhase_=BadgePhase::Working;
            }
            job.fraction=std::max(job.fraction,state.fraction);
            busy|=state.busy;
            applying|=state.applying;
            failed|=state.failed || state.missing;
            computing|=state.busy && !state.applying;
            sum+=state.beforeAck();
        }
    } else {
        auto target=pianoRoll_.tryEditTarget();
        OpenTuneAudioProcessor::RenderObservation state;
        if (target) state=target->observeRender(activeKey);
        else state.missing=true;
        if (target.contended() || state.retry) {
            editorLocalDiscreteDirty_.fetch_or(static_cast<uint32_t>(OpenTuneAudioProcessor::EditorDiscrete::RenderWork));
            return;
        }
        if (badgeKey_!=activeKey || badgeRevision_!=state.revision || badgeTimingRevision_!=state.timingRevision) {
            ++badgeEpoch_;
            badgePhase_=BadgePhase::Hidden;
            badgeFraction_=0;
            badgeKey_=activeKey;
            badgeRevision_=state.revision;
            badgeTimingRevision_=state.timingRevision;
        }
        busy=state.busy;
        applying=state.applying;
        sum=state.beforeAck();
        failed=state.failed || state.missing;
    }
    if (retry) return; // keep the last coherent view until all tracks can be observed
    // 仅清理由渲染器写入的旧提示，保留后续对齐或分组结果。
    if (lastRenderFailure_.isNotEmpty() && (busy || (!failed && (batch || activeKey.isValid())))) {
        if (resultLabel_.getText()==lastRenderFailure_)
            resultLabel_.setText({},juce::dontSendNotification);
        lastRenderFailure_.clear();
    }
    // The final unit belongs to a real UI queue turn, never to a timer estimate.
    const int total=batch ? int(batchRenders_.size()) : 1;
    const auto show=[&](bool finishing) {
        badgeFraction_=std::max(badgeFraction_,sum/total);
        auto text=finishing?tr("正在应用 ","Applying "):tr("渲染 ","Rendering ");
        if (aligning_) text=tr("正在对齐 ","Aligning ");
        text+=juce::String(int(badgeFraction_*100.))+"%";
        if (batch && total>1) text+=tr(" · 共 "," · ")+juce::String(total)+tr(" 轨"," tracks");
        renderBadge_.setMessageText(text);
    };
    if (busy) {
        if (badgePhase_!=BadgePhase::Working) badgeFraction_=0;
        if (!renderBadgeWasShown_ || badgePhase_!=BadgePhase::Working)
            OpenTune::RenderTrace::mark("ui.working",activeKey.objectId);
        ++badgeEpoch_;
        badgePhase_=BadgePhase::Working;
        show(applying && !computing);
    } else if (badgePhase_==BadgePhase::Working || (batch && badgePhase_==BadgePhase::Hidden)) {
        // Prove that a real message turn has elapsed after the last delivery.
        // A new edit invalidates this acknowledgement. Re-sample on the next tick.
        show(true);
        OpenTune::RenderTrace::mark("ui.post",activeKey.objectId);
        badgePhase_=BadgePhase::AwaitingQueue;
        const auto epoch=++badgeEpoch_;
        if (!juce::MessageManager::callAsync([safe=juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(this),epoch] {
            if (safe && safe->badgeEpoch_==epoch && safe->badgePhase_==BadgePhase::AwaitingQueue)
            {
                safe->badgePhase_=BadgePhase::Acknowledged;
                OpenTune::RenderTrace::mark("ui.ack",safe->pianoRoll_.editedContentKey().objectId);
            }
        })) {
            badgePhase_=BadgePhase::Hidden;
            batchRenders_.clear();
        }
    } else if (badgePhase_==BadgePhase::Acknowledged) {
        OpenTune::RenderTrace::mark(failed?"ui.incomplete":"ui.100",activeKey.objectId);
        badgePhase_=BadgePhase::Terminal;
        badgeFraction_=0;
        batchRenders_.clear();
        if (failed) {
            const auto text=tr("渲染未完成","Render incomplete");
            renderBadge_.setMessageText(text);
            lastRenderFailure_=text;
            resultLabel_.setText(text,juce::dontSendNotification);
            a11y::announce(pianoRoll_,text,a11y::SpeechQueue::keepAll);
        } else {
            renderBadge_.setMessageText(tr("渲染完成 100%","Rendered 100%"));
            if (!autoRenderOverlay_.isVisible() && OpenTune::TimeCoordinate::monotonicMilliseconds()-renderStartedMs_>=kRenderDoneSpeechMinMs)
                a11y::announce(pianoRoll_,LOC_RAW("Rendering done"),a11y::SpeechQueue::keepAll);
        }
    } else if (badgePhase_==BadgePhase::Terminal) {
        badgePhase_=BadgePhase::Hidden;
    }
    const bool visible=badgePhase_!=BadgePhase::Hidden;
    if (visible && !renderBadgeWasShown_) renderStartedMs_=OpenTune::TimeCoordinate::monotonicMilliseconds();
    renderBadgeWasShown_=visible;
    if (renderBadge_.isVisible()!=visible) renderBadge_.setVisible(visible);
    if(coral_)coral_->route.setVisible(!visible);
}

// Capture 位消费点：外部编辑可用性、录制按钮、PianoRoll tint。
void OpenTuneAudioProcessorEditor::updateCapturePresentationFromDiscreteState()
{
    transportBar_.setExternalEditAvailable(false);
    Vst3EditLink::Lease selected(&processorRef_,activePeer_,studioGroup());
    if (auto* session = selected?selected->getCaptureSession():nullptr) {
        using OpenTune::Capture::SessionState;
        const auto captureState = session->getGlobalState();
        pianoRoll_.setTrackCaptureTint(captureState == SessionState::HasCapturing);
        if (captureState == SessionState::HasCapturing)
            transportBar_.setRecordButtonState(RecordButtonState::Capturing);
        else if (captureState == SessionState::HasProcessing)
            transportBar_.setRecordButtonState(RecordButtonState::Processing);
        else
            transportBar_.setRecordButtonState(RecordButtonState::Idle);
    }
}

// =========================================================================
// syncHostTransportMetadata �?host transport metadata (BPM / time signature)
// applied to the UI. Called from the heartbeat when the processor's RT-safe
// generation counter moved (audio thread bumps it on change; never posts
// messages, no locks/allocations on the real-time path).
// =========================================================================

void OpenTuneAudioProcessorEditor::syncHostTransportMetadata()
{
    // BPM sync (host-owned, read-only)
    const double bpm = processorRef_.getBpm();
    if (bpm > 0.0 && std::abs(bpm - lastSyncedBpm_) > 0.001) {
        transportBar_.setBpm(bpm);
        pianoRoll_.setBpm(bpm);
        lastSyncedBpm_ = bpm;
    }

    // Time signature sync (host-owned, read-only)
    const int timeSigNum = processorRef_.getTimeSigNumerator();
    const int timeSigDenom = processorRef_.getTimeSigDenominator();
    if (timeSigNum > 0 && timeSigDenom > 0
        && (timeSigNum != lastSyncedTimeSigNum_ || timeSigDenom != lastSyncedTimeSigDenom_)) {
        transportBar_.setTimeSignature(timeSigNum, timeSigDenom);
        pianoRoll_.setTimeSignature(timeSigNum, timeSigDenom);
        lastSyncedTimeSigNum_ = timeSigNum;
        lastSyncedTimeSigDenom_ = timeSigDenom;
    }
}

// =========================================================================
// syncParameterPanelFromSelection
// =========================================================================

void OpenTuneAudioProcessorEditor::syncParameterPanelFromSelection(bool forceClipParameterProjection)
{
    ParameterPanelSyncContext context;
    context.clipRetuneSpeedPercent = pianoRoll_.getCurrentRetuneSpeed() * 100.0f;
    context.clipVibratoDepth = pianoRoll_.getCurrentVibratoDepth();
    context.clipVibratoRate = pianoRoll_.getCurrentVibratoRate();
    context.wasShowingSelectionParameters = showingSingleNoteParams_;
    context.forceClipParameterProjection = forceClipParameterProjection;

    context.hasSelectedNoteParameters = pianoRoll_.getSingleSelectedNoteParameters(
        context.selectedNoteRetuneSpeedPercent,
        context.selectedNoteVibratoDepth,
        context.selectedNoteVibratoRate);

    const auto decision = resolveParameterPanelSyncDecision(context);
    parameterPanel_.setGuideAvailable(pianoRoll_.canAdjustGuide());
    parameterPanel_.setGraphActionsAvailable(pianoRoll_.canRestorePitch(), pianoRoll_.canGluePitch());
    if (pianoRoll_.isLineOnlyMode() && !pianoRoll_.isOpenDyne())
        parameterPanel_.setRetuneSpeed(pianoRoll_.getLineSnapStrength() * 100.0f);
    else if (decision.shouldSetRetuneSpeed)
        parameterPanel_.setRetuneSpeed(decision.retuneSpeedPercent);
    if (decision.shouldSetVibratoDepth) {
        parameterPanel_.setVibratoDepth(decision.vibratoDepth);
    }
    if (decision.shouldSetVibratoRate) {
        parameterPanel_.setVibratoRate(decision.vibratoRate);
    }

    showingSingleNoteParams_ = decision.nextShowingSelectionParameters;
}

// =========================================================================
// languageChanged
// =========================================================================

void OpenTuneAudioProcessorEditor::languageChanged(Language newLanguage)
{
    const bool english = newLanguage == Language::English;
    graphMode_.setButtonText(english ? "OpenTune  Pitch" : juce::String::fromUTF8("OpenTune  音准线"));
    dyneMode_.setButtonText(english ? "OpenDyne  Notes" : juce::String::fromUTF8("OpenDyne  音块"));
    evenLabel_.setText(choirText("平整度"),juce::dontSendNotification);
    legatoLabel_.setText(choirText("过渡圆滑"),juce::dontSendNotification);
    tracksLabel_.setText(choirText(hasCaptureSession_?"轨道  ·  录 / 显 / 参 / 对":"声部  ·  显示 / 参考 / 对齐"),juce::dontSendNotification);
    if (!aligning_) resultLabel_.setText({},juce::dontSendNotification);
    if (linkGroup_.getNumItems() >= 9) {
        linkGroup_.changeItemText(1,choirText(processorRef_.getCaptureSession()?"自动联编":"独立"));
        for (int i=0;i<8;++i) linkGroup_.changeItemText(2+i,choirText("联编组 ")+juce::String::charToString('A'+i));
    }
    rows_.repaint();
    recordBank_.setTooltip(choirText("预备本组全部普通插入轨。开始宿主播放后同时采集，停止播放后结束。多工程请先分组。"));
    edge_.setTooltip(choirText("展开或收起声部列表"));
    pitchAmount_.setTooltip(choirText("100% 按参考音块的中心移动，再做 50% 线条优化。降低百分比可混回本声部原有音高，0% 还原本轮对齐。"));
    contour_.setButtonText(choirText("优化选区"));
    contour_.setTooltip(choirText("按当前调式优化，平整度控制吸附并修复短促的大幅跳音。过渡圆滑调整两音交界。"));
    rhythm_.setButtonText(choirText("节奏对齐"));
    melody_.setButtonText(choirText("旋律对齐"));
    melody_.setTooltip(choirText("按音块中心对齐，再用 50% 力度吸附和圆滑过渡，保留各自颤音。请先对齐节奏，不同旋律的和声只对齐节奏。"));
    rhythm_.setTooltip(choirText("跟随蓝色参考的音块、起音和收音。普通模式只改「编辑中」轨道。手动定点不动。"));
    allTargets_.setButtonText(choirText("全选目标"));

    menuBar_.menuItemsChanged();
    menuBar_.repaint();

    transportBar_.refreshLocalizedText();
    topBar_.refreshLocalizedText();
    parameterPanel_.refreshLocalizedText();
    pianoRoll_.refreshLocalizedText();
    if (desk_ && coral_) {
        // Refresh custom tools and hints in the same turn, including hidden rails.
        updateChoir();
        resized();
    }
    if(renderBadge_.isVisible())updateRenderBadgeFromDiscreteState();
    repaint();
    if (onboardingOverlay_ != nullptr)
        onboardingOverlay_->refreshLanguage();
}

void OpenTuneAudioProcessorEditor::onboardingRequested()
{
    if (onboardingOverlay_ != nullptr && !onboardingOverlay_->isActive())
        onboardingOverlay_->start();
}

ContentKey OpenTuneAudioProcessorEditor::resolveCurrentContentKey()
{
    return resolveCurrentContentSync().activeContentKey;
}


void OpenTuneAudioProcessorEditor::syncPresentedContentRevisions(ContentKey key, const EditableContentSnapshot* snapshot)
{
    const auto revisionPulse = resolveContentRevisionPulse(snapshot ? snapshot->notesRevision : 0,
                                                          snapshot ? snapshot->timeGridRevision : 0,
                                                          snapshot ? snapshot->pitchRevision : 0,
                                                          lastPianoRollNotesRevision_,
                                                          lastPianoRollTimeGridRevision_,
                                                          lastPianoRollPitchRevision_);
    if (key.isValid() && key == lastRevisionObservedContentKey_) {
        if (revisionPulse.notesChanged)
            pianoRoll_.onNotesRevisionChanged();
        if (revisionPulse.timeGridChanged)
            pianoRoll_.onTimeGridRevisionChanged();
        if (revisionPulse.pitchChanged)
            pianoRoll_.onPitchRevisionChanged();
    }
    lastRevisionObservedContentKey_ = key;
    lastPianoRollNotesRevision_ = revisionPulse.nextNotesRevision;
    lastPianoRollTimeGridRevision_ = revisionPulse.nextTimeGridRevision;
    lastPianoRollPitchRevision_ = revisionPulse.nextPitchRevision;

    const auto pitchShift = snapshot ? snapshot->pitchShiftSettings : PitchShiftSettings::identity();
    if (pitchShift != lastPitchShiftIndicatorSettings_) {
        lastPitchShiftIndicatorSettings_ = pitchShift;
        parameterPanel_.setPitchShiftIndicator(pitchShift.semitone, pitchShift.cents);
    }
}

void OpenTuneAudioProcessorEditor::showOriginalF0Failures(std::deque<OriginalF0FailureEvent> events)
{
    for (const auto& event : events) {
        const auto reason = event.reason.isNotEmpty() ? event.reason : LOC(kOriginalF0FailureReasonUnavailable);
        const auto summary = Loc::format(LOC(kOriginalF0FailureDetail),
            juce::String(static_cast<juce::int64>(event.contentKey.objectId)),
            getDomainKindName(event.contentKey.domainKind), reason);
        OpenTune::ConfirmDialogContent::showDiagnostic(
            &contentRoot_, LOC(kOriginalF0FailureTitle), summary,
            AppLogger::makeDiagnosticText("OriginalF0/FCPE domain="
                + juce::String(getDomainKindName(event.contentKey.domainKind)) + " contentKey="
                + juce::String(static_cast<juce::int64>(event.contentKey.objectId)), reason));
    }
}


#include "ChoirEditor.inc"

void OpenTuneAudioProcessorEditor::initStudioBar()
{
    Vst3EditLink::attach(processorRef_.editLink, &processorRef_);
    processorRef_.syncProjectScale();
    auto switchMode = [this](bool notes) {
        if (pianoRoll_.isOpenDyne()==notes) return;
        parameterPanel_.commitPendingEdits();
        const auto viewport = pianoRoll_.viewportState();
        const auto key = pianoRoll_.editedContentKey();
        ProcessingPreferencePatch patch;
        patch.audioEditingScheme = notes ? AudioEditingScheme::Scheme::NotesPrimary
                                        : AudioEditingScheme::Scheme::CorrectedF0Primary;
        applyProcessingPreferencePatch(appPreferences_, patch,processorRef_.getProcessingPreferenceRuntimeOperations(),
            [this] { syncSharedAppPreferences(); });
        if (key.isValid() && key==pianoRoll_.editedContentKey()) pianoRoll_.restoreViewportState(viewport);
        pianoRoll_.grabKeyboardFocus();
    };
    graphMode_.onClick = [switchMode] {switchMode(false);};
    dyneMode_.onClick = [switchMode] {switchMode(true);};
    for (auto* button : {&graphMode_, &dyneMode_}) {
        button->setWantsKeyboardFocus(false);
        contentRoot_.addAndMakeVisible(*button);
    }
    contentRoot_.addChildComponent(linkGroup_);
    linkGroup_.addItem(choirText(processorRef_.getCaptureSession()?"自动联编":"独立"),1);
    for (int i=0;i<8;++i) linkGroup_.addItem(choirText("联编组 ") + juce::String::charToString('A'+i),2+i);
    linkGroup_.setSelectedId(studioGroup()+1,juce::dontSendNotification);
    linkGroup_.setTooltip(choirText("普通插入默认显示同一宿主进程的自动联编实例。多工程可用不同联编组隔离。"));
    linkGroup_.onChange = [this] {
        auto& link = processorRef_.editLink;
        link->group = std::max(0,linkGroup_.getSelectedId()-1);
        processorRef_.syncProjectScale();
        setStudioTarget({});
    };
}

void OpenTuneAudioProcessorEditor::applyClipGain(float delta)
{
    auto writer = pianoRoll_.editTarget();
    if (!writer || !presentedPlacementIdentity_ || !pianoRoll_.isOpenDyne()) return;
    auto snap = writer->getContentSnapshot(pianoRoll_.editedContentKey());
    if (!snap || !snap->timeGrid) return;
    const auto& p = presentedPlacementIdentity_->projection;
    const double a = snap->timeGrid->tauInverse(p.contentStartSeconds);
    const double b = snap->timeGrid->tauInverse(p.contentStartSeconds+p.contentDurationSeconds);
    if (writer->trimAudioGain(pianoRoll_.editedContentKey(),a,b,delta)) {
        pianoRoll_.requestContentRedraw();
        pianoRoll_.grabKeyboardFocus();
    }
}

void OpenTuneAudioProcessorEditor::setStudioTarget(const StudioClip& clip)
{
    if (switchingClip_) return;
    juce::ScopedValueSetter<bool> switching(switchingClip_,true);
    auto next = clip;
    const auto viewport = pianoRoll_.viewportState();
    const bool keep = presentedPlacementIdentity_.has_value() && next.key.isValid();
    parameterPanel_.commitPendingEdits();
    pianoRoll_.setEditedContent({},nullptr,nullptr,16000,true);
    activePeer_ = next.peer;
    lastResolvedScaleContentKey_ = {};
    pianoRoll_.setLinkedTarget(activePeer_,studioGroup());
    pinnedClip_ = next.key;
    lastPianoRollContentKey_ = {};
    lastRevisionObservedContentKey_ = {};
    presentedPlacementIdentity_.reset();
    refreshCaptureProjectionCache();
    auto sync = syncContentProjectionToPianoRoll();
    if (keep) pianoRoll_.restoreViewportState(viewport);
    if (pianoRoll_.isShowing()) pianoRoll_.grabKeyboardFocus();
    syncParameterPanelFromSelection(true);
    pianoRoll_.requestContentRedraw();
}

void OpenTuneAudioProcessorEditor::rebuildStudioList(std::vector<StudioClip> clips, int selected)
{

    bool rebuild = clips.size() != studioClips_.size();
    for (size_t i=0; !rebuild && i<clips.size(); ++i) {
        const auto& a=clips[i];
        const auto& b=studioClips_[i];
        rebuild = a.armed!=b.armed || a.processing!=b.processing || a.track()!=b.track() || a.hostOrder!=b.hostOrder || a.key!=b.key || a.name!=b.name || a.peer!=b.peer
            || a.projection.contentStartSeconds!=b.projection.contentStartSeconds
            || a.projection.timelineStartSeconds!=b.projection.timelineStartSeconds
            || a.projection.timelineDurationSeconds!=b.projection.timelineDurationSeconds
            || a.projection.contentDurationSeconds!=b.projection.contentDurationSeconds;
    }
    if (rebuild) studioClips_ = std::move(clips);
    const bool changed=rebuild || selected!=selectedRow_;
    selectedRow_=selected;
    if (changed && hasCaptureSession_) {
        syncRows();
        updateCapturePresentationFromDiscreteState();
    }
}

OpenTuneAudioProcessorEditor::PianoRollContentSync
OpenTuneAudioProcessorEditor::resolveCurrentContentSync()
{
    PianoRollContentSync sync;



    // position 从缓存选择（原节拍），稳态不再扫描会话或读快照。
    sync.isRegularVst3Capture = true;
    sync.placements = capturePlacements_;
    if (sync.placements.empty() || (selectedRow_>=0 && !pinnedClip_.isValid()))
        return sync;

    sync.activeContentKey = pinnedClip_.isValid() ? pinnedClip_ : chooseActiveCaptureContentKey(capturePlacements_,
                                                          captureActiveDisplaySegmentId_,
                                                          processorRef_.getPosition());
    for (size_t i = 0; i < sync.placements.size(); ++i) {
        if (sync.placements[i].contentKey == sync.activeContentKey) {
            sync.activePlacementIdentity = PianoRollPlacementIdentity{
                sync.placements[i].contentKey, sync.placements[i].projection};
            sync.activeSnapshot = capturePlacementSnapshots_[i];
            break;
        }
    }
    if (!sync.activePlacementIdentity.has_value())
        sync.activeContentKey = {};

    sync.timelineViewStartSeconds = 0.0;
    sync.timelineViewEndSeconds = captureTimelineViewEndSeconds_;

    return sync;
}

void OpenTuneAudioProcessorEditor::refreshCaptureProjectionCache()
{
    capturePlacements_.clear();
    capturePlacementSnapshots_.clear();
    captureActiveDisplaySegmentId_ = 0;
    captureTimelineViewEndSeconds_ = 0.0;


    auto* session = processorRef_.getCaptureSession();
    hasCaptureSession_ = session != nullptr;
    if (session == nullptr)
        return;

    const int group=studioGroup();
    captureActiveDisplaySegmentId_ = 0;
    std::vector<StudioClip> choices;
    std::map<ContentKey,std::shared_ptr<const EditableContentSnapshot>> references;
    int selected = -1;
    auto append = [&](std::shared_ptr<Vst3EditLink> peer) {
        Vst3EditLink::Lease target(&processorRef_,peer,group);
        if (!target || !target->getCaptureSession()) return;
        auto* source = target->getCaptureSession();
        const bool current = peer == activePeer_;
        const int id = target->editLink->id;
        const auto first=choices.size();
        const auto state=source->getGlobalState();
        juce::String name;
        {
            std::lock_guard<std::recursive_mutex> lock(target->editLink->gate);
            name=target->editLink->hostTrackName;
        }
        if (name.isEmpty()) name=choirText("未命名轨道 ")+juce::String(id);
        auto addRow=[&](ContentKey key,ContentTimelineProjection projection) {
            choices.push_back({name,peer,key,projection,uint64_t(id),id,
                state==Capture::SessionState::HasCapturing,state==Capture::SessionState::HasProcessing});
        };
        if (current) captureActiveDisplaySegmentId_ = source->getActiveDisplaySegmentId();
        for (const auto& segment : source->listEditedSegments()) {
            const auto projection = makeCaptureSegmentProjection(segment);
            auto key = segment.contentKey;
            auto snapshot = target->getContentSnapshot(key);
            if (!snapshot) continue;
            if (current && key==pinnedClip_) selected=int(choices.size());
            addRow(key,projection);
            if (!current && !shownTracks_.count(choices.back().track())) continue;
            if (!current) {
                key.sourceWindowDiscriminator = (uint64_t(1)<<63) | static_cast<uint64_t>(id);
                if (const auto old=referenceClips_.find(key); old!=referenceClips_.end()
                    && old->second->pitchCurve==snapshot->pitchCurve
                    && old->second->audioRevision==snapshot->audioRevision
                    && old->second->notesRevision==snapshot->notesRevision
                    && old->second->contentRevision==snapshot->contentRevision
                    && old->second->timeGrid==snapshot->timeGrid)
                    snapshot=old->second;
                references[key] = snapshot;
            }
            capturePlacements_.push_back(makePlacement(key,projection,UIColors::noteBlock));
            capturePlacementSnapshots_.push_back(snapshot);
            captureTimelineViewEndSeconds_ = std::max(captureTimelineViewEndSeconds_,projection.timelineEndSeconds());
        }
        if (choices.size()==first) addRow({},{});
    };
    append({});
    {
        for (auto weak : Vst3EditLink::registry()) {
            auto peer = weak.lock();
            if (peer && peer != processorRef_.editLink && peer->group == group) append(peer);
        }
    }
    if (references != referenceClips_) pianoRoll_.requestContentRedraw();
    referenceClips_ = std::move(references);
    {
        if (selected < 0) {
            for (int i=0;i<static_cast<int>(choices.size());++i) {
                const auto& row = choices[i];
                if (row.peer==activePeer_ && (selected<0 || row.key.objectId==captureActiveDisplaySegmentId_))
                    selected = i;
            }
            pinnedClip_ = selected>=0 ? choices[selected].key : ContentKey{};
        }
        rebuildStudioList(std::move(choices), selected);
    }
}

bool OpenTuneAudioProcessorEditor::keyPressed(const juce::KeyPress& key)
{
    if (onboardingOverlay_ != nullptr && onboardingOverlay_->isActive())
        return true;

    if(coral_ && coral_->picker && coral_->picker->isVisible()) return coral_->picker->keyPressed(key);
    if(coral_ && coral_->options && coral_->options->isVisible())
        return coral_->options->keyPressed(key);
    if(coral_ && coral_->sheet && coral_->sheet->isVisible())
        return coral_->sheet->keyPressed(key);
    return handleEditorShortcut(key);
}

bool OpenTuneAudioProcessorEditor::handleEditorShortcut(const juce::KeyPress& key)
{
    const int keyCode = key.getKeyCode();
    const bool unmodifiedArrow = !key.getModifiers().isAnyModifierKeyDown()
        && (keyCode == juce::KeyPress::upKey || keyCode == juce::KeyPress::downKey
            || keyCode == juce::KeyPress::leftKey || keyCode == juce::KeyPress::rightKey);
    if (unmodifiedArrow && pianoRoll_.hasKeyboardFocus(true))
        return pianoRoll_.keyPressed(key);

    if (pianoRoll_.handleViewportShortcut(key))
        return true;

    const auto& shortcutSettings = appPreferences_.getState().shared.shortcuts;

    if (KeyShortcutConfig::matchesShortcut(shortcutSettings, KeyShortcutConfig::ShortcutId::Undo, key)) {
        undoRequested();
        return true;
    }

    if (KeyShortcutConfig::matchesShortcut(shortcutSettings, KeyShortcutConfig::ShortcutId::Redo, key)) {
        redoRequested();
        return true;
    }

    // Keep graph tools reachable after clicking a toolbar button.
    if (pianoRoll_.isOpenDyne() && !pianoRoll_.hasKeyboardFocus(true)
        && dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) == nullptr) {
        using Id = KeyShortcutConfig::ShortcutId;
        for (auto id : {Id::ToolODSelect, Id::ToolODPitch, Id::ToolODPitchModulation, Id::ToolODPitchDrift,
                        Id::ToolODVolumeEnvelope, Id::ToolDyneSeparation, Id::ToolDynePan, Id::ToolTimeTool})
            if (KeyShortcutConfig::matchesShortcut(shortcutSettings, id, key)) return pianoRoll_.keyPressed(key);
        if (!key.getModifiers().isAnyModifierKeyDown() &&
            (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey ||
             key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey))
            return pianoRoll_.keyPressed(key);
    }
    if (pianoRoll_.isLineOnlyMode() && !pianoRoll_.isOpenDyne() && !pianoRoll_.hasKeyboardFocus(true)
        && dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) == nullptr) {
        using Id = KeyShortcutConfig::ShortcutId;
        for (auto id : {Id::ToolRange, Id::ToolGlue, Id::ToolPan, Id::ToolODScissors, Id::ToolAutoTune,
                        Id::ToolSelect, Id::ToolHandDraw, Id::ToolLineAnchor})
            if (KeyShortcutConfig::matchesShortcut(shortcutSettings, id, key)) return pianoRoll_.keyPressed(key);
    }
    return false;
}

void OpenTuneAudioProcessorEditor::parameterChanged(AudioEditingScheme::ParameterId id, float value)
{
    if (id == AudioEditingScheme::ParameterId::RetuneSpeed && pianoRoll_.isLineOnlyMode() && !pianoRoll_.isOpenDyne()) {
        // 「校正速度」旋钮 = 锚点力度（AutoTune 式 Retune Speed）：0..1，默认 0.4（40%）。
        // 100%=立刻完全贴到目标线；越低越慢滑向目标线、原唱颤音保留越多；0%=不修音。
        const float strength = juce::jlimit(0.0f, 1.0f, value);
        pianoRoll_.setLineSnapStrength(strength, true);
        parameterPanel_.setRetuneSpeed(pianoRoll_.getLineSnapStrength() * 100.0f);
        return;
    }
    const auto result = pianoRoll_.editParameter(id, value);
    if (result.status == AudioEditingScheme::ParameterEditStatus::NoTarget)
        pianoRoll_.setCreationDefault(id, value);
    syncParameterPanelFromSelection(result.status == AudioEditingScheme::ParameterEditStatus::Failed);
    announceParameterEdit(id, result);
}

void OpenTuneAudioProcessorEditor::noteSplitChanged(float value)
{
    // NoTarget 时 editParameter 内部已回落更新创建默认值
    const auto result = pianoRoll_.editParameter(AudioEditingScheme::ParameterId::NoteSplit, value);
    syncParameterPanelFromSelection(result.status == AudioEditingScheme::ParameterEditStatus::Failed);
    announceParameterEdit(AudioEditingScheme::ParameterId::NoteSplit, result);
}

void OpenTuneAudioProcessorEditor::announceParameterEdit(AudioEditingScheme::ParameterId id,
                                                          const AudioEditingScheme::ParameterEditResult& result)
{
    // Only while a panel control has focus (keyboard use). Arrow changes arrive here once the
    // keys stop (AccessibleKnob), typed values and Backspace at once.
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (focused == nullptr || !parameterPanel_.isParentOf(focused))
        return;
    const auto text = pianoRoll_.describeParameterEdit(id, result);
    if (text.isNotEmpty())
        a11y::announce(*focused, text, a11y::SpeechQueue::keepAll);
}

void OpenTuneAudioProcessorEditor::toolSelected(int toolId)
{
    if (toolId < 0 || toolId > static_cast<int>(ToolId::RestorePitch)) {
        return;
    }

    const auto tool = static_cast<ToolId>(toolId);
    pianoRoll_.setCurrentTool(tool);
}

void OpenTuneAudioProcessorEditor::importAudioRequested()
{
#if JucePlugin_Build_AU
    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
                                                "Import Audio",
                                                "Please import audio from your DAW in "
                                                    + juce::String(kHostPluginFormatName) + " mode.");
#else
    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
                                                 LOC(kImportAudioDialog),
                                                 LOC(kVst3ImportAudio));
#endif
}

void OpenTuneAudioProcessorEditor::exportAudioRequested(MenuBarComponent::ExportType exportType)
{
    juce::ignoreUnused(exportType);
#if JucePlugin_Build_AU
    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
                                                "Export Audio",
                                                "Please render/export from your DAW in "
                                                    + juce::String(kHostPluginFormatName) + " mode.");
#else
    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
                                                 LOC(kExportAudio),
                                                 LOC(kVst3ExportAudio));
#endif
}

void OpenTuneAudioProcessorEditor::openProjectRequested()
{
    showHostManagedMessage(&contentRoot_, LOC(kOpenProjectDialog),
                           LOC(kProjectFileManagementStandalone));
}

void OpenTuneAudioProcessorEditor::saveProjectRequested()
{
    showHostManagedMessage(&contentRoot_, LOC(kSaveProject),
                           LOC(kProjectFileManagementStandalone));
}

void OpenTuneAudioProcessorEditor::saveProjectAsRequested()
{
    showHostManagedMessage(&contentRoot_, LOC(kSaveProjectAs),
                           LOC(kProjectFileManagementStandalone));
}

void OpenTuneAudioProcessorEditor::openRecentProjectRequested(const juce::File&)
{
    showHostManagedMessage(&contentRoot_, LOC(kOpenRecentProject),
                           LOC(kProjectFileManagementStandalone));
}

void OpenTuneAudioProcessorEditor::clearRecentProjectsRequested()
{
    // No-op in VST3 mode
}

void OpenTuneAudioProcessorEditor::preferencesRequested()
{
    showPreferencesDialog();
}

void OpenTuneAudioProcessorEditor::showPreferencesDialog()
{
    if(coral_)coral_->showOptions();
}

void OpenTuneAudioProcessorEditor::helpRequested()
{
#if JucePlugin_Build_AU
    showHostManagedMessage(&contentRoot_, "Help",
                           "Open the host DAW plugin help/manual entry for "
                               + juce::String(kHostPluginFormatName) + " usage guidance.");
#else
    showHostManagedMessage(&contentRoot_, LOC(kHelpDialog),
                           LOC(kVst3Help));
#endif
}

void OpenTuneAudioProcessorEditor::aboutRequested()
{
    AboutDialogContent::show(&contentRoot_);
}

void OpenTuneAudioProcessorEditor::showWaveformToggled(bool shouldShow)
{
    appPreferences_.setWaveformVisible(shouldShow);
    pianoRoll_.setShowWaveform(shouldShow);
}

void OpenTuneAudioProcessorEditor::showPianoKeyboardToggled(bool shouldShow)
{
    appPreferences_.setShowPianoKeyboard(shouldShow);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::scaleAssistToggled(bool enabled)
{
    appPreferences_.setScaleAssistEnabled(enabled);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::pitchCenterLineToggled(bool enabled)
{
    appPreferences_.setPitchCenterLineEnabled(enabled);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::lineOnlyModeToggled(bool enabled)
{
    appPreferences_.setLineOnlyModeEnabled(enabled);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::guideDefaultChanged(float strength)
{
    appPreferences_.setLineSnapStrength(strength);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::snapToNoteToggled(bool enabled)
{
    appPreferences_.setSnapToNoteEnabled(enabled);
    syncSharedAppPreferences();
}

void OpenTuneAudioProcessorEditor::noteNameModeChanged(NoteNameMode noteNameMode)
{
    if (appPreferences_.getState().shared.pianoRollVisualPreferences.noteNameMode != noteNameMode) {
        appPreferences_.setNoteNameMode(noteNameMode);
    }

    syncSharedAppPreferences();
    menuBar_.repaint();
}

void OpenTuneAudioProcessorEditor::showUnvoicedFramesToggled(bool shouldShow)
{
    if (appPreferences_.getState().shared.pianoRollVisualPreferences.showUnvoicedFrames != shouldShow) {
        appPreferences_.setShowUnvoicedFrames(shouldShow);
    }

    syncSharedAppPreferences();
    menuBar_.repaint();
}

void OpenTuneAudioProcessorEditor::themeChanged(ThemeId themeId)
{
    if (appPreferences_.getState().shared.theme != themeId) {
        appPreferences_.setTheme(themeId);
    }

    applyThemeToEditor(themeId);
}

void OpenTuneAudioProcessorEditor::applyThemeToEditor(ThemeId themeId)
{

    appliedThemeId_ = themeId;
    UIColors::applyTheme(themeId);

    if (themeId==ThemeId::Aurora || themeId==ThemeId::MilkCoral) {
        auroraLookAndFeel_.refreshPalette();
        setLookAndFeel(&auroraLookAndFeel_);
    } else {
        setLookAndFeel(&openTuneLookAndFeel_);
        openTuneLookAndFeel_.setColour(juce::TextButton::buttonColourId, UIColors::buttonNormal);
        openTuneLookAndFeel_.setColour(juce::TextButton::buttonOnColourId, UIColors::accent);
        openTuneLookAndFeel_.setColour(juce::TextButton::textColourOffId, UIColors::textPrimary);
        openTuneLookAndFeel_.setColour(juce::TextButton::textColourOnId, UIColors::textPrimary);
    }

    // Install process-wide default so independent DialogWindow title bars and
    // ordinary JUCE controls use the project theme.
    AuroraLookAndFeel::installAsDefault();
    if(coral_){
        coral_->dress(timeAmount_);
        coral_->dress(pitchAmount_);
        if(desk_)coral_->dress(desk_->strength);
    }
    topBar_.applyTheme();
    parameterPanel_.applyTheme();
    pianoRoll_.setPlayheadColour(UIColors::playhead);
    sendLookAndFeelChange();
    pianoRoll_.requestThemeRedraw();
    repaint();
}

void OpenTuneAudioProcessorEditor::undoRequested()
{
    parameterPanel_.commitPendingEdits();
    if(desk_ && desk_->replay(false))return;
    // Accessibility: sighted users see what came back; tell screen readers which action was undone.
    auto writer = pianoRoll_.editTarget();
    if (!writer) return;
    if (auto* action = writer->getUndoManager().undo()) {
        refreshCaptureProjectionCache();
        if (syncContentProjectionToPianoRoll().presentedIdentityChanged)
            markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::ActiveContent);
        pianoRoll_.onNotesRevisionChanged();
        a11y::announce(pianoRoll_, Loc::format(LOC_RAW("Undone: {0}"), action->getDescription()));
    } else {
        a11y::announce(pianoRoll_, LOC_RAW("Nothing to undo"));
    }
}

void OpenTuneAudioProcessorEditor::redoRequested()
{
    parameterPanel_.commitPendingEdits();
    if(desk_ && desk_->replay(true))return;
    auto writer = pianoRoll_.editTarget();
    if (!writer) return;
    if (auto* action = writer->getUndoManager().redo()) {
        refreshCaptureProjectionCache();
        if (syncContentProjectionToPianoRoll().presentedIdentityChanged)
            markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::ActiveContent);
        pianoRoll_.onNotesRevisionChanged();
        a11y::announce(pianoRoll_, Loc::format(LOC_RAW("Redone: {0}"), action->getDescription()));
    } else {
        a11y::announce(pianoRoll_, LOC_RAW("Nothing to redo"));
    }
}

void OpenTuneAudioProcessorEditor::mouseTrailThemeChanged(MouseTrailConfig::TrailTheme theme)
{
    juce::ignoreUnused(theme);
}

void OpenTuneAudioProcessorEditor::cursorStyleChanged(CursorStyleId style)
{
    juce::ignoreUnused(style);
}

void OpenTuneAudioProcessorEditor::playRequested()
{
}

void OpenTuneAudioProcessorEditor::pauseRequested()
{
}

void OpenTuneAudioProcessorEditor::stopRequested()
{
}

void OpenTuneAudioProcessorEditor::timelineDisplayModeChanged(TimelineDisplayMode mode)
{
    timelineDisplayMode_ = mode;
    appPreferences_.setTimelineDisplayMode(mode);
    transportBar_.setTimelineDisplayMode(mode);
    pianoRoll_.setTimelineDisplayMode(mode);
}

void OpenTuneAudioProcessorEditor::viewToggled(bool workspaceView)
{
    juce::ignoreUnused(workspaceView);
    // VST3: always single-clip piano view, ignore workspace view toggle
    transportBar_.setWorkspaceView(false);
    pianoRoll_.setVisible(true);
    pianoRoll_.grabKeyboardFocus();
    resized();
    repaint();
}

void OpenTuneAudioProcessorEditor::loopToggled(bool enabled)
{

    juce::ignoreUnused(enabled);
}

void OpenTuneAudioProcessorEditor::bpmChanged(double newBpm)
{

    juce::ignoreUnused(newBpm);
}

void OpenTuneAudioProcessorEditor::timeSignatureChanged(int numerator, int denominator)
{

    juce::ignoreUnused(numerator);
    juce::ignoreUnused(denominator);
}

void OpenTuneAudioProcessorEditor::scaleChanged(int rootNote, int scaleType)
{
    if (suppressScaleChangedCallback_) {
        return;
    }

    const int clampedRoot = juce::jlimit(0, 11, rootNote);
    const int clampedType = juce::jlimit(1, 8, scaleType);
    Vst3EditLink::Lease writer(&processorRef_,activePeer_,studioGroup());
    if (!writer) return;
    writer->syncProjectScale(clampedRoot,clampedType);
    transportBar_.setScale(clampedRoot,clampedType);
    pianoRoll_.setScale(clampedRoot,clampedType);
    if (coral_) coral_->refresh();
}



void OpenTuneAudioProcessorEditor::externalEditRequested()
{
    if (activePeer_) return;
    // 会话状态与启动委托给 Processor（Editor 销毁不清会话）。
    const auto activeKey = resolveCurrentContentKey();
    const auto snapshot = processorRef_.getContentSnapshot(activeKey);
    if (processorRef_.externalEditLaunchRequested(activeKey, snapshot ? *snapshot : EditableContentSnapshot{})) {
        refreshCaptureProjectionCache();
        if (syncContentProjectionToPianoRoll().presentedIdentityChanged)
            markEditorLocalDiscreteDirty(OpenTuneAudioProcessor::EditorDiscrete::ActiveContent);
        return;
    }

    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
                                                LOC(kExternalEdit),
                                                snapshot != nullptr && snapshot->audioBuffer != nullptr
                                                    && snapshot->audioBuffer->getNumSamples() > 0
                                                    ? LOC(kExternalEditUnavailable)
                                                    : LOC(kExternalEditNeedsAudio));
}

void OpenTuneAudioProcessorEditor::recordRequested()
{
    if (hasCaptureSession_ && selectedRow_>=0 && size_t(selectedRow_)<studioClips_.size()) {
        toggleCaptureBank(studioClips_[size_t(selectedRow_)].track());
        return;
    }
    if (auto* session = processorRef_.getCaptureSession()) {
        AppLogger::log("VST3 recordRequested mode=regular-vst3 processor="
            + juce::String::toHexString(reinterpret_cast<uintptr_t>(&processorRef_)));

        // 录音语义：已存在 Capturing 段时本次请求停止录音；否则创建一个新 take。
        using OpenTune::Capture::SessionState;
        if (session->getGlobalState() == SessionState::HasCapturing) {
            session->stopCapture();
            AppLogger::log("VST3 Capture: take stopped");
        } else if (session->armNewCapture()) {
            AppLogger::log("VST3 Capture: take armed");
        }
        return;
    }

    OpenTune::ConfirmDialogContent::showMessage(&contentRoot_,
#if JucePlugin_Build_AU
                                                "Read Audio",
                                                "This " + juce::String(kHostPluginFormatName)
                                                    + " instance is not ready for audio capture.");
#else
                                                LOC(kTooltipRecord),
                                                LOC(kVst3ReadAudioNotReady));
#endif
    return;
}

void OpenTuneAudioProcessorEditor::playheadPositionChangeRequested(double timeSeconds)
{
    juce::ignoreUnused(timeSeconds);
}

bool OpenTuneAudioProcessorEditor::pointerShortcutRequested(KeyShortcutConfig::ShortcutId id)
{
    switch (id) {
        case KeyShortcutConfig::ShortcutId::Undo:
            undoRequested();
            return true;
        case KeyShortcutConfig::ShortcutId::Redo:
            redoRequested();
            return true;
        default:
            return false;
    }
}

void OpenTuneAudioProcessorEditor::autoTuneRequested()
{
    if (activePeer_) return;
    const auto activeKey = resolveCurrentContentKey();
    AppLogger::log("AutoTune: vst3 request contentKey.objectId=" + juce::String(static_cast<juce::int64>(activeKey.objectId)));
    if (!activeKey.isValid()) {
        OpenTune::ConfirmDialogContent::showMessage(
            &contentRoot_,
            LOC(kAutoDialog),
            LOC(kAutoNeedsEditableClip));
        return;
    }

    OriginalF0State f0State = OriginalF0State::NotRequested;
    if (auto snap = processorRef_.getContentSnapshot(activeKey))
        f0State = snap->originalF0State;

    if (f0State == OriginalF0State::Extracting) {
        OpenTune::ConfirmDialogContent::showMessage(
            &contentRoot_,
            LOC(kOriginalF0),
            LOC(kOriginalF0Extracting));
        return;
    }

    if (f0State == OriginalF0State::Failed) {
        auto reason = processorRef_.getContentSnapshot(activeKey);
        juce::String failureReason = reason != nullptr
            ? juce::String(reason->originalF0FailureReason)
            : juce::String{};
        if (failureReason.isEmpty())
            failureReason = "OriginalF0 failure detail is unavailable at the content owner";
        OpenTune::ConfirmDialogContent::showMessage(
            &contentRoot_,
            LOC(kOriginalF0),
            LOC(kOriginalF0ExtractionFailed) + "\n\nReason: " + failureReason);
        return;
    }

    if (f0State != OriginalF0State::Ready) {
        OpenTune::ConfirmDialogContent::showMessage(
            &contentRoot_,
            LOC(kOriginalF0),
            LOC(kOriginalF0NotReadyForClip));
        return;
    }

    const auto result = pianoRoll_.applyAutoTuneToSelection();
    AppLogger::log("AutoTune: vst3 apply result=" + juce::String(result.applied() ? "true" : "false")
        + " message=" + result.message());
    if (!result.applied()) {
        // NoChange = 最终修正已达成：静默，不弹窗
        if (result.status != PianoRollComponent::AutoTuneApplyStatus::NoChange) {
            OpenTune::ConfirmDialogContent::showMessage(
                &contentRoot_,
                LOC(kAutoDialog),
                result.message());
        } else {
            // No dialog by design, but without sight the button seemed to do nothing.
            a11y::announce(pianoRoll_, LOC_RAW("Already corrected"));
        }
        return;
    }
    a11y::announce(pianoRoll_, LOC_RAW("AUTO correction applied"));

}

void OpenTuneAudioProcessorEditor::pitchShiftRequested()
{
    if (activePeer_) return;
    const auto activeKey = resolveCurrentContentKey();
    if (!activeKey.isValid()) return;

    PitchShiftSettings currentSettings = PitchShiftSettings::identity();
        currentSettings = processorRef_.getPitchShiftSettings(activeKey);

    auto* content = new OpenTune::PitchShiftDialogContent(currentSettings);
    content->setDialogParent(&contentRoot_);

    auto commands = getContentCommandsShared();
    // 直接使用 content 的确认/重置回调提交 undo；PitchShiftDialogContent 在回调后自行
    // closeParentDialog()，不额外创建非拥有的生命周期 helper（避免裸组件泄漏）。
    content->setOnConfirm([safeThis = juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(this),
                           activeKey, currentSettings, commands](const OpenTune::PitchShiftSettings& newSettings) {
        if (safeThis == nullptr) return;
        if (newSettings != currentSettings && commands != nullptr)
            commands->commitPitchShiftEdit(activeKey, newSettings);
    });

    content->setOnReset([safeThis = juce::Component::SafePointer<OpenTuneAudioProcessorEditor>(this),
                         activeKey, currentSettings, commands]() {
        if (safeThis == nullptr) return;
        const auto identity = OpenTune::PitchShiftSettings::identity();
        if (identity != currentSettings && commands != nullptr)
            commands->commitPitchShiftEdit(activeKey, identity);
    });

    auto options = juce::DialogWindow::LaunchOptions();
    options.content.setOwned(content);
    options.dialogTitle = LOC(kPitchShift);
    options.dialogBackgroundColour = UIColors::backgroundDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = false;
    options.resizable = false;
    options.componentToCentreAround = &contentRoot_;
    pianoRoll_.grabKeyboardFocus();
    options.launchAsync();
}

void OpenTuneAudioProcessorEditor::currentToolChanged(ToolId tool)
{
    parameterPanel_.setActiveTool(static_cast<int>(tool));
    if(coral_)coral_->refresh();
    if(desk_ && desk_->timing()!=desk_->visible)resized();
}

void OpenTuneAudioProcessorEditor::parameterTargetWillChange(
    PianoRollComponent::Listener::ParameterTargetChangePolicy policy)
{
    if (policy == PianoRollComponent::Listener::ParameterTargetChangePolicy::Commit)
        parameterPanel_.commitPendingEdits();
    else
        parameterPanel_.cancelPendingEdits();
}

void OpenTuneAudioProcessorEditor::parameterTargetDidChange()
{
    syncParameterPanelFromSelection();
}

void OpenTuneAudioProcessorEditor::pitchCurveEdited(int startFrame, int endFrame)
{
    AppLogger::log("AutoTune: pitchCurveEdited startFrame=" + juce::String(startFrame) + " endFrame=" + juce::String(endFrame));
}

void OpenTuneAudioProcessorEditor::overviewNavigateRequested(double visibleStartSeconds,
                                                             double pixelsPerSecond)
{
    pianoRoll_.navigateFromOverview({
        TimelineViewportRequest::Kind::Manual,
        TimelineViewportRequest::ViewKind::PianoRoll,
        visibleStartSeconds,
        0.0,  // Manual 分支不使用 currentVisibleStartSeconds
        0.0,
        pianoRoll_.timelinePolicyViewportWidth(),
        pixelsPerSecond
    });
}

OpenTuneAudioProcessorEditor::PianoRollContentSync
OpenTuneAudioProcessorEditor::syncContentProjectionToPianoRoll()
{
    auto sync = resolveCurrentContentSync();
    ProjectScale manual;
    {
        Vst3EditLink::Lease selected(&processorRef_,activePeer_,studioGroup());
        if (selected) manual=selected->projectScale();
    }
    if (manual.packed && (transportBar_.coralRoot()!=manual.root() || transportBar_.coralScale()!=manual.type()
                         || lastResolvedScaleContentKey_!=sync.activeContentKey
                         || lastResolvedScaleRootNote_!=manual.root() || lastResolvedScaleType_!=manual.type())) {
        transportBar_.setScale(manual.root(),manual.type());
        pianoRoll_.setScale(manual.root(),manual.type());
        lastResolvedScaleContentKey_=sync.activeContentKey;
        lastResolvedScaleRootNote_=manual.root();
        lastResolvedScaleType_=manual.type();
        if (coral_) coral_->refresh();
    }
    const bool identityChanged = sync.activePlacementIdentity.has_value() != presentedPlacementIdentity_.has_value()
        || (sync.activePlacementIdentity.has_value() && !(*sync.activePlacementIdentity == *presentedPlacementIdentity_));
    // 活动内容切换（投影 identity 的 owner 修改点）：由返回值同拍并入心跳消费；

    sync.presentedIdentityChanged = identityChanged;
    // Save old placement viewport before switch
    if (identityChanged)
        rememberPresentedPianoRollViewport();

    if (!sync.hasPlacements()) {
        presentedPlacementIdentity_.reset();
        // 同一 ContentKey 经空状态重新进入时强制首显
        lastResolvedScaleContentKey_ = ContentKey{};
        lastPianoRollContentKey_ = ContentKey{};
        lastPianoRollCurve_.reset();
        lastPianoRollBuffer_.reset();
        lastPianoRollSampleRate_ = 0;
        pianoRoll_.setGuidePlacements({});
        pianoRoll_.setTimelineContentPlacements({});
        pianoRoll_.setEditedContent(ContentKey{},
                                    nullptr,
                                    nullptr,
                                    static_cast<int>(OpenTuneAudioProcessor::getStoredAudioSampleRate()),
                                    identityChanged);
        return sync;
    }

    if (!sync.hasActiveContent()) {
        presentedPlacementIdentity_.reset();
        // 同一 ContentKey 经空状态重新进入时强制首显
        lastResolvedScaleContentKey_ = ContentKey{};
        lastPianoRollContentKey_ = ContentKey{};
        lastPianoRollCurve_.reset();
        lastPianoRollBuffer_.reset();
        lastPianoRollSampleRate_ = 0;
        pianoRoll_.setEditedContent(ContentKey{},
                                    nullptr,
                                    nullptr,
                                    static_cast<int>(OpenTuneAudioProcessor::getStoredAudioSampleRate()),
                                    identityChanged);
        pianoRoll_.setTimelineContentPlacements(desk_?desk_->editablePlacements(sync.placements,sync.isRegularVst3Capture):sync.placements);
        return sync;
    }

    std::shared_ptr<const juce::AudioBuffer<float>> syncBuffer;
    std::shared_ptr<const PitchCurveSnapshot> curveSnapshot;
    DetectedKey detectedKey;
    {

        const auto& snap = sync.activeSnapshot;
        syncBuffer = snap ? snap->audioBuffer : nullptr;
        curveSnapshot = snap ? snap->pitchCurve : nullptr;
        detectedKey = snap ? snap->detectedKey : DetectedKey{};
    }

    const int syncSampleRate = static_cast<int>(OpenTuneAudioProcessor::getStoredAudioSampleRate());

    pianoRoll_.setTimelineContentPlacements(desk_?desk_->editablePlacements(sync.placements,sync.isRegularVst3Capture):sync.placements);

    // 稳态 tick 不重建可变曲线：仅 identity/snapshot/buffer/sample rate 变化时提交。
    if (identityChanged
        || sync.activeContentKey != lastPianoRollContentKey_
        || curveSnapshot != lastPianoRollCurve_
        || syncBuffer != lastPianoRollBuffer_
        || syncSampleRate != lastPianoRollSampleRate_) {
        if (sync.isRegularVst3Capture && pianoRoll_.isOpenDyne())
            if (auto writer = pianoRoll_.editTarget()) writer->initializeLocalNoteTopology(sync.activeContentKey, pianoRoll_.getCurrentAutoTuneParams());
        pianoRoll_.setEditedContent(sync.activeContentKey,
                                    curveSnapshot,
                                    syncBuffer,
                                    syncSampleRate,
                                    identityChanged);
        lastPianoRollContentKey_ = sync.activeContentKey;
        lastPianoRollCurve_ = curveSnapshot;
        lastPianoRollBuffer_ = syncBuffer;
        lastPianoRollSampleRate_ = syncSampleRate;
    }

    // Viewport restore or fit on placement switch
    if (identityChanged && sync.activePlacementIdentity.has_value()) {
        const auto savedViewport = processorRef_.readPianoRollViewport(*sync.activePlacementIdentity);
        if (savedViewport.has_value()) {
            pianoRoll_.restoreViewportState({
                {savedViewport->cameraStartSeconds, savedViewport->cameraPixelsPerSecond},
                savedViewport->pixelsPerSemitone,
                savedViewport->verticalScrollOffset
            });
        } else {
            pianoRoll_.resetUserZoomFlag();
            pianoRoll_.fitToScreen();
            if (pianoRoll_.isOpenDyne() && curveSnapshot)
                pianoRoll_.fitToAllNotes();
            else if (sync.activeContentKey.domainKind == DomainKind::RegularVST3Capture)
                pianoRoll_.requestInitialF0View(sync.activeContentKey);
        }
    }

    presentedPlacementIdentity_ = sync.activePlacementIdentity;

    if (!manual.packed && syncBuffer != nullptr) {
        const int rootNote = static_cast<int>(detectedKey.root);
        const int scaleType = OpenTune::scaleToUiScaleType(detectedKey.scale);

        // 仅当 ContentKey 或 detectedKey 映射出的 root/type 与观察基线不同才回显；
        // 基线是 content 观察值而非 UI 显示值：手动设置未持久化时不会被回读覆盖。
        if (sync.activeContentKey != lastResolvedScaleContentKey_
            || rootNote != lastResolvedScaleRootNote_
            || scaleType != lastResolvedScaleType_) {
            suppressScaleChangedCallback_ = true;
            transportBar_.setScale(rootNote, scaleType);
            suppressScaleChangedCallback_ = false;

            pianoRoll_.setScale(rootNote, scaleType);

            lastResolvedScaleContentKey_ = sync.activeContentKey;
            lastResolvedScaleRootNote_ = rootNote;
            lastResolvedScaleType_ = scaleType;
        }
    }


    return sync;
}

} // namespace OpenTune::PluginUI
