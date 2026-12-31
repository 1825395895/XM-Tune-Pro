#pragma once

#include <juce_graphics/juce_graphics.h>
#include "BlueBreezeTheme.h"
#include "DarkBlueGreyTheme.h"
#include "AuroraTheme.h"
#include "OverdoseTheme.h"
#include "MilkCoralTheme.h"

namespace OpenTune {

enum class ThemeId : int
{
    BlueBreeze = 0,
    DarkBlueGrey = 1,
    Aurora = 2,
    Overdose = 3,
    MilkCoral = 4
};

struct ThemeTokens
{
    juce::Colour primaryPurple;
    juce::Colour accent;
    juce::Colour lightPurple;

    juce::Colour backgroundDark;
    juce::Colour backgroundMedium;
    juce::Colour backgroundLight;

    juce::Colour gradientTop;
    juce::Colour gradientBottom;

    juce::Colour panelBorder;
    juce::Colour buttonNormal;
    juce::Colour buttonHover;
    juce::Colour buttonPressed;

    juce::Colour bevelLight;
    juce::Colour bevelDark;

    juce::Colour textPrimary;
    juce::Colour textSecondary;
    juce::Colour textDisabled;

    juce::Colour rollBackground;
    juce::Colour gridLine;

    juce::Colour correctedF0;

    juce::Colour noteBlock;
    juce::Colour noteBlockBorder;
    juce::Colour noteBlockSelected;

    juce::Colour playhead;

    juce::Colour statusError;

    juce::Colour waveformFill;

    juce::Colour knobBody;
    juce::Colour knobIndicator;
    juce::Colour displayWellTop;
    juce::Colour displayWellBottom;
    juce::Colour displayWellEdge;
    juce::Colour displayText;
    juce::Colour displayTextDim;
    juce::Colour darkControlFace;
    juce::Colour darkControlEdge;
    juce::Colour keyBedWhite;
    juce::Colour keyBedBlack;
    juce::Colour keyBedDivider;

    juce::Colour glassSurface;
    juce::Colour glassHighlight;
    juce::Colour glassEdge;
    juce::Colour panelGlow;
    juce::Colour auroraButtonNormal;
    juce::Colour auroraButtonHover;
    juce::Colour auroraButtonActive;
    juce::Colour pianoRollBackground;
    juce::Colour pianoRollLane;
    juce::Colour pianoRollGrid;
    juce::Colour pianoRollWaveform;
    juce::Colour trackPanelBackground;
    juce::Colour sidebarTrackFade;
    juce::Colour auroraSidebarShellTop;
    juce::Colour auroraSidebarShellMid;
    juce::Colour auroraSidebarShellBottom;
    juce::Colour auroraSidebarTopLip;
    juce::Colour auroraSidebarOuterRim;
    juce::Colour auroraSidebarInnerRim;
    juce::Colour auroraSidebarEdgeAura;
    juce::Colour auroraSidebarCornerBloom;
    juce::Colour knobRim;
    juce::Colour knobGlow;

    float cornerRadius = 8.0f;
};

struct ThemeStyle
{
    float panelRadius = 16.0f;   // Unified with BlueBreeze
    float controlRadius = 10.0f; // Unified with BlueBreeze
    float fieldRadius = 10.0f;   // Unified with BlueBreeze

    float strokeThin = 1.0f;
    float strokeThick = 2.0f;
    float focusRingThickness = 2.0f;

    float shadowAlpha = 0.25f;   // Unified with BlueBreeze
    int shadowRadius = 10;       // Unified with BlueBreeze
    juce::Point<int> shadowOffset { 0, 4 }; // Unified with BlueBreeze

    float glowAlpha = 0.0f;

    juce::Colour timeActive;
    juce::Colour timeInactive;

    bool timeSegmentStyle = true;
};

class Theme
{
public:
    static const ThemeTokens& getTokens(ThemeId themeId)
    {
        switch (themeId)
        {
            case ThemeId::BlueBreeze:
                return blueBreezeTokens();
            case ThemeId::DarkBlueGrey:
                return darkBlueGreyTokens();
            case ThemeId::Aurora:
                return auroraTokens();
            case ThemeId::Overdose:
                return overdoseTokens();
            case ThemeId::MilkCoral:
                return milkCoralTokens();
            default:
                return blueBreezeTokens();
        }
    }

