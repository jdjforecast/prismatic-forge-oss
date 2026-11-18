#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ai/PromptParser.h"
#include "ui/Help.h"
#include "ui/HelpView.h"
#include "ui/Pages.h"

using namespace vf;

class HelpTests final : public juce::UnitTest
{
public:
    HelpTests() : juce::UnitTest ("Help and info", "M7") {}

    void runTest() override
    {
        beginTest ("every parameter a user sees has plain-language help");
        {
            juce::StringArray missing;
            for (const auto& s : paramTable())
            {
                const auto h = help::forParam (s.index);
                if (h.title.isEmpty() || h.what.isEmpty())
                    missing.add (s.id);
            }
            if (! missing.isEmpty()) logMessage ("missing help: " + missing.joinIntoString (", "));
            expect (missing.isEmpty());
        }

        beginTest ("every page has a guide and panels map to help topics");
        for (auto* tab : { "SOUND", "MOD", "SAMPLE", "FX", "VIBE", "MOTION", "SETTINGS" })
        {
            const auto g = help::guideForPage (tab);
            expect (g.what.isNotEmpty() && g.how.isNotEmpty(), tab);
        }
        for (auto* title : { "Osc A", "Filter", "Amp Envelope", "Sequencer", "Next chord", "Ear candy", "Motion scenes", "Key & chords",
                             "Tracks", "More feel", "Export MIDI clips" })
        {
            const auto topic = help::topicForPanel (title);
            expect (topic.isNotEmpty() && help::forTopic (topic).has_value(), title);
        }

        beginTest ("every control on the VIBE page, pop-overs included, has help (SEQ-1)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
            editor->setSize (1180, 802);
            ui::VibePage* page = nullptr;
            std::function<void (juce::Component&)> findPage = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    if (auto* p = dynamic_cast<ui::VibePage*> (child)) { page = p; return; }
                    findPage (*child);
                }
            };
            findPage (*editor);
            expect (page != nullptr);
            if (page != nullptr)
            {
                int controls = 0;
                juce::StringArray missing;
                std::function<void (juce::Component&)> check = [&] (juce::Component& c)
                {
                    for (auto* child : c.getChildren())
                    {
                        const bool control = dynamic_cast<juce::Button*> (child) != nullptr || dynamic_cast<juce::ComboBox*> (child) != nullptr
                                          || dynamic_cast<juce::Slider*> (child) != nullptr;
                        if (control)
                        {
                            ++controls;
                            const auto h = ui::helpFor (child, editor.get());
                            if (! h.has_value() || h->what.isEmpty())
                                missing.add (child->getName() + " / " + child->getParentComponent()->getName()
                                             + (dynamic_cast<juce::Button*> (child) != nullptr ? " " + dynamic_cast<juce::Button*> (child)->getButtonText() : juce::String()));
                        }
                        check (*child);
                    }
                };
                check (*page);
                logMessage ("VIBE controls checked: " + juce::String (controls));
                expect (controls > 40);
                expect (missing.isEmpty(), "no help: " + missing.joinIntoString (", "));
            }
        }

        beginTest ("the import buttons have help and no control names another product (EXP-31m, D1)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
            editor->setSize (1180, 802);

            // Every text a control shows: button text, tooltips, labels, combo box items (pages and hidden controls too).
            juce::StringArray texts { ui::ImportSection::introText() };
            ui::ImportSection* import = nullptr;
            std::function<void (juce::Component&)> collect = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    if (auto* s = dynamic_cast<ui::ImportSection*> (child)) import = s;
                    if (auto* b = dynamic_cast<juce::Button*> (child)) texts.add (b->getButtonText());
                    if (auto* l = dynamic_cast<juce::Label*> (child)) texts.add (l->getText());
                    if (auto* cb = dynamic_cast<juce::ComboBox*> (child))
                        for (int i = 0; i < cb->getNumItems(); ++i) texts.add (cb->getItemText (i));
                    if (auto* tc = dynamic_cast<juce::SettableTooltipClient*> (child)) texts.add (tc->getTooltip());
                    collect (*child);
                }
            };
            collect (*editor);
            logMessage ("texts checked: " + juce::String (texts.size()));
            expect (texts.size() > 300);
            juce::StringArray named;
            for (const auto& t : texts)
                if (t.containsIgnoreCase ("nexus") || t.containsIgnoreCase ("refx")) named.add (t);
            expect (named.isEmpty(), "brand names: " + named.joinIntoString (" | "));

            // ML-4 (D1): no listed artist name either: in those texts, the help every control finds, every parameter's
            // help and every page guide.
            juce::StringArray shown (texts);
            std::function<void (juce::Component&)> helpOf = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    if (const auto h = ui::helpFor (child, editor.get()))
                        shown.add (h->title + " / " + h->what + " / " + h->how);
                    helpOf (*child);
                }
            };
            helpOf (*editor);
            for (const auto& s : paramTable())
            {
                const auto h = help::forParam (s.index);
                shown.add (h.title + " / " + h.what + " / " + h.how);
            }
            for (const auto* page : { "SOUND", "MOD", "SAMPLE", "FX", "VIBE", "MOTION", "SETTINGS" })
            {
                const auto h = help::guideForPage (page);
                shown.add (h.title + " / " + h.what + " / " + h.how);
            }
            juce::StringArray artistsShown;
            for (const auto& t : shown)
                if (const auto name = prompt::findArtist (t); name.isNotEmpty())
                    artistsShown.add (name + " in \"" + t + "\"");
            logMessage ("texts checked for artist names: " + juce::String (shown.size()));
            expect (artistsShown.isEmpty(), "artist names: " + artistsShown.joinIntoString (" | "));

            expect (import != nullptr);
            if (import != nullptr)
            {
                juce::StringArray importButtons, missing;
                for (auto* child : import->getChildren())
                    if (auto* b = dynamic_cast<juce::Button*> (child); b != nullptr && b->getButtonText().startsWith ("Import"))
                    {
                        importButtons.add (b->getButtonText());
                        const auto h = ui::helpFor (b, editor.get());
                        if (! h.has_value() || h->what.isEmpty()) missing.add (b->getButtonText());
                    }
                expect (importButtons.contains ("Import folder...") && importButtons.contains ("Import previews..."),
                        importButtons.joinIntoString (", "));
                expect (missing.isEmpty(), "no help: " + missing.joinIntoString (", "));
            }
        }

        beginTest ("hovering a knob finds its help");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
            editor->setSize (1180, 802);
            juce::Component* knobChild = nullptr;
            std::function<void (juce::Component&)> find = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    if (knobChild != nullptr) return;
                    if (child->getProperties().contains ("helpParam") && (int) child->getProperties()["helpParam"] == idx (P::FltCutoff)
                        && child->getNumChildComponents() > 0)
                        knobChild = child->getChildComponent (0);
                    else
                        find (*child);
                }
            };
            find (*editor);
            expect (knobChild != nullptr);
            if (knobChild != nullptr)
            {
                const auto h = ui::helpFor (knobChild, editor.get());
                expect (h.has_value() && h->title == "Cutoff" && h->how.isNotEmpty());
            }
        }
    }
};

static HelpTests helpTests;
