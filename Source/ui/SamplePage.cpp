#include "SamplePage.h"
#include "VibePage.h"
#include "Visualizers.h"
#include "Help.h"
#include "../analysis/SampleIO.h"

namespace vf::ui
{

namespace
{
    SampleService& service (UiContext& ctx) { return ctx.processor.getSamples(); }

    float paramValue (UiContext& ctx, P p)
    {
        return ctx.apvts.getRawParameterValue (spec (p).id)->load();
    }

    juce::String ms (float seconds)
    {
        return seconds < 1.0f ? juce::String (juce::roundToInt (seconds * 1000.0f)) + " ms"
                              : juce::String (seconds, 2) + " s";
    }
}

//==============================================================================
bool MissingSampleWatch::update (const VibeForgeProcessor& processor)
{
    const auto changes = processor.unreadableSampleChanges();
    if (seen == changes)
        return false;
    seen = changes;
    const auto had = shown.has_value();
    shown.reset();
    if (const auto kept = processor.getUnreadableSample())
    {
        const auto words = help::forTopic ("sample_unreadable");
        jassert (words.has_value());
        MissingSample m;
        m.file = kept->file;
        // A set may give no name (or no path): the file's name stands in, and an empty path is simply not shown.
        m.name = kept->name.isNotEmpty() ? kept->name : kept->file.fromLastOccurrenceOf ("/", false, false);
        if (words.has_value())
        {
            m.headline = words->title;
            m.detail = words->what;
            m.clearTip = words->how;
        }
        shown = std::move (m);
    }
    return had || shown.has_value();
}

//==============================================================================
SampleView::SampleView (UiContext& c) : ctx (c)
{
    getProperties().set ("card", true);
    setTooltip ("Drop a WAV / AIFF / FLAC / MP3 here (from Finder or Ableton's browser). "
                "Drag to move the sample start (Sampler) or the grain position (Granular).");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    lastParams = currentParams();
    missing.update (ctx.processor);
    startTimerHz (20);
}

std::optional<MissingSample> SampleView::shownMissing() const
{
    // As paint: "LOADING..." wins while a new file is on its way.
    const bool loading = service (ctx).state() == SampleService::State::Loading;
    return ctx.processor.getSample() == nullptr && ! loading ? missing.get() : std::nullopt;
}

std::array<float, 6> SampleView::currentParams() const
{
    return { paramValue (ctx, P::SmpMode), paramValue (ctx, P::SmpStart), paramValue (ctx, P::GrPos),
             paramValue (ctx, P::GrSize), paramValue (ctx, P::SmpLevel), paramValue (ctx, P::SmpLoop) };
}

void SampleView::timerCallback()
{
    const auto sample = ctx.processor.getSample();
    const auto now = currentParams();
    const int state = (int) service (ctx).state();
    const bool missingChanged = missing.update (ctx.processor);
    if (sample.get() != peaksFor || now != lastParams || state != lastState || state == (int) SampleService::State::Loading
        || missingChanged)
    {
        lastParams = now;
        lastState = state;
        repaint();
    }
}

void SampleView::rebuildPeaks()
{
    const auto sample = ctx.processor.getSample();
    peaksFor = sample.get();
    peaks.clear();
    if (sample == nullptr)
        return;
    const int columns = juce::jmax (1, (int) waveArea().getWidth());
    const int n = sample->length();
    peaks.resize ((size_t) columns);
    for (int c = 0; c < columns; ++c)
    {
        const int from = (int) ((juce::int64) n * c / columns), to = juce::jmax (from + 1, (int) ((juce::int64) n * (c + 1) / columns));
        float lo = 0.0f, hi = 0.0f;
        for (int ch = 0; ch < sample->channels(); ++ch)
        {
            const auto range = juce::FloatVectorOperations::findMinAndMax (sample->buffer.getReadPointer (ch, from), to - from);
            lo = juce::jmin (lo, range.getStart());
            hi = juce::jmax (hi, range.getEnd());
        }
        peaks[(size_t) c] = { lo, hi };
    }
}

void SampleView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    chassis::drawCard (g, bounds);
    if (dragHover)
    {
        g.setColour (colours::cyan);
        g.drawRoundedRectangle (bounds, sizes::corner, 2.0f);
    }