    static const ThemeStyle& getStyle(ThemeId themeId)
    {
        switch (themeId)
        {
            case ThemeId::BlueBreeze:
                return blueBreezeStyle();
            case ThemeId::DarkBlueGrey:
                return darkBlueGreyStyle();
            case ThemeId::Aurora:
                return auroraStyle();
            case ThemeId::Overdose:
                return overdoseStyle();
            case ThemeId::MilkCoral:
                return milkCoralStyle();
            default:
                return blueBreezeStyle();
        }
    }

private:
    static const ThemeStyle& milkCoralStyle()
    {
        static const ThemeStyle style {
            MilkCoral::Style::PanelRadius,
            MilkCoral::Style::ControlRadius,
            MilkCoral::Style::FieldRadius,

            MilkCoral::Style::StrokeThin,
            MilkCoral::Style::StrokeThick,
            2.0f, // focusRingThickness

            MilkCoral::Style::ShadowAlpha,
            MilkCoral::Style::ShadowRadius,
            { MilkCoral::Style::ShadowOffsetX, MilkCoral::Style::ShadowOffsetY },

            MilkCoral::Style::GlowAmount,

            juce::Colour { MilkCoral::Colors::Accent },
            juce::Colour { MilkCoral::Colors::TextDim }.withAlpha(0.45f),

            false
        };
        return style;
    }

    static const ThemeTokens& milkCoralTokens()
    {
        static const ThemeTokens tokens {
            juce::Colour { MilkCoral::Colors::Violet },      // primaryPurple
            juce::Colour { MilkCoral::Colors::Accent },      // accent
            juce::Colour { MilkCoral::Colors::ElectricBlue },// lightPurple (accent-soft)

            juce::Colour { MilkCoral::Colors::BgDeep },      // backgroundDark
            juce::Colour { MilkCoral::Colors::BgSurface },   // backgroundMedium
            juce::Colour { MilkCoral::Colors::BgOverlay },   // backgroundLight

            juce::Colour { MilkCoral::Colors::SidebarShellTop },    // gradientTop
            juce::Colour { MilkCoral::Colors::SidebarShellBottom }, // gradientBottom

            juce::Colour { MilkCoral::Colors::BorderLight },   // panelBorder
            juce::Colour { MilkCoral::Colors::ButtonNormal },  // buttonNormal
            juce::Colour { MilkCoral::Colors::ButtonHover },   // buttonHover
            juce::Colour { MilkCoral::Colors::ButtonActive },  // buttonPressed

            juce::Colour { MilkCoral::Colors::GlassHighlight }, // bevelLight
            juce::Colour { MilkCoral::Colors::Line },           // bevelDark

            juce::Colour { MilkCoral::Colors::TextPrimary },   // textPrimary
            juce::Colour { MilkCoral::Colors::TextSecondary }, // textSecondary
            juce::Colour { MilkCoral::Colors::TextDim },       // textDisabled

            juce::Colour { MilkCoral::Colors::PianoRollBg },   // rollBackground
            juce::Colour { MilkCoral::Colors::PianoGrid },     // gridLine

            juce::Colour { MilkCoral::Colors::CorrectedF0 },   // correctedF0

            juce::Colour { MilkCoral::Colors::NoteBlock },      // noteBlock
            juce::Colour { MilkCoral::Colors::NoteBlockEdge },  // noteBlockBorder
            juce::Colour { MilkCoral::Colors::NoteBlockHot },   // noteBlockSelected

            juce::Colour { 0xfff7ece1 },                     // playhead

            juce::Colour { MilkCoral::Colors::Error },         // statusError

            juce::Colour { MilkCoral::Colors::PianoWaveform }, // waveformFill

            juce::Colour { MilkCoral::Colors::KnobBody },      // knobBody
            juce::Colour { MilkCoral::Colors::KnobIndicator }, // knobIndicator
            juce::Colour { MilkCoral::Colors::FieldTop },      // displayWellTop
            juce::Colour { MilkCoral::Colors::FieldBottom },   // displayWellBottom
            juce::Colour { MilkCoral::Colors::FieldEdge },     // displayWellEdge
            juce::Colour { MilkCoral::Colors::TextPrimary },   // displayText
            juce::Colour { MilkCoral::Colors::TextSecondary }, // displayTextDim
            juce::Colour { MilkCoral::Colors::DarkControlFace }, // darkControlFace
            juce::Colour { MilkCoral::Colors::DarkControlEdge }, // darkControlEdge
            juce::Colour { MilkCoral::Colors::KeyBedWhite },   // keyBedWhite
            juce::Colour { MilkCoral::Colors::KeyBedBlack },   // keyBedBlack
            juce::Colour { MilkCoral::Colors::KeyBedDivider }, // keyBedDivider

            juce::Colour { MilkCoral::Colors::GlassSurface },   // glassSurface
            juce::Colour { MilkCoral::Colors::GlassHighlight }, // glassHighlight
            juce::Colour { MilkCoral::Colors::GlassEdge },      // glassEdge
            juce::Colour { MilkCoral::Colors::PanelGlow },      // panelGlow
            juce::Colour { MilkCoral::Colors::ButtonNormal },   // auroraButtonNormal
            juce::Colour { MilkCoral::Colors::ButtonHover },    // auroraButtonHover
            juce::Colour { MilkCoral::Colors::ButtonActive },   // auroraButtonActive
            juce::Colour { MilkCoral::Colors::PianoRollBg },    // pianoRollBackground
            juce::Colour { MilkCoral::Colors::PianoLane },      // pianoRollLane
            juce::Colour { MilkCoral::Colors::PianoGrid },      // pianoRollGrid
            juce::Colour { MilkCoral::Colors::PianoWaveform },  // pianoRollWaveform
            juce::Colour { MilkCoral::Colors::PianoRollBg },    // trackPanelBackground
            juce::Colour { MilkCoral::Colors::SidebarTrackFade }, // sidebarTrackFade
            juce::Colour { MilkCoral::Colors::SidebarShellTop },    // auroraSidebarShellTop
            juce::Colour { MilkCoral::Colors::SidebarShellMid },    // auroraSidebarShellMid
            juce::Colour { MilkCoral::Colors::SidebarShellBottom }, // auroraSidebarShellBottom
            juce::Colour { MilkCoral::Colors::SidebarTopLip },      // auroraSidebarTopLip
            juce::Colour { MilkCoral::Colors::SidebarOuterRim },    // auroraSidebarOuterRim
            juce::Colour { MilkCoral::Colors::SidebarInnerRim },    // auroraSidebarInnerRim
            juce::Colour { MilkCoral::Colors::SidebarEdgeAura },    // auroraSidebarEdgeAura
            juce::Colour { MilkCoral::Colors::SidebarCornerBloom }, // auroraSidebarCornerBloom
            juce::Colour { MilkCoral::Colors::KnobRim },        // knobRim
            juce::Colour { MilkCoral::Colors::KnobGlow },       // knobGlow

            MilkCoral::Style::PanelRadius
        };
        return tokens;
    }

