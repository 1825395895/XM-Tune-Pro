#pragma once

#include <juce_graphics/juce_graphics.h>

namespace OpenTune {
namespace MilkCoral {

    // Keep the persisted theme slot and existing C++ identifiers for compatibility.
    struct Colors
    {
        // Backgrounds & surfaces
        static const juce::uint32 BgDeep        = 0xFF181B1E;
        static const juce::uint32 BgSurface     = 0xFF262A2F;
        static const juce::uint32 BgOverlay     = 0xFF30353B;
        static const juce::uint32 BgTertiary    = 0xFF363C43;
        static const juce::uint32 Line          = 0xFF41464D;
        static const juce::uint32 LineSoft      = 0xFF363B42;

        // Semantic surfaces
        static const juce::uint32 GlassSurface  = 0xFF25292E;
        static const juce::uint32 GlassHighlight = 0xFF494F56;
        static const juce::uint32 GlassEdge     = 0xFF424A52;
        static const juce::uint32 PanelGlow     = 0x00181B1E;
        static const juce::uint32 ButtonNormal  = 0xFF30353A;
        static const juce::uint32 ButtonHover   = 0xFF3A4149;
        static const juce::uint32 ButtonActive  = 0xFF50412D;
        static const juce::uint32 TraySideGlow  = 0x00181B1E;

        // Right sidebar shell semantics
        static const juce::uint32 SidebarShellTop    = 0xFF2B3035;
        static const juce::uint32 SidebarShellMid    = 0xFF24282D;
        static const juce::uint32 SidebarShellBottom = 0xFF1E2125;
        static const juce::uint32 SidebarTopLip      = 0xFF4A5056;
        static const juce::uint32 SidebarOuterRim    = 0xFF383C43;
        static const juce::uint32 SidebarInnerRim    = 0xFF33383E;
        static const juce::uint32 SidebarEdgeAura    = 0x00181B1E;
        static const juce::uint32 SidebarCornerBloom = 0x00181B1E;

        static const juce::uint32 PianoRollBg    = 0xFF181B1E;
        static const juce::uint32 PianoLane      = 0xFF25292F;
        static const juce::uint32 PianoGrid      = 0xFF585E66;
        static const juce::uint32 PianoWaveform  = 0xFF484F58;
        static const juce::uint32 SidebarTrackFade = 0x33596168;
        static const juce::uint32 KnobRim        = 0xFF51565D;
        static const juce::uint32 KnobGlassBody  = 0xFF262A2F;
        static const juce::uint32 KnobGlow       = 0x00181B1E;

        // Borders
        static const juce::uint32 BorderLight   = 0xFF444A51;
        static const juce::uint32 BorderGlow    = 0xFF616871;

        // Accents
        static const juce::uint32 Cyan          = 0xFFEEB472;
        static const juce::uint32 Violet        = 0xFFEEB472;
        static const juce::uint32 ElectricBlue  = 0xFF53412F;
        static const juce::uint32 Accent        = 0xFFEEB472;
        static const juce::uint32 AccentHover   = 0xFFFFD184;
        static const juce::uint32 AccentSoft    = 0xFF53412F;
        static const juce::uint32 AccentDeep    = 0xFFF2BE81;
        static const juce::uint32 CorrectedF0   = 0xFFF2BE81;
        static const juce::uint32 NoteBlock     = 0xFFEAB073;
        static const juce::uint32 NoteBlockEdge = 0xFFF8C07A;
        static const juce::uint32 NoteBlockHot  = 0xFFFFE0AB;

        // Text
        static const juce::uint32 TextPrimary   = 0xFFF4EFE7;
        static const juce::uint32 TextSecondary = 0xFFB9BEC6;
        static const juce::uint32 TextDim       = 0xFF91969C;
        static const juce::uint32 TextOnAccent  = 0xFF201D18;

        // Status
        static const juce::uint32 Error         = 0xFFFF8877;
        static const juce::uint32 ErrorSoft     = 0xFF612C24;
        static const juce::uint32 Ok            = 0xFF83D8AD;

        // Controls
        static const juce::uint32 KnobIndicator = 0xFFEEB472;
        static const juce::uint32 KnobBody      = 0xFF31363B;
        static const juce::uint32 FieldTop      = 0xFF1A1D21;
        static const juce::uint32 FieldBottom   = 0xFF15181C;
        static const juce::uint32 FieldEdge     = 0xFF444A51;
        static const juce::uint32 DarkControlFace = 0xFF1B1E22;
        static const juce::uint32 DarkControlEdge = 0xFF454B52;
        static const juce::uint32 KeyBedWhite   = 0xFFD5D6D3;
        static const juce::uint32 KeyBedBlack   = 0xFF33373B;
        static const juce::uint32 KeyBedDivider = 0xFF6A7078;
        static const juce::uint32 KeyBedWhiteBottom = 0xFFB9BCBF;
        static const juce::uint32 KeyBlackBottom    = 0xFF15171B;

        // 调式对比（钢琴卷帘行）
        static const juce::uint32 LaneInScale  = 0xFF181B1E;
        static const juce::uint32 LaneOutScale = 0xFF23272B;

        // Shadows
        static const juce::uint32 SoftShadow   = 0x66000000;
        static const juce::uint32 HaloColour   = 0x66FFB45C;
    };

    struct Style
    {
        static constexpr float PanelRadius      = 16.0f;
        static constexpr float ControlRadius    = 10.0f;
        static constexpr float FieldRadius      = 10.0f;

        static constexpr float StrokeThin       = 1.0f;
        static constexpr float StrokeThick      = 2.0f;

        static constexpr float ShadowAlpha      = 0.16f;
        static constexpr int   ShadowRadius     = 14;
        static constexpr int   ShadowOffsetX    = 0;
        static constexpr int   ShadowOffsetY    = 4;

        static constexpr float GlowAmount       = 0.0f;
    };

} // namespace MilkCoral
} // namespace OpenTune