    const auto sample = ctx.processor.getSample();
    const auto area = waveArea();
    const bool loading = service (ctx).state() == SampleService::State::Loading;

    if (sample == nullptr || loading)
    {
        // A set's sample that couldn't be read (FIX-06): its name and path in place of "drop a sample" (dropping one, or
        // clicking to browse, still replaces it).
        const auto& kept = missing.get();
        const bool showMissing = kept.has_value() && ! loading;
        const auto idle = showMissing ? colours::red : colours::textDim;
        chassis::drawInset (g, area);
        juce::Path dash;
        dash.addRoundedRectangle (area.reduced (8.0f), sizes::corner);
        const float pattern[] { 6.0f, 5.0f };
        juce::Path dashed;
        juce::PathStrokeType (1.2f).createDashedStroke (dashed, dash, pattern, 2);
        g.setColour ((dragHover ? colours::cyan : idle).withAlpha (0.6f));
        g.fillPath (dashed);

        // Drop icon: an arrow down into a tray (local files only - no cloud).
        const auto c = area.getCentre().translated (0.0f, -26.0f);
        juce::Path icon;
        icon.startNewSubPath (c.x, c.y - 14.0f);
        icon.lineTo (c.x, c.y + 6.0f);
        icon.startNewSubPath (c.x - 7.0f, c.y - 1.0f);
        icon.lineTo (c.x, c.y + 6.0f);
        icon.lineTo (c.x + 7.0f, c.y - 1.0f);
        icon.startNewSubPath (c.x - 14.0f, c.y + 4.0f);
        icon.lineTo (c.x - 14.0f, c.y + 12.0f);
        icon.lineTo (c.x + 14.0f, c.y + 12.0f);
        icon.lineTo (c.x + 14.0f, c.y + 4.0f);
        if (dragHover)
            chassis::drawGlow (g, icon, colours::cyan, 1, 2.0f);
        g.setColour (dragHover ? colours::cyan : idle);
        g.strokePath (icon, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        if (showMissing)
        {
            auto rows = area.withTrimmedTop (area.getHeight() * 0.5f).reduced (sizes::gap * 2.0f, 0.0f);
            g.setColour (colours::red);
            g.setFont (type::header (sizes::sampleDropHeadFont));
            g.drawText (kept->headline.toUpperCase(), rows.removeFromTop ((float) sizes::sampleMissingHeadH), juce::Justification::centred, true);
            rows.removeFromTop (sizes::sampleMissingHeadGap);
            g.setColour (colours::text);
            g.setFont (type::preset (sizes::sampleMissingNameFont));
            g.drawText (kept->name, rows.removeFromTop ((float) sizes::sampleMissingLineH), juce::Justification::centred, true);
            g.setColour (colours::textDim);
            g.setFont (type::value (sizes::sampleMissingPathFont));
            g.drawFittedText (kept->file, rows.removeFromTop ((float) (sizes::sampleMissingPathLines * sizes::sampleMissingLineH)).toNearestInt(),
                              juce::Justification::centredTop, sizes::sampleMissingPathLines, 1.0f);
            return;
        }

        g.setColour (colours::text);
        g.setFont (type::header (sizes::sampleDropHeadFont));
        g.drawText (loading ? "LOADING..." : "DROP A SAMPLE", area.withTrimmedTop (area.getHeight() * 0.5f).withHeight (22.0f),
                    juce::Justification::centred);
        g.setColour (colours::textDim);
        g.setFont (type::value (11.0f));
        g.drawText (loading ? "decoding and analysing on this Mac" : juce::String::fromUTF8 ("WAV \xc2\xb7 AIFF \xc2\xb7 FLAC \xc2\xb7 MP3 \xc2\xb7 OGG  -  or click to browse"),
                    area.withTrimmedTop (area.getHeight() * 0.5f + 24.0f).withHeight (18.0f), juce::Justification::centred);
        return;
    }

    if (peaksFor != sample.get() || (int) peaks.size() != juce::jmax (1, (int) area.getWidth()))
        rebuildPeaks();

    const bool granular = lastParams[0] >= 0.5f;
    const float level = lastParams[4];
    const float mid = area.getCentreY(), half = area.getHeight() * 0.46f;
    const float seconds = (float) (sample->length() / sample->sampleRate);

    // Scope well; grid: centre line and 0.25 s ticks (or 1 s for long samples).
    chassis::drawInset (g, area.expanded (4.0f, 6.0f));
    g.setColour (colours::white.withAlpha (0.05f));
    g.drawHorizontalLine ((int) mid, area.getX(), area.getRight());
    const float tick = seconds > 4.0f ? 1.0f : 0.25f;
    for (float t = tick; t < seconds; t += tick)
        g.drawVerticalLine ((int) (area.getX() + area.getWidth() * t / seconds), area.getY(), area.getBottom());

    // Waveform (dimmed when the layer is muted, e.g. the "Synth" variant).
    juce::Path wave;
    for (size_t c = 0; c < peaks.size(); ++c)
    {
        const float x = area.getX() + (float) c;
        wave.addRectangle (x, mid - peaks[c].second * half, 1.0f, juce::jmax (1.0f, (peaks[c].second - peaks[c].first) * half));
    }
    const auto waveColour = granular ? colours::violet : colours::cyan;
    g.setColour (waveColour.withAlpha (level > 0.0f ? 0.85f : 0.3f));
    g.fillPath (wave);

    if (granular)
    {
        // Grain window around the position (size in ms, plus spray as a soft halo).
        const float pos = lastParams[2];
        const float width = juce::jmax (3.0f, area.getWidth() * (lastParams[3] / 1000.0f) / seconds);
        const float x = area.getX() + area.getWidth() * pos;
        g.setColour (colours::magenta.withAlpha (0.22f));
        g.fillRect (juce::Rectangle<float> (x, area.getY(), width, area.getHeight()));
        g.setColour (colours::magenta);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, area.getY(), 2.0f, area.getHeight()));
        g.setFont (type::label (9.5f));
        g.drawText ("GRAIN", juce::Rectangle<float> (x + 4.0f, area.getY(), 60.0f, 14.0f), juce::Justification::centredLeft);
    }
    else
    {
        const float x = area.getX() + area.getWidth() * lastParams[1];
        g.setColour (colours::background.withAlpha (0.55f));
        g.fillRect (juce::Rectangle<float> (area.getX(), area.getY(), x - area.getX(), area.getHeight()));
        g.setColour (colours::amber);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, area.getY(), 2.0f, area.getHeight()));
        g.setFont (type::label (9.5f));
        g.drawText ("START", juce::Rectangle<float> (x + 4.0f, area.getY(), 60.0f, 14.0f), juce::Justification::centredLeft);

        // Loop: the sampler loops from the start marker to the end of the sample.
        if (lastParams[5] >= 0.5f)
        {
            const float y = area.getBottom() - 6.0f;
            g.setColour (colours::cyan);
            g.drawLine (x, y, area.getRight() - 1.0f, y, 1.5f);
            g.drawLine (area.getRight() - 1.0f, y - 6.0f, area.getRight() - 1.0f, y, 1.5f);
            g.drawText ("LOOP", juce::Rectangle<float> (area.getRight() - 64.0f, y - 16.0f, 60.0f, 12.0f), juce::Justification::centredRight);
        }
    }

    // Name (top) and length / format (bottom, mono).
    g.setColour (colours::text);
    g.setFont (type::preset (13.0f));
    g.drawText (sample->name, area.withHeight (16.0f).withTrimmedLeft (60.0f), juce::Justification::centredRight, true);
    g.setColour (colours::textDim);
    g.setFont (type::value (10.5f));
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const auto label = juce::String::formatted ("%.2f s", (double) seconds) + dot + (sample->channels() > 1 ? "stereo" : "mono")
                     + dot + juce::String::formatted ("%.1f kHz", sample->sampleRate / 1000.0);
    g.drawText (label, area.withHeight (16.0f).translated (0.0f, area.getHeight() - 16.0f), juce::Justification::bottomRight);
}

