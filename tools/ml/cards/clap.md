# Model card: clap_audio + clap_text (B3)

- **What:** LAION-CLAP, HTSAT audio encoder (unfused) and RoBERTa text encoder, each with its projection, giving unit
  512-value embeddings in one space; their cosine is the prompt match (B3 judge, later B4 / A6 / C3).
  `clap_audio`: `mel` (1, 1, 1001, 64) log-mel of 10 s at 48 kHz -> `embedding`. `clap_text`: `input_ids` /
  `attention_mask` (1, 77) int32 -> `embedding`.
- **Source:** huggingface.co/laion/clap-htsat-unfused at revision `8fa0f1c6d0433df6e97c127f64b2a1d6c0dcda8a`, every file
  SHA-256-checked by `tools/ml/convert_clap.py`. Licence: Apache-2.0 (model card; `docs/THIRD_PARTY.md`). Not trained by
  us; no data of ours or anyone else's enters it.
- **Conversion:** coremltools 8.1 from torch 2.4.0 traces; ML Program, float16 weights, macOS 14. Two changes, both exact
  or within float16: HTSAT's bicubic resize of the 1001 mel frames to 1024 runs as a fixed 1024 x 1001 matrix (max
  difference from transformers 6.3e-7); the text encoder's additive attention mask is -1e4 instead of float32's minimum
  (which is -inf in float16, and 0 x -inf is NaN).
- **Front ends in the plug-in (C++):** `Source/ml/ClapFrontEnd` - ClapFeatureExtractor's log-mel ("rand_trunc" path:
  repeat-pad to 10 s, periodic Hann 1024 / hop 480, reflect-centred frames, 64 Slaney mels 50 Hz - 14 kHz, dB with a
  1e-10 floor; longer audio keeps its first 10 s instead of a random crop) and RoBERTa's byte-level BPE.
- **Parity (golden files in `Tests/fixtures/ml/clap_*.golden.json`, `VibeForgeTests B3`):** tokenizer id for id on 153
  strings (the prompt corpus + edge cases); log-mel within 0.052 dB (frame means 0.0034 dB; float32 FFT against
  float64); C++ front ends + Core ML (CPU) against transformers + PyTorch fp32: audio cosine >= 0.99998, text >= 0.9997.
- **Compute units (M4, measured):** CPU only. Audio encoder 8 ms per clip on the CPU, 11 ms on the GPU, 73 ms with the
  Neural Engine (the Swin windows fall back and shuttle data); text 7 ms CPU, 3 ms Neural Engine but a 2 s load against
  0.8 s.
- **Size:** 57 MB (audio) + 239 MB (text) compiled, plus 1.2 MB of tokenizer files: AI pack 1.2 is 300 MB.
- **Known limits:** the text encoder knows English only: Spanish prompts are judged by the parser's English description
  (`ai/PromptMatch`). CLAP hears a 2 s guard render repeated to 10 s, so it judges timbre, not a phrase.
