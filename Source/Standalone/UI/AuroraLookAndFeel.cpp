#include "AuroraLookAndFeel.h"
#include "FlatControls.h"
#include "AuroraTheme.h"
#include "UIColors.h"
#include "ButtonMotion.h"
#include "../../Utils/CursorTheme.h"

namespace OpenTune {

// Helper: Draw Neon Glow
void AuroraLookAndFeel::drawNeonGlow(juce::Graphics& g, juce::Path& path, juce::Colour color, float intensity)
{
    // Layered Glow for Richness
    // Inner bright core
    g.setColour(color.withAlpha(0.8f * intensity));
    g.strokePath(path, juce::PathStrokeType(1.5f));
    
    // Middle soft glow
    {
        juce::DropShadow glow;
        glow.radius = static_cast<int>(8.0f * intensity);
        glow.colour = color.withAlpha(0.4f * intensity);
        glow.offset = {0, 0};
        glow.drawForPath(g, path);
    }

    // Outer atmospheric dispersion
    {
        juce::DropShadow glow;
        glow.radius = static_cast<int>(16.0f * intensity);
        glow.colour = color.withAlpha(0.2f * intensity);
        glow.offset = {0, 0};
        glow.drawForPath(g, path);
    }
}

void AuroraLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPosProportional, float rotaryStartAngle,
                                       float rotaryEndAngle, juce::Slider& slider)
{
    FlatControls::dial(g,slider,juce::Rectangle<float>(float(x),float(y),float(width),float(height)),
                       sliderPosProportional,rotaryStartAngle,rotaryEndAngle);
}

void AuroraLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPos, float minSliderPos, float maxSliderPos,
                                       const juce::Slider::SliderStyle style, juce::Slider& slider)
{
    juce::ignoreUnused(minSliderPos, maxSliderPos);

    if (style == juce::Slider::LinearHorizontal) {
        FlatControls::rail(g,slider,x,y,width,height,sliderPos,FlatControls::accent(),
                           UIColors::textPrimary.withAlpha(.22f),UIColors::backgroundDark);
        return;
    }
    if (!slider.getProperties().contains(UIColors::auroraCustomLinearSliderProperty))
    {
        juce::LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
        return;
    }

    const bool vertical = style == juce::Slider::LinearVertical;

    auto bounds = juce::Rectangle<float>((float)x, (float)y, (float)width, (float)height);

    const float trackThickness = 4.0f;
    const float thumbDiameter = 12.0f;
    // bounds 已被 JUCE getSliderLayout 在长轴两端收缩（预留 thumb 行程），
    // 轨道占满该矩形即可，不再额外内缩。
    auto track = vertical
        ? bounds.withWidth(trackThickness).withX(bounds.getCentreX() - trackThickness * 0.5f)
        : bounds.withHeight(trackThickness).withY(bounds.getCentreY() - trackThickness * 0.5f);

    // Resting track — solid deep neutral gray-black, clearly separated from
    // the blue piano roll field
    g.setColour(juce::Colour(0xFF0F1114));
    g.fillRoundedRectangle(track, trackThickness * 0.5f);

    // Filled portion, from the minimum end up to the thumb. Same geometry as
    // the resting track: no halo effects, so both segments read equal width.
    auto fill = vertical
        ? track.withTop(juce::jlimit(track.getY(), track.getBottom(), sliderPos))
        : track.withRight(juce::jlimit(track.getX(), track.getRight(), sliderPos));
    if (!fill.isEmpty())
    {
        g.setColour(juce::Colour(Aurora::Colors::Cyan));
        g.fillRoundedRectangle(fill, trackThickness * 0.5f);
    }

    // Round thumb
    auto thumb = juce::Rectangle<float>(thumbDiameter, thumbDiameter).withCentre(vertical
        ? juce::Point<float>(bounds.getCentreX(), sliderPos)
        : juce::Point<float>(sliderPos, bounds.getCentreY()));

    const auto thumbColour = juce::Colour(Aurora::Colors::TextPrimary);
    g.setColour(thumbColour);
    g.fillEllipse(thumb);

    if (slider.isMouseOverOrDragging())
    {
        juce::Path p;
        p.addEllipse(thumb);
        drawNeonGlow(g, p, thumbColour, 1.0f);
    }
}

void AuroraLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button,
                                           const juce::Colour& backgroundColour,
                                           bool shouldDrawButtonAsHighlighted,
                                           bool shouldDrawButtonAsDown)
{
    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        FlatControls::frame(g,button,shouldDrawButtonAsHighlighted,shouldDrawButtonAsDown,
                            button.getToggleState(),true,false,FlatControls::accent());
        return;
    }

    auto bounds = button.getLocalBounds().toFloat().reduced(1.0f);
    float radius = Aurora::Style::ControlRadius;
    const auto chromeIntensity = static_cast<float>(button.getProperties().getWithDefault(
        UIColors::auroraChromeIntensityProperty, 1.0f));

    UIColors::drawAuroraButtonChrome(g,
                                     bounds,
                                     radius,
                                     shouldDrawButtonAsHighlighted,
                                     shouldDrawButtonAsDown,
                                     button.getToggleState(),
                                     {},
                                     {},
                                     nullptr,
                                     chromeIntensity);
}

void AuroraLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool)
{
    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        const bool on = button.getToggleState();
        g.setColour(!button.isEnabled()
                        ? UIColors::textDisabled
                        : button.findColour(on ? juce::TextButton::textColourOnId
                                               : juce::TextButton::textColourOffId));
    }
    else
    {
        g.setColour(button.findColour(juce::TextButton::textColourOffId));
    }
    g.setFont(getTextButtonFont(button, button.getHeight()));
    g.drawFittedText(button.getButtonText(), button.getLocalBounds().reduced(8, 2),
                     juce::Justification::centred, 2, 1.0f);
}

void AuroraLookAndFeel::drawToggleButton(juce::Graphics& g, juce::ToggleButton& button,
                                       bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        const auto fontSize = juce::jmin(15.0f, static_cast<float>(button.getHeight()) * 0.75f);
        const auto tickWidth = fontSize * 1.1f;
        auto bounds = button.getLocalBounds().toFloat();
        auto tickBounds = juce::Rectangle<float>(4.0f, (bounds.getHeight() - tickWidth) * 0.5f, tickWidth, tickWidth);
        const float checkRadius = 4.5f;

        FlatControls::frame(g,button,shouldDrawButtonAsHighlighted,shouldDrawButtonAsDown,
                            false,false,false,FlatControls::accent());
        const float hover = shouldDrawButtonAsHighlighted ? 1.f : 0.f;
        const float press = shouldDrawButtonAsDown ? 1.f : 0.f;
        const bool on = button.getToggleState();

        juce::Graphics::ScopedSaveState ss(g);
        const float scale = 1.0f - 0.06f * press;
        g.addTransform(juce::AffineTransform::scale(scale, scale, tickBounds.getCentreX(), tickBounds.getCentreY()));

        // 白色瓷面
        g.setColour(on ? juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u } : UIColors::backgroundMedium.interpolatedWith(juce::Colour { UIColors::isMilkCoralTheme()?0xff484039u:0xff384a5au }, hover));
        g.fillRoundedRectangle(tickBounds, checkRadius);

        // 描边
        g.setColour(on ? juce::Colour { UIColors::isMilkCoralTheme()?0xfffdba73u:0xff75ddc8u }
                       : juce::Colour { UIColors::isMilkCoralTheme()?0xff494e54u:0xff485868u }.interpolatedWith(juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u }, hover * 0.65f));
        g.drawRoundedRectangle(tickBounds.reduced(0.5f), checkRadius, 1.2f + 0.3f * hover);

        if (on)
        {
            // 白色对勾
            juce::Path tick;
            const auto r = tickBounds.reduced(tickWidth * 0.24f);
            tick.startNewSubPath(r.getX(), r.getCentreY() + r.getHeight() * 0.02f);
            tick.lineTo(r.getX() + r.getWidth() * 0.36f, r.getBottom() - r.getHeight() * 0.12f);
            tick.lineTo(r.getRight(), r.getY() + r.getHeight() * 0.10f);
            g.setColour(juce::Colours::white);
            g.strokePath(tick, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }

        g.setColour(button.isEnabled() ? UIColors::textPrimary : UIColors::textDisabled);
        g.setFont(fontSize);
        if (!button.getButtonText().isEmpty())
        {
            g.drawFittedText(button.getButtonText(),
                             button.getLocalBounds().withTrimmedLeft(juce::roundToInt(tickWidth) + 10)
                                                  .withTrimmedRight(2),
                             juce::Justification::centredLeft, 10);
        }
        return;
    }

    auto fontSize = juce::jmin(15.0f, (float)button.getHeight() * 0.75f);
    auto tickWidth = fontSize * 1.1f;

    auto bounds = button.getLocalBounds().toFloat();
    auto tickBounds = juce::Rectangle<float>(4.0f, (bounds.getHeight() - tickWidth) * 0.5f, tickWidth, tickWidth);
    
    float checkRadius = 4.0f;
    
    // Checkbox Background
    g.setColour(juce::Colour(Aurora::Colors::BgDeep));
    g.fillRoundedRectangle(tickBounds, checkRadius);
    
    g.setColour(juce::Colour(Aurora::Colors::BorderLight));
    g.drawRoundedRectangle(tickBounds, checkRadius, 1.0f);

    if (button.getToggleState())
    {
        g.setColour(juce::Colour(Aurora::Colors::Cyan));
        g.fillRoundedRectangle(tickBounds.reduced(3.0f), checkRadius * 0.5f);
        
        juce::Path p;
        p.addRoundedRectangle(tickBounds.reduced(3.0f), checkRadius * 0.5f);
        drawNeonGlow(g, p, juce::Colour(Aurora::Colors::Cyan), 0.8f);
    }

    g.setColour(juce::Colour(Aurora::Colors::TextPrimary));
    g.setFont(fontSize);

    if (!button.getButtonText().isEmpty())
    {
        g.drawFittedText(button.getButtonText(),
                         button.getLocalBounds().withTrimmedLeft(juce::roundToInt(tickWidth) + 10)
                                              .withTrimmedRight(2),
                         juce::Justification::centredLeft, 10);
    }
}

void AuroraLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height,
                                               juce::TextEditor& textEditor)
{
    auto bounds = juce::Rectangle<float>((float)width, (float)height);
    float radius = Aurora::Style::ControlRadius;

    UIColors::fillAuroraGlass(g, bounds, radius);
}

void AuroraLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height,
                                            juce::TextEditor& textEditor)
{
    auto bounds = juce::Rectangle<float>((float)width, (float)height);
    const auto focused = textEditor.hasKeyboardFocus(true) && !textEditor.isReadOnly();

    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        const float radius = UIColors::currentThemeStyle().fieldRadius;
        g.setColour(focused ? juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u }
                            : juce::Colour { UIColors::isMilkCoralTheme()?0xff484e54u:0xff485868u }.interpolatedWith(juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u }, textEditor.isMouseOver() ? 0.45f : 0.0f));
        g.drawRoundedRectangle(bounds.reduced(focused ? 1.0f : 0.5f), radius, focused ? 1.6f : 1.1f);
        return;
    }

    float radius = Aurora::Style::ControlRadius;

    if (focused)
        UIColors::drawAuroraGlow(g, bounds.reduced(0.5f), UIColors::knobGlow, 0.38f, 0.58f);

    UIColors::drawAuroraGlassFrame(g, bounds, radius, focused);
}

void AuroraLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                                   int buttonX, int buttonY, int buttonW, int buttonH,
                                   juce::ComboBox& box)
{
    auto bounds = juce::Rectangle<float>(static_cast<float>(width), static_cast<float>(height));
    float radius = Aurora::Style::ControlRadius;
    const auto chromeIntensity = static_cast<float>(box.getProperties().getWithDefault(
        UIColors::auroraChromeIntensityProperty, 1.0f));

    bool isActive = isButtonDown || box.isPopupActive();

    UIColors::drawAuroraButtonChrome(g,
                                     bounds.reduced(2.0f), // 与 UnifiedToolbarButton 缩进一致，视觉高度统一 36px
                                     radius,
                                     box.isMouseOver(),
                                     isButtonDown,
                                     isActive,
                                     {},
                                     {},
                                     nullptr,
                                     chromeIntensity);
    
    // Arrow
    if (buttonW > 0 && buttonH > 0)
    {
        juce::Path arrow;
        float arrowSize = 4.25f;
        float cx = buttonX + buttonW * 0.5f;
        float cy = buttonY + buttonH * 0.5f;
        
        arrow.addTriangle(cx - arrowSize, cy - arrowSize * 0.5f,
                          cx + arrowSize, cy - arrowSize * 0.5f,
                          cx, cy + arrowSize * 0.5f);
                          
        g.setColour(UIColors::textSecondary.withAlpha(isActive ? 0.78f : 0.62f));
        g.fillPath(arrow);
    }
}

int AuroraLookAndFeel::getDefaultScrollbarWidth()
{
    return UIColors::scrollBarThickness;
}

void AuroraLookAndFeel::drawScrollbar(juce::Graphics& g,
                                      juce::ScrollBar& scrollBar,
                                      int x,
                                      int y,
                                      int width,
                                      int height,
                                      bool isScrollbarVertical,
                                      int thumbStartPosition,
                                      int thumbSize,
                                      bool isMouseOver,
                                      bool isMouseDown)
{
    juce::ignoreUnused(scrollBar);

    auto bounds = juce::Rectangle<float>(static_cast<float>(x),
                                         static_cast<float>(y),
                                         static_cast<float>(width),
                                         static_cast<float>(height));
    if (bounds.isEmpty())
        return;

    const float availableThickness = isScrollbarVertical ? bounds.getWidth() : bounds.getHeight();
    const float trackThickness = juce::jmin(UIColors::scrollBarThumbThickness, availableThickness * 0.55f);
    auto track = isScrollbarVertical
        ? bounds.withWidth(trackThickness).withX(bounds.getCentreX() - trackThickness * 0.5f).reduced(0.0f, 8.0f)
        : bounds.withHeight(trackThickness).withY(bounds.getCentreY() - trackThickness * 0.5f).reduced(8.0f, 0.0f);

    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        // 奶咖珊瑚：暖灰滑轨 + 珊瑚滑块
        g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xff343a41u:0xff485868u }.withAlpha(0.70f));
        g.fillRoundedRectangle(track, trackThickness * 0.5f);

        if (thumbSize <= 0)
            return;

        auto thumb = isScrollbarVertical
            ? juce::Rectangle<float>(bounds.getCentreX() - trackThickness * 0.5f,
                                     static_cast<float>(thumbStartPosition),
                                     trackThickness,
                                     static_cast<float>(thumbSize)).reduced(0.0f, 2.0f)
            : juce::Rectangle<float>(static_cast<float>(thumbStartPosition),
                                     bounds.getCentreY() - trackThickness * 0.5f,
                                     static_cast<float>(thumbSize),
                                     trackThickness).reduced(2.0f, 0.0f);
        thumb = thumb.getIntersection(bounds.reduced(3.0f));
        if (thumb.isEmpty())
            return;

        g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u }.withAlpha(isMouseDown ? 0.80f : (isMouseOver ? 0.66f : 0.46f)));
        g.fillRoundedRectangle(thumb, trackThickness * 0.5f);
        return;
    }

    g.setColour(UIColors::glassSurface.withAlpha(0.12f));
    g.fillRoundedRectangle(track, trackThickness * 0.5f);

    if (thumbSize <= 0)
        return;

    auto thumb = isScrollbarVertical
        ? juce::Rectangle<float>(bounds.getCentreX() - trackThickness * 0.5f,
                                 static_cast<float>(thumbStartPosition),
                                 trackThickness,
                                 static_cast<float>(thumbSize)).reduced(0.0f, 2.0f)
        : juce::Rectangle<float>(static_cast<float>(thumbStartPosition),
                                 bounds.getCentreY() - trackThickness * 0.5f,
                                 static_cast<float>(thumbSize),
                                 trackThickness).reduced(2.0f, 0.0f);

    thumb = thumb.getIntersection(bounds.reduced(3.0f));
    if (thumb.isEmpty())
        return;

    const auto glowAlpha = isMouseDown ? 0.24f : (isMouseOver ? 0.18f : 0.08f);
    UIColors::drawAuroraGlow(g, thumb, UIColors::correctedF0, glowAlpha, 0.38f);

    juce::ColourGradient fill(UIColors::correctedF0.withAlpha(isMouseDown ? 0.44f : 0.34f),
                              thumb.getX(),
                              thumb.getY(),
                              UIColors::panelGlow.withAlpha(isMouseDown ? 0.20f : 0.14f),
                              thumb.getRight(),
                              thumb.getBottom(),
                              false);
    g.setGradientFill(fill);
    g.fillRoundedRectangle(thumb, trackThickness * 0.5f);

    const auto outline = UIColors::correctedF0.withAlpha(isMouseDown ? 0.82f : (isMouseOver ? 0.70f : 0.56f));
    g.setColour(outline);
    g.drawRoundedRectangle(thumb.reduced(0.5f), trackThickness * 0.5f, 1.0f);
}

void AuroraLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    auto bounds = juce::Rectangle<float>(static_cast<float>(width), static_cast<float>(height));
    float radius = Aurora::Style::ControlRadius;

    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        // Menu surface
        g.setColour(UIColors::backgroundMedium);
        g.fillRoundedRectangle(bounds, radius);
        g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xff484e54u:0xff485868u });
        g.drawRoundedRectangle(bounds.reduced(0.5f), radius, 1.0f);
        return;
    }

    // Dark Glass
    g.setColour(juce::Colour(Aurora::Colors::BgDeep).withAlpha(0.95f));
    g.fillRoundedRectangle(bounds, radius);
    
    g.setColour(juce::Colour(Aurora::Colors::BorderLight));
    g.drawRoundedRectangle(bounds, radius, 1.0f);
}

void AuroraLookAndFeel::drawPopupMenuItem(juce::Graphics& g, const juce::Rectangle<int>& area,
                                        bool isSeparator, bool isActive, bool isHighlighted,
                                        bool isTicked, bool hasSubMenu, const juce::String& text,
                                        const juce::String& shortcutKeyText,
                                        const juce::Drawable* icon, const juce::Colour* textColour)
{
    if ((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora))
    {
        if (isSeparator)
        {
            auto r = area.reduced(8, 0);
            g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xff40464du:0xff3e5364u });
            g.fillRect(r.removeFromTop(1));
            return;
        }

        if (isHighlighted && isActive)
        {
            auto pill = area.toFloat().reduced(4.0f, 2.0f);
            g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xff50412du:0xff284745u });
            g.fillRoundedRectangle(pill, 6.0f);
            g.setColour(juce::Colour { UIColors::isMilkCoralTheme()?0xffffb45cu:0xff75ddc8u });
            g.fillRoundedRectangle(pill.withWidth(3.0f).reduced(0.0f, 3.0f).withX(pill.getX()), 1.5f);
        }

        g.setColour(!isActive ? UIColors::textDisabled
                              : (isHighlighted ? UIColors::textPrimary : UIColors::textPrimary.withAlpha(0.88f)));
        g.setFont(UIColors::getUIFont(14.0f));

        auto r = area.reduced(9,0);
        auto mark = r.removeFromLeft(18);
        if (isTicked) {
            auto c=mark.getCentre().toFloat();
            g.setColour(FlatControls::accent());
            g.drawLine(c.x-5,c.y,c.x-2,c.y+3,1.65f);
            g.drawLine(c.x-2,c.y+3,c.x+4,c.y-4,1.65f);
        }
        if (hasSubMenu) {
            auto c=r.removeFromRight(12).getCentre().toFloat();
            g.drawLine(c.x-2,c.y-4,c.x+2,c.y,1.5f);
            g.drawLine(c.x+2,c.y,c.x-2,c.y+4,1.5f);
        }
        if (shortcutKeyText.isNotEmpty())
            r.removeFromRight(juce::GlyphArrangement::getStringWidthInt(UIColors::getUIFont(13.f),shortcutKeyText)+12);
        g.setColour(!isActive ? UIColors::textDisabled : UIColors::textPrimary);
        g.drawFittedText(text,r,juce::Justification::centredLeft,1);

        if (shortcutKeyText.isNotEmpty())
        {
            g.setColour(UIColors::textSecondary);
            g.setFont(UIColors::getUIFont(13.0f));
            g.drawFittedText(shortcutKeyText, area.reduced(10, 0), juce::Justification::centredRight, 1);
        }
        return;
    }

    if (isSeparator)
    {
        auto r = area.reduced(5, 0);
        g.setColour(juce::Colour(Aurora::Colors::BorderLight));
        g.fillRect(r.removeFromTop(1));
        return;
    }

    if (isHighlighted)
    {
        g.setColour(juce::Colour(Aurora::Colors::Cyan).withAlpha(0.15f));
        g.fillRect(area);
        
        g.setColour(juce::Colour(Aurora::Colors::Cyan));
        auto r = area.reduced(2, 0);
        g.fillRect(r.removeFromLeft(3)); // Side highlight bar
        
        g.setColour(juce::Colour(Aurora::Colors::TextPrimary));
    }
    else
    {
        g.setColour(juce::Colour(Aurora::Colors::TextSecondary));
    }

    g.setFont(UIColors::getUIFont(14.0f));
    
    auto r = area.reduced(10, 0);
    g.drawFittedText(text, r, juce::Justification::centredLeft, 1);
    
    if (isTicked)
    {
        auto tickArea = r.removeFromRight(20);
        auto tickCenter = tickArea.getCentre().toFloat();
        float tickRadius = 4.0f;
        
        g.setColour(juce::Colour(Aurora::Colors::Cyan));
        g.fillEllipse(tickCenter.x - tickRadius, tickCenter.y - tickRadius, 
                      tickRadius * 2.0f, tickRadius * 2.0f);
    }
}

