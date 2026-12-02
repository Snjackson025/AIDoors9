# AIDoors9 workflow

## Program

`DoorsAI9.cpp` is the program: the AIDoors Hardened Core — a work-stealing
thread pool, lock-free particle-swarm optimizer (PSO) in 7 dimensions, an
atomic stigmergy field, Doors, and a Nexus with a CLI (`create`, `destroy`,
`list`, `bifurcate`, `quit`). It needs `Vector7D.h` and C++17.

The repo's older split headers (`Door.h`, `PSOEngine.h`, `ThreadPool.h`,
`WorkStealingQueue.h`, `AtomicStigmergyField.h`, `Padded.h`) and their
empty `.cpp` files remain in the repo but are not used by the program.
`AIDoors9.vcxproj` sets `<LanguageStandard>stdcpp17</LanguageStandard>`
in all four configurations, because the program uses C++17
(`std::optional`, `std::clamp`, structured bindings).

## The Doorkeeper — the AIDoors9 character

Type `talk` at the main prompt to speak with the Doorkeeper, the
conversational character inside `DoorsAI9.cpp` (class
`DoorCharacter`, before `main()`). It holds a typed conversation,
remembers the user across runs in
`aidoors9_character_memory.txt` (name and facts — `my name is ...`,
`remember ...`, `what do you remember`, `forget ...`, `forget
all`), answers from bundled knowledge about the Doors, the swarm,
the stigmergy field, 7D, and Saul's other projects, holds opinions
with reasons (it argues PSO over gradient descent on this
landscape, and against bigger swarms and more doors past the core
count), answers the real local time, and never guesses — anything
it does not know gets exactly "I do not know that yet. I will not
guess."

Real actions from chat, on the Nexus's real features:

- `list` — prints the live door status table and the live door count.
- `create <id> [swarm]` — starts a real Door.
- `destroy <id>` — stops a real Door (and says so honestly when the
  door does not exist).
- `bifurcate <id> <newid>` — copies a real Door.
- `how many doors` — the live door count.

Honest limits, stated in chat: no microphone, camera, or speaker,
and no network, so no live news or weather — FoxMail and
Call_VarsAI14 are the projects with live data. Say `bye` to leave
the chat; the Doors keep running.

## Local check

```sh
sh scripts/aidoors9-check.sh
```

Builds all `.cpp` files with `g++ -std=c++17 -Wall -Wextra`, then runs a
scripted session (`create`, `list`, `bifurcate`, `destroy`, `quit`) and
requires the banner, `ACTIVE DOORS`, and both door names in the output.
It then runs two scripted `talk` sessions with the Doorkeeper — the
first remembers a name and a fact, the second recalls them (proving
memory across runs), checks the real local time, creates a door from
chat, counts it, asks an opinion question and an unknowable question,
then forgets the fact. 11 character checks in all. Exits non-zero on
any failure.

## GitHub Actions

`.github/workflows/build-and-test.yml` builds the solution with MSBuild
(Debug x64) and runs the same smoke test against `x64\Debug\AIDoors9.exe`.
It fails if the build fails, the exe is missing, the exit code is non-zero,
or the expected output is missing. Muse cannot push workflow files, so the
file is added or replaced through the GitHub web UI.
