#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <vector>

namespace OpenTune {

/**
 * 按钮动效驱动器：为任意 juce::Button 提供 60Hz 平滑的 hover / press / halo 插值。
 *
 * 用法（在 paintButton 或 LookAndFeel::drawButtonBackground 里）：
 *     auto s = ButtonMotion::get().animate(button);
 *     // s.hover 0..1 悬停淡入；s.press 0..1 按下进度；s.halo 1→0 释放回弹/光环进度
 *
 * 状态保存在 Button 的 properties 中，按钮销毁后由 SafePointer 自动回收。
 */
class ButtonMotion final : private juce::Timer
{
public:
    struct State
    {
        float hover = 0.0f; // 0..1 悬停淡入
        float press = 0.0f; // 0..1 按下进度
        float halo  = 0.0f; // 1→0 释放后的回弹/光环进度（1 = 刚松开）
    };

    static ButtonMotion& get()
    {
        static ButtonMotion instance;
        return instance;
    }

    /** 注册并读取当前动画状态（在绘制时调用）。 */
    State animate(juce::Button& button)
    {
        bool known = false;
        for (auto& tracked : tracked_)
        {
            if (tracked.getComponent() == &button)
            {
                known = true;
                break;
            }
        }

        if (!known)
        {
            tracked_.push_back(juce::Component::SafePointer<juce::Button>(&button));
            if (!isTimerRunning())
                startTimerHz(60);
        }

        return read(button);
    }

    /** 只读状态，不注册（不启动计时器）。 */
    static State read(const juce::Button& button)
    {
        const auto& props = button.getProperties();
        State s;
        s.hover = static_cast<float>(static_cast<double>(props.getWithDefault(hoverKey, 0.0)));
        s.press = static_cast<float>(static_cast<double>(props.getWithDefault(pressKey, 0.0)));
        s.halo  = static_cast<float>(static_cast<double>(props.getWithDefault(haloKey, 0.0)));
        return s;
    }

    /** 供非 Button 自绘控件使用的通用通道（按组件存储，独立于 Button 注册表）。 */
    static State readComponent(const juce::Component& component)
    {
        const auto& props = component.getProperties();
        State s;
        s.hover = static_cast<float>(static_cast<double>(props.getWithDefault(hoverKey, 0.0)));
        s.press = static_cast<float>(static_cast<double>(props.getWithDefault(pressKey, 0.0)));
        s.halo  = static_cast<float>(static_cast<double>(props.getWithDefault(haloKey, 0.0)));
        return s;
    }

private:
    static constexpr const char* hoverKey = "mcAnimHover";
    static constexpr const char* pressKey = "mcAnimPress";
    static constexpr const char* haloKey  = "mcAnimHalo";

    static void write(juce::Component& c, const State& s)
    {
        c.getProperties().set(hoverKey, static_cast<double>(s.hover));
        c.getProperties().set(pressKey, static_cast<double>(s.press));
        c.getProperties().set(haloKey, static_cast<double>(s.halo));
    }

    void timerCallback() override
    {
        constexpr double dt = 1.0 / 60.0;
        const float hoverSmooth = 1.0f - std::exp(-static_cast<float>(dt) * 18.0f); // ~90ms
        const float pressSmooth = 1.0f - std::exp(-static_cast<float>(dt) * 34.0f); // ~50ms
        const float haloDecay   = static_cast<float>(dt) / 0.42f;                    // 420ms

        bool anyActive = false;

        for (auto it = tracked_.begin(); it != tracked_.end();)
        {
            auto* b = it->getComponent();
            if (b == nullptr)
            {
                it = tracked_.erase(it);
                continue;
            }

            auto s = read(*b);

            const bool hovering = b->isMouseOver() || b->isMouseOverOrDragging();
            const bool down = b->isDown();

            const float targetHover = (hovering && b->isEnabled()) ? 1.0f : 0.0f;
            const float targetPress = (down && b->isEnabled()) ? 1.0f : 0.0f;

            // 刚按下：触发光环（从 1 开始衰减）
            if (targetPress > 0.5f && s.press < 0.5f)
                s.halo = 1.0f;

            const float newHover = s.hover + (targetHover - s.hover) * hoverSmooth;
            const float newPress = s.press + (targetPress - s.press) * pressSmooth;
            const float newHalo  = s.halo > 0.0f ? juce::jmax(0.0f, s.halo - haloDecay) : 0.0f;

            const bool hoverSettled = std::abs(newHover - targetHover) < 0.004f;
            const bool pressSettled = std::abs(newPress - targetPress) < 0.004f;
            const bool haloSettled  = newHalo <= 0.0f;

            State next;
            next.hover = hoverSettled ? targetHover : newHover;
            next.press = pressSettled ? targetPress : newPress;
            next.halo  = haloSettled ? 0.0f : newHalo;

            const bool changed = std::abs(next.hover - s.hover) > 0.0005f
                              || std::abs(next.press - s.press) > 0.0005f
                              || std::abs(next.halo - s.halo) > 0.0005f;

            if (changed)
            {
                write(*b, next);
                b->repaint();
            }

            if (!hoverSettled || !pressSettled || !haloSettled)
                anyActive = true;

            ++it;
        }

        if (!anyActive)
            stopTimer();
    }

    std::vector<juce::Component::SafePointer<juce::Button>> tracked_;
};

} // namespace OpenTune