#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace vf::ui
{

// ---- "Prismatic Fire" design tokens (SPEC 8.1). The only place colours are defined. -------------
namespace tokens
{
    inline const juce::Colour bgChassis        { 0xff0c0d10 };   // window background
    inline const juce::Colour bgPanel          { 0xff14161b };   // module cards
    inline const juce::Colour bgRaised         { 0xff1c1f26 };   // hover, selected cells
    inline const juce::Colour bgInset          { 0xff101115 };   // fields, scopes, wells
    inline const juce::Colour lineHairline     { 0xff282d37 };   // 0.5 - 1 px card borders
    inline const juce::Colour lineField        { 0xff2a2f3d };   // input borders, knob tracks
    inline const juce::Colour textPrimary      { 0xffe2e8f0 };   // values, headings
    inline const juce::Colour textSecondary    { 0xff94a3b8 };   // labels (minimum for any readable text)
    inline const juce::Colour textDisabled     { 0xff475569 };   // disabled only, never labels
    inline const juce::Colour accentAmber      { 0xffff6b1a };   // energy, drive, gain, Generate, dynamics
    inline const juce::Colour accentMagenta    { 0xfff72585 };   // filter, resonance, envelopes, triggers
    inline const juce::Colour accentCyan       { 0xff4cc9f0 };   // space, time, mod sources, selection / focus
    inline const juce::Colour accentViolet     { 0xff7209b7 };   // fills and gradient ends only (2.3:1)
    inline const juce::Colour accentVioletText { 0xffb983ff };   // violet text, thin strokes, scale tones
    inline const juce::Colour statusOk         { 0xff34d399 };   // Local AI ready
    inline const juce::Colour statusError      { 0xffff4d4f };   // errors, clipping
    inline const juce::Colour white            { 0xffffffff };   // playheads, highlights
}

// ---- Names used across the UI, mapped onto the tokens --------------------------------------------
namespace colours
{
    inline const juce::Colour background   = tokens::bgChassis;
    inline const juce::Colour panel        = tokens::bgPanel;
    inline const juce::Colour panelRaised  = tokens::bgRaised;
    inline const juce::Colour inset        = tokens::bgInset;
    inline const juce::Colour outline      = tokens::lineHairline;
    inline const juce::Colour track        = tokens::lineField;
    inline const juce::Colour text         = tokens::textPrimary;
    inline const juce::Colour textDim      = tokens::textSecondary;
    inline const juce::Colour textFaint    = tokens::textSecondary;   // readable hints: never below text.secondary
    inline const juce::Colour textDisabled = tokens::textDisabled;
    inline const juce::Colour cyan         = tokens::accentCyan;
    inline const juce::Colour magenta      = tokens::accentMagenta;
    inline const juce::Colour violet       = tokens::accentVioletText; // strokes and text
    inline const juce::Colour violetFill   = tokens::accentViolet;     // fills and gradient ends
    inline const juce::Colour amber        = tokens::accentAmber;
    inline const juce::Colour green        = tokens::statusOk;
    inline const juce::Colour red          = tokens::statusError;
    inline const juce::Colour white        = tokens::white;

    // Keyboard keys (SPEC 7.3): light keys, dark sharps, hairline separators.
    inline const juce::Colour keyWhite     = tokens::textPrimary;
    inline const juce::Colour keyBlack     = tokens::bgRaised;
    inline const juce::Colour keySeparator = tokens::textSecondary;
}

namespace sizes
{
    constexpr int headerH = 46;
    constexpr int promptH = 62;
    constexpr int tabsH = 32;
    constexpr int macrosH = 104;
    constexpr int keyboardH = 64;
    constexpr int gap = 8;
    constexpr int panelTitleH = 22;
    constexpr float corner = 4.0f;          // cards, fields, buttons (SPEC 8.3)
    constexpr int optionRowH = 22;          // a compact labelled choice (oscillator Phase / Detune, SQ-03)
    constexpr int optionLabelW = 44;
    constexpr float optionLabelFont = 10.5f;
    constexpr int settingsRowH = 40;        // SETTINGS > Playing & host rows (control + note)
    constexpr int settingsRowGap = 4;
    constexpr int settingsInfoH = 30;       // a status line under a settings row (Keyboard: what Auto found), up to 2 lines
    constexpr int keyboardBoxW = 150;       // SETTINGS > controller card: Keyboard size box (PF-044)
    constexpr int fitChordsW = 106;         // ... its "Fit chords" switch
    constexpr int mpeToggleW = 70;          // ... the MPE switch (PF-045)
    constexpr int mpeBendW = 140;           // ... the MPE bend range box
    constexpr int settingsCtlGap = 12;      // ... the gap between those controls
    constexpr int settingsToggleTop = 14;   // a switch sits level with a box under its label
    constexpr int modInvW = 34;             // MOD matrix: the INV switch of a slot (PF-043)
    constexpr int modInvH = 22;
    constexpr float lfoDotD = 7.0f;         // LFO display: the live cursor dot (PF-047)
    constexpr int aiCardH = 180;            // SETTINGS > Local AI card, with packs (F-02); Playing & host needs the rest
    constexpr int aiCardPad = 14;
    constexpr int aiIntroH = 28;            // ... its "runs on this Mac" text, up to 2 lines
    constexpr int aiGap = 4;
    constexpr int aiButtonH = 28;           // ... Rebuild / Scan packs / Open packs folder
    constexpr int aiRebuildW = 190;
    constexpr int aiScanW = 110;
    constexpr int aiFolderW = 150;
    constexpr int aiLineH = 18;             // ... a one-line status
    constexpr int aiPacksH = 30;            // ... the installed packs, up to 2 lines
    constexpr int aiSkippedW = 120;         // ... the "Skipped files" button

    // Toasts: 3 s, or 6 s with a button (Undo, SEQ-1).
    constexpr int toastH = 32;
    constexpr float toastFont = 13.0f;
    constexpr int toastButtonW = 64;
    constexpr int toastLift = 30;           // above the macro strip
    constexpr int toastMs = 3000, toastActionMs = 6000;

    // VIBE page as the sequencer (SEQ-1, spec 2026-10-14 §4.1). Budgets at 1180 x 802: grid >= 200 px, drum rows >= 28 px.
    constexpr int vibeDescribeH = 30;       // describe bar + Set vibe / Sounds for this vibe / Save vibe
    constexpr int vibeFeelH = 38;           // summary, Key & chords, the Feel fields (label over a control)
    constexpr int vibeChordTrackH = 40;     // chord slots + Next chord ideas
    constexpr int vibeIdeasW = 132;         // the Next chord ideas button
    constexpr int vibeTracksW = 250;        // the tracks column (SEQ-4: +20 px for each lane's level and pan)
    constexpr int vibeTrackRowGap = 4;
    constexpr int vibeExportH = 28;         // the Export button under the tracks
    constexpr int vibeIconW = 22;           // a track row's lock / clip grip
    constexpr int vibeSoloW = 20;           // a track row's S (solo) button (SEQ-2)
    constexpr float vibeKeysMarkW = 14.0f;  // a track's "the keys play this lane" mark (SEQ-2) ...
    constexpr float vibeKeysMarkH = 9.0f;
    constexpr float vibeKeysMarkSlot = 16.0f;   // ... the room it takes after the lane name
    constexpr float vibeKeysMarkGap = 4.0f;
    constexpr int vibeEditorHeadH = 24;     // "EDITING: BASS · Main sound" + Undo / Redo
    constexpr int vibeUndoW = 62;
    constexpr int vibeSettingsH = 38;       // the lane's labelled settings
    constexpr int vibeSoundRowH = 40;       // the lane's sound row: Sound, Edit in SOUND and the quick controls, labels above (SEQ-3)
    constexpr int vibeSoundMenuButtonW = 190;   // ... the Sound button (the lane sound's name)
    constexpr int vibeEditSoundW = 112;     // ... Edit in SOUND
    constexpr int vibeLevelW = 118;         // ... Level
    constexpr int vibePanW = 92;            // ... Pan
    constexpr int vibeMacroKnobW = 44;      // ... each of the lane sound's 8 macros (at most; they share what is left)
    constexpr float vibeMacroLabelFont = 9.5f;
    constexpr int vibeLaneMenuW = 330;      // the lane Sound menu pop-over
    constexpr int vibeLaneMenuItemH = 26;   // ... a row (a button, the prompt field)
    constexpr int vibeLaneMenuTitleH = 22;  // ... its title and section labels
    constexpr float vibeLaneMenuFont = 12.0f;
    constexpr int vibeLaneMenuGenerateW = 92;   // ... its Generate button
    constexpr int editBannerButtonW = 64;   // the "Editing BASS sound" banner's Done / Cancel (SEQ-3)
    constexpr int editBannerPad = 3;        // ... around its buttons
    constexpr int editBannerTextInset = 10; // ... before its text
    constexpr int editBannerTabW = 86;      // the page tabs while the banner shares their row
    constexpr float editBannerFont = 11.5f;
    // The drum editor (SEQ-4, spec §4.5). At 1180 x 802 the chips take 26 px of the 202 px area: rows stay >= 28 px.
    constexpr int drumChipsH = 22;          // the chip row above the grid (Kick ... Perc, Eraser; the step pages on its right)
    constexpr int drumChipW = 78;           // ... a chip
    constexpr int drumChipGap = 4;
    constexpr int drumLabelW = 112;         // the grid's row labels: name, LINE badge, Fill
    constexpr int drumLabelGap = 6;         // ... and the space after them
    constexpr int drumNameW = 70;           // ... the name and the badge
    constexpr int drumFillW = 40;           // ... the Fill button
    constexpr int drumFillH = 20;
    constexpr float drumNameFont = 9.5f;
    constexpr float drumBadgeFont = 8.5f;
    constexpr float drumBadgePadW = 8.0f;   // the LINE badge around its text ...
    constexpr float drumBadgePadH = 5.0f;
    constexpr float drumBadgeGap = 2.0f;    // ... and under the row's name
    constexpr float drumChanceTop = 5.0f;   // a hit's "75%" below its roll ticks
    constexpr int drumTextPadV = 3;         // a Text view field inside its row
    constexpr float drumLineHitW = 3.0f;    // a line row's hit: a bar where it plays
    constexpr int drumStatusW = 210;        // the Text view's status beside each row's line
    constexpr float drumTextFont = 12.0f;
    constexpr int drumTextToggleW = 96;     // "Text view" in the drum lane's sound row
    constexpr float drumPagesW = 200.0f;    // the step pages ("1-32  33-64") in the chip row
    // Level and pan in the tracks column (SEQ-4, spec §4.1): a third line in each track row.
    constexpr int vibeTrackMixH = 14;       // ... the line
    constexpr int vibeTrackPanW = 34;       // ... the pan slider
    constexpr int vibeTrackValueW = 46;     // ... "-2.1 dB" / "80%" beside the level
    constexpr int vibeTrackPanValueW = 26;  // ... "L20" beside the pan
    constexpr float vibeTrackMixFont = 10.0f;
    constexpr int vibeTrackTextGap = 8;     // a track row's dot to its text
    constexpr int vibeTrackValuePad = 3;    // around a level / pan value
    // MOTION's Ideas list (SEQ-4 fixes the overlap): each idea takes a row this tall; the ones that do not fit are left out.
    constexpr int ideasRowH = 38;
    constexpr int ideasTryW = 54;
    constexpr int ideasTryH = 26;
    constexpr int ideasTryGap = 6;
    constexpr float macroStripSubFont = 10.0f;  // the MACROS strip's "Main sound" / "Bass sound" under its title (SEQ-3)
    constexpr int browserHeadingW = 100;    // the preset browser's heading ("PRESETS") ...
    constexpr int browserLaneHeadingW = 200;    // ... and while it picks a lane's sound ("SOUND FOR BASS", SEQ-3)
    constexpr int vibePad = 8;              // inside the tracks / editor cards
    constexpr int vibeRowGap = 6;           // between the VIBE page's rows and the editor's parts
    constexpr int vibeFieldLabelH = 14;     // a Feel / settings field's label above its control (as ChoiceBox)
    constexpr float vibeFieldLabelFont = 11.0f;
    constexpr int vibePopoverW = 560;       // Key & chords, More feel, Export
    constexpr int vibePopoverH = 170;
    constexpr int vibeIdeasPopW = 640;      // Next chord ideas
    constexpr int vibeIdeasPopH = 190;
    constexpr int vibeButtonW = 100;        // Set vibe, Save vibe, More feel
    constexpr int vibeWideButtonW = 150;    // Sounds for this vibe
    constexpr int vibeKeysW = 124;          // Key & chords
    constexpr int vibeOnW = 72;             // the Vibe switch
    constexpr int vibeJamW = 64;            // Feel: the Jam switch
    constexpr int vibePlaysW = 118;         // Feel: Plays
    constexpr int vibeValueFieldW = 86;     // Feel: Swing, Gate (compact knob + value)
    constexpr int vibeGrooveW = 150;        // Feel: Groove
    constexpr int vibeControlH = 24;        // a box / button in a labelled field
    constexpr int vibeSliderH = 18;         // a slider in a labelled field (drum Level, FX send)
    constexpr int vibeTrackDot = 16;        // a track's on / off dot
    constexpr int vibeTrackInset = 6;       // a track row's left / right margin
    constexpr float vibeSummaryFont = 12.5f;
    constexpr float vibeTrackNameFont = 13.0f;
    constexpr float vibeTrackInfoFont = 11.0f;
    constexpr float vibeEditorTitleFont = 12.5f;
    constexpr float vibeEditorInfoFont = 12.0f;
    constexpr float vibeSoundRowFont = 11.5f;
    constexpr float vibePopoverDim = 0.35f;  // how much the page dims behind a pop-over

    // SAMPLE: a set's sample that couldn't be read (FIX-06), in the drop area and the Analysis panel.
    constexpr float sampleDropHeadFont = 15.0f;      // the drop area's headline ("DROP A SAMPLE", "SAMPLE COULDN'T BE READ")
    constexpr float sampleMissingHeadFont = 13.5f;   // "Sample couldn't be read" in the Analysis panel
    constexpr float sampleMissingNameFont = 13.0f;   // the sample's name
    constexpr float sampleMissingPathFont = 11.0f;   // its file path (mono)
    constexpr float sampleMissingTextFont = 12.5f;   // the explanation
    constexpr int sampleMissingHeadH = 22;
    constexpr int sampleMissingLineH = 18;           // the name; the path takes up to sampleMissingPathLines
    constexpr int sampleMissingPathLines = 2;
    constexpr int sampleMissingTextLines = 6;        // the explanation
    constexpr int sampleMissingGap = 6;
    constexpr float sampleMissingHeadGap = 2.0f;     // the drop area's headline to the name
}

// ---- Typography (SPEC 8.2): embedded SIL OFL fonts, one size scale ------------------------------
namespace type
{
    juce::Font header (float height = 12.5f);            // Space Grotesk SemiBold, for UPPERCASE section headers (+0.04em)
    juce::Font preset (float height = 14.0f);            // Space Grotesk SemiBold (preset name, wordmark)
    juce::Font label (float height = 10.0f);             // Inter Medium (+0.06em under 10 px)
    juce::Font body (float height, bool bold = false);   // Inter Regular / SemiBold
    juce::Font value (float height = 11.0f);             // JetBrains Mono (values, Hz, dB, ms, notes, CC)

    // The embedded typefaces (for the LookAndFeel's default font mapping).
    juce::Typeface::Ptr sans (bool bold);
}

// Body text (existing call sites): Inter.
inline juce::Font font (float height, bool bold = false) { return type::body (height, bold); }

inline juce::ColourGradient accentGradient (juce::Rectangle<float> r)
{
    return juce::ColourGradient (colours::cyan, r.getX(), r.getCentreY(), colours::magenta, r.getRight(), r.getCentreY(), false);
}

} // namespace vf::ui