    static const ThemeStyle& blueBreezeStyle()
    {
        static const ThemeStyle style {
            BlueBreeze::Style::PanelRadius,
            BlueBreeze::Style::ControlRadius,
            BlueBreeze::Style::ControlRadius,

            BlueBreeze::Style::StrokeThin,
            BlueBreeze::Style::StrokeThick,
            2.0f,

            0.16f,
            18,
            { 0, 5 },

            0.0f,

            juce::Colour { BlueBreeze::Colors::AccentBlue },
            juce::Colour { BlueBreeze::Colors::TextDim }.withAlpha(0.2f),

            true
        };

        return style;
    }

    static const ThemeStyle& darkBlueGreyStyle()
    {
        static const ThemeStyle style {
            DarkBlueGrey::Style::PanelRadius,
            DarkBlueGrey::Style::ControlRadius,
            DarkBlueGrey::Style::FieldRadius,

            DarkBlueGrey::Style::StrokeThin,
            DarkBlueGrey::Style::StrokeThick,
            DarkBlueGrey::Style::FocusRingThickness,

            DarkBlueGrey::Style::ShadowAlpha,
            DarkBlueGrey::Style::ShadowRadius,
            { DarkBlueGrey::Style::ShadowOffsetX, DarkBlueGrey::Style::ShadowOffsetY },

            DarkBlueGrey::Style::GlowAlpha,

            juce::Colour { DarkBlueGrey::Colors::TimeActive },
            juce::Colour { DarkBlueGrey::Colors::TimeInactive },

            false
        };

        return style;
    }

