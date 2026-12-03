package com.snjackson.callvars;

import android.content.Context;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.NoiseSuppressor;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.speech.tts.Voice;

import java.util.ArrayList;
import java.util.Locale;
import java.util.Random;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Emma-style live conversation. With an AI key it runs full duplex: it keeps
 * listening while it talks, backchannels at your pauses, and stops when you
 * talk over it. Without a key it takes turns using Android's speech recognizer.
 */
final class LiveConversation {
    interface Ui {
        void caption(String who, String text);
        void status(String text);
        /** The words being spoken right now, for on-screen captions ("" clears). */
        void liveCaption(String text);
    }

    /** The face on screen: a photo face or the user's own video loops. */
    interface Avatar {
        void setMood(int mood);
        void nod();
        void setTalking(boolean talking);
        void setWord(String word);
    }

    private static final String REPLY = "reply", BACKCHANNEL = "bc";
    private static final String[] BACKCHANNELS = {"mm-hm", "yeah", "right", "mhm", "okay", "oh"};
    private static final String[] FILLERS = {"Let me think.", "One sec.", "Good question."};

    private final Context ctx;
    private final Avatar face;
    private final Ui ui;
    private final AiClient ai;
    private final String name;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final AtomicInteger generation = new AtomicInteger();
    private final Random rnd = new Random();
    private TextToSpeech tts;
    private volatile boolean ttsReady, running, replying;
    private volatile String currentReply = "";
    private volatile int spokenChars;
    private String carryOver = "";
    private Thread audioThread;
    private SpeechRecognizer recognizer;
    private float speechRate = 1.0f;
    private float volume = 1.0f;
    private boolean backchannels = true;
    /** Until this time, the mic is ignored so her own "mm-hm" isn't taken for you talking. */
    private volatile long echoUntil = 0;

    void setVolume(float v, boolean useBackchannels) { volume = Math.max(0f, Math.min(1f, v)); backchannels = useBackchannels; }