void SampleView::setFromMouse (float x)
{
    const auto area = waveArea();
    const float v = juce::jlimit (0.0f, 1.0f, (x - area.getX()) / area.getWidth());
    setParamFromUi (ctx, lastParams[0] >= 0.5f ? P::GrPos : P::SmpStart, v);
}

void SampleView::mouseDown (const juce::MouseEvent& e)
{
    if (ctx.processor.getSample() == nullptr)
    {
        if (onBrowse) onBrowse();
        return;
    }
    dragging = true;
    setFromMouse ((float) e.x);
}

void SampleView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging)
        setFromMouse ((float) e.x);
}

void SampleView::mouseUp (const juce::MouseEvent&)
{
    dragging = false;
}

bool SampleView::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;wave;aif;aiff;flac;ogg;mp3;m4a;caf"))
            return true;
    return false;
}

void SampleView::filesDropped (const juce::StringArray& files, int, int)
{
    dragHover = false;
    for (const auto& f : files)
        if (sampleio::isSupported (juce::File (f)))
        {
            service (ctx).loadFile (juce::File (f));
            break;
        }
    repaint();
}

//==============================================================================
SampleInfo::SampleInfo (UiContext& c) : Panel (c, "Analysis & Match", std::nullopt, colours::magenta)
{
    for (auto* b : { &load, &clear, &match, &cancel, &extract })
        addAndMakeVisible (*b);
    match.getProperties().set ("accent", true);
    match.setTooltip ("Search synth settings that sound like the sample (about 12 s). "
                      "You get three variants: Synth only, Synth + sample layer, and a granular texture.");
    cancel.setTooltip ("Stop searching and keep the best match so far");
    extract.setTooltip ("Read the sample as a loop: its hits become the drum lane, its timing the \"From loop\" groove "
                        "and Swing, its chords the chord track (one per bar) in its key. Vibe turns on.");
    extract.getProperties().set ("helpTopic", "loop_extract");
    extract.onClick = [this] { service (ctx).extractLoop (ctx.processor.currentBpm()); };
    // B2: the sample's notes with Basic Pitch (AI pack), then a MIDI clip to drag into Live.
    addAndMakeVisible (extractNotes);
    extractNotes.getProperties().set ("helpTopic", "extract_notes");
    extractNotes.onClick = [this]
    {
        if (! service (ctx).extractNotes())
            ctx.toast ("Extract notes needs the AI pack: copy it to ~/Music/VibeForge/Packs and press Settings > Scan packs");
    };
    auto drag = std::make_unique<DragMidiButton> (ctx, "Drag notes into Live", [this] { return service (ctx).writeNotesMidi (ctx.processor.currentBpm()); },
                                                  "No notes yet - press Extract notes");
    drag->setTooltip ("The notes Basic Pitch heard in the sample, as a MIDI clip at the host's tempo. Drag it onto a MIDI track in "
                      "Live, or click to save it in Music/VibeForge/Clips.");
    dragNotes = std::move (drag);
    addChildComponent (*dragNotes);
    notesShown = service (ctx).notesCount();
    load.onClick = [this] { if (onBrowse) onBrowse(); };
    clear.onClick = [this] { service (ctx).clear(); };
    match.onClick = [this] { service (ctx).match (matchSeed++); };
    cancel.onClick = [this] { service (ctx).cancel(); };

    service (ctx).addChangeListener (this);
    missing.update (ctx.processor);
    refresh();
}

