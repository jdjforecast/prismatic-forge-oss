#pragma once

#include "Pages.h"
#include "../theory/ChordSuggester.h"
#include "../theory/MidiExport.h"
#include "../theory/VibeDescriber.h"

namespace vf::ui
{

// A button that writes a file on demand (MIDI clip, WAV render): click saves it (and says where),
// dragging it drops the file into Ableton (a clip on a track, or into the browser).
class DragMidiButton final : public juce::Component, public juce::SettableTooltipClient
{
public:
    DragMidiButton (UiContext& ctx, juce::String label, std::function<juce::File()> makeFile,
                    juce::String emptyMessage = "Nothing to export yet - play something in Vibe mode first");
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseEnter (const juce::MouseEvent&) override { hover = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { hover = false; repaint(); }

private:
    UiContext& ctx;
    juce::String label, emptyMessage;
    std::function<juce::File()> makeFile;
    bool hover = false, dragging = false;
};

// Chord slots of the sequencer's chord track. Click a slot to choose its chord.
class ChordTrackView final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit ChordTrackView (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    juce::Rectangle<float> slotBounds (int i) const;
    void showSlotMenu (int slot);

    UiContext& ctx;
    int lastSlot = -2;
    vibe::Sequencer lastSeq;
    int lastKey = -1, lastScale = -1;
};

// The lanes: Chords, Bass, Arp, Free (vibe::kLanes melodic lanes), then Drums.
constexpr int kDrumsLane = vibe::kLanes;
constexpr int kLaneCount = vibe::kLanes + 1;
juce::Colour laneColour (int lane);                       // the lane's colour (Drums: amber, SPEC 8.4)
juce::String laneUpperName (int lane);                    // "CHORDS" ... "DRUMS"
// What the lane plays through, in a few words: "Main sound", "MIDI out · ch 2", "Kit: Trap 808" (SEQ-2 adds lane sounds).
juce::String laneSoundLabel (const vibe::Sequencer& s, const vibe::LaneSounds& sounds, int lane);

// The selected lane's settings, each with its label above (SEQ-1): Style, Plays through (Sound / MIDI out / both),
// MIDI ch, Octave, Rate, Long notes; Drums: Style, Kit, Plays through, MIDI ch, Rate, Level, FX send. Every change is one
// undo step ("Bass rate").
class LaneSettingsRow final : public juce::Component, private juce::Timer
{
public:
    explicit LaneSettingsRow (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

    void setLane (int lane);
    int lane() const noexcept { return selected; }
    bool drumsSelected() const noexcept { return selected == kDrumsLane; }

private:
    void timerCallback() override;
    void refresh();
    void fillStyles();
    void fillKits();                                      // built-in and pack kits (F-02); again after a pack scan
    void change (const juce::String& what, const std::function<void (vibe::Sequencer&)>& edit);
    struct Field { juce::Component* control; juce::String label; float weight; };
    std::vector<Field> fields();                          // the lane's controls, their labels and widths, in order

    UiContext& ctx;
    int selected = 0;
    int stylesFor = -1;                                   // 0 = pattern styles, 1 = drum styles
    int kitsGeneration = -1;                              // packs::Snapshot::generation the kit menu was filled from
    vibe::Sequencer lastSeq;
    juce::ComboBox style, output, channel, octave, rate, kit;   // kit: drums only (PF-042)
    juce::TextButton longNotes { "Long notes" };
    juce::Slider level, fxSend;                           // Drums: kit level, Drums -> FX send
};

// Step pages (PF-062): a 64-step pattern shows 32 steps at a time; the page follows the playhead while it plays, the mouse
// wheel or the menu picks one.
struct StepPages
{
    static constexpr int kPerPage = 32;
    int page = 0;
    bool follow = true;
    int first (int length) const noexcept { return length > kPerPage ? page * kPerPage : 0; }
    int count (int length) const noexcept { return std::min (length, kPerPage); }
    bool paged (int length) const noexcept { return length > kPerPage; }
    // Returns true if the page changed.
    bool followPlayhead (int playhead, int length) noexcept
    {
        if (! paged (length)) { const bool changed = page != 0; page = 0; return changed; }
        const int want = follow && playhead >= 0 ? playhead / kPerPage : std::min (page, (length - 1) / kPerPage);
        const bool changed = want != page;
        page = want;
        return changed;
    }
    void turn (int length) noexcept { if (paged (length)) { page = (page + 1) % ((length + kPerPage - 1) / kPerPage); follow = false; } }
    void drawLabel (juce::Graphics&, juce::Rectangle<float> area, int length) const;
};

// Groove (PF-052): a feel over every lane and the drum lane - micro-timing, velocity and probability per 16th - that
// also sets the Swing control to its own swing. Not a parameter: the set keeps it with the sequencer.
class GrooveBox final : public juce::Component, private juce::Timer
{
public:
    explicit GrooveBox (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    static constexpr int kFromLoopId = 100000;           // above any groove's item id (index + 2)
    void timerCallback() override;
    void fillGrooves();                                 // built-in and pack grooves (F-02); again after a pack scan
    UiContext& ctx;
    juce::ComboBox combo;
    int groovesGeneration = -1;
};

// The drum lane's grid (SPEC 9.5): rows Kick, Snare, Clap, Closed hat, Open hat, Perc. Click toggles a
// hit, drag up / down sets its velocity, right-click for ghost / normal / accent, rolls, chance or clearing a row.
// Velocity cells in amber; the playhead is a white line. A drag is one undo step. SEQ-4: with a chip picked (DrumEditor),
// a click or a drag across steps paints that drum (the Eraser clears); a row that plays a pattern line shows the line's
// hits where they play, with a LINE badge, and a click on it offers Convert to grid or Edit text.
class DrumGridView final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit DrumGridView (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    float rowHeight() const;                                     // for the snapshot budget check (>= 28 px)
    juce::Rectangle<float> cellBounds (int row, int step) const;
    juce::Rectangle<int> labelBounds (int row) const;            // the row's label: name, LINE badge, Fill
    int stepAtX (int x) const;                                   // the step column under x (this page), -1 if none
    const StepPages& stepPages() const noexcept { return pages; }

    std::function<int()> paintVoice;                             // the picked chip: a drum row, kDrumVoices = Eraser, -1 none
    std::function<void()> onEscape;                              // Esc: put the chip down
    std::function<void (int row)> onEditText;                    // a line row's "Edit text"
    // A chip dragged over the grid (DrumEditor): the step column it would land on (-1 none) and its drum.
    void setDropHint (int step, int voice);

private:
    void timerCallback() override;
    std::pair<int, int> cellAt (juce::Point<int> p) const;       // (row, step) or (-1, -1)
    void edit (const std::function<void (vibe::DrumLane&)>& change, const juce::String& what = "Edit drums");
    void showMenu (int row, int step);
    void showLineMenu (int row);
    void paintAt (juce::Point<int> p);                           // a picked chip paints (or erases) the cell under p
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    UiContext& ctx;
    StepPages pages;
    int lastStep = -2;
    vibe::DrumLane lastLane;
    int dragRow = -1, dragStep = -1, dragStartY = 0;
    float dragStartVel = 0.0f;
    bool dragMoved = false;
    bool painting = false;                                       // a chip paints this drag
    int lastPainted = -1;                                        // the step it painted last (row * kMaxSteps + step)
    int dropStep = -1, dropVoice = -1;
};

// A drum chip (SEQ-4): drag it onto a step column for a hit of its drum there, or click it to pick it and paint. The Eraser
// chip (voice kDrumVoices) clears what it paints over.
class DrumChip final : public juce::TextButton
{
public:
    DrumChip (int voice, juce::String label);
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    std::function<void (int voice, juce::Point<int> screen)> onDragMove;     // while dragged
    std::function<void (int voice, juce::Point<int> screen)> onDrop;         // released after a drag
    const int voice;

private:
    bool dragged = false;
};

// The drum editor's Text view (SEQ-4): each row as a pattern line, editable. Return (or leaving the field) applies it: a line
// the grid holds goes on the grid, any other line stays a line row; Esc puts the text back. The status beside each line says
// what the row is ("grid · 4 hits", "LINE · 3 bars", an error with its column).
class DrumTextView final : public juce::Component, private juce::Timer
{
public:
    explicit DrumTextView (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;                                     // rows level with the grid's rows (same height)
    void focusRow (int row);
    void refreshAll();                                           // every row's text from the lane now (not only on the timer)

private:
    void timerCallback() override;
    void commit (int row);
    void refresh (int row);                                      // the row's text from the lane (unless it is being typed)
    juce::String modelText (int row) const;                      // a line row's line, else the grid row as a line
    void show (int row);                                         // puts the row's text in its field (and remembers it)
    juce::String status (int row) const;

    UiContext& ctx;
    std::array<juce::TextEditor, vibe::kDrumVoices> editors;
    std::array<juce::String, vibe::kDrumVoices> errors;         // a typed line that does not compile: what and where
    std::array<juce::String, vibe::kDrumVoices> shown;          // what each field was given: anything else was typed
    std::array<bool, vibe::kDrumVoices> dense {};               // the row's text does not compile: read-only, edit on the grid
    vibe::DrumLane lastLane;
};

// The drum editor (SEQ-4, spec 2026-10-14 §4.5): the chips row (Kick ... Perc, Eraser; the step pages at its right), a Fill
// button per row, and the grid or its Text view.
class DrumEditor final : public juce::Component, private juce::Timer
{
public:
    explicit DrumEditor (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

    void setTextView (bool on);
    bool textView() const noexcept { return text.isVisible(); }
    float rowHeight() const { return grid.rowHeight(); }
    juce::Rectangle<int> gridArea() const { return grid.getBounds(); }
    int picked() const noexcept { return pickedVoice; }
    void pick (int voice);                                       // -1 puts the chip down
    void editText (int row);                                     // the Text view, with that row's line to type in
    std::function<void (bool textOn)> onViewChanged;

private:
    void timerCallback() override;
    void showFillMenu (int row);
    void dropChip (int voice, juce::Point<int> screen);

    UiContext& ctx;
    DrumGridView grid;
    DrumTextView text;
    std::vector<std::unique_ptr<DrumChip>> chips;               // the six drums, then the Eraser
    std::array<juce::TextButton, vibe::kDrumVoices> fills;
    int pickedVoice = -1;
    int lastPage = -1;
};

// The step grid: click toggles a step, drag up / down sets velocity, right-click for note, octave,
// accent, slide, chord, gate and probability. The playhead follows the engine. A drag is one undo step.
class StepGridView final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit StepGridView (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    int stepAt (juce::Point<int> p) const;
    juce::Rectangle<float> stepBounds (int i) const;
    void showStepMenu (int step);
    void edit (const std::function<void (vibe::Pattern&)>& change);
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    StepPages pages;

public:
    int lane = 0;                      // which sequencer lane the grid shows and edits
    void setLane (int l) { lane = l; lastPlayhead = -2; repaint(); }

private:
    UiContext& ctx;
    int lastPlayhead = -2;
    vibe::Pattern lastPattern;
    bool lastEnabled = true;
    int dragStep = -1;
    float dragStartVel = 0.0f;
    int dragStartY = 0;
    bool dragMoved = false;
};

// Next-chord guide: suggestions after the chord you just played, as clickable chips. Clicking a
// chip auditions it and lights up the key to press; "+" adds it to the chord track.
class ChordGuide final : public Panel, private juce::Timer
{
public:
    explicit ChordGuide (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    Genre genre = Genre::Generic;

private:
    void timerCallback() override;
    void refresh();
    int keyFor (const theory::Chord& c) const;     // the key to press for a suggestion
    void audition (const theory::Chord& c);

    std::vector<theory::Suggestion> suggestions;
    std::vector<theory::Chord> history;
    std::vector<juce::Rectangle<int>> chips, plusButtons;
    int lastSerial = -1, lastKey = -1, lastScale = -1, lastMode = -1;
    std::vector<int> auditionNotes;
    double auditionOffAt = 0.0;
};

// The tracks column (SEQ-1): one row per lane - on / off dot, name, what it plays (its own sound's name, Main sound, MIDI
// out, the kit), S (solo, SEQ-2), lock, and a grip that drags the lane's 4-bar MIDI clip into Live (click saves it). Click
// a row to edit that lane: the keys play its sound (a keyboard mark on its name, SEQ-2). SEQ-4 (spec §4.1): a third line
// with the lane's level and pan - a lane with its own sound (the same values as its sound row's Level and Pan), the drums'
// kit level; "Main" for a lane on the main sound. Each change is one undo step, a drag one step.
class TrackList final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    TrackList (UiContext& ctx, std::function<juce::File (int lane)> makeClip);
    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseMove (const juce::MouseEvent&) override;