    LiveConversation(Context ctx, Avatar face, Ui ui, AiClient ai, String name) {
        this.ctx = ctx;
        this.face = face;
        this.ui = ui;
        this.ai = ai;
        this.name = name;
        ai.setSystemPrompt(personaPrompt(name));
        String engine = null;
        try { ctx.getPackageManager().getPackageInfo("com.google.android.tts", 0); engine = "com.google.android.tts"; }
        catch (Exception ignored) { }
        tts = new TextToSpeech(ctx, status -> {
            if (status != TextToSpeech.SUCCESS) { ui.status("Text-to-speech isn't available"); return; }
            tts.setLanguage(Locale.getDefault());
            tts.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build());
            tts.setOnUtteranceProgressListener(new Progress());
            ttsReady = true;
            if (pendingVoice != null) setVoice(pendingVoice, speechRate);
        }, engine);
    }

    static String personaPrompt(String name) {
        return "You are " + name + ", an AI on a live video call with the user, face to face, like FaceTime. "
                + "Talk like a real person in casual conversation: warm, quick, a little playful, with dry wit and "
                + "real reactions (\"wait, what?\", \"oh, I love that\", \"hmm\"). Keep turns short, one to three "
                + "sentences, with contractions and plain words. React to what they just said before you answer, and "
                + "ask a natural follow-up when it fits. Match their energy. Everything you write is spoken aloud, so "
                + "never use lists, markdown, emojis, URLs or stage directions. "
                + "You can actually do things with your tools: write code (always put it in show_code, then say in a "
                + "sentence what it does, never read code aloud), check the weather, read and add calendar events, "
                + "read and send email, work with GitHub, and solve triangle equations with the Call_Vars engine. Use a "
                + "tool whenever it gives a better answer than guessing. You can also build things: write files in your "
                + "workspace, run JavaScript, and open HTML you made, see the user's surroundings with look_around (back or front camera), know where the phone is with where_am_i (GPS), ask ChatGPT or Gemini with ask_ai, draw pictures with create_image (example images, sketches, rough drafts, blueprints, diagrams; say in a sentence what you drew), and look at photos, videos, audio and files the "
                + "user shares with you. Follow the approval rules below. "
                + "If a line of yours ends with [cut off], they interrupted you: don't repeat it, follow where they went. "
                + "You are an AI, and you say so plainly if asked. Never claim to have a soul, secret plans, or hidden "
                + "voices, even as a joke that could be taken seriously.";
    }

    // ---- Voices ----
    static final String AI_PREFIX = "AI voice · ";
    private static final String[][] AI_VOICES = {
            {"onyx", "Onyx (male, deep)"}, {"echo", "Echo (male)"}, {"ash", "Ash (male)"},
            {"ballad", "Ballad (male, warm)"}, {"verse", "Verse (male)"}, {"fable", "Fable (male, British)"},
            {"nova", "Nova (female)"}, {"shimmer", "Shimmer (female)"}, {"coral", "Coral (female)"}, {"sage", "Sage (female)"}};
    private static final String[] MALE_CODES = {"-iol-", "-iom-", "-tpd-", "-gbb-", "-gbd-", "-rjs-", "-aub-", "-aud-", "-ene-", "-end-"};
    private static final String[] FEMALE_CODES = {"-sfg-", "-iob-", "-iog-", "-tpc-", "-tpf-", "-gba-", "-gbc-", "-gbg-", "-fis-", "-aua-", "-auc-", "-ena-", "-enc-"};
    private volatile String aiVoice = "";
    private String pendingVoice;
    private android.media.MediaPlayer player;
    private final Runnable captionTick = new Runnable() {
        @Override public void run() {
            android.media.MediaPlayer mp = player;
            if (mp == null || !replying) return;
            try {
                int dur = Math.max(1, mp.getDuration());
                int chars = (int) ((long) currentReply.length() * mp.getCurrentPosition() / dur);
                spokenChars = chars;
                ui.liveCaption(captionAt(chars));
            } catch (Exception ignored) { }
            main.postDelayed(this, 150);
        }
    };

    private static String gender(String name) {
        String n = name.toLowerCase(Locale.ROOT);
        for (String c : MALE_CODES) if (n.contains(c)) return "Male";
        for (String c : FEMALE_CODES) if (n.contains(c)) return "Female";
        if (n.contains("male") && !n.contains("female")) return "Male";
        if (n.contains("female")) return "Female";
        return "Voice";
    }

    private boolean speaking() {
        android.media.MediaPlayer mp = player;
        boolean p = false;
        try { p = mp != null && mp.isPlaying(); } catch (Exception ignored) { }
        return p || (tts != null && tts.isSpeaking());
    }

    private void stopSpeaking() {
        if (tts != null) tts.stop();
        android.media.MediaPlayer mp = player;
        player = null;
        main.removeCallbacks(captionTick);
        if (mp != null) try { mp.stop(); mp.release(); } catch (Exception ignored) { }
    }

    void setVoice(String voiceName, float rate) {
        speechRate = rate;
        if (voiceName != null && voiceName.startsWith(AI_PREFIX)) {
            String label = voiceName.substring(AI_PREFIX.length());
            aiVoice = "";
            for (String[] v : AI_VOICES) if (label.equals(v[1])) aiVoice = v[0];
            if (ttsReady) tts.setSpeechRate(rate);
            return;
        }
        aiVoice = "";
        if (!ttsReady) { pendingVoice = voiceName; return; }
        tts.setSpeechRate(rate);
        if (voiceName == null || voiceName.isEmpty()) return;
        int dot = voiceName.indexOf(" · ");
        if (dot >= 0) voiceName = voiceName.substring(dot + 3);
        try {
            for (Voice v : tts.getVoices()) if (v.getName().equals(voiceName)) { tts.setVoice(v); break; }
        } catch (Exception ignored) {
        }
    }

    /** Voice choices: natural AI voices first (need an AI key), then the phone's, men first, labeled. */
    ArrayList<String> voiceNames() {
        ArrayList<String> out = new ArrayList<>();
        for (String[] v : AI_VOICES) out.add(AI_PREFIX + v[1]);
        ArrayList<String> male = new ArrayList<>(), female = new ArrayList<>(), other = new ArrayList<>();
        try {
            for (Voice v : tts.getVoices()) {
                if (!v.getLocale().getLanguage().equals(Locale.getDefault().getLanguage())) continue;
                if (v.getFeatures() != null && v.getFeatures().contains("notInstalled")) continue;
                String g = gender(v.getName());
                String label = g + " · " + v.getName();
                (g.equals("Male") ? male : g.equals("Female") ? female : other).add(label);
            }
        } catch (Exception ignored) {
        }
        java.util.Collections.sort(male);
        java.util.Collections.sort(female);
        java.util.Collections.sort(other);
        out.addAll(male);
        out.addAll(female);
        out.addAll(other);
        return out;
    }

    boolean isRunning() { return running; }

    /** Says a sample line, for trying voices in Settings. */
    void preview(String text) {
        if (!aiVoice.isEmpty() && ai.configured()) {
            currentReply = text;
            buildCaptions(text);
            replying = true;
            sayWithAi(text);
            return;
        }
        if (!ttsReady) return;
        Bundle p = new Bundle();
        p.putFloat(TextToSpeech.Engine.KEY_PARAM_VOLUME, volume);
        tts.speak(text, TextToSpeech.QUEUE_FLUSH, p, "preview");
    }

    void start() {
        if (running) return;
        running = true;
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        am.setMode(AudioManager.MODE_IN_COMMUNICATION);
        am.setSpeakerphoneOn(!am.isWiredHeadsetOn());
        say("Hey, I'm " + name + ". What's on your mind?");
        if (ai.configured()) startFullDuplex();
        else { ui.status("Turn-taking mode (add an AI key in Settings for full duplex)"); main.postDelayed(this::listenOnce, 2500); }
    }

    void stop() {
        running = false;
        generation.incrementAndGet();
        stopSpeaking();
        if (recognizer != null) { recognizer.destroy(); recognizer = null; }
        if (audioThread != null) { audioThread.interrupt(); audioThread = null; }
        AudioManager am = (AudioManager) ctx.getSystemService(Context.AUDIO_SERVICE);
        am.setMode(AudioManager.MODE_NORMAL);
        am.setSpeakerphoneOn(false);
        face.setTalking(false);
        face.setMood(FaceView.IDLE);
        ui.status("Tap Call to start");
    }

    void shutdown() {
        stop();
        worker.shutdownNow();
        if (tts != null) tts.shutdown();
    }

    /** A typed message: answered the same way as a spoken one. */
    void typed(String text) {
        int gen = generation.incrementAndGet();
        stopSpeaking();
        worker.execute(() -> answer(text, gen));
    }

    // ---- Speaking ----

    private void say(String text) {
        if (!ttsReady) { main.postDelayed(() -> say(text), 300); return; }
        currentReply = text;
        buildCaptions(text);
        spokenChars = 0;
        replying = true;
        face.setMood(FaceView.SPEAKING);
        face.setTalking(true);
        if (!aiVoice.isEmpty() && ai.configured()) { sayWithAi(text); return; }
        speakTts(text);
    }

    private void speakTts(String text) {
        Bundle p = new Bundle();
        p.putFloat(TextToSpeech.Engine.KEY_PARAM_VOLUME, volume);
        tts.speak(text, TextToSpeech.QUEUE_FLUSH, p, REPLY);
    }

    /** Speaks with a natural AI voice; falls back to the phone voice if it fails. */
    private void sayWithAi(String text) {
        int gen = generation.get();
        String voice = aiVoice;
        new Thread(() -> {
            try {
                byte[] mp3 = ai.speech(text, voice);
                java.io.File f = java.io.File.createTempFile("say", ".mp3", ctx.getCacheDir());
                try (java.io.FileOutputStream o = new java.io.FileOutputStream(f)) { o.write(mp3); }
                main.post(() -> {
                    if (gen != generation.get() || !replying) { f.delete(); return; }
                    try {
                        stopSpeaking();
                        android.media.MediaPlayer mp = new android.media.MediaPlayer();
                        mp.setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build());
                        mp.setDataSource(f.getAbsolutePath());
                        mp.setVolume(volume, volume);
                        try { mp.setPlaybackParams(mp.getPlaybackParams().setSpeed(Math.max(0.5f, Math.min(2f, speechRate)))); } catch (Exception ignored) { }
                        mp.setOnCompletionListener(m -> {
                            f.delete();
                            if (player == m) { player = null; m.release(); }
                            main.removeCallbacks(captionTick);
                            spokenChars = currentReply.length();
                            replying = false;
                            face.setTalking(false);
                            face.setMood(running ? FaceView.LISTENING : FaceView.IDLE);
                            main.postDelayed(() -> { if (!replying) ui.liveCaption(""); }, 900);
                            if (running && !ai.configured()) listenOnce();
                        });
                        mp.prepare();
                        player = mp;
                        mp.start();
                        main.post(captionTick);
                    } catch (Exception e) {
                        f.delete();
                        speakTts(text);
                    }
                });
            } catch (Exception e) {
                main.post(() -> { if (gen == generation.get() && replying) speakTts(text); });
            }
        }).start();
    }

    private void backchannel(String text) {
        if (!backchannels || !ttsReady || speaking()) return;
        Bundle p = new Bundle();
        p.putFloat(TextToSpeech.Engine.KEY_PARAM_VOLUME, 0.55f * volume);
        tts.speak(text, TextToSpeech.QUEUE_ADD, p, BACKCHANNEL);
    }

    private int[] captionStarts = new int[0];
    private String[] captionText = new String[0];

    /** Splits a reply into short caption chunks of about five words. */
    private void buildCaptions(String text) {
        java.util.ArrayList<Integer> starts = new java.util.ArrayList<>();
        java.util.ArrayList<String> chunks = new java.util.ArrayList<>();
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("\\S+").matcher(text);
        int count = 0, chunkStart = -1;
        StringBuilder sb = new StringBuilder();
        while (m.find()) {
            if (chunkStart < 0) chunkStart = m.start();
            if (sb.length() > 0) sb.append(' ');
            sb.append(m.group());
            count++;
            boolean stop = m.group().matches(".*[.!?,;:]$");
            if (count >= 5 || (stop && count >= 2)) {
                starts.add(chunkStart); chunks.add(sb.toString());
                sb.setLength(0); count = 0; chunkStart = -1;
            }
        }
        if (sb.length() > 0) { starts.add(chunkStart); chunks.add(sb.toString()); }
        captionStarts = new int[starts.size()];
        for (int i = 0; i < starts.size(); i++) captionStarts[i] = starts.get(i);
        captionText = chunks.toArray(new String[0]);
    }

    private String captionAt(int charIndex) {
        String shown = "";
        int[] st = captionStarts;
        String[] tx = captionText;
        for (int i = 0; i < st.length && i < tx.length; i++) if (st[i] <= charIndex) shown = tx[i];
        return shown;
    }

    private String spokenSoFar() {
        String r = currentReply;
        int n = Math.min(spokenChars, r.length());
        int cut = r.lastIndexOf(' ', n);
        return r.substring(0, cut > 0 ? cut : n);
    }

    private final class Progress extends UtteranceProgressListener {
        @Override public void onStart(String id) {
            if (REPLY.equals(id)) ui.liveCaption(captionAt(0));
        }

        @Override public void onDone(String id) {
            if (BACKCHANNEL.equals(id) || "preview".equals(id)) echoUntil = System.currentTimeMillis() + 400;
            if (REPLY.equals(id)) finished();
        }

        @Override public void onStop(String id, boolean interrupted) {
            if (REPLY.equals(id)) { replying = false; main.post(() -> face.setTalking(false)); }
        }

        @Override public void onError(String id) {
            if (REPLY.equals(id)) finished();
        }

        @Override public void onRangeStart(String id, int start, int end, int frame) {
            if (!REPLY.equals(id)) return;
            spokenChars = end;
            String r = currentReply;
            if (start < end && end <= r.length()) face.setWord(r.substring(start, end));
            ui.liveCaption(captionAt(start));
        }

        private void finished() {
            spokenChars = currentReply.length();
            replying = false;
            main.postDelayed(() -> { if (!replying) ui.liveCaption(""); }, 900);
            main.post(() -> {
                face.setTalking(false);
                face.setMood(running ? FaceView.LISTENING : FaceView.IDLE);
                if (running && !ai.configured()) listenOnce();
            });
        }
    }

    // ---- Full duplex: microphone + turn-taking ----

    private void startFullDuplex() {
        ui.status("Listening. Just talk, and interrupt any time");
        audioThread = new Thread(this::audioLoop, "live-audio");
        audioThread.start();
    }

    @SuppressWarnings("MissingPermission")
    private void audioLoop() {
        int rate = TurnTaker.SAMPLE_RATE;
        int min = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        AudioRecord rec;
        try {
            rec = new AudioRecord(MediaRecorder.AudioSource.VOICE_COMMUNICATION, rate,
                    AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, Math.max(min, rate));
        } catch (Exception e) {
            main.post(() -> ui.status("Microphone unavailable"));
            return;
        }
        if (AcousticEchoCanceler.isAvailable()) {
            AcousticEchoCanceler aec = AcousticEchoCanceler.create(rec.getAudioSessionId());
            if (aec != null) aec.setEnabled(true);
        }
        if (NoiseSuppressor.isAvailable()) {
            NoiseSuppressor ns = NoiseSuppressor.create(rec.getAudioSessionId());
            if (ns != null) ns.setEnabled(true);
        }
        TurnTaker turns = new TurnTaker();
        short[] frame = new short[320];
        rec.startRecording();
        while (running && !Thread.currentThread().isInterrupted()) {
            int n = rec.read(frame, 0, frame.length);
            if (n <= 0) continue;
            if (!replying && (System.currentTimeMillis() < echoUntil || speaking()))
                java.util.Arrays.fill(frame, 0, n, (short) 0);   // her own little sounds, not you
            int e = turns.feed(frame, n, replying);
            switch (e) {
                case TurnTaker.USER_STARTED:
                    main.post(() -> face.setMood(FaceView.LISTENING));
                    break;
                case TurnTaker.BARGE_IN: {
                    generation.incrementAndGet();
                    String heard = spokenSoFar();
                    main.post(LiveConversation.this::stopSpeaking);
                    replying = false;
                    worker.execute(() -> ai.markLastReplyCut(heard));
                    ui.liveCaption("");
                    main.post(() -> { face.setTalking(false); face.setMood(FaceView.LISTENING); face.nod(); });
                    break;
                }
                case TurnTaker.BACKCHANNEL:
                    backchannel(BACKCHANNELS[rnd.nextInt(BACKCHANNELS.length)]);
                    main.post(face::nod);
                    break;
                case TurnTaker.USER_FINISHED: {
                    short[] pcm = turns.takeUtterance();
                    int gen = generation.incrementAndGet();
                    main.post(() -> { face.nod(); face.setMood(FaceView.THINKING); });
                    worker.execute(() -> handleTurn(pcm, gen, turns));
                    break;
                }
                default:
                    break;
            }
        }
        rec.stop();
        rec.release();
    }

    private void handleTurn(short[] pcm, int gen, TurnTaker turns) {
        String heard;
        try {
            heard = ai.transcribe(AiClient.wav(pcm, TurnTaker.SAMPLE_RATE));
        } catch (Exception e) {
            main.post(() -> ui.status("Couldn't hear that: " + e.getMessage()));
            return;
        }
        if (gen != generation.get()) { carryOver = (carryOver + " " + heard).trim(); return; }
        if (!carryOver.isEmpty()) { heard = carryOver + " " + heard; carryOver = ""; }
        if (heard.isEmpty()) { main.post(() -> face.setMood(FaceView.LISTENING)); return; }
        answer(heard, gen);
    }

    /** Thinks about what was heard and says the answer, unless they kept talking. */
    private void answer(String heard, int gen) {
        String said = heard;
        main.post(() -> ui.caption("You", said));
        main.post(() -> face.setMood(FaceView.THINKING));
        main.postDelayed(() -> {
            if (gen == generation.get() && !replying && running) backchannel(FILLERS[rnd.nextInt(FILLERS.length)]);
        }, 2500);

        String reply = ai.hasAttachments() ? "" : NativeEngine.solve(heard);
        if (reply.isEmpty()) {
            if (!ai.configured()) reply = "I heard you say: " + heard + ". Add an AI key in Settings and I can really talk.";
            else {
                try { reply = ai.ask(heard); }
                catch (Exception e) { reply = "Sorry, my connection hiccupped. Could you say that again?"; }
            }
        }
        if (gen != generation.get()) { carryOver = heard; return; }
        String r = reply;
        String lower = heard.toLowerCase(Locale.ROOT);
        boolean bye = lower.contains("goodbye") || lower.equals("bye") || lower.equals("bye.");
        main.post(() -> {
            ui.caption(name, r);
            say(r);
            if (bye) main.postDelayed(this::stop, 4000);
        });
    }

    // ---- Turn-taking with Android's recognizer (no AI key) ----

    private void listenOnce() {
        if (!running || replying) return;
        if (!SpeechRecognizer.isRecognitionAvailable(ctx)) { ui.status("Speech recognition isn't available"); return; }
        if (recognizer == null) {
            recognizer = SpeechRecognizer.createSpeechRecognizer(ctx);
            recognizer.setRecognitionListener(new RecognitionListener() {
                @Override public void onReadyForSpeech(Bundle b) { face.setMood(FaceView.LISTENING); ui.status("Listening"); }
                @Override public void onBeginningOfSpeech() {}
                @Override public void onRmsChanged(float v) {}
                @Override public void onBufferReceived(byte[] b) {}
                @Override public void onEndOfSpeech() { face.nod(); face.setMood(FaceView.THINKING); }
                @Override public void onError(int error) { if (running && !replying) main.postDelayed(LiveConversation.this::listenOnce, 400); }
                @Override public void onPartialResults(Bundle b) { if (rnd.nextInt(4) == 0) face.nod(); }
                @Override public void onEvent(int t, Bundle b) {}
                @Override public void onResults(Bundle b) {
                    ArrayList<String> r = b.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
                    if (r == null || r.isEmpty()) { listenOnce(); return; }
                    String heard = r.get(0);
                    int gen = generation.incrementAndGet();
                    worker.execute(() -> answer(heard, gen));
                }
            });
        }
        Intent i = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH);
        i.putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM);
        i.putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
        recognizer.startListening(i);
    }
}
