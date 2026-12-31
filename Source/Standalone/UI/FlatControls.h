#pragma once
#include "UIColors.h"

// Rendering only. JUCE remains responsible for mouse capture, value mapping,
// accessibility, edit boxes and gesture notifications.
namespace OpenTune::FlatControls {
using namespace juce;
inline Colour action(bool warm) { return Colour(warm ? 0xffeeb472 : 0xffe8b885); }
inline Colour accent() { return action(UIColors::isMilkCoralTheme()); }

inline void frame(Graphics& g, Component& c, bool over, bool down, bool selected,
                  bool outline, bool solid, Colour colour)
{
    auto b = c.getLocalBounds().toFloat().reduced(1.2f);
    if (b.isEmpty()) return;
    const bool active = c.isEnabled();
    if (!active) { over = down = solid = false; }
    if (down) b.reduce(1,1);
    if (solid || over || down || selected || outline) {
        g.setColour(solid ? (down ? colour.darker(.2f) : over ? colour.brighter(.09f) : colour)
                          : colour.withAlpha(down ? .28f : selected ? .145f : over ? .09f : .0f));
        if(solid || (outline && !selected && !over && !down && active)){
            auto base=solid?colour:UIColors::backgroundLight;
            if(down)base=base.darker(.24f);else if(over)base=base.brighter(.14f);
            g.setGradientFill(ColourGradient(base.brighter(.06f),0,b.getY(),base.darker(.085f),0,b.getBottom(),false));
        }
        g.fillRoundedRectangle(b,4);
    }
    if (outline || over || down) {
        g.setColour(over || down ? colour : UIColors::textPrimary.withAlpha(active ? .22f : .11f));
        g.drawRoundedRectangle(b,5,down ? 1.7f : 1.f);
    }
    if (selected) {
        g.setColour(solid ? Colour(0xff181b1e) : colour.withAlpha(active ? 1.f : .45f));
        g.fillRoundedRectangle(b.getCentreX()-8,b.getBottom()-4,16,2,1);
    }
    if (active && c.hasKeyboardFocus(false)) {
        g.setColour(solid ? Colour(0xff181b1e) : colour);
        g.drawRoundedRectangle(b.reduced(2),3,1.7f);
    }
}

inline void focus(Graphics& g, Slider& s, Colour color) {
    if (!s.isEnabled() || !s.hasKeyboardFocus(true)) return;
    g.setColour(color);
    g.drawRoundedRectangle(s.getLocalBounds().toFloat().reduced(1),4,1.4f);
}

inline void rail(Graphics& g, Slider& s, int x, int y, int w, int h, float p,
                 Colour color, Colour bed, Colour surface)
{
    if (w < 1 || h < 1) return;
    const bool down = s.isEnabled() && s.getThumbBeingDragged() >= 0;
    const bool over = down || (s.isEnabled() && s.isMouseOverOrDragging(true));
    if (!s.isEnabled()) color = color.withAlpha(.42f);
    float cy = y + h*.5f;
    float start = float(x), end = float(x+w);
    p = jlimit(start,end,p);
    float zero = (s.getMinimum()<0 && s.getMaximum()>0)
        ? start + w * float(s.valueToProportionOfLength(0)) : start;
    g.setColour(Colour(0xff0d1014));
    g.fillRoundedRectangle(start-1,cy-3,float(w+2),6,3);
    g.setColour(bed);
    g.fillRoundedRectangle(start,cy-2,float(w),4,2);
    for (float tick : {start, zero, end}) g.drawVerticalLine(roundToInt(tick),cy-5,cy+5);
    g.setColour(color);
    if (std::abs(p-zero)>.1f) g.fillRoundedRectangle(jmin(p,zero),cy-2,std::abs(p-zero),4,2);
    const float r = jmin(down ? 6.f : over ? 8.f : 6.6f,h*.45f);
    Rectangle<float> handle(p-r,cy-r,2*r,2*r);
    g.setColour(down ? color : UIColors::textPrimary);
    g.fillEllipse(handle);
    g.setColour(color);
    g.drawEllipse(handle,over ? 2.35f : 1.8f);
    if (down || p<=start+.1f || p>=end-.1f) {
        if (down) g.setColour(surface);
        g.fillEllipse(p-2,cy-2,4,4);
    }
    focus(g,s,color);
}

inline void dial(Graphics& g, Slider& s, Rectangle<float> box, float pos, float a, float b) {
    const bool down = s.isEnabled() && s.getThumbBeingDragged() >= 0;
    const bool over = down || (s.isEnabled() && s.isMouseOverOrDragging(true));
    const auto tint = accent().withAlpha(s.isEnabled() ? 1.f : .4f);
    const auto c = box.getCentre();
    const float r = jmin(19.f, jmin(box.getWidth(), box.getHeight())*.5f-3);
    if (r<=3) return;
    float angle = jmap(pos,a,b);
    auto arc = [&](float stop, Colour col) {
        Path p;
        p.addCentredArc(c.x,c.y,r,r,0,a,stop,true);
        g.setColour(col);
        g.strokePath(p,PathStrokeType(over ? 3.3f : 2.6f,PathStrokeType::curved,PathStrokeType::rounded));
    };
    arc(b,UIColors::textPrimary.withAlpha(.19f));
    arc(angle,tint);
    auto at = [&](float theta,float radius) {return c.getPointOnCircumference(radius,theta);};
    for (int i=0;i<=10;++i) {
        float tick=a+(b-a)*i/10.f;
        g.setColour(UIColors::textPrimary.withAlpha(.55f));
        g.drawLine(Line<float>(at(tick,r-2.5f),at(tick,r-(i%5?3.5f:5.f))),1.25f);
    }
    const auto cap=box.withSizeKeepingCentre(2*r-9,2*r-9);
    g.setGradientFill(ColourGradient(Colour(over?0xff69717a:0xff555c63),c.x,cap.getY(),Colour(0xff1e2125),c.x,cap.getBottom(),false));
    g.fillEllipse(cap);
    g.setColour(Colour(0xff111418));g.drawEllipse(cap,1.f);
    g.setColour(down ? tint : UIColors::textPrimary);
    g.drawLine(Line<float>(c,at(angle,r-3)),2.25f);
    g.fillEllipse(c.x-2,c.y-2,4,4);
    focus(g,s,tint);
}
}
