# B1 spike: Apple Foundation Models (on-device LLM) inside the plug-in

Date 2026-10-14 · AI §B1 · time box 2 h · code in `build-dev/scratch/b1` (not in the product)

## Verdict: **GO for B5**, with the conditions below

Apple's on-device model can be called from our plug-in's process through a small Swift bridge with C entry points, from a
worker thread, in a plain host (as Live loads a VST3) and inside the App Sandbox (as GarageBand / AUv3 hosts run a
plug-in). It is fast enough to refine a prompt in the background (0.75-1.8 s warm), deterministic with greedy sampling,
and handles English and Spanish. It is not fast enough, nor reliable enough on explicit words, to replace the rule parser:
it complements it.

## What was measured (this Mac: M4, macOS 27.0.1)

| Question | Result |
|---|---|
| Availability | `SystemLanguageModel.default.availability` = available. States to handle: Apple Intelligence off, device not eligible, model not ready (downloading), framework missing (macOS < 26). Supported languages include en and es |
| Context limit | `contextSize` = 8,192 tokens (instructions + schema + prompt + answer). A SoundIntent schema and a 20-word prompt use a small part of it |
| Latency, typed SoundIntent (9 fields: role, genre, 6 dims 0..1, up to 3 extra words), 5 prompts of ~20 words | first request 2.8 s, then 1.6-1.8 s each (new session per prompt). `prewarm()` returns immediately |
| Latency, smaller schema (role + 3 dims) through the C bridge | first 1.3-1.4 s, then 0.73-0.76 s |
| Determinism | default sampling: dims differ between runs (space 0.3 vs 0.8); `GenerationOptions(sampling: .greedy)`: identical answers |
| Quality | role and genre right on 5 of 5 typed prompts (Spanish included); dims sensible; but "dreamy reggaeton pluck with soft bell tones" came back as **bell**, overriding the explicit role word; "lofi keys" got grit 1.0 |
| From a C++ host (`dlopen` of a Swift dylib, call on a worker thread) | works; timeout honoured (50 ms timeout returns "timeout", the task is cancelled) |
| Inside the App Sandbox (ad-hoc signed app with `com.apple.security.app-sandbox`, container created) | works, same answers and latency |
| Inside Live / Logic | not run: Live is open with the maintainer's set (not touched). The dlopen and sandbox tests cover the two hosting models; the real check goes into the final E2E pass |
| Build | the `@Generable` / `@Guide` macros need Xcode's macro plugins, which the Command Line Tools on this Mac lack. `DynamicGenerationSchema` (schema built at run time) needs no macros and works with `swiftc` from the CLT |
| Terms | Apple's [acceptable use requirements](https://developer.apple.com/apple-intelligence/acceptable-use-requirements-for-the-foundation-models-framework/) (no illegal, harmful, adult or IP-infringing output, no guardrail circumvention...) apply through the Developer Program License Agreement. Synth settings and original lyrics are fine; B12 must keep "original lyrics only". **Confirm** (Jaime / counsel): the agreement's wording for on-device use in a product distributed outside the App Store (a plug-in) |

## Conditions for B5

1. **The rule parser stays in charge.** Explicit words (a role, a genre, "dark") keep the rule parser's reading; the LLM fills
   dimensions and the words the parser did not understand (`extraWords`, unknown terms), and its numbers blend in with a
   weight. The model overrode an explicit "pluck" in one of five prompts.
2. **Never in the way.** Generation starts from the rule parser at once (as today); the LLM answer arrives 0.75-1.8 s later
   and refines the next variations / reroll, or the user sees "Refined by Apple Intelligence". Worker thread only, 3 s
   timeout, cancel on a new prompt. Never the audio or message thread.
3. **Greedy sampling**, so the same prompt gives the same sound.
4. **Availability gate** with graceful fallback (today's parser) and a one-line status in Settings > Local AI ("Apple
   Intelligence: on / off / downloading / needs macOS 26").
5. **Build:** one Swift file (`Source/ai/AppleLlm.swift`, C entry points with `@_cdecl`, `DynamicGenerationSchema`, no
   macros), compiled by CMake (Swift language with Ninja) into the shared code; FoundationModels **weak-linked**
   (`-weak_framework FoundationModels`) and every call behind `if #available(macOS 26, *)`, so the plug-in still loads on
   macOS 14 / 15. A C++ wrapper (`Source/ai/AppleLlm.h`) is the only caller. Same rules as `ml/ModelHost`: no Swift or
   Objective-C anywhere near `processBlock`.
6. **Tests** skip when the model is unavailable (CI, older macOS); a golden prompt set (B3 / B5) checks role agreement with
   the rule parser and that dims move the right way.
7. **Ledger:** the Apple FoundationModels row moves from *confirm* to *yes (on-device, under the DPLA + acceptable use
   requirements)* once the outside-App-Store wording is confirmed.

## Bridge sketch (from the spike)

```swift
// Source/ai/AppleLlm.swift (B5). Called from a worker thread; blocks it until the answer or the timeout.
@_cdecl("vf_fm_availability") public func vf_fm_availability() -> Int32      // 0 ok, 1 AI off, 2 not eligible, 3 not ready, 4 other
@_cdecl("vf_fm_intent") public func vf_fm_intent(_ prompt: UnsafePointer<CChar>, _ out: UnsafeMutablePointer<CChar>,
                                                 _ outSize: Int32, _ timeoutMs: Int32) -> Int32
// body: Task.detached { LanguageModelSession(instructions:).respond(to:schema:options: .greedy) } + DispatchSemaphore with
// the timeout; the answer as JSON in `out` (C++ parses it with juce::JSON into a SoundIntent delta).
```

```cpp
// Source/ai/AppleLlm.h (B5)
namespace vf::applellm {
    enum class Availability { Ready, Off, NotEligible, Downloading, NeedsMacOS26 };
    Availability availability();                                    // cheap; any thread but the audio thread
    std::optional<SoundIntentDelta> interpret (const juce::String& prompt, int timeoutMs, const std::atomic<bool>* cancel);
}
```

Sources: [Acceptable use requirements for the Foundation Models framework](https://developer.apple.com/apple-intelligence/acceptable-use-requirements-for-the-foundation-models-framework/) ·
[Get started with the Foundation Models framework](https://developer.apple.com/foundation-models-framework/)
