// Keep the pending root inside the popup. Only a scale button commits.
struct KeyPicker final : juce::Component {
    CoralWorkspace& ui;
    std::array<Btn,20> items;
    Rect panel;
    int pending = 0;
    explicit KeyPicker(CoralWorkspace& w) : ui(w) {
        setComponentID("xmKeyPicker");
        setWantsKeyboardFocus(true);
        setFocusContainerType(FocusContainerType::keyboardFocusContainer);
        for (int i=0; i<20; ++i) {
            auto& b=items[i];
            ui.style(b);
            b.setComponentID(i<12 ? "xmRoot"+S(i) : "xmScale"+S(i-11));
            addAndMakeVisible(b);
            b.onClick=[this,i] {
                if (!isVisible()) return;
                if (i<12) {
                    pending=i;
                    highlight();
                } else {
                    close();
                    ui.ed.scaleChanged(pending,i-11);
                }
            };
        }
    }
    ~KeyPicker() override {
        for (auto& b:items) b.setLookAndFeel(nullptr);
    }
    void highlight() {
        for (int i=0; i<20; ++i)
            items[i].setToggleState(i<12 ? i==pending : i-11==ui.ed.transportBar_.coralScale(),
                                    juce::dontSendNotification);
    }
    void open() {
        static const char* roots[]={"C","C#","D","Eb","E","F","F#","G","Ab","A","Bb","B"};
        static const char* kinds[]={"大调","小调","半音阶","和声小调","多利亚","混合利底亚","大调五声","小调五声"};
        static const char* en[]={"Major","Minor","Chromatic","Harmonic minor","Dorian","Mixolydian","Major pentatonic","Minor pentatonic"};
        for (int i=0; i<20; ++i)
            items[i].setButtonText(i<12 ? S(roots[i]) : ui.tr(kinds[i-12],en[i-12]));
        pending=std::clamp(ui.ed.transportBar_.coralRoot(),0,11);
        highlight();
        setBounds(ui.root.getLocalBounds());
        resized();
        setVisible(true);
        toFront(true);
        if (isShowing()) grabKeyboardFocus();
    }
    void resized() override {
        auto& anchor=ui.btn[Key];
        const int x=std::clamp(anchor.getBounds().getCentreX()-183,6,std::max(6,getWidth()-372));
        panel={x,anchor.getBottom()+5,366,294};
        for (int i=0; i<12; ++i)
            items[i].setBounds(x+14+(i%3)*56,panel.getY()+42+(i/3)*60,50,54);
        for (int i=0; i<8; ++i)
            items[i+12].setBounds(x+196,panel.getY()+42+i*30,156,26);
    }
    void paint(G& g) override {
        const auto box=panel.toFloat();
        g.setColour(juce::Colours::black.withAlpha(.18f));
        g.fillRoundedRectangle(box.translated(0,3).expanded(2),12);
        g.setColour(paper());g.fillRoundedRectangle(box,10);
        g.setColour(line());g.drawRoundedRectangle(box,10,1);
        g.drawVerticalLine(panel.getX()+187,float(panel.getY()+14),float(panel.getBottom()-14));
        g.setFont(ft(15,true));g.setColour(ink());
        g.drawText(ui.tr("主音","Root"),panel.getX()+16,panel.getY()+7,160,30,juce::Justification::centredLeft);
        g.drawText(ui.tr("调式","Scale"),panel.getX()+202,panel.getY()+7,150,30,juce::Justification::centredLeft);
    }
    void close() {
        setVisible(false);
        if (ui.btn[Key].isShowing()) ui.btn[Key].grabKeyboardFocus();
    }
    bool keyPressed(const juce::KeyPress& k) override {
        if (k==juce::KeyPress::escapeKey) close();
        return k.getKeyCode()!=juce::KeyPress::tabKey;
    }
    void mouseDown(const juce::MouseEvent& e) override {
        if (!panel.contains(e.getPosition())) close();
    }
    void focusOfChildComponentChanged(FocusChangeType) override {
        if (isVisible() && !hasKeyboardFocus(true)) setVisible(false);
    }
    void focusLost(FocusChangeType) override {
        if (isVisible() && !hasKeyboardFocus(true)) setVisible(false);
    }
};
std::unique_ptr<KeyPicker> picker;
