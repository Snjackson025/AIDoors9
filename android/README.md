# Call_Vars AI14 for Android

A FaceTime-style live call with an Emma-style AI:

- **Live face**: record two 10-second clips of yourself in the app (Face > listening clip, talking clip). The app loops
  them and switches to the talking clip while the AI speaks. Or use a photo, which breathes, blinks, nods and lip-syncs.
- **Real conversation**: listens while it talks, says "mm-hm" at your pauses, stops when you cut in, bold live captions.
- **Skills** (needs an AI key in Settings): writes code (shown on screen and saved), weather (Open-Meteo, your
  location), your phone's calendars (synced Google Calendar included), email (IMAP/SMTP with an app password),
  GitHub (personal access token), and the Call_Vars equation engine (same C++ code, via JNI).
- **Brain**: knows you and your projects, learns your GitHub repos, remembers facts from every call (edit them under Brain).
- **Settings** (full screen): voice, speed, her volume, call and media volume, permission switches with Allow buttons, what she may do on her own, AI service, accounts, her workspace.
- **+**: share a photo, video (frames + transcribed audio), audio (transcribed), or file with her.
- **Code workspace**: she writes files, runs JavaScript to test them, and opens HTML she builds full screen.
- It asks before sending email, adding events, filing issues or committing files.

Build: `gradle -p android assembleDebug`, or the **Android APK** workflow, which publishes `AIDoors9.apk`
at the `android-latest` release.
