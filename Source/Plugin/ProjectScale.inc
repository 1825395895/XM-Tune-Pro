// All fan-out is performed on the message thread. No pitch edits, undo
// transactions, render requests or persistent process-wide default.
ProjectScale OpenTuneAudioProcessor::projectScale() const
{
    if (auto* capture = getCaptureSession()) return capture->projectScale();
    return {};
}

void OpenTuneAudioProcessor::syncProjectScale(int root, int type)
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    auto choice = projectScale();
    const bool manual = root >= 0 && root < 12 && type >= 1 && type <= 8;
    auto path = editLink->hostProjectPath;
    auto group = editLink->group.load();
    auto links = Vst3EditLink::registry();
    const auto matches = [&](const auto& peer) {
        if (peer == editLink) return true;
        if (path.isNotEmpty() || peer->hostProjectPath.isNotEmpty())
            return path.isNotEmpty() && path == peer->hostProjectPath;
        // Bank 0 is process-wide discovery, not evidence of a common project.
        return group > 0 && peer->group.load() == group;
    };
    auto visit = [&](auto fn) {
        for (auto& weak : links) {
            auto peer = weak.lock();
            if (!peer || !matches(peer)) continue;
            Vst3EditLink::Lease lease(nullptr, peer, peer->group.load());
            if (lease) fn(*lease.processor);
        }
    };
    visit([&](auto& proc) {
        const auto candidate = proc.projectScale();
        if (candidate.newerThan(choice)) choice = candidate;
    });
    if (manual) choice = ProjectScale::confirm(root, type, choice.packed);
    if (!choice.packed) return;
    visit([&](auto& proc) {
        if (!choice.newerThan(proc.projectScale())) return;
        if (auto* session = proc.getCaptureSession()) {
            session->installProjectScale(choice);
            proc.markEditorDiscreteDirty(EditorDiscrete::Capture);
            if (choice.live)
                proc.updateHostDisplay(juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged(true));
        }
    });
}

void OpenTuneAudioProcessor::requestScaleSync()
{
    juce::MessageManager::callAsync([weak = std::weak_ptr<Vst3EditLink>(editLink)] {
        if (auto link = weak.lock()) {
            Vst3EditLink::Lease lease(nullptr,link,link->group.load());
            if (lease) lease->syncProjectScale();
        }
    });
}

void OpenTuneAudioProcessor::setHostProjectPath(juce::String path)
{
    if (!juce::File::isAbsolutePath(path)) path.clear();
    path = path.replaceCharacter('\\','/');
#if JUCE_WINDOWS
    path = path.toLowerCase();
#endif
    if (editLink->hostProjectPath == path) return;
    // Reused processor or Save As: retain local clip metadata, but never
    // broadcast a live choice issued for a different, known file.
    if (editLink->hostProjectPath.isNotEmpty()) {
        if (auto* session = getCaptureSession()) session->installProjectScale({});
    }
    editLink->hostProjectPath = path;
    requestScaleSync();
}

// Wrapper notifications can precede runtime initialisation or arrive off the UI thread.
void receiveProjectPath(juce::AudioProcessor* processor, juce::String path)
{
    if (auto* p = dynamic_cast<OpenTuneAudioProcessor*>(processor)) {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
            p->setHostProjectPath(path);
            return;
        }
        juce::MessageManager::callAsync([weak = std::weak_ptr<Vst3EditLink>(p->editLink), path] {
            if (auto link = weak.lock()) {
                Vst3EditLink::Lease lease(nullptr,link,link->group.load());
                if (lease) lease->setHostProjectPath(path);
                else link->hostProjectPath = juce::File::isAbsolutePath(path)
                    ? path.replaceCharacter('\\','/').toLowerCase() : juce::String{};
            }
        });
    }
}