    // moveKeys: the keys follow (a click on the row itself; not its dot, solo or lock - review I5).
    void select (int lane, bool moveKeys = false);
    int selected = 0;
    std::function<void (int lane)> onSelect;
    std::function<void (int lane)> onKeys;

    juce::Rectangle<int> rowBounds (int lane) const;
    juce::Rectangle<int> dotBounds (int lane) const;
    juce::Rectangle<int> lockBounds (int lane) const;
    juce::Rectangle<int> soloBounds (int lane) const;
    juce::Rectangle<int> gripBounds (int lane) const;
    juce::Rectangle<int> mixBounds (int lane) const;              // the level / pan line

private:
    void timerCallback() override;
    void updateMix();                                            // the sliders' values and which show
    void changeLevel (int lane, float value);
    void changePan (int lane, float value);
    UiContext& ctx;
    vibe::Sequencer lastSeq;
    vibe::LaneSounds lastSounds;
    int lastKit = -2;
    std::vector<std::unique_ptr<DragMidiButton>> grips;
    std::array<juce::Slider, kLaneCount> levels, pans;           // pans: the melodic lanes only (the kit has no pan)
};

// Gives a melodic lane a sound from the Sound menu, the browser or the recent list (SEQ-3): it keeps the lane's level and
// pan, is one undo step ("Bass sound: Deep Reese") and says so in a toast.
void giveLaneSound (UiContext& ctx, int lane, vibe::LaneSound sound);

// The lane editor (SEQ-1): "EDITING: BASS · Main sound" in the lane's colour with Undo / Redo, the lane's labelled
// settings, its grid (step grid or drum grid) and its sound row. SEQ-3's sound row: Sound (opens the lane's sound menu),
// Edit in SOUND, and the quick controls of a lane with its own sound - Level, Pan and its 8 macros (each change one undo
// step, a drag one step).
class LaneEditor final : public juce::Component, private juce::Timer
{
public:
    explicit LaneEditor (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

    void setLane (int lane);
    int lane() const noexcept { return settings.lane(); }
    juce::Rectangle<int> gridBounds() const;              // the grid's area (snapshot budget check; Drums: the cells' rows)
    juce::Rectangle<int> drumEditorBounds() const { return drums.getBounds(); }   // chips + grid
    float drumRowHeight() const { return drums.rowHeight(); }
    DrumEditor& drumEditor() noexcept { return drums; }
    std::function<juce::String()> soundWarning;          // "this sound's attack is slower than the Bass lane's notes"
    std::function<void (juce::Component& anchor)> onSoundMenu;   // the page opens the Sound menu over this button
    juce::Component& soundMenuButton() noexcept { return soundButton; }

private:
    void timerCallback() override;
    void updateUndo();
    void updateSoundRow();
    // A quick control moved: the lane's own sound with `edit` applied, as the undo step "<Lane> <what>".
    void changeSound (const juce::String& what, const std::function<void (vibe::LaneSound&)>& edit);
    juce::Rectangle<int> headerArea() const;
    juce::Rectangle<int> soundArea() const;

    UiContext& ctx;
    LaneSettingsRow settings;
    StepGridView steps;
    DrumEditor drums;
    juce::TextButton textView { "Text view" };           // Drums: the grid as pattern lines (SEQ-4), in the sound row
    juce::TextButton undo { "Undo" }, redo { "Redo" };
    juce::TextButton soundButton, editButton { "Edit in SOUND" };
    juce::Slider level, pan;
    std::array<juce::Slider, kNumMacros> macros;
    bool quickVisible = false;                            // level, pan and macros show (the lane has its own sound)
    int macroCellW = sizes::vibeMacroKnobW;               // each macro's share of the row (its label's width)
    juce::String warning;
    vibe::Sequencer lastSeq;
    vibe::LaneSounds lastSounds;
    int lastEditing = -2;
};

// The lane's Sound menu (SEQ-3, spec 2026-10-14 §4.3), a pop-over on the VIBE page: Main sound, Browse (the library with
// the lane's sound types), Generate (a prompt field; the lane's role word is added when it names no sound type), Copy
// main sound, and the sounds given to lanes in this session.
class LaneSoundMenu final : public juce::Component, private juce::Timer
{
public:
    explicit LaneSoundMenu (UiContext& ctx);
    void setLane (int lane);
    std::function<void()> onDone;                        // closes the pop-over
    void paint (juce::Graphics&) override;
    void resized() override;
    int preferredHeight() const;

private:
    void timerCallback() override;
    void refresh();
    void generate();