juce::Font AuroraLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return UIColors::getUIFont(14.0f);
}

juce::Font AuroraLookAndFeel::getLabelFont(juce::Label&)
{
    return UIColors::getLabelFont(14.0f);
}

juce::Font AuroraLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    if (box.getProperties().contains("fontHeight"))
        return UIColors::getUIFont(static_cast<float>(static_cast<double>(box.getProperties()["fontHeight"])));

    return UIColors::getUIFont(16.0f);
}

juce::Font AuroraLookAndFeel::getPopupMenuFont()
{
    return UIColors::getUIFont(14.0f);
}

juce::Label* AuroraLookAndFeel::createComboBoxTextBox(juce::ComboBox& box)
{
    auto* label = new juce::Label();
    label->setFont(getComboBoxFont(box));
    label->setMinimumHorizontalScale(1.0f);

    if (box.getProperties().contains("noArrow"))
        label->setJustificationType(juce::Justification::centred);
    else
        label->setJustificationType(juce::Justification::centredLeft);

    return label;
}

void AuroraLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setFont(getComboBoxFont(box));
    label.setMinimumHorizontalScale(1.0f);

    if (box.getProperties().contains("noArrow"))
    {
        label.setBounds(0, 0, box.getWidth(), box.getHeight());
    }
    else
    {
        label.setBounds(6, 1, box.getWidth() - 36, box.getHeight() - 2);
    }
}

// ============================================================================
// Process-level default LookAndFeel
// ============================================================================

