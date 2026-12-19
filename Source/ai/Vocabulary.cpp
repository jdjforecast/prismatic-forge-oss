#include "Vocabulary.h"
#include "../packs/Packs.h"
#include <atomic>
#include <map>
#include <mutex>
#include "ArtistBlocklist.h"
#include "PromptParser.h"
#include "StyleCatalog.h"
#include "VibeForgeData.h"
#include <algorithm>
#include <cmath>

namespace vf
{

namespace
{
    using D = Dim;
    using R = Role;
    using G = Genre;
    using F = Flag;

    // Words that modify the next matched term.
    const std::vector<std::string> kIntensityUp   { "very", "super", "really", "extremely", "ultra", "so", "mega", "hella", "crazy",
                                                    "insanely", "massively", "totally", "muy", "bien", "re", "bastante", "demasiado", "full" };
    const std::vector<std::string> kIntensityDown { "slightly", "bit", "little", "kinda", "kind", "somewhat", "subtle", "subtly", "mild",
                                                    "mildly", "poco", "algo", "touch", "hint", "tad", "lightly" };
    const std::vector<std::string> kNegation      { "not", "no", "without", "non", "sin", "never", "zero", "nada", "dont", "isnt", "less",
                                                    "fewer", "menos" };
    // Words only Spanish prompts use (English prompts never contain them).
    const std::vector<std::string> kSpanishFunction { "con", "para", "que", "una", "unos", "unas", "sonido", "quiero", "estilo", "tipo", "como",
                                                      "muy", "mas", "menos", "sin", "algo", "hazlo", "dame", "necesito", "pon", "ponle",
                                                      "ritmo", "suena", "sonar", "mucho", "poco", "mejor" };
    // Never fuzzy-matched (too short / too common to be a typo of a style word).
    const std::vector<std::string> kStopwords     { "the", "a", "an", "with", "like", "and", "sound", "sounds", "some", "that", "this", "for",
                                                    "make", "me", "want", "give", "style", "type", "vibe", "vibes", "kind", "of", "in", "on",
                                                    "un", "una", "el", "la", "los", "las", "de", "del", "estilo", "tipo", "algo", "quiero",
                                                    "something", "please", "track", "song", "song", "maker" };
    const std::vector<std::string> kTweakCues     { "more", "less", "make", "add", "remove", "increase", "decrease", "turn", "too", "reduce",
                                                    "boost", "lower", "raise", "mas", "menos", "quita", "quitale", "agrega", "ponle", "sube",
                                                    "change", "bring", "cut" };

    bool contains (const std::vector<std::string>& list, const std::string& w)
    {
        return std::find (list.begin(), list.end(), w) != list.end();
    }

