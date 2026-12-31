#pragma once
#include "UIColors.h"

namespace OpenTune {
// One non-interactive overlay per editor, including custom icon buttons.
// The hit rectangle and popup anchor stay fixed throughout the animation.
class PressFeedback final : public juce::Component, private juce::Timer {
public:
    PressFeedback() {
        setInterceptsMouseClicks(false,false);
        setAccessible(false);
        setWantsKeyboardFocus(false);
    }
    void watch(juce::Component& owner) {
        root=&owner;
        owner.addMouseListener(this,true);
    }
    ~PressFeedback() override {
        stopTimer();
        if (root) root->removeMouseListener(this);
    }
    void mouseDown(const juce::MouseEvent& event) override {
        if (!root || !event.mods.isLeftButtonDown()) return;
        for(auto* c=event.eventComponent;c && c!=root.getComponent();c=c->getParentComponent()) {
            if (!dynamic_cast<juce::Button*>(c) && !dynamic_cast<juce::ComboBox*>(c)) continue;
            if (!c->isEnabled()) return;
            target=c;
            started=juce::Time::getMillisecondCounterHiRes();
            root->addAndMakeVisible(this);
            setBounds(root->getLocalArea(c,c->getLocalBounds()));
            toFront(false);
            startTimerHz(30);
            repaint();
            return;
        }
    }
    void paint(juce::Graphics& g) override {
        auto b=getLocalBounds().toFloat().reduced(1.25f);
        if (b.isEmpty()) return;
        g.setColour(UIColors::textPrimary.withAlpha(.085f*(1.f-progress())));
        g.fillRoundedRectangle(b,5.f);
    }
private:
    float progress() const {
        return juce::jlimit(0.f,1.f,float((juce::Time::getMillisecondCounterHiRes()-started)/105.));
    }
    void timerCallback() override {
        if (!root || !target || !target->isVisible() || progress()>=1.f) {
            stopTimer(); setVisible(false); target=nullptr; return;
        }
        repaint();
    }
    juce::Component::SafePointer<juce::Component> root,target;
    double started=0.;
};
}