std::optional<MissingSample> SampleInfo::shownMissing() const
{
    return service (ctx).sample() == nullptr ? missing.get() : std::nullopt;
}

SampleInfo::~SampleInfo()
{
    service (ctx).removeChangeListener (this);
}

void SampleInfo::refresh()
{
    const auto& s = service (ctx);
    const bool hasSample = s.sample() != nullptr;
    const bool matching = s.state() == SampleService::State::Matching;
    const bool extracting = s.state() == SampleService::State::Extracting || s.state() == SampleService::State::Transcribing;
    const bool loading = s.state() == SampleService::State::Loading;     // a new file is on its way: not the old one
    // A set's sample that couldn't be read (FIX-05 keeps it and saves it back): Clear drops it (FIX-06).
    missing.update (ctx.processor);
    const auto kept = shownMissing();
    match.setEnabled (hasSample && ! matching && ! extracting && ! loading);
    clear.setEnabled ((hasSample || kept.has_value()) && ! matching && ! extracting);
    clear.setTooltip (kept.has_value() ? kept->clearTip : juce::String());
    extract.setEnabled (hasSample && ! loading);
    extract.setVisible (! matching && ! extracting);
    // Extract notes: "Needs the AI pack" without it (PROGRAM 3.1); a drag button once the sample's notes are in.
    const bool aiPack = ml::transcribe::basicPitchModel().isDirectory();
    const bool haveNotes = hasSample && ! s.notes().empty();
    extractNotes.setButtonText (aiPack ? "Extract notes" : "Notes: needs the AI pack");
    extractNotes.setTooltip (aiPack ? "Hear the sample's notes (Basic Pitch, on this Mac) and make a MIDI clip of them to drag into Live."
                                    : "Extract notes uses the AI pack (Basic Pitch). Copy the pack to ~/Music/VibeForge/Packs, then Settings > Scan packs.");
    extractNotes.setEnabled (hasSample && ! loading && aiPack);
    extractNotes.setVisible (! matching && ! extracting && ! haveNotes);
    if (dragNotes != nullptr)
        dragNotes->setVisible (! matching && ! extracting && haveNotes);
    if (s.notesCount() != notesShown)
    {
        notesShown = s.notesCount();
        ctx.toast ("Heard " + s.notesSummary() + " - drag them into Live");
    }
    cancel.setVisible (matching || extracting);
    // A loop's read-out shows in the processor's toast with Undo (SEQ-1): "Extract changed Drums and the chord track: ...".
    match.setButtonText (s.lastMatchPercent() >= 0.0f ? "Match again" : "Match sound");
    // 10 Hz for the progress; otherwise 4 Hz to notice a kept sample that comes or goes with no change message (a set
    // without a sample restored while none is loaded).
    startTimerHz (matching || extracting ? 10 : 4);
    repaint();
}