    static const ThemeTokens& blueBreezeTokens()
    {
        static const ThemeTokens tokens {
            juce::Colour { BlueBreeze::Colors::AccentBlue },
            juce::Colour { BlueBreeze::Colors::AccentBlue },
            juce::Colour { BlueBreeze::Colors::AccentBlueSoft },

            juce::Colour { BlueBreeze::Colors::GraphBgDeep },
            juce::Colour { BlueBreeze::Colors::FieldFogMid },
            juce::Colour { BlueBreeze::Colors::FieldFogTop },

            juce::Colour { BlueBreeze::Colors::CanvasTop },
            juce::Colour { BlueBreeze::Colors::CanvasBottom },

            juce::Colour { BlueBreeze::Colors::PanelBorder },
            juce::Colour { BlueBreeze::Colors::ControlBottom },
            juce::Colour { BlueBreeze::Colors::ControlHover },
            juce::Colour { BlueBreeze::Colors::ControlPressed },

            juce::Colour { BlueBreeze::Colors::SourceLight },
            juce::Colour { BlueBreeze::Colors::PanelInset },

            juce::Colour { BlueBreeze::Colors::TextDark },
            juce::Colour { BlueBreeze::Colors::TextDim },
            juce::Colour { 0xFFA1AFBA },

            juce::Colour { BlueBreeze::Colors::FieldFogMid },
            juce::Colour { BlueBreeze::Colors::GridSoft }.withAlpha(0.18f),

            juce::Colour { 0xFF1D6FC0 }, // correctedF0

            juce::Colour { 0xFF235AA8 },
            juce::Colour { 0xFF3A69A2 },
            juce::Colour { 0xFF2F6FC4 },

            juce::Colour { BlueBreeze::Colors::SourceLight },

            juce::Colour { BlueBreeze::Colors::NodeRed },

            juce::Colour { 0x600C3C4A },

            juce::Colour { BlueBreeze::Colors::KnobBody },
            juce::Colour { BlueBreeze::Colors::KnobIndicator },
            juce::Colour { BlueBreeze::Colors::DisplayTop },
            juce::Colour { BlueBreeze::Colors::DisplayBottom },
            juce::Colour { BlueBreeze::Colors::DisplayEdge },
            juce::Colour { BlueBreeze::Colors::DisplayText },
            juce::Colour { BlueBreeze::Colors::DisplayTextDim },
            juce::Colour { BlueBreeze::Colors::DarkFaceBottom },
            juce::Colour { BlueBreeze::Colors::DarkFaceEdge },
            juce::Colour { BlueBreeze::Colors::KeyBedTop },
            juce::Colour { BlueBreeze::Colors::KeyBlackTop },
            juce::Colour { BlueBreeze::Colors::KeyBedDivider },

            juce::Colour { BlueBreeze::Colors::ControlBottom }.withAlpha(0.58f),
            juce::Colour { BlueBreeze::Colors::SourceLight }.withAlpha(0.56f),
            juce::Colour { BlueBreeze::Colors::PanelBorder },
            juce::Colour { BlueBreeze::Colors::AccentGlow },
            juce::Colour { BlueBreeze::Colors::ControlBottom },
            juce::Colour { BlueBreeze::Colors::ControlHover },
            juce::Colour { BlueBreeze::Colors::ControlPressed },
            juce::Colour { BlueBreeze::Colors::FieldFogBottom },
            juce::Colour { BlueBreeze::Colors::LaneSoft }.withAlpha(0.14f),
            juce::Colour { BlueBreeze::Colors::GridSoft }.withAlpha(0.14f),
            juce::Colour { 0xFF0C3C4A },
            juce::Colour { BlueBreeze::Colors::FieldFogBottom },
            juce::Colour { BlueBreeze::Colors::FieldFogBottom },
            juce::Colour { BlueBreeze::Colors::FieldFogMid },
            juce::Colour { BlueBreeze::Colors::GraphBgDeep },
            juce::Colour { BlueBreeze::Colors::SourceLight }.withAlpha(0.18f),
            juce::Colour { BlueBreeze::Colors::PanelBorder }.withAlpha(0.50f),
            juce::Colour { BlueBreeze::Colors::AccentBlue }.withAlpha(0.18f),
            juce::Colour { BlueBreeze::Colors::AccentBlue }.withAlpha(0.10f),
            juce::Colour { BlueBreeze::Colors::AccentBlue }.withAlpha(0.08f),
            juce::Colour { BlueBreeze::Colors::GraphBgDeep },
            juce::Colour { BlueBreeze::Colors::KnobEdge },
            juce::Colour { BlueBreeze::Colors::KnobGlow },

            BlueBreeze::Style::PanelRadius
        };

        return tokens;
    }