    // Role priors when a genre is named but no role is.
    std::vector<std::pair<R, float>> genreRolePrior (G g)
    {
        switch (g)
        {
            case G::MelodicTechno:    return { { R::Lead, .25f }, { R::Pluck, .2f }, { R::Pad, .2f }, { R::Bass, .2f }, { R::Arp, .15f } };
            case G::HardTechno:       return { { R::Rumble, .25f }, { R::Hoover, .2f }, { R::Stab, .2f }, { R::Bass, .2f }, { R::Lead, .15f } };
            case G::AcidTechno:       return { { R::AcidBass, .7f }, { R::Lead, .15f }, { R::Stab, .15f } };
            case G::MinimalTechno:    return { { R::Bass, .35f }, { R::Pluck, .25f }, { R::Stab, .25f }, { R::Keys, .15f } };
            case G::DeepHouse:        return { { R::Keys, .3f }, { R::Stab, .25f }, { R::Bass, .2f }, { R::Pad, .15f }, { R::OrganBass, .1f } };
            case G::TechHouse:        return { { R::Bass, .5f }, { R::Stab, .2f }, { R::Pluck, .15f }, { R::VocalChop, .15f } };
            case G::AfroHouse:        return { { R::Pluck, .25f }, { R::Bell, .2f }, { R::Keys, .2f }, { R::Pad, .15f }, { R::Bass, .2f } };
            case G::ProgressiveHouse: return { { R::Pluck, .3f }, { R::SupersawLead, .25f }, { R::Pad, .2f }, { R::Bass, .15f }, { R::Arp, .1f } };
            case G::UKGarage:         return { { R::OrganBass, .35f }, { R::Stab, .25f }, { R::Keys, .2f }, { R::VocalChop, .2f } };
            case G::Amapiano:         return { { R::LogDrum, .45f }, { R::Keys, .3f }, { R::Pad, .15f }, { R::Bass, .1f } };
            case G::BigRoom:          return { { R::SupersawLead, .4f }, { R::Lead, .3f }, { R::Pluck, .15f }, { R::Bass, .15f } };
            case G::FutureBass:       return { { R::SupersawLead, .5f }, { R::Pluck, .2f }, { R::VocalChop, .15f }, { R::Bass, .15f } };
            case G::Dubstep:          return { { R::Growl, .6f }, { R::Sub808, .15f }, { R::Lead, .15f }, { R::Pad, .1f } };
            case G::Trance:           return { { R::SupersawLead, .35f }, { R::Arp, .25f }, { R::Pluck, .2f }, { R::Pad, .2f } };
            case G::HardDance:        return { { R::Hoover, .3f }, { R::SupersawLead, .3f }, { R::Lead, .25f }, { R::Bass, .15f } };
            case G::LiquidDnB:        return { { R::Reese, .3f }, { R::Pad, .3f }, { R::Keys, .2f }, { R::Pluck, .2f } };
            case G::NeuroDnB:         return { { R::Reese, .55f }, { R::Growl, .3f }, { R::Bass, .15f } };
            case G::Jungle:           return { { R::Reese, .3f }, { R::Sub808, .25f }, { R::Hoover, .2f }, { R::Pad, .25f } };
            case G::Trap:             return { { R::Sub808, .45f }, { R::Bell, .25f }, { R::Lead, .15f }, { R::Pad, .15f } };
            case G::Drill:            return { { R::Sub808, .5f }, { R::Bell, .2f }, { R::Pad, .15f }, { R::Lead, .15f } };
            case G::BoomBap:          return { { R::Keys, .4f }, { R::Bass, .3f }, { R::Pad, .15f }, { R::Lead, .15f } };
            case G::LoFi:             return { { R::Keys, .45f }, { R::Pad, .25f }, { R::Bass, .2f }, { R::Pluck, .1f } };
            case G::Reggaeton:        return { { R::Pluck, .3f }, { R::Keys, .2f }, { R::Sub808, .2f }, { R::Lead, .15f }, { R::Bass, .15f } };
            case G::Dembow:           return { { R::Pluck, .3f }, { R::Lead, .25f }, { R::Sub808, .25f }, { R::Stab, .2f } };
            case G::Phonk:            return { { R::Bell, .35f }, { R::Sub808, .35f }, { R::Lead, .2f }, { R::Keys, .1f } };
            case G::Afrobeats:        return { { R::Pluck, .35f }, { R::Bell, .2f }, { R::Keys, .2f }, { R::Bass, .15f }, { R::Lead, .1f } };
            case G::Ambient:          return { { R::Pad, .45f }, { R::Atmos, .3f }, { R::Drone, .25f } };
            case G::Generic: case G::Count:
                break;
        }
        return { { R::Lead, .2f }, { R::Pad, .2f }, { R::Pluck, .2f }, { R::Bass, .2f }, { R::Keys, .2f } };
    }
}

//==============================================================================
Vocabulary::Vocabulary()
{
    build();
    addCatalog();
    index();
}

const Vocabulary& Vocabulary::get()
{
    // One vocabulary per pack snapshot (F-02), so styles a Scan adds are understood; each is kept for the session (a
    // parse in flight holds a reference). Style indices stay valid across snapshots (packs keep them in place).
    static std::mutex lock;
    static std::vector<std::unique_ptr<Vocabulary>> built;
    static std::atomic<const Vocabulary*> current { nullptr };
    static std::atomic<int> builtFor { -1 };
    const int generation = packs::current().generation;
    if (const auto* v = current.load (std::memory_order_acquire); v != nullptr && builtFor.load() == generation)
        return *v;
    std::lock_guard<std::mutex> l (lock);
    if (const auto* v = current.load (std::memory_order_acquire); v != nullptr && builtFor.load() == generation)
        return *v;
    built.push_back (std::unique_ptr<Vocabulary> (new Vocabulary()));
    current.store (built.back().get(), std::memory_order_release);
    builtFor = generation;
    return *built.back();
}

Vocabulary::Entry& Vocabulary::add (std::initializer_list<const char*> terms)
{
    Entry e;
    for (auto* t : terms)
        e.terms.push_back (normalise (t).toStdString());
    entries.push_back (std::move (e));
    return entries.back();
}

void Vocabulary::build()
{
    // ------------------------------------------------------------------ roles
    add ({ "bass", "bassline", "basses", "low end", "lowend", "bajo", "bajos", "linea de bajo" }).role (R::Bass).dim (D::Weight, 0.65f, 0.3f);
    add ({ "808", "808s", "eight oh eight", "sub bass", "subbass", "sub", "subs", "boom", "boomy", "ocho cero ocho", "sub bajo" }).role (R::Sub808).flag (F::PitchDrop, 0.5f);
    add ({ "reese", "reese bass", "rolling bass" }).role (R::Reese).dim (D::Movement, 0.75f, 0.6f);
    add ({ "acid", "303", "tb303", "tb 303", "squelch", "squelchy", "acidic", "acido", "acida" }).role (R::AcidBass, 0.8f).genre (G::AcidTechno, 0.5f).flag (F::AcidResonance);
    add ({ "hoover", "hoovers", "mentasm", "rave stab", "rave synth" }).role (R::Hoover).dim (D::Thickness, 0.85f, 0.6f);
    add ({ "growl", "growly", "growling", "wobble", "wobbles", "wobbly", "wub", "wubs", "yoi", "talking bass" })
        .role (R::Growl).dim (D::Movement, 0.9f, 0.8f).dim (D::Grit, 0.8f, 0.6f);
    add ({ "rumble", "rumbling", "rumbly" }).role (R::Rumble).dim (D::Space, 0.7f, 0.5f).dim (D::Brightness, 0.15f, 0.5f);
    add ({ "log drum", "logdrum", "log drums" }).role (R::LogDrum).genre (G::Amapiano, 0.6f);
    add ({ "organ bass" }).role (R::OrganBass).genre (G::UKGarage, 0.3f);
    add ({ "organ", "organs", "m1 organ", "organo" }).role (R::OrganBass, 0.5f).role (R::Keys, 0.5f);
    add ({ "lead", "leads", "melody", "topline", "hook", "solo", "melodia", "lider" }).role (R::Lead);
    add ({ "supersaw", "super saw", "supersaws", "saw stack", "anthem", "trance lead", "festival lead", "hypersaw", "hyper saw" })
        .role (R::SupersawLead).dim (D::Width, 0.85f, 0.6f).dim (D::Thickness, 0.85f, 0.6f);
    add ({ "pad", "pads", "strings", "string pad", "chords pad", "colchon", "fondo" }).role (R::Pad).dim (D::Length, 0.85f, 0.5f);
    add ({ "pluck", "plucks", "plucky", "pizz", "pizzicato", "plucked", "punteo", "punteos" }).role (R::Pluck).dim (D::Length, 0.2f, 0.5f).dim (D::Punch, 0.75f, 0.4f);
    add ({ "stab", "stabs", "chord stab", "chord stabs", "hit", "hits" }).role (R::Stab).dim (D::Length, 0.2f, 0.5f).dim (D::Punch, 0.8f, 0.5f);
    add ({ "keys", "piano", "rhodes", "epiano", "e piano", "electric piano", "wurli", "wurlitzer", "teclado", "teclas", "ep", "piano electrico" }).role (R::Keys);
    add ({ "bell", "bells", "mallet", "mallets", "marimba", "glock", "glockenspiel", "kalimba", "chime", "chimes", "campana", "campanas", "cowbell", "caja de musica" })
        .role (R::Bell).dim (D::Metallic, 0.75f, 0.6f);
    add ({ "arp", "arps", "arpeggio", "arpeggiated", "sequence", "sequenced", "arpegio" }).role (R::Arp);
    add ({ "atmos", "atmosphere", "atmospheric", "soundscape", "texture", "textures", "fx", "riser", "sweep", "ambiente", "atmosfera" })
        .role (R::Atmos).dim (D::Space, 0.85f, 0.5f).dim (D::Texture, 0.7f, 0.5f);
    add ({ "vocal", "vocals", "vox", "voice", "voices", "choir", "chant", "vocal chop", "vocal chops", "voz", "coro" })
        .role (R::VocalChop).flag (F::Vocal);
    add ({ "drone", "drones", "dron" }).role (R::Drone).dim (D::Length, 1.0f, 0.8f);
    add ({ "chords", "chord", "acordes", "acorde" }).role (R::Keys, 0.4f).role (R::Stab, 0.3f).role (R::Pad, 0.3f);

    // ------------------------------------------------------------------ genres
    add ({ "melodic techno", "afterlife", "anyma", "tale of us", "melodic" }).genre (G::MelodicTechno);
    add ({ "hard techno", "industrial", "warehouse", "schranz", "rave techno", "industrial techno" }).genre (G::HardTechno).dim (D::Grit, 0.8f, 0.4f).dim (D::Energy, 0.9f, 0.4f);
    add ({ "acid techno", "acid house" }).genre (G::AcidTechno).flag (F::AcidResonance);
    add ({ "techno", "tekno" }).genre (G::MelodicTechno, 0.35f).genre (G::HardTechno, 0.35f).genre (G::MinimalTechno, 0.3f);
    add ({ "minimal", "minimal techno", "microhouse", "minimal house" }).genre (G::MinimalTechno);
    add ({ "deep house", "soulful house", "jazzy house" }).genre (G::DeepHouse);
    add ({ "tech house", "techhouse" }).genre (G::TechHouse);
    add ({ "afro house", "afro", "organic house" }).genre (G::AfroHouse);
    add ({ "progressive house", "progressive", "prog house", "prog", "melodic house" }).genre (G::ProgressiveHouse);
    add ({ "house" }).genre (G::DeepHouse, 0.4f).genre (G::TechHouse, 0.4f).genre (G::ProgressiveHouse, 0.2f);
    add ({ "uk garage", "ukg", "garage", "2 step", "2step", "two step", "speed garage" }).genre (G::UKGarage);
    add ({ "amapiano" }).genre (G::Amapiano);
    add ({ "big room", "bigroom", "festival", "mainstage", "main stage", "edm" }).genre (G::BigRoom).dim (D::Energy, 0.95f, 0.5f);
    add ({ "future bass", "kawaii" }).genre (G::FutureBass);
    add ({ "dubstep", "riddim", "brostep", "tearout", "bass music" }).genre (G::Dubstep);
    add ({ "trance", "uplifting", "psytrance", "psy", "goa" }).genre (G::Trance);
    add ({ "hardstyle", "hard dance", "rawstyle", "hardcore", "gabber", "frenchcore" }).genre (G::HardDance).dim (D::Grit, 0.85f, 0.5f);
    add ({ "liquid", "liquid dnb", "liquid funk", "liquid drum and bass" }).genre (G::LiquidDnB);
    add ({ "neuro", "neurofunk", "neuro dnb" }).genre (G::NeuroDnB);
    add ({ "dnb", "drum and bass", "drum n bass", "drum n b", "drumandbass", "d n b", "dnb bass" }).genre (G::NeuroDnB, 0.5f).genre (G::LiquidDnB, 0.5f);
    add ({ "jungle", "breakbeat", "breaks", "amen", "junglist" }).genre (G::Jungle);
    add ({ "trap", "trapeo" }).genre (G::Trap);
    add ({ "drill", "uk drill", "ny drill", "brooklyn drill", "ukdrill", "bk drill" }).genre (G::Drill).flag (F::Glide, 0.8f);
    add ({ "boom bap", "boombap", "90s hip hop", "golden era" }).genre (G::BoomBap);
    add ({ "hip hop", "hiphop", "rap", "hip-hop" }).genre (G::BoomBap, 0.4f).genre (G::Trap, 0.4f).genre (G::LoFi, 0.2f);
    add ({ "lofi", "lo fi", "lo-fi", "chillhop", "study beats" }).genre (G::LoFi).dim (D::Vintage, 0.9f, 0.6f);
    add ({ "reggaeton", "regueton", "reguetón", "perreo", "urbano", "latin urban", "sandunga" }).genre (G::Reggaeton);
    add ({ "latin", "latino", "latina" }).genre (G::Reggaeton, 0.6f).genre (G::Dembow, 0.4f);
    add ({ "latin trap", "trap latino" }).genre (G::Trap, 0.6f).genre (G::Reggaeton, 0.4f);
    add ({ "dembow", "dominican", "dominicano" }).genre (G::Dembow);
    add ({ "phonk", "brazilian funk", "funk carioca", "baile funk", "funk brasileiro" }).genre (G::Phonk);
    add ({ "afrobeats", "afrobeat", "afro pop", "afropop", "afroswing" }).genre (G::Afrobeats);
    add ({ "ambient", "cinematic", "film", "score", "meditation", "meditative", "ambiental", "film score" }).genre (G::Ambient).dim (D::Space, 0.9f, 0.5f);

    // ------------------------------------------------------------------ brightness / warmth
    add ({ "bright", "brighter", "shiny", "sparkly", "sparkling", "crisp", "brillante", "claro", "brilliant" }).dim (D::Brightness, 0.85f).comparative (D::Brightness, 1.0f);
    add ({ "dark", "darker", "moody", "oscuro", "oscura", "oscuros", "sombrio", "night", "nocturnal" }).dim (D::Brightness, 0.15f).comparative (D::Brightness, -1.0f);
    add ({ "filtered", "filtrado", "filtrada" }).dim (D::Brightness, 0.3f).comparative (D::Brightness, -1.0f);
    add ({ "murky", "muddy", "muffled", "underwater", "dull", "apagado" }).dim (D::Brightness, 0.05f).comparative (D::Brightness, -1.0f);
    add ({ "airy", "breathy", "air", "aireado", "aireada" }).dim (D::Brightness, 0.75f).dim (D::Texture, 0.55f, 0.6f).dim (D::Space, 0.6f, 0.4f);
    add ({ "glassy", "glass", "crystal", "crystalline", "cristalino" }).dim (D::Brightness, 0.8f).dim (D::Metallic, 0.6f, 0.7f);
    // Grit first: "not harsh" lowers bite / grit, it doesn't make the sound dark.
    add ({ "harsh", "piercing", "screaming", "screechy", "screech" }).dim (D::Grit, 0.75f).dim (D::Brightness, 0.9f, 0.7f).comparative (D::Grit, 1.0f);
    add ({ "deep", "deeper", "profundo" }).dim (D::Brightness, 0.3f, 0.6f).dim (D::Weight, 0.75f, 0.5f).comparative (D::Brightness, -1.0f);
    add ({ "fizzy", "buzzy", "buzz" }).dim (D::Brightness, 0.85f).dim (D::Texture, 0.6f, 0.5f);
    add ({ "icy", "ice", "frozen", "helado" }).dim (D::Brightness, 0.8f).dim (D::Warmth, 0.15f).dim (D::Metallic, 0.4f, 0.5f);
    add ({ "warm", "warmer", "cozy", "caliente", "calido", "calida", "tibio" }).dim (D::Warmth, 0.9f).dim (D::Brightness, 0.35f, 0.5f).comparative (D::Warmth, 1.0f);
    add ({ "cold", "colder", "sterile", "frio", "fria" }).dim (D::Warmth, 0.1f).comparative (D::Warmth, -1.0f);
    add ({ "analog", "analogue", "moog", "juno", "jupiter", "analogico" }).dim (D::Warmth, 0.85f).dim (D::Vintage, 0.55f, 0.5f);
    add ({ "digital", "digitally", "clinical" }).dim (D::Warmth, 0.2f).dim (D::Metallic, 0.45f, 0.4f);
    add ({ "mellow", "smooth", "silky", "suave", "sedoso" }).dim (D::Brightness, 0.35f, 0.6f).dim (D::Grit, 0.1f).dim (D::Punch, 0.3f, 0.5f);
    add ({ "soft", "softer", "gentle", "delicate", "tender" }).dim (D::Punch, 0.15f).dim (D::Brightness, 0.4f, 0.5f).dim (D::Energy, 0.3f, 0.4f).comparative (D::Punch, -1.0f);

    // ------------------------------------------------------------------ grit / energy
    add ({ "gritty", "grittier", "dirty", "dirtier", "grimy", "filthy", "nasty", "sucio", "sucia" }).dim (D::Grit, 0.85f).comparative (D::Grit, 1.0f);
    add ({ "distorted", "distortion", "saturated", "saturation", "overdriven", "driven", "crunchy", "crunch", "fuzz", "fuzzy", "distorsion", "distorsionado", "saturado", "saturada" })
        .dim (D::Grit, 0.8f).comparative (D::Grit, 1.0f);
    add ({ "aggressive", "angry", "brutal", "violent", "agresivo", "agresiva", "rabioso" }).dim (D::Grit, 0.85f).dim (D::Energy, 0.9f).dim (D::Punch, 0.8f, 0.6f);
    add ({ "heavy", "heavier", "pesado", "pesada" }).dim (D::Grit, 0.7f).dim (D::Weight, 0.8f).dim (D::Thickness, 0.7f, 0.5f).comparative (D::Weight, 1.0f);
    add ({ "raw", "crudo", "rough" }).dim (D::Grit, 0.7f).dim (D::Vintage, 0.4f, 0.3f);
    add ({ "clean", "cleaner", "pure", "pristine", "limpio", "limpia", "puro" }).dim (D::Grit, 0.05f).dim (D::Texture, 0.1f, 0.5f).comparative (D::Grit, -1.0f);
    add ({ "energetic", "driving", "hype", "hyped", "intense", "powerful", "fuerte", "energetico", "potente", "banger", "bangin", "banging" })
        .dim (D::Energy, 0.9f).dim (D::Punch, 0.7f, 0.4f);
    add ({ "chill", "chilled", "calm", "relaxed", "lazy", "laid back", "laidback", "tranquilo", "relajado", "chilling" }).dim (D::Energy, 0.2f).dim (D::Grit, 0.2f, 0.4f);
    add ({ "euphoric", "uplifting", "anthemic", "euforico", "euforia" }).dim (D::Energy, 0.85f).dim (D::Brightness, 0.8f, 0.6f).dim (D::Space, 0.75f, 0.5f).dim (D::Width, 0.8f, 0.5f);
    add ({ "hypnotic", "trippy", "psychedelic", "hipnotico", "hipnotica" }).dim (D::Movement, 0.7f).dim (D::Energy, 0.55f, 0.4f).dim (D::Space, 0.6f, 0.4f);
    add ({ "groovy", "groove", "funky", "funk", "bouncy", "bounce", "rebote" }).dim (D::Punch, 0.7f, 0.6f).dim (D::Pump, 0.45f, 0.4f).dim (D::Length, 0.35f, 0.4f);
    add ({ "sexy", "sensual", "seductive", "sensual" }).dim (D::Warmth, 0.75f).dim (D::Energy, 0.45f, 0.4f).dim (D::Space, 0.55f, 0.4f);
    add ({ "dreamy", "dream", "dreamlike", "sonador", "etereo", "ethereal", "floaty", "floating" })
        .dim (D::Space, 0.85f).dim (D::Brightness, 0.6f, 0.4f).dim (D::Energy, 0.3f, 0.5f).dim (D::Width, 0.8f, 0.5f).dim (D::Movement, 0.5f, 0.3f);
    add ({ "sad", "melancholic", "melancholy", "emotional", "emotive", "nostalgic", "triste", "melancolico", "nostalgico", "bittersweet" })
        .dim (D::Brightness, 0.35f, 0.5f).dim (D::Energy, 0.35f, 0.5f).dim (D::Space, 0.7f, 0.5f).dim (D::Length, 0.7f, 0.4f);
    add ({ "happy", "joyful", "cheerful", "feliz", "alegre", "fun", "playful" }).dim (D::Brightness, 0.75f).dim (D::Energy, 0.7f, 0.5f);
    add ({ "epic", "cinematic epic", "massive", "huge", "enorme", "gigante", "giant", "colossal" })
        .dim (D::Thickness, 0.9f).dim (D::Width, 0.85f, 0.6f).dim (D::Space, 0.75f, 0.5f).dim (D::Energy, 0.8f, 0.4f);
    add ({ "mysterious", "mystery", "eerie", "spooky", "haunting", "creepy", "misterioso", "tenebroso" })
        .dim (D::Brightness, 0.3f, 0.6f).dim (D::Space, 0.75f, 0.5f).dim (D::Movement, 0.6f, 0.4f).dim (D::Metallic, 0.4f, 0.3f);
    add ({ "romantic", "romantico", "romantica", "love", "lovely" }).dim (D::Warmth, 0.75f).dim (D::Space, 0.6f, 0.4f).dim (D::Energy, 0.4f, 0.4f);
    add ({ "danceable", "bailable", "club", "dancefloor" }).dim (D::Energy, 0.75f).dim (D::Pump, 0.5f, 0.4f).dim (D::Punch, 0.7f, 0.4f);

    // ------------------------------------------------------------------ movement / space / width
    add ({ "moving", "evolving", "animated", "alive", "living", "morphing", "modulated", "rolling", "pulsing", "pulsating", "throbbing", "evolutivo", "evolutiva" })
        .dim (D::Movement, 0.8f).comparative (D::Movement, 1.0f);
    add ({ "movement", "motion", "modulation", "lfo", "movimiento" }).dim (D::Movement, 0.75f).comparative (D::Movement, 1.0f);
    add ({ "static", "steady", "stable", "still", "estatico" }).dim (D::Movement, 0.05f).comparative (D::Movement, -1.0f);
    add ({ "spacious", "space", "spacey", "spacy", "roomy", "reverb", "reverby", "reverberant", "wet", "wetter", "washed", "wash", "echo", "echoey",
           "hall", "cathedral", "cavernous", "distant", "far", "espacioso", "reverberacion" })
        .dim (D::Space, 0.85f).comparative (D::Space, 1.0f);
    add ({ "dry", "drier", "tight", "upfront", "in your face", "seco", "seca" }).dim (D::Space, 0.05f).comparative (D::Space, -1.0f);
    add ({ "wide", "wider", "stereo", "ancho", "amplio", "spread" }).dim (D::Width, 0.9f).comparative (D::Width, 1.0f);
    add ({ "narrow", "narrower", "mono", "centered", "centred", "focused" }).dim (D::Width, 0.1f).comparative (D::Width, -1.0f);
    add ({ "big", "bigger", "grande", "large" }).dim (D::Thickness, 0.75f).dim (D::Space, 0.65f, 0.4f).dim (D::Width, 0.75f, 0.4f).comparative (D::Thickness, 1.0f);
    add ({ "small", "smaller", "tiny", "pequeno" }).dim (D::Thickness, 0.2f).dim (D::Width, 0.3f, 0.4f).comparative (D::Thickness, -1.0f);

    // ------------------------------------------------------------------ punch / length / thickness
    add ({ "punchy", "punchier", "punch", "snappy", "snap", "percussive", "tight attack", "knock", "knocking", "golpe", "contundente", "pegado", "pegada" })
        .dim (D::Punch, 0.9f).comparative (D::Punch, 1.0f);
    add ({ "hard", "harder", "duro", "dura" }).dim (D::Punch, 0.8f).dim (D::Grit, 0.6f, 0.5f).dim (D::Energy, 0.8f, 0.4f).comparative (D::Grit, 1.0f);
    add ({ "short", "shorter", "staccato", "clicky", "choppy", "corto", "corta" }).dim (D::Length, 0.1f).comparative (D::Length, -1.0f);
    add ({ "long", "longer", "sustained", "sustain", "ringing", "largo", "larga" }).dim (D::Length, 0.9f).comparative (D::Length, 1.0f);
    add ({ "lush", "rich", "full" }).dim (D::Thickness, 0.8f).dim (D::Length, 0.75f, 0.4f).dim (D::Space, 0.65f, 0.4f).dim (D::Width, 0.75f, 0.4f);
    add ({ "fat", "fatter", "thick", "thicker", "phat", "beefy", "chunky", "gordo", "grueso", "gruesa" }).dim (D::Thickness, 0.9f).dim (D::Weight, 0.7f, 0.4f).comparative (D::Thickness, 1.0f);
    // Weight (GEN-10): low-end body, not width or density.
    add ({ "subby", "sub heavy", "heavy low end", "big low end", "weighty", "weight", "bottom heavy", "bottom end", "body", "bodied",
           "cuerpo", "mucho cuerpo", "grave", "graves", "mucho grave" })   // "full body": "full" is an intensity word; "con" splits
        .dim (D::Weight, 0.85f).comparative (D::Weight, 1.0f);
    add ({ "lightweight", "weightless" }).dim (D::Weight, 0.15f).comparative (D::Weight, -1.0f);
    add ({ "thin", "thinner", "lean", "hollow", "delgado", "fino" }).dim (D::Thickness, 0.15f).dim (D::Weight, 0.3f, 0.5f).comparative (D::Thickness, -1.0f);
    add ({ "detuned", "detune", "unison", "chorus", "chorused", "desafinado" }).dim (D::Thickness, 0.8f).dim (D::Width, 0.75f, 0.5f);

    // ------------------------------------------------------------------ texture / metallic / pump / vintage
    add ({ "grainy", "granular", "grains", "glitchy", "glitch", "stuttering", "textured", "noisy", "noise", "noisier", "ruido", "ruidoso" })
        .dim (D::Texture, 0.85f).comparative (D::Texture, 1.0f);
    add ({ "shimmer", "shimmering", "shimmery", "sparkle" }).dim (D::Texture, 0.6f).dim (D::Brightness, 0.8f, 0.5f).dim (D::Space, 0.75f, 0.5f);
    add ({ "metallic", "metal", "metalico", "clangy", "clang", "fm", "robotic", "robot", "robotico" }).dim (D::Metallic, 0.85f).comparative (D::Metallic, 1.0f);
    add ({ "pumping", "pumpy", "pump", "sidechain", "sidechained", "side chain", "ducking", "ducked", "breathing", "bombeo" })
        .dim (D::Pump, 0.85f).comparative (D::Pump, 1.0f);
    add ({ "vintage", "retro", "old school", "oldschool", "classic", "old", "antiguo", "clasico" }).dim (D::Vintage, 0.8f).comparative (D::Vintage, 1.0f);
    add ({ "80s", "eighties", "synthwave", "outrun", "ochentas" }).dim (D::Vintage, 0.7f).dim (D::Brightness, 0.65f, 0.4f).dim (D::Width, 0.7f, 0.4f);
    add ({ "90s", "nineties", "noventas" }).dim (D::Vintage, 0.6f);
    add ({ "tape", "cassette", "vhs", "wow", "flutter", "warped", "worn", "dusty", "vinyl", "crackle", "crackly", "vinilo", "polvoriento", "polvorienta", "polvorientos", "polvorientas" })
        .dim (D::Vintage, 0.9f).dim (D::Texture, 0.5f, 0.5f);
    add ({ "modern", "futuristic", "moderno", "futurista" }).dim (D::Vintage, 0.05f).comparative (D::Vintage, -1.0f);
    add ({ "loud", "louder" }).dim (D::Energy, 0.8f).comparative (D::Energy, 1.0f);
    add ({ "quiet", "quieter", "subtle background" }).dim (D::Energy, 0.2f).comparative (D::Energy, -1.0f);

    // ------------------------------------------------------------------ flags
    add ({ "glide", "gliding", "glides", "slide", "slides", "sliding", "portamento", "legato", "slidey", "deslizante" }).flag (F::Glide);
    add ({ "resonant", "resonance", "resonante", "squelching", "squelchy filter" }).flag (F::AcidResonance, 0.7f);
    add ({ "vowel", "formant", "talking", "talkbox", "human", "vocoder", "yoy" }).flag (F::Vocal);
    add ({ "pitch drop", "pitch dive", "laser", "zap", "pew" }).flag (F::PitchDrop);

    // ------------------------------------------------------------------ drums
    add ({ "kick", "kicks", "kick drum", "bass drum", "bombo", "bombos", "bd" }).role (R::Kick);
    add ({ "snare", "snares", "redoblante", "caja", "rimshot", "rim shot", "sd" }).role (R::Snare);
    add ({ "clap", "claps", "handclap", "hand clap", "palmas", "aplauso", "snap", "snaps" }).role (R::Clap);
    add ({ "hat", "hats", "hihat", "hihats", "hi hat", "hi hats", "open hat", "closed hat", "cymbal", "cymbals", "shaker", "platillo", "charles", "hh" })
        .role (R::HiHat);
    add ({ "perc", "percs", "percussion hit", "tom", "toms", "conga", "congas", "bongo", "bongos", "woodblock", "rim", "clave", "timbal", "timbales" })
        .role (R::Perc);
    add ({ "drums", "drum kit", "drumkit", "kit", "drum", "drum beat", "drum loop", "percussion", "bateria", "bateria electronica", "tambores", "percusion" })
        .drumKit();
    add ({ "beat", "beats", "instrumental" }).weakDrumKit();

    // ------------------------------------------------------------------ oscillator shapes
    add ({ "saw", "saws", "sawtooth", "sierra" }).waveShape (0);
    add ({ "square", "squares", "cuadrada", "cuadrado" }).waveShape (1);
    add ({ "sine", "sinewave", "sine wave", "seno", "sinusoidal" }).waveShape (2);
    add ({ "triangle", "triangular" }).waveShape (3);
    add ({ "pulse", "pwm", "pulse width" }).waveShape (4);
}

void Vocabulary::addCatalog()
{
    const auto& cat = StyleCatalog::get();

    for (int i = 0; i < (int) cat.moods().size(); ++i)
    {
        const auto& m = cat.moods()[(size_t) i];
        Entry e;
        for (const auto& a : m.aliases)
        {
            const auto n = normalise (a);
            e.terms.push_back (n.toStdString());
            for (const auto& joined : { normalise (prompt::protectNames (" " + a.toLowerCase() + " ")),
                                        normalise (prompt::protectNames (" " + n + " ")) })
                if (joined != n && std::find (e.terms.begin(), e.terms.end(), joined.toStdString()) == e.terms.end())
                    e.terms.push_back (joined.toStdString());
        }
        e.moodIndex = i;
        for (int d = 0; d < kNumDims; ++d)
            if (m.dims.weight[(size_t) d] > 0.0f)
                e.dim ((Dim) d, m.dims.value[(size_t) d], 0.8f);
        entries.push_back (std::move (e));
    }

    for (int i = 0; i < (int) cat.references().size(); ++i)
    {
        const auto& r = cat.references()[(size_t) i];
        Entry e;
        for (const auto& a : r.aliases)
        {
            // Also as the prompt arrives once segment() joined its names ("dusty boom bap" -> "dusty boombap").
            const auto n = normalise (a);
            e.terms.push_back (n.toStdString());
            for (const auto& joined : { normalise (prompt::protectNames (" " + a.toLowerCase() + " ")),
                                        normalise (prompt::protectNames (" " + n + " ")) })
                if (joined != n && std::find (e.terms.begin(), e.terms.end(), joined.toStdString()) == e.terms.end())
                    e.terms.push_back (joined.toStdString());
        }
        e.refIndex = i;
        e.soundName = r.kind == "sound";
        for (int g = 0; g < kNumGenres; ++g)
            if (r.genres[(size_t) g] > 0.0f)
                e.genre ((Genre) g, r.genres[(size_t) g]);
        for (int d = 0; d < kNumDims; ++d)
            if (r.dims.weight[(size_t) d] > 0.0f)
                e.dim ((Dim) d, r.dims.value[(size_t) d], 0.6f);
        e.refRole = r.defaultRole;      // only used when the prompt names no role
        entries.push_back (std::move (e));
    }
}

void Vocabulary::index()
{
    // ML-4: the parser hands listed artist names over as tokens (prompt::markArtists). A term holding one is also known
    // with its token, so the token finds all the name found: its style, and a genre or a classic sound naming it
    // ("anyma" in Melodic Techno, "vangelis brass"). An entry listing a term twice counts twice ("fred again" and
    // "fred again.." are one term), so its token is listed as often as the most-listed term it stands for.
    for (auto& e : entries)
    {
        std::map<std::string, int> listed, tokens;
        for (const auto& t : e.terms)
            ++listed[t];
        for (const auto& [t, times] : listed)
            if (const auto marked = normalise (prompt::markArtists (juce::String (t))).toStdString(); marked != t)
                tokens[marked] = std::max (tokens[marked], times);
        for (const auto& [t, times] : tokens)
            for (int i = 0; i < times; ++i)
                e.terms.push_back (t);
    }

    for (int i = 0; i < (int) entries.size(); ++i)
    {
        const auto& e = entries[(size_t) i];
        // Names can be misspelled ("deadma5", "armin van buren", "arpegio"); adjectives are common
        // words that must not be "corrected" into styles ("later" is not "laser").
        const bool nameEntry = e.refIndex >= 0 || ! e.roles.empty() || ! e.genres.empty() || e.kit;
        for (const auto& t : e.terms)
        {
            lookup[t].push_back (i);
            const int words = 1 + (int) std::count (t.begin(), t.end(), ' ');
            maxPhraseWords = std::max (maxPhraseWords, words);
            const bool eligible = words > 1 ? t.size() >= 5
                                            : (e.refIndex >= 0 ? t.size() >= 5 : (nameEntry && t.size() >= 6));
            const bool token = t.find (artists::kTokenPrefix) != std::string::npos;   // ML-4: never typed, never a typo target
            if (eligible && ! token)
                fuzzyTerms.push_back ({ t, words });
        }
    }
    std::sort (fuzzyTerms.begin(), fuzzyTerms.end());
    fuzzyTerms.erase (std::unique (fuzzyTerms.begin(), fuzzyTerms.end()), fuzzyTerms.end());

    for (auto* t : { "bajo", "oscuro", "oscura", "brillante", "suave", "sucio", "sucia", "triste", "feliz", "alegre", "grande", "ancho", "corto",
                     "largo", "caliente", "frio", "fria", "limpio", "agresivo", "pesado", "perreo", "bailable", "romantico", "melodia", "acordes",
                     "campana", "teclado", "seco", "gordo", "moderno", "clasico", "ruido", "espacioso", "tranquilo", "relajado", "calido", "sonador",
                     "profundo", "bateria", "bombo", "caja", "palmas", "platillo", "colchon", "fondo", "teclas", "voz", "coro", "cuadrada", "sierra",
                     "electrico", "punteo", "percusion", "ambiental", "evolutivo", "evolutiva", "aireado", "aireada", "siniestro", "siniestra",
                     "saturado", "saturada", "pegado", "pegada", "polvoriento", "polvorienta", "polvorientas", "atmosfera", "latino", "acido", "acida",
                     "grave", "graves", "cuerpo", "filtrado", "filtrada", "sostenido", "bemol", "menor", "mayor" })
        spanishTerms.insert (t);
}

bool Vocabulary::isNotTypo (const std::string& normalisedWord)
{
    // Dictionary words that sit one edit away from a term (generated from the system word list).
    static const std::unordered_set<std::string> words = []
    {
        std::unordered_set<std::string> w;
        int size = 0;
        if (const auto* data = VibeForgeData::getNamedResource ("notypo_txt", size))
        {
            const juce::String text (juce::CharPointer_UTF8 (data), (size_t) size);
            for (const auto& line : juce::StringArray::fromLines (text))
                if (line.isNotEmpty())
                    w.insert (line.trim().toStdString());
        }
        return w;
    }();
    return words.count (normalisedWord) > 0;
}

std::vector<std::string> Vocabulary::fuzzyTermList() const
{
    std::vector<std::string> out;
    for (const auto& [t, w] : fuzzyTerms) out.push_back (t);
    return out;
}

const std::vector<int>* Vocabulary::fuzzyLookup (const std::string& phrase, int words) const
{
    if (phrase.size() < 5)
        return nullptr;
    // Up to 1 edit for 5-11 characters, 2 for longer names; first letter must agree.
    const int maxEdits = phrase.size() >= 12 ? 2 : 1;
    const std::string* best = nullptr;
    int bestDist = maxEdits + 1;
    for (const auto& [term, w] : fuzzyTerms)
    {
        if (w != words || term[0] != phrase[0])
            continue;
        const int d = levenshtein (phrase, term, maxEdits);
        if (d < bestDist) { bestDist = d; best = &term; if (d == 0) break; }
    }
    if (best == nullptr)
        return nullptr;
    const auto it = lookup.find (*best);
    return it != lookup.end() ? &it->second : nullptr;
}

//==============================================================================
juce::String Vocabulary::normalise (const juce::String& text)
{
    auto s = text.toLowerCase();
    static const char* from[] { "\xc3\xa1", "\xc3\xa9", "\xc3\xad", "\xc3\xb3", "\xc3\xba", "\xc3\xb1", "\xc3\xbc", "\xc3\xa0", "\xc3\xa8", "\xc3\xa7" };
    static const char* to[]   { "a", "e", "i", "o", "u", "n", "u", "a", "e", "c" };
    for (size_t i = 0; i < std::size (from); ++i)
        s = s.replace (juce::String::fromUTF8 (from[i]), to[i]);
    s = s.replace ("d&b", "dnb").replace ("&", " and ").replace ("'", "");

    juce::String out;
    out.preallocateBytes ((size_t) s.length() + 1);
    bool lastSpace = true;
    for (auto c : s)
    {
        const bool keep = juce::CharacterFunctions::isLetterOrDigit (c);
        if (keep) { out += c; lastSpace = false; }
        else if (! lastSpace) { out += ' '; lastSpace = true; }
    }
    return out.trim();
}

int Vocabulary::levenshtein (const std::string& a, const std::string& b, int maxDistance)
{
    if (std::abs ((int) a.size() - (int) b.size()) > maxDistance)
        return maxDistance + 1;
    std::vector<int> prev (b.size() + 1), cur (b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = (int) j;
    for (size_t i = 1; i <= a.size(); ++i)
    {
        cur[0] = (int) i;
        int rowMin = cur[0];
        for (size_t j = 1; j <= b.size(); ++j)
        {
            const int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min ({ prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost });
            rowMin = std::min (rowMin, cur[j]);
        }
        if (rowMin > maxDistance) return maxDistance + 1;
        std::swap (prev, cur);
    }
    return prev[b.size()];
}

SoundIntent Vocabulary::parse (const juce::String& text, bool hasCurrentSound) const
{
    SoundIntent intent;

    juce::StringArray tokens;
    tokens.addTokens (normalise (text), " ", "");
    tokens.removeEmptyStrings();
    std::vector<std::string> words;
    for (const auto& t : tokens)
        words.push_back (t.toStdString());

    std::array<float, kNumDims> sumV {}, sumW {};
    float intensity = 1.0f;
    int intensityAge = 99, negateAge = 99;
    bool anyEntry = false;

    // Tweak detection state
    bool tweakCue = ! words.empty() && contains (kTweakCues, words.front());
    int tweakDim = -1;
    float tweakDir = 0.0f;
    bool sawLess = false, sawMore = false;

    std::vector<std::pair<int, float>> refRoles;   // reference default roles (used if no role is named)
    bool weakKit = false;
    int tooAge = 99;
    size_t wordIndex = 0;
    size_t tweakWordEnd = 0;
    bool tweakNegated = false, tweakToo = false;

    auto applyEntry = [&] (const Entry& e)
    {
        anyEntry = true;
        const bool negated = negateAge <= 3;
        const float k = intensityAge <= 2 ? intensity : 1.0f;

        if (! negated)
        {
            for (auto [r, w] : e.roles)  { intent.role[(size_t) r] += w; intent.hasRoleEvidence = true; }
            for (auto [g, w] : e.genres) { intent.genre[(size_t) g] += w; intent.hasGenreEvidence = true; }
            if (e.refRole >= 0) refRoles.push_back ({ e.refRole, 0.9f });
            if (e.weakKit) weakKit = true;
            if (e.shape >= 0) intent.waveShape = e.shape;
        }
        // A negated entry only inverts its primary quality ("not harsh" = less grit, not darker).
        const int primary = e.comparativeDim >= 0 ? e.comparativeDim : (e.dims.empty() ? -1 : (int) e.dims.front().dim);
        for (const auto& d : e.dims)
        {
            if (negated && (int) d.dim != primary)
                continue;
            float v = d.value;
            if (negated) { v = 1.0f - v; intent.negated[(size_t) d.dim] = true; }
            v = juce::jlimit (0.0f, 1.0f, 0.5f + (v - 0.5f) * k);
            sumV[(size_t) d.dim] += v * d.weight;
            sumW[(size_t) d.dim] += d.weight;
        }
        for (auto [f, p] : e.flags)
            intent.flag[(size_t) f] = negated ? 0.0f : std::max (intent.flag[(size_t) f], p);

        if (! negated)
        {
            if (e.kit) intent.wantsKit = true;
            auto addWeighted = [] (std::vector<std::pair<int, float>>& list, int index)
            {
                for (auto& [i, w] : list)
                    if (i == index) { w += 1.0f; return; }
                list.push_back ({ index, 1.0f });
            };
            if (e.moodIndex >= 0) addWeighted (intent.moods, e.moodIndex);
            if (e.refIndex >= 0)  addWeighted (intent.references, e.refIndex);
        }

        if (e.comparativeDim >= 0 && tweakDim < 0)
        {
            tweakDim = e.comparativeDim;
            tweakDir = e.comparativeDirection;
            tweakNegated = negated;
            tweakToo = tooAge <= 3;
            tweakWordEnd = wordIndex;
        }
        intensityAge = negateAge = tooAge = 99;
    };

    // Sound types inside a matched name ("moog bass", "909 kick", "log drum amapiano") still count, read as the longest
    // known phrases, so a genre swallows its words ("happy future bass": "future bass" is a genre, not a bass). In a
    // style name they count half, so a sound type the user names as well ("... stab") wins.
    auto applyRoleWords = [&] (const std::string& phrase, float scale)
    {
        juce::StringArray parts;
        parts.addTokens (juce::String (phrase), " ", "");
        for (int j = 0; j < parts.size();)
        {
            int used = 1;
            for (int n = std::min (maxPhraseWords, parts.size() - j); n >= 1; --n)
            {
                if (n == parts.size()) continue;                    // the name itself
                std::string sub = parts[j].toStdString();
                for (int k = 1; k < n; ++k) sub += " " + parts[j + k].toStdString();
                const auto it = lookup.find (sub);
                if (it == lookup.end()) continue;
                bool word = false;                                 // a vocabulary word or phrase, not another name
                for (int idx : it->second)
                {
                    const auto& e = entries[(size_t) idx];
                    if (e.refIndex >= 0 || e.moodIndex >= 0) continue;
                    word = true;
                    for (auto [r, w] : e.roles) { intent.role[(size_t) r] += w * scale; intent.hasRoleEvidence = true; }
                    if (e.kit && scale >= 1.0f) intent.wantsKit = true;
                }
                if (word) { used = n; break; }
            }
            j += used;
        }
    };

    bool sawToo = false;
    for (const auto& w : words)
        if (spanishTerms.count (w) > 0 || contains (kSpanishFunction, w))
            intent.spanish = true;

    for (size_t i = 0; i < words.size();)
    {
        const auto& w = words[i];
        wordIndex = i;

        if (w == "less" || w == "menos" || w == "fewer") sawLess = true;
        if (w == "more" || w == "mas") sawMore = true;

        if (w == "too" || w == "demasiado") { sawToo = true; tooAge = 0; ++i; continue; }
        if (contains (kIntensityUp, w))   { intensity = 1.45f; intensityAge = 0; ++i; continue; }
        if (contains (kIntensityDown, w)) { intensity = 0.55f; intensityAge = 0; ++i; continue; }
        if (contains (kNegation, w))      { negateAge = 0; ++i; continue; }
        // ML-6: "mk" before a roman numeral is a gear version ("Rhodes Mk II"), not the artist (prompt::isGearVersion).
        if (w == "mk" && i + 1 < words.size() && prompt::isGearVersion ("mk", juce::String (words[i + 1])))
        {
            ++intensityAge; ++negateAge; ++tooAge;
            ++i;
            continue;
        }

        // Longest phrase match first.
        bool matched = false;
        for (int n = std::min (maxPhraseWords, (int) (words.size() - i)); n >= 1 && ! matched; --n)
        {
            std::string phrase = words[i];
            for (int k = 1; k < n; ++k)
                phrase += " " + words[i + (size_t) k];
            if (auto it = lookup.find (phrase); it != lookup.end())
            {
                bool named = false, style = false;
                for (int idx : it->second)
                {
                    const auto& e = entries[(size_t) idx];
                    applyEntry (e);
                    named = named || e.refIndex >= 0 || e.moodIndex >= 0;
                    style = style || (e.refIndex >= 0 && ! e.soundName);
                }
                if (named && n > 1)
                    applyRoleWords (phrase, style ? 0.5f : 1.0f);
                i += (size_t) n;
                matched = true;
            }
        }
        if (matched) continue;

        // Joined tokens ("dead mau5" -> "deadmau5") and fuzzy multi-word names ("armin van buren").
        for (int n = std::min (3, (int) (words.size() - i)); n >= 2 && ! matched; --n)
        {
            std::string joined, spaced = words[i];
            for (int k = 0; k < n; ++k) joined += words[i + (size_t) k];
            for (int k = 1; k < n; ++k) spaced += " " + words[i + (size_t) k];
            const std::vector<int>* hit = nullptr;
            if (auto it = lookup.find (joined); it != lookup.end()) hit = &it->second;
            bool allDictionary = true;
            for (int k = 0; k < n; ++k)
                allDictionary = allDictionary && isNotTypo (words[i + (size_t) k]);
            if (hit == nullptr && ! contains (kStopwords, words[i]) && ! allDictionary)
                hit = fuzzyLookup (spaced, n);
            if (hit != nullptr)
            {
                for (int idx : *hit)
                    applyEntry (entries[(size_t) idx]);
                i += (size_t) n;
                matched = true;
            }
        }
        if (matched) continue;

        // Plural / typo tolerance for single words.
        const std::vector<int>* hit = nullptr;
        if (w.size() > 3 && w.back() == 's')
            if (auto it = lookup.find (w.substr (0, w.size() - 1)); it != lookup.end())
                hit = &it->second;
        if (hit == nullptr && ! contains (kStopwords, w) && ! isNotTypo (w))
            hit = fuzzyLookup (w, 1);
        if (hit != nullptr)
            for (int idx : *hit)
                applyEntry (entries[(size_t) idx]);

        ++intensityAge;
        ++negateAge;
        ++tooAge;
        ++i;
    }

    // A reference's usual role ("deadmau5" -> lead) only when the prompt names no role itself.
    if (! intent.hasRoleEvidence)
        for (auto [r, w] : refRoles) { intent.role[(size_t) r] += w; intent.hasRoleEvidence = true; }
    // "trap beat": a kit, unless a melodic sound was named ("a beat with a bassline").
    if (weakKit && ! intent.hasRoleEvidence)
        intent.wantsKit = true;

    // Dimensions: weighted average of all mentions.
    for (int d = 0; d < kNumDims; ++d)
    {
        if (sumW[(size_t) d] > 0.0f)
        {
            intent.dim[(size_t) d] = sumV[(size_t) d] / sumW[(size_t) d];
            intent.dimWeight[(size_t) d] = std::min (1.0f, sumW[(size_t) d] * 0.9f);
        }
    }

    // Tweak: comparative / cue phrasing about an existing sound, with no new role named.
    if (hasCurrentSound && tweakDim >= 0 && ! intent.hasRoleEvidence && (tweakCue || sawLess || sawMore || sawToo || words.size() <= 4))
    {
        intent.kind = SoundIntent::Kind::Tweak;
        intent.tweakDim = (Dim) tweakDim;
        // "less bright" / "not bright" flip; "too bright" flips; "not bright enough" flips back.
        bool enough = false;
        for (size_t k = tweakWordEnd; k < words.size() && k <= tweakWordEnd + 3; ++k)
            enough = enough || words[k] == "enough" || words[k] == "suficiente";
        float dir = tweakDir != 0.0f ? tweakDir : 1.0f;
        if (tweakNegated) dir = -dir;
        if (tweakToo) dir = -dir;
        if (tweakNegated && enough) dir = -dir;
        intent.tweakDirection = dir >= 0.0f ? 1.0f : -1.0f;
        intent.tweakAmount = intensity > 1.0f && intensityAge < 99 ? 0.85f : (intensity < 1.0f && intensityAge < 99 ? 0.25f : 0.5f);
    }

    // Genre named but no role: use genre role priors.
    if (! intent.hasRoleEvidence && intent.hasGenreEvidence)
    {
        std::array<float, kNumGenres> g = intent.genre;
        float gs = 0.0f;
        for (auto v : g) gs += v;
        for (int gi = 0; gi < kNumGenres; ++gi)
            if (g[(size_t) gi] > 0.0f)
                for (auto [r, p] : genreRolePrior ((Genre) gi))
                    intent.role[(size_t) r] += p * g[(size_t) gi] / gs;
    }
    else if (intent.hasRoleEvidence && intent.hasGenreEvidence)
    {
        // Light genre prior on roles helps ambiguous prompts ("chords" in "deep house chords").
        for (int gi = 0; gi < kNumGenres; ++gi)
            if (intent.genre[(size_t) gi] > 0.0f)
                for (auto [r, p] : genreRolePrior ((Genre) gi))
                    intent.role[(size_t) r] += 0.15f * p * intent.genre[(size_t) gi];
    }

    // Nothing points at a role: a pad (what the generator plays), so the summary says so too.
    {
        float any = 0.0f;
        for (auto v : intent.role) any += v;
        if (any <= 0.0f && ! intent.wantsKit)
            intent.role[(size_t) Role::Pad] = 1.0f;
    }

    const bool roleEvidence = intent.hasRoleEvidence;
    intent.normalise();
    intent.hasRoleEvidence = roleEvidence;
    intent.roleConfidence = roleEvidence ? 0.8f : (intent.hasGenreEvidence ? 0.4f : 0.0f);
    intent.genreConfidence = intent.hasGenreEvidence ? 0.8f : 0.0f;

    if (! anyEntry)
        intent.roleConfidence = intent.genreConfidence = 0.0f;

    return intent;
}

} // namespace vf