void SampleInfo::timerCallback()
{
    if (missing.update (ctx.processor))
    {
        refresh();
        return;
    }
    const auto state = service (ctx).state();
    if (state == SampleService::State::Matching || state == SampleService::State::Extracting
        || state == SampleService::State::Transcribing)
        repaint (progressArea);
}

void SampleInfo::resized()
{
    auto content = getContentArea();
    auto buttons = content.removeFromBottom (28);
    const int w = (buttons.getWidth() - 2 * 6) / 3;
    load.setBounds (buttons.removeFromLeft (w));
    buttons.removeFromLeft (6);
    clear.setBounds (buttons.removeFromLeft (w));
    buttons.removeFromLeft (6);
    match.setBounds (buttons);
    content.removeFromBottom (6);
    progressArea = content.removeFromBottom (30);
    {
        // Two actions share the row (the row shows the progress while a match / extraction runs).
        auto row = progressArea.reduced (0, 2);
        const int left = row.getWidth() * 11 / 20;
        extract.setBounds (row.removeFromLeft (left));
        row.removeFromLeft (6);
        extractNotes.setBounds (row);
        if (dragNotes != nullptr) dragNotes->setBounds (row);
    }
    cancel.setBounds (progressArea.removeFromRight (54).reduced (0, 3));
    progressArea.removeFromRight (6);
    content.removeFromBottom (4);
    textArea = content;
}