    static const ThemeTokens& darkBlueGreyTokens()
    {
        static const ThemeTokens tokens {
            juce::Colour { DarkBlueGrey::Colors::PrimaryBlue },
            juce::Colour { DarkBlueGrey::Colors::Accent },
            juce::Colour { DarkBlueGrey::Colors::LightBlue },

            juce::Colour { DarkBlueGrey::Colors::BackgroundDark },
            juce::Colour { DarkBlueGrey::Colors::BackgroundMedium },
            juce::Colour { DarkBlueGrey::Colors::BackgroundLight },

            juce::Colour { DarkBlueGrey::Colors::GradientTop },
            juce::Colour { DarkBlueGrey::Colors::GradientBottom },

            juce::Colour { DarkBlueGrey::Colors::PanelBorder },
            juce::Colour { DarkBlueGrey::Colors::ButtonNormal },
            juce::Colour { DarkBlueGrey::Colors::ButtonHover },
            juce::Colour { DarkBlueGrey::Colors::ButtonPressed },

            juce::Colour { DarkBlueGrey::Colors::BevelLight },
            juce::Colour { DarkBlueGrey::Colors::BevelDark },

            juce::Colour { DarkBlueGrey::Colors::TextPrimary },
            juce::Colour { DarkBlueGrey::Colors::TextSecondary },
            juce::Colour { DarkBlueGrey::Colors::TextDisabled },

            juce::Colour { DarkBlueGrey::Colors::RollBackground },
            juce::Colour { DarkBlueGrey::Colors::GridLine },

            juce::Colour { DarkBlueGrey::Colors::CorrectedF0 },

            juce::Colour { DarkBlueGrey::Colors::NoteBlock },
            juce::Colour { DarkBlueGrey::Colors::NoteBlockBorder },
            juce::Colour { DarkBlueGrey::Colors::NoteBlockSelected },

            juce::Colour { DarkBlueGrey::Colors::Playhead },

            juce::Colour { DarkBlueGrey::Colors::StatusError },

            juce::Colour { DarkBlueGrey::Colors::WaveformFill },

            juce::Colour { DarkBlueGrey::Colors::KnobBody },
            juce::Colour { DarkBlueGrey::Colors::KnobIndicator },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark }.darker(0.18f),
            juce::Colour { DarkBlueGrey::Colors::PanelBorder },
            juce::Colour { DarkBlueGrey::Colors::TextPrimary },
            juce::Colour { DarkBlueGrey::Colors::TextDisabled },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark },
            juce::Colour { DarkBlueGrey::Colors::PanelBorder },
            juce::Colour { DarkBlueGrey::Colors::TextPrimary },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark },
            juce::Colour { DarkBlueGrey::Colors::PanelBorder },