    UiContext& ctx;
    int lane = 1;
    juce::TextButton mainButton, browseButton, copyButton, generateButton { "Generate" };
    juce::TextEditor prompt;
    std::vector<std::unique_ptr<juce::TextButton>> recent;
    juce::String copyNote;                                // "its sample layer stays on the main sound"
};

// While a lane's sound is open in SOUND (SEQ-3): "EDITING BASS SOUND" in the lane's colour with Done and Cancel, on every
// page (the editor puts it in the tab row). It says that host automation of synth controls reaches the lane's sound.
class LaneEditBanner final : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit LaneEditBanner (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;
    std::function<void()> onFinished;                    // Done or Cancel went through (the editor goes back to VIBE)

private:
    UiContext& ctx;
    juce::TextButton done { "Done" }, cancel { "Cancel" };
};

// A pop-over on the VIBE page: one panel at a time over the page, anchored to the button that opened it. A click outside
// it or Esc closes it; the keyboard and macros outside the page stay playable.
class PopOver final : public juce::Component
{
public:
    PopOver();
    void open (juce::Component& content, juce::Rectangle<int> bounds);
    void close();
    bool isOpenWith (const juce::Component& content) const noexcept { return isVisible() && current == &content; }
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override { close(); }
    bool keyPressed (const juce::KeyPress&) override;

private:
    juce::Component* current = nullptr;
};

// The VIBE page is the sequencer (SEQ-1, spec 2026-10-14 §4.1): the describe bar; one line with Vibe on, the key summary,
// Key & chords (pop-over), the Feel fields and More feel (pop-over); the chord track with Next chord ideas (pop-over); the
// tracks column with Export (pop-over: the MIDI clips); the lane editor. Cmd+Z / Shift+Cmd+Z undo / redo while it has focus.
class VibePage final : public Page, private juce::Timer
{
public:
    explicit VibePage (UiContext& ctx);
    void resized() override;
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;