void SampleInfo::paint (juce::Graphics& g)
{
    Panel::paint (g);
    const auto& s = service (ctx);

    auto text = textArea;
    auto line = [&] (const juce::String& label, const juce::String& value, juce::Colour c = colours::text)
    {
        auto r = text.removeFromTop (18);
        g.setFont (type::label (9.5f));
        g.setColour (colours::textDim);
        g.drawText (label.toUpperCase(), r.removeFromLeft (70), juce::Justification::centredLeft);
        g.setFont (type::value (11.5f));
        g.setColour (c);
        g.drawText (value, r, juce::Justification::centredLeft, true);
    };

    if (s.error().isNotEmpty())
    {
        g.setColour (colours::red);
        g.setFont (font (12.0f));
        g.drawFittedText (s.error(), text.removeFromTop (34), juce::Justification::topLeft, 2);
    }

    if (const auto kept = shownMissing())
    {
        // A set's sample that couldn't be read (FIX-06): what it was, where it was, and why nothing plays.
        g.setColour (colours::red);
        g.setFont (font (sizes::sampleMissingHeadFont, true));
        g.drawText (kept->headline, text.removeFromTop (sizes::sampleMissingHeadH), juce::Justification::centredLeft, true);
        g.setColour (colours::text);
        g.setFont (type::preset (sizes::sampleMissingNameFont));
        g.drawText (kept->name, text.removeFromTop (sizes::sampleMissingLineH), juce::Justification::centredLeft, true);
        g.setColour (colours::textDim);
        g.setFont (type::value (sizes::sampleMissingPathFont));
        if (kept->file.isNotEmpty())
            g.drawFittedText (kept->file, text.removeFromTop (sizes::sampleMissingPathLines * sizes::sampleMissingLineH),
                              juce::Justification::topLeft, sizes::sampleMissingPathLines, 1.0f);
        text.removeFromTop (sizes::sampleMissingGap);
        g.setFont (font (sizes::sampleMissingTextFont));
        g.drawFittedText (kept->detail, text.reduced (0, 2), juce::Justification::topLeft, sizes::sampleMissingTextLines);
    }
    else if (s.sample() == nullptr || ! s.hasFeatures())
    {
        g.setColour (colours::textDim);
        g.setFont (font (12.5f));
        g.drawFittedText ("Load or drop a sample. Prismatic Forge measures its pitch, envelope, brightness and texture, "
                          "then searches the synth for settings that sound like it - and can layer the sample itself "
                          "(Sampler) or turn it into a granular texture.",
                          text.reduced (0, 2), juce::Justification::topLeft, 6);
    }
    else
    {
        const auto& f = s.features();
        g.setColour (colours::text);
        g.setFont (font (13.5f, true));
        g.drawText (s.summary(), text.removeFromTop (22), juce::Justification::centredLeft, true);
        text.removeFromTop (2);

        const bool pitched = f.f0 > 0.0f && f.pitchConfidence > 0.55f && ! f.polyphonic;
        line ("Pitch", pitched ? juce::MidiMessage::getMidiNoteName ((int) std::lround (f.midiNote), true, true, 3)
                                     + "  " + juce::String (f.f0, 1) + " Hz  (" + juce::String (juce::roundToInt (f.pitchConfidence * 100.0f)) + "% sure)"
                               : juce::String (f.polyphonic ? "several notes (chord / phrase)" : "no clear pitch"));
        line ("Envelope", "A " + ms (f.attack) + "   D " + ms (f.decay) + "   S " + juce::String (juce::roundToInt (f.sustain * 100.0f))
                              + "%   R " + ms (f.release));
        const float c = f.centroidMean;
        const juce::String tone = c < 400.0f ? "very dark" : c < 900.0f ? "dark" : c < 2000.0f ? "warm" : c < 4000.0f ? "bright" : "very bright";
        line ("Tone", tone + " (" + (c >= 1000.0f ? juce::String (c / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (c)) + " Hz")
                          + ")   noise " + juce::String (juce::roundToInt (f.flatness * 100.0f)) + "%   width "
                          + juce::String (juce::roundToInt (f.width * 100.0f)) + "%"
                          + (f.beating > 0.3f ? "   detuned" : ""));
        if (s.loopSummary().isNotEmpty())
            line ("Loop", s.loopSummary(), colours::green);
        if (s.lastMatchPercent() >= 0.0f)
            line ("Match", juce::String (matcher::similarityBand (s.lastMatchPercent())) + " match (" + juce::String (juce::roundToInt (s.lastMatchPercent()))
                           + "%) - pick Synth / Layer / Grain above",
                  colours::green);

        // Visuals: amplitude envelope and harmonic profile (what the matcher is aiming for).
        text.removeFromTop (8);
        auto vis = text.withTrimmedBottom (2);
        if (vis.getHeight() > 40)
        {
            auto envArea = vis.removeFromLeft (vis.getWidth() / 2 - 4).toFloat();
            vis.removeFromLeft (8);
            auto harmArea = vis.toFloat();
            for (auto* r : { &envArea, &harmArea })
                chassis::drawScopeWell (g, *r, 6, 3);
            g.setFont (type::label (9.0f));
            g.setColour (colours::textDim);
            g.drawText ("ENVELOPE", envArea.reduced (6.0f, 3.0f), juce::Justification::topLeft);
            g.drawText (pitched ? "HARMONICS" : "SPECTRUM", harmArea.reduced (6.0f, 3.0f), juce::Justification::topLeft);

            const auto e = envArea.reduced (6.0f, 6.0f).withTrimmedTop (12.0f);
            juce::Path env;
            const int n = (int) f.envelope.size();
            for (int i = 0; i < n; ++i)
            {
                const float x = e.getX() + e.getWidth() * (float) i / (float) juce::jmax (1, n - 1);
                const float y = e.getBottom() - e.getHeight() * f.envelope[(size_t) i];
                if (i == 0) env.startNewSubPath (x, e.getBottom());
                env.lineTo (x, y);
            }
            env.lineTo (e.getRight(), e.getBottom());
            env.closeSubPath();
            chassis::drawTrace (g, env, colours::magenta, 1.2f, &env, e);

            const auto h = harmArea.reduced (6.0f, 6.0f).withTrimmedTop (12.0f);
            if (pitched)
            {
                const float bw = h.getWidth() / (float) kHarmonics;
                for (int k = 0; k < kHarmonics; ++k)
                {
                    const float v = std::sqrt (juce::jlimit (0.0f, 1.0f, f.harmonics[(size_t) k]));   // sqrt: quiet partials stay visible
                    auto bar = juce::Rectangle<float> (h.getX() + bw * (float) k + 1.0f, h.getBottom() - h.getHeight() * v, bw - 2.0f, h.getHeight() * v);
                    g.setColour (colours::cyan.withAlpha (k % 2 == 0 ? 0.9f : 0.6f));
                    g.fillRoundedRectangle (bar, 1.5f);
                }
            }
            else if (! f.mel.empty())
            {
                // Average log-mel spectrum.
                std::array<float, kMelBands> avg {};
                for (const auto& frame : f.mel)
                    for (int b = 0; b < kMelBands; ++b) avg[(size_t) b] += frame[(size_t) b];
                const float hi = *std::max_element (avg.begin(), avg.end()) / (float) f.mel.size();
                juce::Path spec;
                for (int b = 0; b < kMelBands; ++b)
                {
                    const float db = 20.0f * (avg[(size_t) b] / (float) f.mel.size() - hi);   // log10 power -> dB-ish
                    const float v = juce::jlimit (0.0f, 1.0f, 1.0f + db / 60.0f);
                    const float x = h.getX() + h.getWidth() * (float) b / (kMelBands - 1);
                    if (b == 0) spec.startNewSubPath (x, h.getBottom() - h.getHeight() * v);
                    else spec.lineTo (x, h.getBottom() - h.getHeight() * v);
                }
                chassis::drawTrace (g, spec, colours::cyan, 1.4f);
            }
        }
    }

    if (s.state() == SampleService::State::Extracting)
    {
        g.setColour (colours::text);
        g.setFont (font (11.0f, true));
        g.drawText ("Reading the loop: hits, timing, chords...", progressArea, juce::Justification::centredLeft);
    }
    if (s.state() == SampleService::State::Transcribing)
    {
        g.setColour (colours::text);
        g.setFont (font (11.0f, true));
        g.drawText ("Hearing the notes (Basic Pitch, on this Mac)...", progressArea, juce::Justification::centredLeft);
    }

    // Progress bar while matching.
    if (s.state() == SampleService::State::Matching)
    {
        const auto p = s.progress();
        const float budget = (float) s.options.timeBudgetSeconds;
        const float frac = juce::jlimit (0.0f, 1.0f, p.elapsedSeconds / juce::jmax (0.1f, budget));
        auto bar = progressArea.toFloat().reduced (0.0f, 8.0f);
        g.setColour (colours::track);
        g.fillRoundedRectangle (bar, 3.0f);
        g.setGradientFill (accentGradient (bar));
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (6.0f, bar.getWidth() * frac)), 3.0f);
        g.setColour (colours::text);
        g.setFont (font (11.0f, true));
        g.drawText ("Matching...  " + juce::String (juce::roundToInt (p.matchPercent)) + "% similar  -  "
                        + juce::String (p.evaluations) + " sounds tried",
                    progressArea.withTrimmedBottom (18).translated (0, -2), juce::Justification::centredLeft);
    }
}