            juce::Colour { DarkBlueGrey::Colors::BackgroundMedium },
            juce::Colour { DarkBlueGrey::Colors::BevelLight },
            juce::Colour { DarkBlueGrey::Colors::PanelBorder },
            juce::Colour { DarkBlueGrey::Colors::GlowColor }.withAlpha(0.25f),
            juce::Colour { DarkBlueGrey::Colors::ButtonNormal },
            juce::Colour { DarkBlueGrey::Colors::ButtonHover },
            juce::Colour { DarkBlueGrey::Colors::ButtonPressed },
            juce::Colour { DarkBlueGrey::Colors::RollBackground },
            juce::Colour { DarkBlueGrey::Colors::LaneC },
            juce::Colour { DarkBlueGrey::Colors::GridLine },
            juce::Colour { DarkBlueGrey::Colors::WaveformFill },
            juce::Colour { DarkBlueGrey::Colors::RollBackground },
            juce::Colour { DarkBlueGrey::Colors::ShadowTrack },
            juce::Colour { DarkBlueGrey::Colors::BackgroundMedium },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark },
            juce::Colour { DarkBlueGrey::Colors::BackgroundDark }.darker(0.18f),
            juce::Colour { DarkBlueGrey::Colors::BevelLight }.withAlpha(0.16f),
            juce::Colour { DarkBlueGrey::Colors::PanelBorder }.withAlpha(0.64f),
            juce::Colour { DarkBlueGrey::Colors::GlowColor }.withAlpha(0.16f),
            juce::Colour { DarkBlueGrey::Colors::GlowColor }.withAlpha(0.08f),
            juce::Colour { DarkBlueGrey::Colors::GlowColor }.withAlpha(0.06f),
            juce::Colour { DarkBlueGrey::Colors::KnobIndicator },
            juce::Colour { DarkBlueGrey::Colors::GlowColor }.withAlpha(0.25f),

            DarkBlueGrey::Style::CornerRadius
        };

        return tokens;
    }

    static const ThemeStyle& auroraStyle()
    {
        static const ThemeStyle style {
            Aurora::Style::PanelRadius,
            Aurora::Style::ControlRadius,
            Aurora::Style::FieldRadius,

            Aurora::Style::StrokeThin,
            Aurora::Style::StrokeThick,
            2.0f, // focusRingThickness

            Aurora::Style::ShadowAlpha,
            Aurora::Style::ShadowRadius,
            { Aurora::Style::ShadowOffsetX, Aurora::Style::ShadowOffsetY },

            Aurora::Style::GlowAmount,

            juce::Colour { Aurora::Colors::Cyan },
            juce::Colour { Aurora::Colors::TextDim },

            false // Time segment style
        };
        return style;
    }

    static const ThemeStyle& overdoseStyle()
    {
        static const ThemeStyle style {
            Overdose::Style::PanelRadius,
            Overdose::Style::ControlRadius,
            Overdose::Style::FieldRadius,

            Overdose::Style::StrokeThin,
            Overdose::Style::StrokeThick,
            Overdose::Style::FocusRingThickness,

            Overdose::Style::ShadowAlpha,
            Overdose::Style::ShadowRadius,
            { Overdose::Style::ShadowOffsetX, Overdose::Style::ShadowOffsetY },

            Overdose::Style::GlowAlpha,

            juce::Colour { Overdose::Colors::TextHighlight },
            juce::Colour { Overdose::Colors::TextSecondary },

            false // timeSegmentStyle
        };
        return style;
    }

    static const ThemeTokens& auroraTokens()
    {
        // Cool slate surface. Keep the guide hue separate from editable notes.
        static const ThemeTokens tokens=[]{
            using C=juce::Colour;
            auto t=milkCoralTokens();
            t.accent=t.primaryPurple=t.knobIndicator=C(0xffe8b885);
            t.backgroundDark=C(0xff131b24);t.backgroundMedium=C(0xff202d38);
            t.backgroundLight=t.buttonNormal=C(0xff2a3a48);
            t.buttonHover=C(0xff384a5a);t.buttonPressed=C(0xff484039);
            t.panelBorder=t.gridLine=t.displayWellEdge=C(0xff3e5364);
            t.textPrimary=t.displayText=C(0xffedf4fa);
            t.textSecondary=t.displayTextDim=C(0xffb0c1d0);
            t.rollBackground=t.pianoRollBackground=C(0xff131b24);
            t.pianoRollLane=C(0xff1d2934);t.pianoRollGrid=C(0xff536576);
            t.pianoRollWaveform=t.waveformFill=C(0xff465563);
            t.correctedF0=t.noteBlock=t.accent;
            return t;
        }();
        return tokens;
    }

    static const ThemeTokens& overdoseTokens()
    {
        static const ThemeTokens tokens {
            juce::Colour { Overdose::Colors::PrimaryPink },   // primaryPurple
            juce::Colour { Overdose::Colors::AccentPink },    // accent
            juce::Colour { Overdose::Colors::SoftPink },      // lightPurple

            juce::Colour { Overdose::Colors::BackgroundDark },  // backgroundDark
            juce::Colour { Overdose::Colors::BackgroundMedium }, // backgroundMedium
            juce::Colour { Overdose::Colors::BackgroundLight }, // backgroundLight

            juce::Colour { Overdose::Colors::GradientTop },   // gradientTop
            juce::Colour { Overdose::Colors::GradientBottom }, // gradientBottom

            juce::Colour { Overdose::Colors::PanelBorder },   // panelBorder
            juce::Colour { Overdose::Colors::ButtonNormal },  // buttonNormal
            juce::Colour { Overdose::Colors::ButtonHover },   // buttonHover
            juce::Colour { Overdose::Colors::ButtonPressed }, // buttonPressed

            juce::Colour { Overdose::Colors::PanelHighlight },  // bevelLight
            juce::Colour { Overdose::Colors::PanelInsetShadow }, // bevelDark

            juce::Colour { Overdose::Colors::TextPrimary },   // textPrimary
            juce::Colour { Overdose::Colors::TextSecondary }, // textSecondary
            juce::Colour { Overdose::Colors::TextDisabled },  // textDisabled

            juce::Colour { Overdose::Colors::RollBackground }, // rollBackground
            juce::Colour { Overdose::Colors::GridLine },      // gridLine

            juce::Colour { Overdose::Colors::CorrectedF0 },   // correctedF0

            juce::Colour { Overdose::Colors::NoteBlock },     // noteBlock
            juce::Colour { Overdose::Colors::NoteBlockBorder }, // noteBlockBorder
            juce::Colour { Overdose::Colors::NoteBlockSelected }, // noteBlockSelected

            juce::Colour { Overdose::Colors::Playhead },      // playhead

            juce::Colour { Overdose::Colors::StatusError },   // statusError

            juce::Colour { Overdose::Colors::WaveformFill },  // waveformFill

            juce::Colour { Overdose::Colors::KnobBody },      // knobBody
            juce::Colour { Overdose::Colors::KnobIndicator }, // knobIndicator
            juce::Colour { Overdose::Colors::FieldTop },      // displayWellTop
            juce::Colour { Overdose::Colors::FieldBottom },   // displayWellBottom
            juce::Colour { Overdose::Colors::FieldEdge },     // displayWellEdge
            juce::Colour { Overdose::Colors::TextPrimary },   // displayText
            juce::Colour { Overdose::Colors::TextDisabled },  // displayTextDim
            juce::Colour { Overdose::Colors::DarkControlFace }, // darkControlFace
            juce::Colour { Overdose::Colors::DarkControlEdge }, // darkControlEdge
            juce::Colour { Overdose::Colors::KeyBedWhite },   // keyBedWhite
            juce::Colour { Overdose::Colors::KeyBedBlack },   // keyBedBlack
            juce::Colour { Overdose::Colors::KeyBedDivider }, // keyBedDivider

            juce::Colour { Overdose::Colors::GlassSurface },  // glassSurface
            juce::Colour { Overdose::Colors::GlassHighlight }, // glassHighlight
            juce::Colour { Overdose::Colors::GlassEdge },     // glassEdge
            juce::Colour { Overdose::Colors::PanelGlow },     // panelGlow
            juce::Colour { Overdose::Colors::ButtonNormal },  // auroraButtonNormal
            juce::Colour { Overdose::Colors::ButtonHover },   // auroraButtonHover
            juce::Colour { Overdose::Colors::ButtonActiveTop }, // auroraButtonActive
            juce::Colour { Overdose::Colors::RollBackground }, // pianoRollBackground
            juce::Colour { Overdose::Colors::LaneC },         // pianoRollLane
            juce::Colour { Overdose::Colors::GridLineStrong }, // pianoRollGrid
            juce::Colour { Overdose::Colors::PianoWaveform }, // pianoRollWaveform
            juce::Colour { Overdose::Colors::RollBackground }, // trackPanelBackground
            juce::Colour { Overdose::Colors::SidebarTrackFade }, // sidebarTrackFade
            juce::Colour { Overdose::Colors::SidebarShellTop }, // auroraSidebarShellTop
            juce::Colour { Overdose::Colors::SidebarShellMid }, // auroraSidebarShellMid
            juce::Colour { Overdose::Colors::SidebarShellBottom }, // auroraSidebarShellBottom
            juce::Colour { Overdose::Colors::SidebarTopLip }, // auroraSidebarTopLip
            juce::Colour { Overdose::Colors::SidebarOuterRim }, // auroraSidebarOuterRim
            juce::Colour { Overdose::Colors::SidebarInnerRim }, // auroraSidebarInnerRim
            juce::Colour { Overdose::Colors::SidebarEdgeAura }, // auroraSidebarEdgeAura
            juce::Colour { Overdose::Colors::SidebarCornerBloom }, // auroraSidebarCornerBloom
            juce::Colour { Overdose::Colors::KnobRim },       // knobRim
            juce::Colour { Overdose::Colors::KnobGlow },      // knobGlow

            Overdose::Style::PanelRadius
        };
        return tokens;
    }
};

} // namespace OpenTune
