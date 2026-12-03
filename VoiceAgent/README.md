# VoiceAgent

Two-way audio, spoken responses, and chat with other agents and AI services,
in one header (`VoiceAgent.h`).

## Run it

```
<program>.exe --agent Alpha --listen 5050
<program>.exe --agent Beta --connect 127.0.0.1:5050
<program>.exe --agent Emma --live
<program>.exe --agent-selftest
```

Without these flags the program runs exactly as before.

| Command | What it does |
| --- | --- |
| `<text>` | send a message to every connected agent |
| `@Name <text>` | address one agent (it answers when `/auto on`) |
| `/ai <text>` | ask the AI service; the answer is spoken and shared |
| `/talk` | speak a phrase; it's sent as a message |
| `/ask` | speak a question; hear the agent's spoken answer |
| `/voice` | start or stop the live two-way voice line |
| `/live` | face-to-face conversation (below) |
| `/auto on\|off`, `/speak on\|off` | auto-answer, read messages aloud |
| `/connect host:port`, `/peers`, `/quit` | |

## Live conversation (`--live` or `/live`)

A face-to-face conversation in the style of Nuance Labs' Emma:

- **Full duplex** — it keeps listening while it talks.
- **Backchannels** — while you talk it nods and says "mm-hm", "right", "yeah" at your natural pauses.
- **Barge-in** — start talking over it and it stops mid-sentence, remembers what you actually heard, and follows your lead.
- **Natural turn-taking** — it answers when you pause (about 0.65 s), ignores coughs, and fills a slow answer with "hmm".
- **Animated face** — a window shows a face that breathes, blinks, nods, glances up while thinking, and lip-syncs to its own voice. Put a headshot at `VoiceAgent/face.jpg` (or set `VOICE_AGENT_FACE`), with `face.ini` beside it marking the eyes, mouth and chin as fractions of the photo's size. With no photo it draws a simple face.
- Press Enter, or say "goodbye", to end.

Tips: headphones keep its voice out of the mic. `VOICE_AGENT_VOICE=David` (or any installed
Windows voice name) picks the voice. Speech-to-text uses the AI service's `/audio/transcriptions`
endpoint (Whisper) when `CALLVARS_AI_KEY` is set (`CALLVARS_STT_URL`, `CALLVARS_STT_MODEL` to override),
and Windows speech recognition otherwise.

## AI service

Set these before starting (any OpenAI-compatible endpoint works, including
a local Ollama at `http://localhost:11434/v1/chat/completions`):

```
set CALLVARS_AI_KEY=your-key
set CALLVARS_AI_URL=https://api.openai.com/v1/chat/completions   (optional)
set CALLVARS_AI_MODEL=gpt-4o-mini                                (optional)
```

## How it's wired in

In the file with `main()`:

```cpp
#define VOICE_AGENT_IMPLEMENTATION
#include "VoiceAgent/VoiceAgent.h"

int main(int argc, char** argv) {
    { int va = voice_agent::Main(argc, argv); if (va >= 0) return va; }
    ...
}
```

To let other agents ask this program to do its own work, pass a responder:
`voice_agent::Main(argc, argv, [](const std::string& msg) { return std::string(); })`
(return a non-empty answer to handle a message, empty to fall back to the AI service).

Audio and speech use Windows' built-in APIs (winmm, SAPI); other platforms
build and chat but run audio and speech as silent stubs.