void AuroraLookAndFeel::refreshPalette()
{
    const auto ink=UIColors::textPrimary;
    const auto field=UIColors::backgroundMedium;
    const bool light=(UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora);
    setColour(juce::TextButton::buttonColourId,UIColors::buttonNormal);
    setColour(juce::TextButton::buttonOnColourId,UIColors::lightPurple);
    setColour(juce::TextButton::textColourOffId,ink);
    setColour(juce::TextButton::textColourOnId,light?FlatControls::accent():ink);
    setColour(juce::ToggleButton::textColourId,ink);
    setColour(juce::Label::textColourId,ink);
    setColour(juce::TextEditor::backgroundColourId,field);
    setColour(juce::TextEditor::textColourId,ink);
    setColour(juce::TextEditor::highlightColourId,UIColors::accent.withAlpha(.36f));
    setColour(juce::TextEditor::highlightedTextColourId,ink);
    setColour(juce::ComboBox::textColourId,ink);
    setColour(juce::ComboBox::backgroundColourId,juce::Colours::transparentBlack);
    setColour(juce::PopupMenu::backgroundColourId,UIColors::backgroundMedium);
    setColour(juce::PopupMenu::textColourId,ink);
    setColour(juce::PopupMenu::headerTextColourId,UIColors::textSecondary);
    setColour(juce::Slider::textBoxTextColourId,ink);
    setColour(juce::Slider::textBoxBackgroundColourId,field);
    setColour(juce::Slider::textBoxOutlineColourId,UIColors::panelBorder);
    setColour(juce::TabbedButtonBar::tabTextColourId,ink);
    setColour(juce::TabbedButtonBar::frontTextColourId,ink);
}
void AuroraLookAndFeel::installAsDefault()
{
    auto& instance = getDefaultInstance();
    instance.refreshPalette();

    juce::LookAndFeel::setDefaultLookAndFeel(&instance);
}

AuroraLookAndFeel& AuroraLookAndFeel::getDefaultInstance()
{
    static AuroraLookAndFeel instance;
    return instance;
}

// ============================================================================
// DocumentWindow title bar — Aurora glass style
// ============================================================================

void AuroraLookAndFeel::drawDocumentWindowTitleBar(juce::DocumentWindow& window, juce::Graphics& g,
                                                   int w, int h, int titleSpaceX, int titleSpaceW,
                                                   const juce::Image* icon, bool drawTitleTextOnLeft)
{
    juce::ignoreUnused(drawTitleTextOnLeft);

    if (w * h == 0)
        return;

    auto bounds = juce::Rectangle<int>(0, 0, w, h).toFloat();
    auto titleBarBg = window.findColour(juce::DocumentWindow::backgroundColourId);

    g.setColour(titleBarBg);
    g.fillAll();

    // Bottom separator
    g.setColour((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora) ? UIColors::panelBorder
                                             : juce::Colour(Aurora::Colors::BorderLight));
    g.drawLine(bounds.getX(), bounds.getBottom() - 1.0f,
               bounds.getRight(), bounds.getBottom() - 1.0f, 1.0f);

    // Title text — always white on dark Aurora background; dark brown on MilkCoral
    g.setColour((UIColors::isMilkCoralTheme() || UIColors::currentThemeId()==ThemeId::Aurora) ? UIColors::textPrimary
                                             : juce::Colour(Aurora::Colors::TextPrimary).withAlpha(0.92f));
    g.setFont(UIColors::getUIFont(14.0f));

    auto font = g.getCurrentFont();
    auto textW = juce::GlyphArrangement::getStringWidthInt(font, window.getName());
    auto iconW = 0;
    auto iconH = 0;

    if (icon != nullptr)
    {
        iconH = static_cast<int>(font.getHeight());
        iconW = icon->getWidth() * iconH / icon->getHeight() + 4;
    }

    textW = juce::jmin(titleSpaceW, textW + iconW);
    auto textX = juce::jmax(titleSpaceX, (w - textW) / 2);

    if (textX + textW > titleSpaceX + titleSpaceW)
        textX = titleSpaceX + titleSpaceW - textW;

    if (icon != nullptr)
    {
        g.setOpacity(window.isActiveWindow() ? 1.0f : 0.6f);
        g.drawImageWithin(*icon, textX, (h - iconH) / 2, iconW, iconH,
                          juce::RectanglePlacement::centred, false);
        textX += iconW;
        textW -= iconW;
    }

    g.drawText(window.getName(), textX, 0, textW, h, juce::Justification::centredLeft, true);
}

juce::MouseCursor AuroraLookAndFeel::getMouseCursorFor(juce::Component& component)
{
    return CursorThemeManager::getInstance().resolveCursor(LookAndFeel_V4::getMouseCursorFor(component));
}

} // namespace OpenTune
