#include "Help.h"
#include <map>

namespace vf::help
{

namespace
{
    using E = Entry;

    const std::map<P, E>& params()
    {
        static const std::map<P, E> m {
            // ---- global / voice
            { P::MasterGain, { "Master Gain", "Overall output level of Prismatic Forge.", "Leave it near 0 dB and balance in Live's mixer; lower it if the meter hits red." } },
            { P::VoiceMode, { "Voice Mode", "Poly plays chords; Mono plays one note at a time; Legato glides between overlapping notes.", "Basslines and acid lines: Mono or Legato. Pads and chords: Poly." } },
            { P::Glide, { "Glide", "How long the pitch slides from one note to the next (Mono / Legato).", "Short glide (20-80 ms) for 808s and acid slides; long glide for dramatic leads." } },
            { P::BendRange, { "Bend Range", "How far the pitch wheel bends, in semitones.", "2 for subtle bends, 12 for dive-bomb 808s." } },
            { P::OscPhase, { "Random Phase", "Starts each note's oscillators at a random point (analog feel) or always the same (punchy, consistent): off starts every unison voice at the same point, so a stack starts louder. Each oscillator's own Phase (under its waveform) can override this; its Reset spreads the unison voices so a stack starts at its normal level.", "Turn off for tight basses and plucks, on for wide pads and supersaws." } },

            // ---- oscillators
            { P::AOn, { "Osc A On", "Switches oscillator A on or off.", "Turn one oscillator off to hear what the other adds." } },
            { P::ATable, { "Osc A Table", "The family of waveforms: Analog (classic shapes), Digital, Formant (vocal), Metallic (bells, FM), Keys, Growl.", "Right-click the waveform for every shape; scroll over it to change table." } },
            { P::APos, { "Osc A Position", "Morphs through the shapes of the table (e.g. sine -> triangle -> saw -> square).", "Drag the waveform left / right, or map it to a mod source for moving timbres." } },
            { P::ALevel, { "Osc A Level", "Volume of oscillator A in the mix.", "Balance A and B; keep the sum below clipping (watch the scope)." } },
            { P::AOct, { "Osc A Octave", "Shifts oscillator A in octaves.", "Stack A at 0 and B at -1 for a fatter bass." } },
            { P::ASemi, { "Osc A Semi", "Shifts oscillator A in semitones.", "+7 (a fifth) or +12 on one oscillator gives instant power-chord leads." } },
            { P::AFine, { "Osc A Fine", "Fine tuning in cents.", "A few cents apart from Osc B makes a slow, warm beating." } },
            { P::AUnison, { "Osc A Unison", "Stacks several copies of the oscillator, slightly detuned.", "5-7 voices for supersaws and wide pads; 1 for clean basses (unison smears the low end)." } },
            { P::ADetune, { "Osc A Detune", "How far apart the unison copies are tuned.", "Low = thick and gentle, high = wide and aggressive (trance / big room)." } },
            { P::ASpread, { "Osc A Spread", "Pans the unison copies across the stereo field.", "Keep it low on basses so the low end stays mono." } },
            { P::BOn, { "Osc B On", "Switches oscillator B on or off.", "" } },
            { P::BTable, { "Osc B Table", "The family of waveforms for oscillator B.", "Metallic on B + FM gives bells; Formant gives vocal textures." } },
            { P::BPos, { "Osc B Position", "Morphs through the shapes of B's table.", "" } },
            { P::BLevel, { "Osc B Level", "Volume of oscillator B.", "" } },
            { P::BOct, { "Osc B Octave", "Shifts oscillator B in octaves.", "" } },
            { P::BSemi, { "Osc B Semi", "Shifts oscillator B in semitones.", "Try +7 or +19 with Sync on for screaming leads." } },
            { P::BFine, { "Osc B Fine", "Fine tuning of B in cents.", "Detune B against A by 5-10 cents for a reese bass." } },
            { P::BUnison, { "Osc B Unison", "Unison copies of oscillator B.", "" } },
            { P::BDetune, { "Osc B Detune", "Detune of B's unison copies.", "" } },
            { P::BSpread, { "Osc B Spread", "Stereo spread of B's unison copies.", "" } },
            { P::BSync, { "Osc B Sync", "Restarts B's waveform with A's cycle: bright, tearing 'sync' leads.", "Turn on, then sweep Osc B Semi for the classic sync sweep." } },
            { P::FmAmount, { "FM B > A", "Oscillator B modulates A's pitch at audio rate: metallic, bell-like, growly tones.", "Small amounts add bite; lots of FM = bells and dubstep growls. Try Metallic table on B." } },
            { P::SubLevel, { "Sub", "A clean sine / triangle one or two octaves below: weight without mud.", "Essential for 808s and deep house bass; keep it mono." } },
            { P::SubShape, { "Sub Shape", "Sine (clean) or triangle / square (more audible on small speakers).", "" } },
            { P::SubOct, { "Sub Octave", "How far below the oscillators the sub sits.", "" } },
            { P::NoiseLevel, { "Noise", "Adds noise: air, breath, texture and snap.", "A touch on plucks and hats adds realism; a lot + filter sweep = riser." } },
            { P::NoiseType, { "Noise Type", "White (bright), Pink (softer) or Crackle (vinyl dust).", "Crackle + Vintage sounds lo-fi." } },

            // ---- sample layer
            { P::SmpLevel, { "Sample Level", "Volume of the loaded sample layer.", "0 = synth only. Load a sample on the SAMPLE page first." } },
            { P::SmpMode, { "Sample Mode", "Sampler plays the sample pitched across the keys; Granular turns it into a cloud of tiny grains.", "Granular + long release = instant ambient texture from any sound." } },
            { P::SmpRoot, { "Sample Root", "The key where the sample plays at its original pitch.", "Set automatically after analysis; change it if the sample sounds out of tune." } },
            { P::SmpTune, { "Sample Tune", "Transposes the sample in semitones.", "" } },
            { P::SmpStart, { "Sample Start", "Where playback starts inside the sample.", "Skip a slow attack or a click; drag the START line on the waveform." } },
            { P::SmpLoop, { "Sample Loop", "Loops the sample while the key is held.", "For sustained pads and drones." } },
            { P::SmpRoute, { "Sample Route", "Filter + Amp: the sample goes through the synth's filter and envelope. Direct: you hear the sample as recorded.", "Use Direct to layer a sample under the synth without changing it." } },
            { P::GrPos, { "Grain Position", "Which part of the sample the grains are read from.", "Drag the GRAIN window on the waveform; modulate it with an LFO for motion." } },
            { P::GrSize, { "Grain Size", "Length of each grain.", "Short (10-40 ms) = buzzy / glitchy; long (150-500 ms) = smooth pads." } },
            { P::GrDensity, { "Grain Density", "How many grains per second.", "Low = sparse, rhythmic; high = continuous cloud." } },
            { P::GrSpray, { "Grain Spray", "Randomises where each grain starts around the position.", "More spray = more blurred, washy texture." } },
            { P::GrPitchRand, { "Grain Pitch Random", "Random pitch per grain, in semitones.", "Small values add chorus; 12 = sparkly octave shimmer." } },
            { P::GrReverse, { "Grain Reverse", "Chance that a grain plays backwards.", "" } },

            // ---- filter
            { P::FltType, { "Filter Type", "LP12 / LP24 (low-pass: removes highs), BP (band), HP (removes lows), Notch, Ladder (fat analog), Formant (vowels), "
                                           "Comb (metallic, pitched ringing), Diode (squelchy acid-box style), Scream (screaming, distorts when pushed).",
                            "Ladder or Diode + resonance for acid; Comb with Key track at 100 % rings at the note; Scream for aggressive sweeps; HP to thin out pads." } },
            { P::Flt2On, { "Filter 2", "A second filter, after filter 1 (Serial) or beside it (Parallel).", "HP after a LP = a band that sweeps; two parallel band-passes = vocal / phaser-like tones." } },
            { P::Flt2Type, { "Filter 2 Type", "Same models as filter 1.", "HP is the classic partner for a low-pass filter 1." } },
            { P::Flt2Cutoff, { "Filter 2 Cutoff", "Where filter 2 cuts.", "" } },
            { P::Flt2Res, { "Filter 2 Resonance", "Emphasis at filter 2's cutoff.", "" } },
            { P::FltRouting, { "Filter Routing", "Serial: filter 1 then filter 2. Parallel: both hear the oscillators and their outputs are added.", "" } },
            { P::Flt2Follow, { "Filter 2 Follow", "How much filter 2 moves with filter 1's key track, envelope and modulation (0 = stays put).",
                               "100 % keeps the two filters a fixed distance apart while filter 1 sweeps." } },
            { P::FltCutoff, { "Cutoff", "The brightness of the sound: where the filter starts cutting.", "Down = darker / warmer, up = brighter. Automate it for builds and drops." } },
            { P::FltRes, { "Resonance", "Emphasises the frequencies at the cutoff: from subtle to squelchy whistle.", "High resonance + moving cutoff = acid / 303." } },
            { P::FltDrive, { "Filter Drive", "Saturates into the filter: warmer, thicker, grittier.", "" } },
            { P::FltKeytrack, { "Key Track", "Makes the filter follow the notes you play (higher notes brighter).", "Around 50% keeps leads and basses even across the keyboard." } },
            { P::FltEnvAmt, { "Env Amount", "How much the filter envelope opens (+) or closes (-) the cutoff on each note.", "Pluck = high amount + short decay. Negative = 'wah' downward sweeps." } },

            // ---- envelopes
            { P::AmpA, { "Attack", "How fast the sound fades in.", "0-5 ms for punchy plucks and basses; 0.5-2 s for soft, swelling pads." } },
            { P::AmpD, { "Decay", "How long it takes to fall to the sustain level after the attack.", "" } },
            { P::AmpS, { "Sustain", "The level held while the key stays down.", "0 = pluck (fades out even if held), 100% = organ / pad." } },
            { P::AmpR, { "Release", "How long the sound rings after you let go.", "Short for tight basses; long for pads and ambient." } },
            { P::AmpVel, { "Velocity", "How much playing harder makes it louder.", "0 for even, machine-like levels (EDM); higher for expressive keys." } },
            { P::Lfo1Phase, { "LFO phase", "Where in its cycle the LFO starts: when a note retriggers it, when the song starts (tempo sync), and its place against the beat. 180 degrees starts a sine at its middle going down.", "Shift a synced wobble so it opens on the beat, or offset LFO 2 from LFO 1 for movement that never lines up." } },
            { P::Lfo2Phase, { "LFO phase", "Where in its cycle the LFO starts: when a note retriggers it, when the song starts (tempo sync), and its place against the beat.", "Offset it from LFO 1 for movement that never lines up." } },
            { P::Lfo1Smooth, { "LFO smooth", "Rounds the LFO's corners: a square becomes a soft pulse, a sample-and-hold a gentle drift. Its time follows the LFO's speed, so the shape stays the same at any tempo.", "A little on a square for a pumping filter without clicks; a lot on S&H for an analog-style drift." } },
            { P::Lfo2Smooth, { "LFO smooth", "Rounds the LFO's corners; its time follows the LFO's speed.", "A little on a square to soften it; a lot on S&H for slow drift." } },
            { P::Quality, { "Quality", "How cleanly the voices' filter, drive and FM run: Draft 1x (lightest on the CPU, a little aliasing on bright, driven or FM sounds), Standard 2x, HQ 4x (the cleanest top end, the most CPU). Notes already playing keep the mode they started with.", "Standard while you play; Draft on an older laptop with big projects; HQ for final renders (or leave HQ when rendering offline on)." } },
            { P::QualityOfflineHq, { "HQ when rendering offline", "When Live exports or freezes the track, the voices render at HQ (4x) whatever the Quality setting.", "Leave it on: exports get the cleanest sound at no cost while you play." } },
            { P::MpeOn, { "MPE", "For MPE keyboards (Seaboard, LinnStrument, Osmose, Live's MPE clips): each note gets its own pitch bend, pressure and slide on MIDI channels 2 to 16. Pressure opens that note's filter (and is its Aftertouch in the mod matrix); slide (CC 74) moves its wavetable position. Channel 1 still bends and controls every note, and mapped knobs listen on channel 1 only.", "Turn it on with an MPE controller, and turn on MPE for the plug-in in Live too (right-click its title bar)." } },
            { P::MpeBendRange, { "MPE bend range", "How far a note bends at full pitch bend on its own channel. 48 semitones is the MPE standard.", "Match your controller's own setting (48 is the MPE standard)." } },
            { P::ControllerZone, { "Fit chords", "One-finger chords and the chord track are voiced inside the keyboard's reach (the Keyboard setting). Sets made before this setting existed load with it off, so their chords play as they were made.", "Turn it on in an older set to fit its chords to your keyboard." } },
            { P::ControllerKeys, { "Keyboard", "The size of the keyboard you play: one-finger chords and the chord track are voiced inside its reach (25 keys C3 to C5, 37 keys C3 to E5, 49 keys and more C1 to C6). Auto recognises common compact keyboards by their MIDI name and widens as you play lower or higher; with nothing recognised, chords sit where the style puts them.", "Leave it on Auto; pick a size if a chord lands outside the keys you have." } },
            { P::FltMorph, { "Filter morph", "On the LP12 filter type, slides the response from low-pass (0) through band-pass (50 %) to high-pass (100 %), one continuous move. Other filter types ignore it.", "Sweep it for a filter that opens from muffled to thin; park it near 50 % for a vocal, telephone tone." } },
            { P::APhase, { "Osc A phase", "Where each note starts the oscillator's wave. Global follows the Random phase switch (Voice). Reset starts the same way every time, its unison voices spread so a stack starts at its normal level; Random starts somewhere new each note; Free lets the wave run on from the last note.", "Reset for tight, repeatable basses and plucks; Random for big, lively stacks; Free for smooth legato lines." } },
            { P::BPhase, { "Osc B phase", "Where each note starts oscillator B's wave: Global (the Random phase switch), Reset (the same every time, unison spread), Random (new each note) or Free (runs on from the last note).", "Reset for repeatable layers; Random for width and life." } },
            { P::ADetuneCurve, { "Osc A detune curve", "How the unison voices spread their pitch. Super: a dense centre with wider outer voices (the classic supersaw). Linear: even steps. Exponential: a tight centre with a few voices far out.", "Super for trance and big-room leads; Linear for an even chorus; Exponential to keep the centre solid with shimmer at the edges." } },
            { P::BDetuneCurve, { "Osc B detune curve", "How oscillator B's unison voices spread their pitch: Super (dense centre, wide edges), Linear (even) or Exponential (tight centre, far edges).", "Match Osc A for one big stack, or pick a different curve to thicken it." } },
            { P::AmpACurve, { "Attack curve", "The shape of the fade-in: low = an even, linear rise; high = a fast jump that eases into the top. The attack time stays the same.", "High for snappy plucks and stabs; low for pads that swell evenly. 50% is the classic shape." } },
            { P::AmpDCurve, { "Decay curve", "The shape of the fall to the sustain level: high = a natural exponential fall (fast, then slow); low = a straighter, steadier fall.", "Lower it for plucks that hold their body a moment before falling away." } },
            { P::AmpRCurve, { "Release curve", "The shape of the fade-out after you let go: high = a natural exponential tail; low = a straighter fade that ends cleanly at the release time.", "Lower it when a long release lingers too quietly at the end." } },
            { P::FltA, { "Filter Attack", "How fast the filter envelope opens.", "" } },
            { P::FltD, { "Filter Decay", "How fast the filter closes again: the length of the 'pluck'.", "The heart of plucks and acid: 100-300 ms." } },
            { P::FltS, { "Filter Sustain", "Filter envelope level while held.", "" } },
            { P::FltR, { "Filter Release", "Filter envelope time after release.", "" } },
            { P::ModA, { "Mod Attack", "Attack of the free modulation envelope (route it in the MOD page).", "" } },
            { P::ModD, { "Mod Decay", "", "" } },
            { P::ModS, { "Mod Sustain", "", "" } },
            { P::ModR, { "Mod Release", "", "" } },
            { P::PenvAmt, { "Pitch Env Amount", "A quick pitch drop or rise at the start of each note.", "Positive + short decay = 808 knock or kick punch; large = laser zaps." } },
            { P::PenvDecay, { "Pitch Env Decay", "How long the pitch sweep lasts.", "" } },

            // ---- LFOs
            { P::Lfo1Shape, { "LFO 1 Shape", "The shape of the wobble: sine, triangle, saw, square, random steps, smooth random.", "Square = trance-gate chops; smooth random = organic drift." } },
            { P::Lfo1Sync, { "LFO 1 Sync", "Locks the LFO to Live's tempo.", "On for wobbles and gates that groove with the beat." } },
            { P::Lfo1Rate, { "LFO 1 Rate", "LFO speed in Hz (when not synced).", "" } },
            { P::Lfo1Div, { "LFO 1 Division", "LFO speed in note values (when synced).", "1/8 or 1/16 for dubstep wobbles; 1 bar for slow sweeps." } },
            { P::Lfo1Retrig, { "LFO 1 Retrigger", "Restarts the LFO on every note.", "On for consistent wobbles per note; off for free-running motion." } },
            { P::Lfo2Shape, { "LFO 2 Shape", "", "" } },
            { P::Lfo2Sync, { "LFO 2 Sync", "", "" } },
            { P::Lfo2Rate, { "LFO 2 Rate", "", "" } },
            { P::Lfo2Div, { "LFO 2 Division", "", "" } },
            { P::Lfo2Retrig, { "LFO 2 Retrigger", "", "" } },

            // ---- macros
            { P::MacroEnergy, { "Energy", "One knob for intensity: brightness, drive and punch together.", "Ride it up in builds, down in breakdowns. Mapped to CC 70 (Akai knob 1)." } },
            { P::MacroTone, { "Tone", "Dark <-> bright, without touching anything else.", "CC 71." } },
            { P::MacroSpace, { "Space", "Dry <-> big room: reverb, delay and width together.", "CC 72. Keep basses near the left." } },
            { P::MacroMovement, { "Movement", "Static <-> alive: modulation depth and speed.", "CC 73." } },
            { P::MacroGrit, { "Grit", "Clean <-> dirty: drive, saturation and noise.", "CC 74." } },
            { P::MacroLength, { "Length", "Short / plucky <-> long / sustained.", "CC 75." } },
            { P::MacroPump, { "Pump", "Sidechain-style ducking to the beat.", "CC 76. The house / EDM pump without routing a kick." } },
            { P::MacroTexture, { "Texture", "Smooth <-> grainy: noise, granular and shimmer.", "CC 77." } },

            // ---- FX
            { P::DrvOn, { "Drive", "Distortion / saturation on / off.", "" } },
            { P::DrvType, { "Drive Type", "Tube (warm), Fold (aggressive wavefolding), Crush (lo-fi bits), Hard (clipping), Tape (soft, glued), Transformer (fat lows, clean highs).",
                            "Tube for warmth, Fold for growls, Crush for lo-fi, Tape to glue, Transformer to thicken a bass without fizz." } },
            { P::DrvAmt, { "Drive Amount", "How hard the sound is driven.", "" } },
            { P::DrvTone, { "Drive Tone", "Brightness of the distortion.", "" } },
            { P::DrvMix, { "Drive Mix", "Blend between clean and driven.", "50% keeps the body and adds bite (parallel distortion)." } },
            { P::MfxOn, { "Mod FX", "Chorus / Ensemble / Flanger / Phaser / Tape on or off.", "" } },
            { P::MfxMode, { "Mod FX Mode", "Chorus (wide), Ensemble (lush strings), Flanger (jet), Phaser (swirl), Tape (wobble / lo-fi).", "" } },
            { P::MfxRate, { "Mod FX Rate", "Speed of the modulation.", "" } },
            { P::MfxDepth, { "Mod FX Depth", "Intensity of the modulation.", "" } },
            { P::MfxFeedback, { "Mod FX Feedback", "Resonance of flanger / phaser.", "" } },
            { P::MfxMix, { "Mod FX Mix", "How much effect is blended in.", "" } },
            { P::GfxOn, { "Granular FX", "Turns the sound itself into grains: shimmer, freeze, glitch clouds.", "" } },
            { P::GfxSize, { "Granular Size", "Grain length.", "" } },
            { P::GfxDensity, { "Granular Density", "Grains per second.", "" } },
            { P::GfxPitch, { "Granular Pitch", "Transposes the grains.", "+12 for sparkle, -12 for dark swells." } },
            { P::GfxShimmer, { "Shimmer", "Feeds octave-up grains back: the angelic shimmer reverb sound.", "" } },
            { P::GfxSpray, { "Granular Spray", "Randomness of grain timing.", "" } },
            { P::GfxReverse, { "Granular Reverse", "Chance of backwards grains.", "" } },
            { P::GfxFreeze, { "Freeze", "Holds the current sound forever as a frozen texture.", "Freeze a chord, then play something else on top. The bass below 120 Hz is not frozen: it stays dry and follows what you play." } },
            { P::GfxFeedback, { "Granular Feedback", "Re-grains the output: denser, stranger clouds.", "" } },
            { P::GfxMix, { "Granular Mix", "How much granular sound is blended in.", "" } },
            { P::DlyOn, { "Delay", "Tempo-synced echoes on / off.", "" } },
            { P::DlyDiv, { "Delay Time", "Echo time in note values (dotted / triplet available).", "1/8 dotted = the melodic techno classic." } },
            { P::DlyFeedback, { "Delay Feedback", "How many echoes.", "High feedback + Fill scene = echo-out transitions." } },
            { P::DlyPingPong, { "Ping-Pong", "Echoes bounce left and right.", "" } },
            { P::DlyMode, { "Delay Mode", "Digital (clean repeats), Tape (wobbly, darker repeats that saturate), Reverse (each echo plays backwards).",
                            "Tape + high feedback = dub. Reverse on a pluck or vocal chop = a swell into the next beat." } },
            { P::DlyTone, { "Delay Tone", "Darker or brighter echoes.", "Darker echoes sit behind the main sound." } },
            { P::DlyMix, { "Delay Mix", "Echo level.", "" } },
            { P::RevOn, { "Reverb", "Room / hall / cathedral space on / off.", "" } },
            { P::RevType, { "Reverb Type", "Hall (big, smooth), Plate (dense, bright), Room (small, dense), Spring (drippy dub / surf tank), Shimmer (octave-up halo).",
                            "Plate for snares and keys, Room for drums, Spring for dub, Shimmer for ambient pads." } },
            { P::RevSize, { "Reverb Size", "How big the space is.", "" } },
            { P::RevDecay, { "Reverb Decay", "How long the reverb tail takes to fall 60 dB, at 1 kHz: with engine 4 every type rings that long within 15 %, except a Shimmer at its smallest Size or past 10 s (its octave-up tail climbs out of the band and fades sooner) and a Room at its smallest Size (up to 17 % shorter). Damping makes the highs die sooner.", "" } },
            { P::RevDamp, { "Reverb Damping", "How quickly the highs fade in the tail.", "Low damping = cold, icy; high = warm, dark." } },
            { P::RevPredelay, { "Reverb Pre-Delay", "Gap before the reverb starts: keeps the attack clear.", "20-40 ms keeps vocals and plucks upfront." } },
            { P::RevMix, { "Reverb Mix", "Reverb level.", "Basses: keep it near 0; pads: 30-60%." } },
            { P::PumpOn, { "Pump", "Rhythmic volume ducking like a kick sidechain.", "" } },
            { P::PumpRate, { "Pump Rate", "How often it ducks (quarter notes = four-on-the-floor).", "" } },
            { P::PumpDepth, { "Pump Depth", "How much it ducks.", "" } },
            { P::PumpCurve, { "Pump Curve", "Shape of the recovery: snappy or smooth.", "" } },
            { P::SqOn, { "Squash", "Upward / downward multiband compression (OTT-style): loud, detailed, in-your-face.", "Use a little on everything; a lot on EDM leads and basses." } },
            { P::SqDepth, { "Squash Depth", "How hard it compresses.", "" } },
            { P::SqTime, { "Squash Time", "How fast it reacts.", "" } },
            { P::SqLow, { "Squash Low", "How much the low band (below the low split) is compressed, up and down.", "Lower it to keep a kick or sub punchy while the rest gets squashed." } },
            { P::SqMid, { "Squash Mid", "How much the mid band (between the splits) is compressed.", "" } },
            { P::SqHigh, { "Squash High", "How much the high band (above the high split) is compressed.", "Lower it if the top end gets hissy or harsh." } },
            { P::SqSplitLow, { "Squash Low split", "Where the low band ends (120 Hz by default).", "" } },
            { P::SqSplitHigh, { "Squash High split", "Where the high band starts (2.5 kHz by default).", "" } },
            { P::TrOn, { "Transient", "A short attack added to every note: a click, a noise burst, a metal tick, a pipe chiff, or the start of the loaded sample. It comes after the amp envelope, so even a slow pad gets a defined start.", "Plucks, stabs and keys that should cut through a mix." } },
            { P::TrType, { "Transient Type", "Click (a bright edge), Noise burst (breath, snap), Metal tick (a hi-hat-like ping), Chiff (the breathy start of an organ pipe, at the note's pitch), Sample (10-50 ms of the sample loaded in SAMPLE).", "" } },
            { P::TrLevel, { "Transient Level", "How loud the attack is.", "" } },
            { P::TrLength, { "Transient Length", "How long it lasts, 5 to 50 ms (10 to 50 ms for Sample).", "Under 15 ms is a click; 30 ms and more reads as a separate layer." } },
            { P::TrTone, { "Transient Tone", "Darker to brighter (for Chiff: closer to the note or further up its harmonics).", "" } },
            { P::TrHp, { "Transient High-pass", "Takes the low end out of the attack so it does not thump.", "" } },
            { P::TrStart, { "Transient Sample start", "Where in the loaded sample the attack is taken from (Sample type).", "" } },
            { P::Drift, { "Drift", "Slow, random movement of pitch, cutoff and envelope times, different on every note and every unison voice, like an analog synth warming up. Engine 5.", "A little (10-30 %) makes pads and leads breathe; a lot sounds detuned and loose." } },
            { P::VoiceVariance, { "Voice Variance", "Each of the 16 voices is slightly different (pitch, cutoff, envelope), like the voice cards of an analog polysynth, so a chord never sounds like copies. Engine 5.", "Chords and stabs: 20-40 %." } },
            { P::Warmth, { "Warmth", "Gentle, asymmetric saturation of the oscillators before the filter: adds even harmonics and a little thickness without getting louder. Engine 5.", "Basses and keys that sound thin or too clean." } },
            { P::UnisonStack, { "Unison Stack", "x2 doubles each oscillator's unison voices (up to 14) for huge supersaws and pads. Up to 8 notes at x2 with 7 + 7 voices; more notes start at x1. Engine 5.", "Trance leads and wide pads; costs about twice the CPU of the oscillators." } },
            { P::DimOn, { "Dimension", "Widens the sound like a classic dimension chorus, in the side only: two short, moving copies of the middle go to the sides. The mono sum stays exactly the dry sound, so nothing cancels on a mono speaker or club system, and no bass goes to the sides.", "Pads, keys and leads that should feel wide but stay solid in mono." } },
            { P::DimMix, { "Dimension Mix", "How much width is added.", "" } },
            { P::DimTime, { "Dimension Time", "The copies' delay, 5 to 15 ms: shorter is tighter, longer is roomier.", "" } },
            { P::DimRate, { "Dimension Rate", "How fast the copies move.", "Slow (0.2-0.5 Hz) for a calm shimmer." } },
            { P::DimDepth, { "Dimension Depth", "How far the copies move (up to 1.5 ms).", "" } },
            { P::SqAutoGain, { "Squash Auto gain", "Keeps the loudness of what goes in, so Depth changes the character, not the level (off: a fixed +3 dB, as before). New instances start with it on; sets and presets made before it existed load with it off.", "Turn it on to compare Depth settings fairly." } },
            { P::OutWidth, { "Width", "Stereo width of the whole sound.", "Keep basses narrow and pads wide." } },
            { P::OutHp, { "High-Pass", "Removes low end below this frequency.", "Clean up pads and leads so they don't fight the bass." } },
            { P::OutLp, { "Low-Pass", "Removes highs above this frequency.", "" } },
            { P::OutTilt, { "Tilt EQ", "Tilts the whole spectrum darker (-) or brighter (+).", "" } },
            { P::OutMonoBass, { "Mono Bass", "Keeps everything below ~150 Hz in mono.", "On for club-safe low end." } },
            { P::PatchLevel, { "Patch Level", "Loudness correction set by the AI so every sound arrives at a similar level.", "Normally left alone." } },

            // ---- vibe
            { P::VibeOn, { "Vibe On", "Turns on Vibe mode: scale lock, one-finger chords and patterns.", "" } },
            { P::VibeKey, { "Key", "The key of your song.", "Not sure? Describe the vibe and it's chosen for you." } },
            { P::VibeScale, { "Scale", "The mood of the notes: Major (happy), Minor (dark), Dorian (jazzy), Phrygian (mysterious), Lydian (dreamy)...", "" } },
            { P::VibeLock, { "Scale Lock", "Wrong notes snap to the nearest note of the scale.", "Leave on and you can't play a 'wrong' note." } },
            { P::VibeChords, { "One-finger chords", "Off: normal notes. Any Key: every key plays a chord of the scale. White Keys: C D E F G A B play chords I-VII of your key, and the black keys play the favourite borrowed chords.",
                               "Black keys in a minor key: C# = the major V (strong pull home), D# = IV (dorian lift), F# = bII (dark), G# = major I, A# = II. "
                               "In a major key: C# = iv (sad turn), D# = bVI (epic), F# = bVII (rock), G# = bIII, A# = II. The glowing keys are the next-chord ideas." } },
            { P::VibeVoicing, { "Voicing", "How chords are built: Triad, 7th, 9th, Sus, Power, Stab (techno), Deep House (minor 9 stack), Spread.", "Deep House for soulful chords; Stab for techno; Power for rock / hard dance." } },
            { P::VibeVoiceLead, { "Voice Leading", "Moves chords by the smallest steps so progressions flow smoothly.", "On for pads and keys; off for stabs where you want the same shape." } },
            { P::VibeOctave, { "Chord Octave", "Moves the chords up or down in octaves.", "" } },
            { P::PatOn, { "Sequencer On", "Turns the pattern / step sequencer on.", "" } },
            { P::PatStyle, { "Style", "Loads a pattern into the selected lane: arps, offbeat bass, rolling 16ths, trance gate, dembow, tresillo, UK garage, techno stab, acid line...", "Pick one, then edit the steps below. The Chords lane's style is the automatable 'Pattern Style' parameter." } },
            { P::PatRate, { "Rate", "Step length: 1/16 is standard; 1/8 is slower; T = triplets.", "" } },
            { P::PatSwing, { "Swing", "Delays every second step for a shuffled groove.", "30-55% for UK garage, hip hop and house shuffle." } },
            { P::PatStrum, { "Strum", "Plays a chord's notes one after another, low to high, this many milliseconds apart - like a strummed guitar or a rolled piano chord.", "10-30 ms for keys, more for a slow harp-like roll. Single notes are not affected." } },
            { P::VibeSplit, { "Chord split", "Splits the chord you hold across the lanes: the lowest note goes to the Bass lane, a top note more than an octave above the rest to the Free lane, and the rest - voiced close and moving as little as possible from the last chord - to the Chords and Arp lanes.", "Play a wide two-hand chord and the whole band takes its part." } },
            { P::VibeSplitSub, { "Split sub", "With Chord split on, the Bass lane also plays its note an octave lower.", "Adds weight under small bass patches." } },
            { P::PatVelJitter, { "Velocity Jitter", "Each step plays a little softer or louder (up to 30 % either way), the same way every time the loop comes round.", "A little (10-30 %) takes the machine edge off chords and hats." } },
            { P::PatTimeJitter, { "Timing Jitter", "Each step lands a little early or late (up to 12 ms), the same way every time the loop comes round.", "Small amounts sound played by hand; large ones sound loose." } },
            { P::PatTimeShift, { "Timing Shift", "Moves the whole sequencer early (push, negative) or late (lay back, positive), up to 30 ms.", "Lay back a few ms for a relaxed groove, push for urgency." } },
            { P::PatGate, { "Gate", "How long the notes play: 1.0 (default) is each style's designed length, lower is stabbier.",
                            "Slow pads and leads need long notes: keep Gate up, turn on Long for the lane, or use the Sustain style. The Vibe page warns when a sound is too slow for its pattern." } },
            { P::PatOctaves, { "Octaves", "How many octaves arpeggios climb.", "" } },
            { P::PatSource, { "Plays", "Held Keys: the pattern plays what you hold. Chord Track: it plays the chord track by itself when Live is playing.", "Chord Track + record = a whole progression without playing anything." } },
            { P::MidiOut, { "MIDI Out", "Vibe Notes: everything this synth plays (chords, patterns) is also sent out of the plugin on channel 1. Lanes set to MIDI Out are always sent, on their own channel.",
                              "In Live: on another MIDI track set 'MIDI From' to this track and 'Prismatic Forge', and arm it. Live merges all channels, so route one MIDI lane per track (or use Capture per lane)." } },
            { P::MorphOn, { "Morph", "Blend between the four variations A-D with the XY pad instead of picking one.",
                            "Generate or roll the dice, switch Morph on, then drag the dot. Switching it off keeps the sound where the dot is." } },
            { P::MorphX, { "Morph X", "Left (A / C) to right (B / D) on the morph pad.", "Map it to a knob or automate it in Live for evolving sounds." } },
            { P::MorphY, { "Morph Y", "Top (A / B) to bottom (C / D) on the morph pad.", "" } },
            { P::Dice, { "Dice", "Rolls four new variations around the current sound into A-D.", "Map it to a pad: each hit is a new idea; Back returns to the previous roll." } },
            { P::DiceAmount, { "Dice Amount", "How far the dice stray from the current sound.", "Low = subtle alternatives of the same sound; high = new directions." } },
            { P::OnStop, { "On Stop", "What happens to the sound when you stop Live's transport. The sequencer lanes, Jam chords and any notes sent to MIDI out always stop.",
                           "Fade Voices (default): notes fade out in 5 ms and reverb / delay tails ring out. Fade Voices + Clear FX: the tails are cut too. "
                           "Let Ring: notes release with their own envelope. Playing the keyboard while stopped always works." } },
            { P::EngineVersion, { "Engine", "Which revision of the sound engine this set uses. Sets made before an update keep the engine they were made with, so they sound the same; new instances use the newest.",
                                  "2: reverb, delay, mod FX and granular add no bass below 120 Hz (their echoes keep their side), and Mono Bass works on the synth before the effects, leaving kicks and 808s untouched. 3: cleaner wavetables (no steps when a note glides), the Ladder, LP12 and LP24 filters keep their bass as the resonance rises, and the Ladder rings on by itself at full resonance. 6: the main sound, the VIBE lanes' own sounds and the drums together stay under 0 dB (a limiter on their sum), and a lane sound that has been silent for a second rests (it stops computing until its next note). Switch an older set to the newest engine when you want these improvements." } },
            { P::VibeJam, { "Jam", "Pure vibe mode: play chords on the keyboard and the lanes follow. The chord you play keeps looping after you let go, until you play the next one.",
                            "Jam picks the lane and patterns from the sound (pad = Chords, bass = Bass, pluck / lead = Arp), the tempo and the genre, and sends a companion part to MIDI out. "
                            "Generate a new sound or change the tempo and it re-plans; grids you edited are kept." } },

            // ---- motion
            { P::SceneBuild, { "Build", "Opens the filter, adds energy, noise and pump into the next section.", "Trigger 8 bars before a drop (set Length to 8)." } },
            { P::SceneDrop, { "Drop", "One bar of rising high-pass tension; everything slams back on the next downbeat.", "Trigger one bar before the drop." } },
            { P::SceneBreakdown, { "Breakdown", "Darker, wider, more space, less pump.", "" } },
            { P::SceneFill, { "Fill", "A one-bar echo-out and filter wobble.", "Use on bar 8 or 16 of a phrase." } },
            { P::SceneTapeStop, { "Tape Stop", "Slows the sound to a stop like a turntable losing power.", "" } },
            { P::SceneWashOut, { "Wash Out", "Drowns the sound in reverb and echoes.", "Perfect for DJ-style mix-outs." } },
            { P::SceneLength, { "Scene Length", "How long Build, Breakdown and Wash Out last.", "" } },
            { P::MotionAmount, { "Motion Amount", "Scales how strong every scene is.", "" } },
            { P::MotionPrint, { "Print to Live automation", "On: every scene hit (on-screen or from your controller) is written to the scene's parameter, so Live records the trigger (turn on Automation Arm). Off: hits play the scene without writing anything.",
                                "Record a take in Arrangement view: each hit is recorded as a short pulse, and on playback (loops and export too) "
                                "every pulse replays its scene once, on the same bar. A hit just after a downbeat starts in that bar." } },
        };
        return m;
    }