    // Snapshot tool and tests: pick a lane, open a pop-over by name ("keys", "ideas", "feel", "export", "sound" (the
    // selected lane's Sound menu), "" closes).
    void selectLane (int lane);
    void showPopOver (const juce::String& which);
    const LaneEditor& laneEditor() const { return *editor; }
    LaneEditor& laneEditor() { return *editor; }

private:
    void timerCallback() override;
    void applyDescription();
    juce::File captureFile (int bars);
    juce::File clipFile (int lane, bool all);
    juce::String keySummary() const;                      // "A minor · White keys · Triad · 95 BPM"
    void togglePopOver (juce::Component& content, juce::Component& anchor, int width, int height, bool alignRight);

    juce::TextEditor describe;
    juce::TextButton setVibe { "Set vibe" }, soundForVibe { "Sounds for this vibe" }, saveVibe { "Save vibe" };
    LaneSoundMenu* soundMenu = nullptr;
    juce::String soundJobShown;                   // the lane job's status the button shows ("Making bass...")
    juce::TextButton keysButton, feelButton, ideasButton, exportButton;
    juce::Component* vibeOn = nullptr;
    std::vector<juce::Component*> feel;                   // Jam, Plays, Swing, Groove, Gate (left to right)
    ChordGuide* guide = nullptr;
    Panel* keysPanel = nullptr;
    Panel* feelPanel = nullptr;
    Panel* clipsPanel = nullptr;
    Panel* tracksPanel = nullptr;
    ChordTrackView* trackView = nullptr;
    TrackList* tracks = nullptr;
    LaneEditor* editor = nullptr;
    juce::ComboBox* captureSource = nullptr;     // Result / Keys played / Selected lane
    PopOver popOver;
    juce::Rectangle<int> summaryArea;
    juce::String lastSummary;
    juce::String jamTip;                          // the Jam switch's own tooltip (while Jam plays: what it planned)
    bool lastOn = false;
    juce::String slowWarning;                     // "this sound is too slow for the pattern" (empty = fine)
    juce::String slowSoundWarning() const;
};

} // namespace vf::ui