//==============================================================================
SamplePage::SamplePage (UiContext& c) : Page (c)
{
    auto view = std::make_unique<SampleView> (ctx);
    auto* viewPtr = view.get();
    addAndMakeVisible (*view);
    panels.push_back (std::move (view));

    auto info = std::make_unique<SampleInfo> (ctx);
    auto* infoPtr = info.get();
    addAndMakeVisible (*info);
    panels.push_back (std::move (info));

    viewPtr->onBrowse = [this] { browse(); };
    infoPtr->onBrowse = [this] { browse(); };

    auto* smp = panel ("Sampler Layer", std::nullopt, colours::amber);
    smp->make<Knob> (ctx, P::SmpLevel, "Level");
    smp->make<ChoiceBox> (ctx, P::SmpMode, "Mode");
    smp->make<ChoiceBox> (ctx, P::SmpRoute, "Route");
    smp->make<Knob> (ctx, P::SmpRoot, "Root");
    smp->make<Knob> (ctx, P::SmpTune, "Tune");
    smp->make<Knob> (ctx, P::SmpStart, "Start");
    smp->make<Toggle> (ctx, P::SmpLoop, "Loop");
    smp->setColumns (4);

    auto* gr = panel ("Granular", std::nullopt, colours::violet);
    gr->make<Knob> (ctx, P::GrPos, "Position");
    gr->make<Knob> (ctx, P::GrSize, "Size");
    gr->make<Knob> (ctx, P::GrDensity, "Density");
    gr->make<Knob> (ctx, P::GrSpray, "Spray");
    gr->make<Knob> (ctx, P::GrPitchRand, "Pitch rnd");
    gr->make<Knob> (ctx, P::GrReverse, "Reverse");
    gr->setColumns (3);

    addRow (1.25f, { { viewPtr, 0.6f }, { infoPtr, 0.4f } });
    addRow (1.0f, { { smp, 0.55f }, { gr, 0.45f } });
}

void SamplePage::browse()
{
    chooser = std::make_unique<juce::FileChooser> ("Load a sample to match", juce::File(), sampleio::wildcard());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<SamplePage> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr)
                                  return;
                              const auto file = fc.getResult();
                              if (file.existsAsFile())
                                  safe->ctx.processor.getSamples().loadFile (file);
                          });
}

} // namespace vf::ui