    const std::map<juce::String, E>& topics()
    {
        static const std::map<juce::String, E> t {
            { "prompt", { "Describe a sound", "Type what you want in plain words and press Generate. You get four variations (A-D).",
                          "Try: \"dark rolling techno bass\", \"cold pads\", \"neon reggaeton pluck\", \"bajo oscuro de reggaeton\", or several at once: \"808, bell and dark pad\". "
                          "With a sound loaded, tweak it: \"darker\", \"less reverb\", \"too harsh\". Reroll gives new takes, Locks keeps parts, mutate sets how different the variations are." } },
            { "prompt_match", { "Match", "How close each variation sounds to your prompt, from -1 to 1 (higher is closer), measured on this Mac by the AI pack's "
                                "sound-and-words model (CLAP).",
                                "A is the closest of 12 candidates; B, C and D are the closest darker, aggressive and experimental takes. It judges the "
                                "prompt as understood: Spanish prompts and \"not ...\" prompts by their English description. Compare numbers within one "
                                "prompt, not across prompts. No number without the AI pack." } },
            { "presets", { "Presets", "Click the preset name to open the browser; the arrows step through presets.",
                           "Save stores the current sound. Presets saved with a vibe can also restore key, chords and the sequencer." } },
            { "browser", { "Preset Browser", "Search and filter every preset (factory, yours, imported) by sound type, genre, favourites and rating.",
                           "Rest the mouse on a preset to hear it; double-click (or Enter) loads it. Click the stars to rate (click the same star again to clear), "
                           "the heart to keep it in Favourites. More like this lists the presets closest in sound to the selected one. "
                           "Hide rough imports hides imported presets the synth could only roughly match. Esc closes." } },
            { "osc", { "Oscillators", "The raw tone. Each oscillator morphs through a table of waveforms and can be stacked (unison) for width.",
                       "Click the shape chips under the waveform for classic shapes. Saw = bright and buzzy (leads, supersaws), square = hollow (8-bit, basses), "
                       "sine = pure (subs), triangle = soft. Detune two oscillators slightly for a reese / supersaw." } },
            { "morph", { "Morph and Dice", "Blend the four variations A-D with the XY pad, or roll the dice for four new ones around your sound.",
                         "1. Generate a sound (or load a preset). 2. Press Dice, or just touch the pad. 3. Drag the dot: continuous controls glide, "
                         "effects fade in and out. Clicking A-D moves the dot to that corner. Switching Morph off keeps the sound where the dot is. "
                         "Map Morph X / Y to a controller (or automate them in Live) and right-click Dice to put it on a pad." } },
            { "filter2", { "Filter 2", "A second filter for dual-filter sounds: after filter 1 (Serial) or beside it (Parallel).",
                           "Try LP (filter 1) + HP (filter 2) in serial for a band that sweeps, or two band-passes in parallel for vowel-like tones. "
                           "Follow makes filter 2 move with filter 1's envelope and LFOs. The curve in the Filter panel shows both together." } },
            { "sub_noise", { "Sub & Noise", "A clean sub oscillator for weight and a noise source for air and snap.", "" } },
            { "filter", { "Filter", "Shapes the brightness. The curve shows what's kept (under the line) and what's cut.",
                          "Drag the dot on the curve to set cutoff (left / right) and resonance (up / down). Low-pass + envelope = plucks and acid." } },
            { "amp_env", { "Amp Envelope", "How the volume moves over a note: Attack (fade in), Decay, Sustain (held level), Release (after you let go).",
                           "Drag the points. Pluck: 0 attack, short decay, 0 sustain. Pad: slow attack, full sustain, long release." } },
            { "filter_env", { "Filter Envelope", "How the brightness moves over a note (amount set by Env Amount in the Filter).", "Short decay = pluck; slow attack = swelling pads." } },
            { "mod_env", { "Mod Envelope", "A spare envelope you can route to anything in the MOD page.", "" } },
            { "pitch_env", { "Pitch Envelope", "A quick pitch sweep at the start of each note.", "The 808 / kick 'knock' and laser zaps." } },
            { "voice", { "Voice", "Poly / Mono / Legato, glide and pitch bend range.", "" } },
            { "lfo", { "LFOs", "Slow (or fast) wobbles you can route to anything: wobble bass, tremolo, filter sweeps, gates.",
                       "Sync to tempo and pick a division for grooves that lock to the beat." } },
            { "mod_matrix", { "Modulation", "Connect a source (LFO, envelope, velocity, mod wheel...) to a destination (pitch, cutoff, table position...) with an amount.",
                              "Slot 8 is driven by the Movement macro. Negative amounts invert the movement." } },
            { "drive", { "Drive", "Saturation and distortion for warmth, grit and loudness.",
                         "Types: Tube (warm, rounded), Tape (soft, glued), Transformer (fat lows, clean highs), "
                         "Fold (buzzy, metallic), Crush (bit-crush, lo-fi), Hard (clipped, aggressive)." } },
            { "squash", { "Squash", "Multiband upward / downward compression (like OTT): brings out detail and makes things loud.", "" } },
            { "modfx", { "Mod FX", "Chorus, ensemble, flanger, phaser and tape wobble for width and movement.", "" } },
            { "granular", { "Granular FX", "Chops the sound into tiny grains: shimmer, freeze and glitchy clouds.", "" } },
            { "transient", { "Transient", "A short attack layer on every note, after the amp envelope and with its own decay: click, noise burst, metal tick, chiff, or the start of the loaded sample.",
                             "Starts with the note, sample-accurate. Keep it under 15 ms for a click, longer for a layered hit." } },
            { "dimension", { "Dimension", "Width like a classic dimension chorus, added to the sides only: the mono sum stays the dry sound and no bass goes wide.",
                             "Time sets the copies' delay (5-15 ms), Rate and Depth how they move, Mix how much width. Safe on anything that must work in mono." } },
            { "delay", { "Delay", "Tempo-synced echoes.",
                         "Modes: Digital (clean repeats), Tape (wobbly, darker repeats that saturate; changing the time re-pitches like a tape echo), "
                         "Reverse (each echo plays backwards: swells into the beat). Ping-pong bounces any mode left / right." } },
            { "reverb", { "Reverb", "Room to cathedral-sized space.",
                          "Types: Hall (big and smooth), Plate (dense and bright: vocals, snares, keys), Room (small and dense: drums and tight sounds, usually with a short Decay), "
                          "Spring (dub / surf / guitar-amp drip), Shimmer (an octave-up halo that grows in the tail: ambient pads). "
                          "Pre-delay keeps the attack clear; damping sets how warm or icy the tail is." } },
            { "pump", { "Pump", "Sidechain-style ducking to the beat.", "" } },
            { "output", { "Output", "Width, high / low-pass, tilt EQ and mono bass for the final sound.", "" } },
            { "macros", { "Macros", "Eight performance knobs that each move many settings musically. Always visible, mapped to CC 70-77 (Akai MPK knobs).",
                          "Right-click a macro -> MIDI Learn to map any controller knob. Generated sounds set macros to the middle so you can push either way." } },
            { "sample", { "Sample", "Drop a sample to analyse it and build a synth patch that sounds like it.",
                          "Drop a WAV / AIFF / FLAC / MP3 on the waveform (or anywhere on the window), then Match sound. You get Synth (the matched patch), "
                          "Layer (synth + your sample) and Grain (synth + a granular texture). Reroll searches again." } },
            { "analysis", { "Analysis & Match", "What Prismatic Forge heard in your sample (pitch, envelope, tone) and the matcher.", "" } },
            // The sample panel's words for a set's sample that couldn't be read (FIX-06): title, explanation, Clear's tooltip.
            { "sample_unreadable", { "Sample couldn't be read",
                                     "Its file is missing or can't be opened, and the set holds no copy of it that could be read, so "
                                     "nothing plays from it. The set keeps it and saves it back as it came.",
                                     "Clear drops it: the set then saves without it. To get it back, put the file where it was and reopen "
                                     "the set, or load the sample again." } },
            { "sampler_layer", { "Sampler Layer", "Your sample, played across the keyboard with the synth.", "Route Direct to hear it untouched." } },
            { "granular_layer", { "Granular Layer", "Your sample turned into grains.", "" } },
            { "key_chords", { "Key & chords", "Sets the key and how the keyboard behaves: scale lock, one-finger chords, voicing.",
                              "White Keys mode: C D E F G A B play the seven chords of your key - you can't play a wrong chord - and the black keys add borrowed colour (the major V, bVI, bVII...)." } },
            { "next_chord", { "Next chord", "Suggestions for the next chord after what you just played, with plain-word tags.",
                              "Click a chip to hear it (its key lights up on the keyboard - black keys for borrowed chords), + adds it to the chord track. "
                              "'resolve' goes home, 'tension' builds up, 'lift' brightens, 'dark turn' surprises." } },
            { "sequencer", { "Sequencer", "Four lanes (Chords, Bass, Arp, Free) of patterns that play the keys you hold, or the chord track by itself.",
                             "Click a chord slot to pick any chord (borrowed chords are amber). Pick a lane in Tracks, choose its Style, then click steps on / off, drag up / down for velocity, right-click for accent, slide, chord hits, octave and probability. "
                             "Each lane can play this synth or go to MIDI out for another instrument. Set Plays = Chord Track and press play in Live for a hands-free progression." } },
            { "lanes", { "Lane settings", "Each lane has its own grid, style, rate and octave; all lanes follow the same chords (the keys you hold or the chord track).",
                         "Pick a lane in Tracks, then its Style; Rate 'Global' follows the Rate in More feel, 1/8 on one lane plays it half-time. Typical: Chords on the synth, Bass to MIDI out for a bass synth on another track." } },
            { "lane_output", { "Lane MIDI channel", "The MIDI channel a lane's notes use when it plays through MIDI out.",
                               "In Live, a second MIDI track with 'MIDI From: <this track> / Prismatic Forge' plays the MIDI lanes. Channels matter for multi-timbral synths and hardware." } },
            { "plays_through", { "Plays through", "Sound: the lane plays Prismatic Forge (the patch on the SOUND page). MIDI out: it only sends its notes out, for another instrument. Both: it does both. The drum lane plays its kit instead of a sound.",
                                 "A lane on MIDI out shows it in amber in Tracks and its sound row says it sends notes, not sound." } },
            { "tracks", { "Tracks", "The sequencer's lanes: Chords, Bass, Arp, Free and Drums. Each row shows whether the lane is on, what it plays through and whether it is locked.",
                          "Click a row to edit that lane on the right. Its dot switches it on / off, the padlock locks it, the grip drags its 4-bar MIDI clip into Live (click it to save the file). The third line holds the lane's level and pan. The power switch on the card is Pattern On." } },
            { "lane_solo", { "Lane solo", "S plays only the soloed lanes - their sound and their MIDI out. Solo two or more to hear them together; the drum lane has its own S.",
                             "A solo does not stop a lane: its steps and arp keep moving, so it comes back in place. Solo is saved with the set but is not an undo step." } },
            { "lane_sound", { "Lane sound", "Each melodic lane plays the main sound (the SOUND page) or its own sound, with its own effects. Sound opens the lane's sound menu: Main sound, Browse, Generate, Copy main sound and the sounds you gave lanes recently.",
                              "The keys play the sound of the lane you select (the kit when Drums is selected). A lane's own sound is saved with the set and with a vibe; the MACROS strip and automation in Live stay on the main sound. Each change is one step for Undo." } },
            { "lane_sound_menu", { "Lane sound menu", "Main sound: the lane plays the SOUND page's patch. Browse: the preset library, filtered to this lane's kind of sound (Chords: keys, pads, stabs; Bass: basses; Arp: plucks; Free: leads). Generate: describe a sound and it is made for this lane. Copy main sound: a copy of the SOUND page as it is now. Recent: sounds you gave lanes in this session.",
                                   "Generate adds the lane's kind of sound to what you type (\"dark rolling\" becomes a dark rolling bass on the Bass lane); \"darker\" changes the lane's own sound. A sample layer stays on the main sound: lane sounds play the synth and its effects." } },
            { "lane_quick", { "Quick controls", "Level, Pan and the eight macros of this lane's own sound (Energy, Tone, Space, Movement, Grit, Length, Pump, Texture). They change only this lane.",
                              "Level shows dB (0 dB = as made, up to +6 dB). Double-click Pan to centre it. A drag is one Undo step. The MACROS strip at the bottom stays on the main sound and is what Live automates." } },
            { "lane_edit", { "Edit in SOUND", "Opens this lane's own sound on the SOUND, MOD and FX pages, with every control, while the main sound keeps playing as it was.",
                             "The banner at the top says which lane you are editing: Done keeps the changes (one Undo step on VIBE), Cancel puts the lane's sound back. The prompt bar, presets and Reroll work on the lane meanwhile; so does host automation of synth controls." } },
            { "lane_edit_banner", { "Editing a lane sound", "SOUND, MOD and FX show a VIBE lane's own sound, not the main sound. Done keeps the changes in the lane; Cancel keeps the sound it had. Either way the main sound comes back exactly as it was.",
                                    "Saving the set meanwhile keeps the main sound as the main sound and the edited sound in its lane; the set reopens out of edit mode. VIBE's Undo waits until Done or Cancel." } },
            { "sounds_for_vibe", { "Sounds for this vibe", "Makes sounds that fit the description: the main sound (the Chords lane plays it) and, one after another, a sound for the Bass, Arp and Free lanes when they are on, unlocked and play sound.",
                                   "The lanes' new sounds are one Undo step; the main sound joins the prompt bar's history (Back takes it back). Lock a lane to keep its sound." } },
            { "lane_lock", { "Lane lock", "A locked lane keeps its pattern and settings when an action rewrites lanes: Set vibe, Jam, Extract groove and chords, and loading a vibe from the browser.",
                             "Locks never stop your own edits. Key, chords, swing and the global Rate still apply to every lane. The toast says which lanes an action changed and which it kept. Locks are saved with the set." } },
            { "lane_clip", { "Lane clip", "Drag the grip into a MIDI track in Live: 4 bars of the chord track played by that lane only (the drum lane: General MIDI drum notes).",
                             "Click the grip instead to save the file to Music/VibeForge/Clips." } },
            { "lane_editor", { "Lane editor", "The lane picked in Tracks: its settings, its grid and the sound it plays.",
                               "Click steps on / off, drag up / down for velocity, right-click a step for more. Drums: chips, Fill and the Text view (see the drum editor). The sound row says where this lane's sound comes from." } },
            { "vibe_undo", { "Undo / Redo", "Takes back (or redoes) the last 100 changes on the VIBE page: steps, lane settings, the chord track, locks, Set vibe, Jam, Extract and loaded vibes. Each action is one step with a name.",
                             "Cmd+Z / Shift+Cmd+Z when the plug-in window has the keyboard. Undo also puts back the key, scale and pattern settings the action changed. Live's own Undo covers your knob moves." } },
            { "more_feel", { "More feel", "The rest of the feel: the global Rate, Octaves, Strum, velocity and timing jitter and the timing shift.",
                             "Strum spreads a chord's notes (ms); Vel / Time jitter make it human; Shift pushes the whole sequencer early (-) or late (+)." } },
            { "drum_mix", { "Drum level and FX send", "Level: the drum kit's volume. FX send: how much of the drums goes through the synth's effects (drive, reverb, delay...); 0 keeps them dry.",
                            "Keep the send low for tight drums; a little reverb send glues them to the synth." } },
            { "drum_editor", { "Drum editor", "The drum lane's grid: one row per drum (Kick, Snare, Clap, Closed hat, Open hat, Perc), one column per step. Click a cell to add or remove a hit, drag up / down for its velocity, right-click for ghost / normal / accent, a roll (x2 / x3 / x4) or a chance (100 / 75 / 50 / 25 %).",
                               "Chips above the grid paint drums; Fill sets a whole row; Text view shows every row as a pattern line. A step with a chance below 100 % is paler and shows its percentage; it comes and goes the same way every time the pattern comes round (like a melodic step's probability). Every change is one Undo step." } },
            { "drum_chips", { "Drum chips", "Kick, Snare, Clap, Closed hat, Open hat and Perc, and the Eraser. Drag a chip onto a step column for a hit of that drum there. Or click a chip, then click or drag across steps to paint that drum; the Eraser clears the hits you paint over.",
                              "Click the chip again or press Esc to put it down; then a click on a cell toggles it again. Painting leaves a hit that is already there as it is. A drag is one Undo step." } },
            { "drum_fill", { "Fill", "Sets a whole drum row at once: Every beat, Backbeat (beats 2 and 4), Off-beats, Every 8th, Every 16th, Spread k hits in n steps (Euclid - 3 in 8 is the tresillo, 5 in 8 the cinquillo), Copy bar 1 to every bar, or Clear.",
                             "A fill replaces the row (velocity 100, no rolls) and removes its pattern line; Copy bar 1 keeps the row's first bar and repeats it. Each fill is one Undo step." } },
            { "drum_text", { "Drum Text view", "Each drum row as a pattern line you can type: one word per step (kick, snare, clap, hat, ohat, perc / rim), ~ a rest, hat*3 a roll, :80 velocity, ? half the time, ?75% any chance. [ ] squeeze steps into one, < > take turns bar by bar, /2 plays every other bar, (3,8) spreads 3 hits over 8, {...}%16 lays steps 16 to a bar.",
                             "Return applies a line. If every hit lands on a step (or an even roll inside one), it goes on the grid - a longer line lengthens the pattern and the other rows repeat - and the text shows the grid again. A line the grid cannot hold (triplets across steps, more than 64 steps) stays a line row. Esc puts the text back; an empty line clears the row." } },
            { "pattern_lines", { "Pattern lines", "A drum row marked LINE plays a typed pattern line instead of its grid row: its hits are drawn exactly where they play, and the badge says how many bars it takes before it repeats.",
                                 "Click the row: Convert to grid puts it on the grid (hits between steps move to the nearest one), Edit text opens it in the Text view, Remove the line plays the row's grid again. Sets saved with pattern lines load as line rows and play exactly as before. Lines play without swing or groove: the line is the timing." } },
            { "track_mix", { "Lane level and pan", "Each track's third line: the level and pan of a lane with its own sound (the same as Level and Pan in its sound row; 0 dB as made, up to +6 dB) and the drum kit's level. A lane on the main sound shows \"Level: Main\": the SOUND page sets it.",
                             "Double-click a level for 0 dB (the drums: 80 %), a pan for centre. A drag is one Undo step. The kit has no pan." } },
            { "groove", { "Groove", "A feel laid over every lane and the drums: each 16th of the bar gets a small push or drag (a few milliseconds), a softer or louder hit, and on some grooves a chance to drop out. Picking one also sets Swing to its own swing.",
                          "Lazy Boom Bap drags the backbeat; Dembow Push pushes the tresillo; Trap Ghosts lets weak 16ths come and go. From loop is the feel read from a sample (SAMPLE > Extract groove and chords). Turn Swing after picking to taste." } },
            { "loop_extract", { "Extract groove and chords", "Reads the loaded sample as a loop. Drum hits become the drum lane (kick, snare and hat rows, up to 4 bars of 16ths), their timing the From loop groove and Swing, and the chords the chord track (one per bar) in the key it hears. Vibe turns on; Jam turns off so it keeps them.",
                                "Use a loop cut to whole bars that starts on the downbeat: it is read at the project tempo when it fits, else at the tempo its length gives. Drums and music together work; a pad gives chords and no drums. With the AI pack the chords come from the notes it hears (much more reliable)." } },
            { "extract_notes", { "Extract notes", "Hears the notes in the loaded sample - a melody, a bassline, chords - with Basic Pitch (Spotify's open model, from the AI pack, running on this Mac) and turns them into a MIDI clip you drag onto a track in Live.",
                                 "Works best on one instrument; with drums and a full mix it still finds the chords and the bass. With the AI pack, Extract groove and chords reads its chords from these notes too." } },
            { "drum_kit", { "Drum kit", "The sound of the built-in drums: Classic, Trap 808, Dembow, UK Garage and one kit per style. Auto follows the drum style (Trap plays Trap 808, Dembow plays Dembow...).",
                            "Pick a kit to keep it whatever style you choose; a set saved before kits existed keeps the Classic sound." } },
            { "lane_length", { "Long notes", "Every note of the lane lasts almost the whole step instead of the pattern's short length.",
                               "Leads, pads and sounds with a slow attack need it - short pattern notes end before they are heard. Jam turns it on for them." } },
            { "jam", { "Jam", "Pure vibe mode: play a chord and it keeps grooving until your next chord; the lanes follow the sound, tempo and genre.",
                       "Turn Jam on, play white keys (each one is a chord of your key). Change sound (Generate) or tempo and Jam re-plans the lanes. "
                       "Slow sounds get room to speak: leads play long notes, pads hold the chord, and a slow attack gets a slower lane." } },
            { "capture_source", { "Capture source", "What Capture puts in the clip: Result (the finished chords and patterns), Keys played (exactly what you pressed) or one lane (Drums: the hits it played, as General MIDI drum notes on its channel).",
                                  "Replaying on this Prismatic Forge track? Use Keys played - Vibe mode will turn it into chords again. For another instrument, use Result or a lane." } },
            { "midi_clips", { "MIDI clips", "Turn what you played into MIDI clips in Live.",
                              "Drag Capture into a MIDI track slot (or click to save the file). Choose what it captures: Result, Keys played or one lane. "
                              "Generate clip renders 4 bars of the chord track through the enabled lanes; Lane clip renders only the selected lane." } },
            { "scenes", { "Motion scenes", "One-click transitions that start on the next bar and hand the sound back when they end.",
                          "Right-click a pad to map it to a controller pad: pads that send notes (Akai MPK default) or CC, momentary or toggle. "
                          "Turn on 'Print to Live automation' to record your scene hits as automation." } },
            { "ear_candy", { "Ear candy", "Transition sounds made from your current sound, key and tempo.",
                             "Pick a type and length, Render, then drag the WAV into an audio track. Risers go before drops, impacts on the downbeat, reverse swells into sections." } },
            { "ideas", { "Ideas", "Suggestions of what fits this part of the song for your genre.", "Choose the section, then Try: scenes arm on the next bar, ear candy renders and plays." } },
            { "keyboard", { "Keyboard", "Click to play. Glowing keys are the Vibe mode's next-chord ideas; lit keys are the notes sounding now.",
                            "Your computer keyboard works too when Live's computer MIDI keyboard is on (M key in Live)." } },
            { "midi_mapping", { "MIDI controller mappings", "Map knobs, faders and pads of any controller.",
                                "Right-click any knob -> MIDI Learn, then move the controller. Endless encoders: choose a relative mode." } },
            { "import", { "Import sounds as presets", "Turns a folder of sounds (sample packs, other synths' preset previews) into Prismatic Forge presets.",
                          "Only the audio is analysed; nothing is copied into the presets. Stopping keeps what's done and resumes next time." } },
            { "ai", { "Local AI", "The AI runs 100% on this Mac: descriptions, variations, sample matching, chords and Jam all work without a connection.",
                      "Nothing you type, play or load is sent anywhere. Rebuild factory presets if you deleted some by accident." } },
        };
        return t;
    }
}

Entry forParam (P p)
{
    const auto& m = params();
    if (auto it = m.find (p); it != m.end())
    {
        auto e = it->second;
        if (e.what.isEmpty())   // shared help for numbered twins (LFO 2, Osc B, mod envelope)
        {
            const auto name = spec (p).name;
            if (name.startsWith ("LFO 2")) e.what = "Same as LFO 1, for a second independent wobble.";
            else if (name.startsWith ("Mod")) e.what = "Stage of the free modulation envelope (route it in the MOD page).";
            else e.what = "Same as on oscillator A.";
        }
        return e;
    }
    const auto& s = spec (p);
    if (s.id.startsWith ("m") && s.id.containsChar ('_') && s.name.startsWith ("Mod "))
        return { s.name, "One slot of the modulation matrix: a source moves a destination by the amount.", "Slot 8 follows the Movement macro." };
    return { s.name, "", "" };
}

std::optional<Entry> forTopic (const juce::String& topic)
{
    const auto& t = topics();
    if (auto it = t.find (topic); it != t.end())
        return it->second;
    return std::nullopt;
}

juce::String topicForPanel (const juce::String& title)
{
    const auto t = title.toLowerCase();
    if (t.startsWith ("osc")) return "osc";
    if (t.contains ("sub")) return "sub_noise";
    if (t == "filter") return "filter";
    if (t == "filter 2") return "filter2";
    if (t == "morph") return "morph";
    if (t.contains ("amp env")) return "amp_env";
    if (t.contains ("filter env")) return "filter_env";
    if (t.contains ("mod env")) return "mod_env";
    if (t.contains ("pitch")) return "pitch_env";
    if (t == "voice") return "voice";
    if (t.startsWith ("lfo")) return "lfo";
    if (t.contains ("matrix") || t == "modulation") return "mod_matrix";
    if (t.contains ("drive")) return "drive";
    if (t.contains ("squash")) return "squash";
    if (t.contains ("mod fx") || t.contains ("chorus")) return "modfx";
    if (t.contains ("granular") && ! t.contains ("layer")) return "granular";
    if (t.contains ("dimension")) return "dimension";
    if (t == "transient") return "transient";
    if (t.contains ("delay")) return "delay";
    if (t.contains ("reverb")) return "reverb";
    if (t.contains ("pump")) return "pump";
    if (t.contains ("output")) return "output";
    if (t.contains ("analysis")) return "analysis";
    if (t.contains ("sampler")) return "sampler_layer";
    if (t.contains ("key & chords")) return "key_chords";
    if (t.contains ("next chord")) return "next_chord";
    if (t.contains ("sequencer")) return "sequencer";
    if (t == "tracks") return "tracks";
    if (t.contains ("more feel")) return "more_feel";
    if (t.contains ("midi clips")) return "midi_clips";
    if (t.contains ("motion scenes")) return "scenes";
    if (t.contains ("ear candy")) return "ear_candy";
    if (t == "ideas") return "ideas";
    return {};
}

Entry guideForPage (const juce::String& tab)
{
    const auto t = tab.toUpperCase();
    if (t == "SOUND")
        return { "SOUND page", "The whole synth voice: two morphing oscillators, sub and noise, two filters, envelopes and voice mode.",
                 "1. Generate a sound from the prompt bar, or start from a preset.\n"
                 "2. Shape the tone: drag the waveforms or click the shape chips.\n"
                 "3. Set brightness with the filter (drag the dot on the curve).\n"
                 "4. Set the feel with the Amp Envelope: pluck, stab, pad...\n"
                 "5. Hover anything to read what it does in the help bar; click 'i' on a panel for tips." };
    if (t == "MOD")
        return { "MOD page", "Movement: LFOs, the mod envelope and the modulation matrix.",
                 "1. Choose an LFO shape and sync it to the tempo.\n2. In the matrix, pick a source and a destination and raise the amount.\n"
                 "3. Wobble bass: LFO 1 (sine, 1/8) -> Cutoff. Trance gate: LFO (square, 1/16) -> Amp." };
    if (t == "SAMPLE")
        return { "SAMPLE page", "Turn any sample into a synth patch, or play it as a sampler / granular layer.",
                 "1. Drop a sample on the waveform (or anywhere on the window) - drag from Live's browser works too.\n"
                 "2. Read the analysis: pitch, envelope, tone.\n3. Match sound: about 10 seconds. Pick Synth, Layer or Grain in the chips.\n"
                 "4. Reroll searches again. The sample is saved inside your Live set." };
    if (t == "FX")
        return { "FX page", "The effect chain, in order: Drive -> Squash -> Mod FX -> Granular -> Delay -> Reverb -> Pump -> Output.",
                 "Switch effects on with their power buttons. Keep reverb and delay low on basses; use Output High-Pass to clean up pads." };
    if (t == "VIBE")
        return { "VIBE page", "The sequencer: play in key without theory - one-finger chords, a chord track, and five lanes (Chords, Bass, Arp, Free, Drums) you edit one at a time.",
                 "1. Describe the vibe (\"dark reggaeton in F# minor\") and press Set vibe. Key & chords holds the key, scale and chord settings.\n"
                 "2. Play white keys: each one is a chord of your key. Next chord ideas shows good next chords (their keys glow).\n"
                 "3. Hold a key: the lanes play. Or set Plays = Chord Track and press play in Live.\n"
                 "4. Tracks: click a lane to edit it on the right - its settings, its grid and the sound it plays. The dot switches it on / off; level and pan sit under its name.\n"
                 "   Drums: drag a chip (Kick, Snare...) onto a step or click it and paint; Fill sets a row; Text view types rows as pattern lines.\n"
                 "   Sound gives a lane its own sound (Browse, Generate, Copy main); Level, Pan and its macros sit beside it, and Edit in SOUND opens it with every control (Done / Cancel in the banner).\n"
                 "5. Lock a lane (padlock) and Set vibe, Jam, Extract and loaded vibes leave it alone. Undo / Redo (Cmd+Z) take back any change.\n"
                 "6. Jam: turn it on and just play chords - they keep grooving, and the lanes follow your sound and tempo.\n"
                 "7. Drag a lane's grip into Live for its clip; Export MIDI has Capture and Generate. Save vibe stores everything in a preset." };
    if (t == "MOTION")
        return { "MOTION page", "Transitions, ear candy and sound morphing for arrangements and live sets.",
                 "1. Press a scene pad: it starts on the next bar (Build before a drop, Breakdown after it, Fill at the end of a phrase).\n"
                 "2. Map pads to your controller with right-click.\n3. Print to Live automation records scenes as editable automation.\n"
                 "4. Render ear candy from your sound and drag the WAV into Live. Ideas suggests what fits each section.\n"
                 "5. Morph: roll the Dice for four variations and drag the dot between them." };
    if (t == "SETTINGS")
        return { "SETTINGS page", "Controller mappings, what Stop does, the local AI and library import.",
                 "Load the Akai map for CC 70-77 macros, choose what Live's Stop does to the sound, or import a folder of sounds as presets." };
    return { tab, "", "" };
}

} // namespace vf::help
