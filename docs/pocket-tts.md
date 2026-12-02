# Pocket TTS

Pocket TTS is an optional speech engine for Windows and Linux. System speech
remains the default. Gaze Grid runs a separate Pocket process and plays its audio
through Qt Multimedia. No cloud speech service is used.

## Setup

1. Obtain the **standalone Rust Pocket TTS runtime** from the
   [v4.0.1 release](https://github.com/kyutai-labs/pocket-tts/releases/tag/v4.0.1)
   (standalone binary version 3.3.0). Its Windows executable's service options
   were checked during integration; other releases need the same command contract.
   Choose a binary compatible with your operating system and CPU. Upstream's
   normal x86 builds require AVX2; its `v2` builds support older CPUs.
2. Obtain a compatible model configuration (`.yaml`), its weights and tokenizer,
   and an exported Pocket voice (`.safetensors`). Follow the model and voice
   providers' download conditions and keep their attribution. Voice states must
   match the model architecture; voices exported for another model may not load.
3. Use local paths for every asset referenced by the YAML configuration. Relative
   paths resolve from the configuration's folder. Do not depend on the runtime's
   automatic downloads for offline use.
4. In **Settings → Typing & speech → Speech**, select **Pocket TTS** under
   **Engine**. Choose the executable under **Runtime** and the YAML configuration
   under **Model**.
5. Select **Add voice**, choose a `.safetensors` file, and select **Preview**.
   Import checks the tensor container and Pocket state keys; Preview verifies that
   the runtime can load the voice with the selected model and produce audio.
6. Select **Save preferences**. Verify Preview
   again with networking disabled.

This integration does not bundle a Pocket runtime, model, or voices. The Python
CLI is not the tested service contract. Model access may require accepting
conditions at the provider before downloading. See the
[model card](https://huggingface.co/kyutai/pocket-tts) and
[voice licenses](https://huggingface.co/kyutai/tts-voices).

## Additional voices

**Add voice** copies the file into `pocket-voices` in Gaze Grid's configuration
directory. Moving or deleting the original file does not affect the imported
copy. Imports with matching filenames are stored separately. Choose an imported
voice in **Voice**, use **Preview**, enter a **Voice name** and select **Rename**,
or use **Remove** to delete the managed copy. Removing a voice does not delete
the original file. The online catalogue and creating voices from recordings are
not included.

Piper ONNX voices and arbitrary model-weight safetensors files are not supported.
The importer accepts Pocket voice states up to 128 MiB. Imported files are checked
for readable headers, bounded tensor shapes and offsets, and the first layer's
cache and offset keys. The runtime checks the remaining architecture constraints.

## Playback and failures

The helper retains its model and selected voice after successful playback.
Changing the model, runtime, or voice restarts it on the next request. Stop clears
queued audio, rejects stale responses, and kills active synthesis. The next request
after Stop reloads the helper; this favors reliable cancellation over warm-start
latency. Switching back to System also stops Pocket playback.

Startup has a two-minute limit; stalled HTTP requests have a 60-second inactivity
limit. Helper failures are reported in the existing action status. Gaze Grid does
not silently switch engines when Pocket fails. Check Runtime, Model, Voice, and
your audio output, then retry. The helper is unavailable in sign-in mode.

## Development

Install Qt Multimedia alongside the existing Qt modules. The integration uses
`QProcess`, Qt Network with proxies disabled, and `QAudioSink`. It launches:

```text
pocket-tts serve --host 127.0.0.1 --port <port> --config <local.yaml> --default-voice <managed.safetensors>
```

It waits for the standalone runtime's listener announcement, checks `GET /health`,
then sends URL-encoded `text` to `POST /tts`. Audio follows the standalone runtime's
44-byte streaming WAV header: mono PCM, signed 16-bit little endian. Playback
honors the header's sample rate; the declared stream length is a placeholder.
Network and application buffers are bounded. The model process is launched without
a console window by Qt on Windows.

`pocket-speech-tests` uses a local fake service for lifecycle and protocol checks.
It needs no model or audio device. Actual synthesis quality, older CPU performance,
audio-device changes, and offline model completeness require hardware acceptance
with the exact runtime and assets intended for distribution. Pin and record those
versions and their licenses before bundling them in a release.
