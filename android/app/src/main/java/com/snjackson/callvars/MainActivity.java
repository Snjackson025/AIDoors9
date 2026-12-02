package com.snjackson.callvars;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.provider.MediaStore;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/** A FaceTime-style call with the AI: its face full screen, you in the corner, captions, and controls. */
public class MainActivity extends Activity implements LiveConversation.Ui, LiveConversation.Avatar, Tools.CodeSink {
    private static final int PICK_PHOTO = 1, PERMS = 2, CLIP_LISTEN = 3, CLIP_TALK = 4,
            ADD_IMAGE = 5, ADD_VIDEO = 6, ADD_AUDIO = 7, ADD_FILE = 8, PERMS_SETTINGS = 9;

    private SharedPreferences prefs;
    private FaceView photoFace;
    private FaceVideoView videoFace;
    private boolean useVideo;
    private SelfView self;
    private TextView nameLabel, status, caption, youSaid;
    private LinearLayout typeRow;
    private FrameLayout codePanel;
    private TextView codeText, codeTitle;
    private Button callButton;
    private final AiClient ai = new AiClient();
    private Tools tools;
    private Brain brain;
    private int callStartIndex;
    private final java.util.concurrent.ExecutorService learner = java.util.concurrent.Executors.newSingleThreadExecutor();
    private LiveConversation live;
    private EditText input;
    private android.webkit.WebView jsView;
    private FrameLayout previewPanel;
    private android.webkit.WebView previewView;
    private Runnable refreshPermissions;
    private final StringBuilder transcript = new StringBuilder();

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setStatusBarColor(Color.BLACK);
        prefs = getSharedPreferences("callvars", MODE_PRIVATE);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);

        photoFace = new FaceView(this);
        root.addView(photoFace, new FrameLayout.LayoutParams(-1, -1));
        videoFace = new FaceVideoView(this);
        root.addView(videoFace, new FrameLayout.LayoutParams(-1, -1));

        // Top bar: name and status.
        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.VERTICAL);
        top.setPadding(dp(18), dp(14), dp(18), dp(24));
        top.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xAA000000, 0x00000000}));
        nameLabel = text(22, true);
        status = text(14, false);
        status.setAlpha(0.85f);
        top.addView(nameLabel);
        top.addView(status);
        root.addView(top, new FrameLayout.LayoutParams(-1, -2, Gravity.TOP));

        // You, in the corner.
        self = new SelfView(this);
        FrameLayout.LayoutParams sp = new FrameLayout.LayoutParams(dp(104), dp(150), Gravity.TOP | Gravity.END);
        sp.setMargins(0, dp(84), dp(14), 0);
        root.addView(self, sp);
        self.setElevation(dp(6));

        // Bottom: captions, typing row, controls.
        LinearLayout bottom = new LinearLayout(this);
        bottom.setOrientation(LinearLayout.VERTICAL);
        bottom.setGravity(Gravity.CENTER_HORIZONTAL);
        bottom.setPadding(dp(16), dp(40), dp(16), dp(18));
        bottom.setBackground(new GradientDrawable(GradientDrawable.Orientation.BOTTOM_TOP,
                new int[]{0xCC000000, 0x00000000}));

        youSaid = text(14, false);
        youSaid.setGravity(Gravity.CENTER);
        youSaid.setAlpha(0.8f);
        bottom.addView(youSaid);

        caption = text(25, true);
        caption.setGravity(Gravity.CENTER);
        caption.setAllCaps(true);
        caption.setShadowLayer(dp(4), 0, dp(1), Color.BLACK);
        caption.setPadding(0, dp(6), 0, dp(14));
        bottom.addView(caption);

        typeRow = new LinearLayout(this);
        typeRow.setVisibility(View.GONE);
        input = new EditText(this);
        input.setHint("Message " + prefs.getString("name", "Emma"));
        input.setTextColor(Color.WHITE);
        input.setHintTextColor(0x99FFFFFF);
        input.setSingleLine(true);
        typeRow.addView(input, new LinearLayout.LayoutParams(0, -2, 1f));
        Button send = pill("Send", 0xFF2D7FF9);
        send.setOnClickListener(v -> {
            String t = input.getText().toString().trim();
            if (t.isEmpty()) return;
            input.setText("");
            live.typed(t);
        });
        typeRow.addView(send);
        bottom.addView(typeRow, new LinearLayout.LayoutParams(-1, -2));

        LinearLayout controls = new LinearLayout(this);
        controls.setGravity(Gravity.CENTER);
        controls.setPadding(0, dp(8), 0, 0);
        controls.addView(round("Chat", 0x55FFFFFF, v -> showChat()));
        controls.addView(round("+", 0x55FFFFFF, v -> addMenu()));
        controls.addView(round("Face", 0x55FFFFFF, v -> faceMenu()));
        callButton = round("Call", 0xFF34C759, v -> toggle());
        controls.addView(callButton);
        controls.addView(round("Brain", 0x55FFFFFF, v -> brainDialog()));
        controls.addView(round("Set", 0x55FFFFFF, v -> settings()));
        bottom.addView(controls);
        root.addView(bottom, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));

        // Code panel, shown when the AI writes code.
        codePanel = new FrameLayout(this);
        codePanel.setVisibility(View.GONE);
        codePanel.setBackgroundColor(0xF0101418);
        LinearLayout cp = new LinearLayout(this);
        cp.setOrientation(LinearLayout.VERTICAL);
        cp.setPadding(dp(14), dp(14), dp(14), dp(14));
        LinearLayout head = new LinearLayout(this);
        head.setGravity(Gravity.CENTER_VERTICAL);
        codeTitle = text(16, true);
        head.addView(codeTitle, new LinearLayout.LayoutParams(0, -2, 1f));
        Button copy = pill("Copy", 0xFF2D7FF9);
        copy.setOnClickListener(v -> {
            ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            cm.setPrimaryClip(ClipData.newPlainText("code", codeText.getText()));
            status("Code copied");
        });
        head.addView(copy);
        Button close = pill("Close", 0xFF555555);
        close.setOnClickListener(v -> codePanel.setVisibility(View.GONE));
        head.addView(close);
        cp.addView(head);
        codeText = new TextView(this);
        codeText.setTypeface(Typeface.MONOSPACE);
        codeText.setTextColor(0xFFE6EDF3);
        codeText.setTextSize(12);
        codeText.setTextIsSelectable(true);
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.addView(codeText);
        ScrollView vs = new ScrollView(this);
        vs.addView(hs);
        cp.addView(vs, new LinearLayout.LayoutParams(-1, 0, 1f));
        codePanel.addView(cp);
        FrameLayout.LayoutParams cpp = new FrameLayout.LayoutParams(-1, -1);
        cpp.setMargins(dp(10), dp(80), dp(10), dp(200));
        root.addView(codePanel, cpp);

        previewPanel = new FrameLayout(this);
        previewPanel.setVisibility(View.GONE);
        previewPanel.setBackgroundColor(Color.WHITE);
        previewView = new android.webkit.WebView(this);
        previewView.getSettings().setJavaScriptEnabled(true);
        previewView.getSettings().setAllowFileAccess(true);
        previewPanel.addView(previewView, new FrameLayout.LayoutParams(-1, -1));
        Button closePreview = pill("Close", 0xCC000000);
        closePreview.setOnClickListener(v -> previewPanel.setVisibility(View.GONE));
        FrameLayout.LayoutParams cpl = new FrameLayout.LayoutParams(-2, dp(40), Gravity.TOP | Gravity.END);
        cpl.setMargins(0, dp(10), dp(10), 0);
        previewPanel.addView(closePreview, cpl);
        root.addView(previewPanel, new FrameLayout.LayoutParams(-1, -1));

        setContentView(root);

        tools = new Tools(this, prefs, this);
        brain = new Brain(this);
        tools.brain = brain;
        ai.tools = tools;
        ai.brain = brain;
        ai.notice = name -> status(toolStatus(name));
        loadSettings();
        loadFace();
        newConversation();
        applyAudioSettings();
        status("Tap Call to start");
        learnGitHub(false);
    }

    private void learnGitHub(boolean force) {
        if (prefs.getString("github_token", "").trim().isEmpty()) {
            if (force) status("Add a GitHub token in Set first");
            return;
        }
        if (!force && !brain.githubStale()) return;
        if (force) status("Learning from GitHub...");
        learner.execute(() -> {
            String r = brain.learnFromGitHub(tools);
            if (force) status(r);
        });
    }

    private void brainDialog() {
        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(dp(20), dp(8), dp(20), 0);
        TextView hint = new TextView(this);
        hint.setText("What " + prefs.getString("name", "Emma") + " remembers about you, one fact per line. Edit, add or delete lines. "
                + "She also learns from every call, and from your GitHub when a token is set.");
        form.addView(hint);
        EditText facts = new EditText(this);
        facts.setText(String.join("\n", brain.facts()));
        facts.setMinLines(6);
        facts.setGravity(Gravity.TOP);
        facts.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        form.addView(facts);
        TextView gh = new TextView(this);
        String g = brain.githubSummary();
        gh.setText(g.isEmpty() ? "GitHub: not learned yet." : "GitHub: knows " + g.split("\n").length + " repos.");
        gh.setPadding(0, dp(8), 0, 0);
        form.addView(gh);
        ScrollView sv = new ScrollView(this);
        sv.addView(form);
        new AlertDialog.Builder(this)
                .setTitle("Brain")
                .setView(sv)
                .setPositiveButton("Save", (d, w) -> {
                    brain.replaceFacts(java.util.Arrays.asList(facts.getText().toString().split("\n")));
                    status("Memory saved");
                })
                .setNeutralButton("Learn GitHub", (d, w) -> learnGitHub(true))
                .setNegativeButton("Conversation", (d, w) -> showChat())
                .show();
    }

    private void newConversation() {
        String name = prefs.getString("name", "Emma");
        nameLabel.setText(name);
        live = new LiveConversation(this, this, this, ai, name);
    }

    private static String toolStatus(String tool) {
        switch (tool) {
            case "get_weather": return "Checking the weather...";
            case "list_calendar_events": case "create_calendar_event": return "Looking at your calendar...";
            case "list_emails": case "send_email": return "Checking your email...";
            case "github": return "On GitHub...";
            case "show_code": return "Writing code...";
            case "call_vars_solve": return "Solving with Call_Vars...";
            case "write_file": case "read_file": case "list_files": case "delete_file": return "Working on code...";
            case "run_javascript": return "Running code...";
            case "preview_html": return "Opening what I built...";
            case "remember": return "Remembering that...";
            default: return "Working...";
        }
    }

    // ---------- Small UI helpers ----------

    private int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density + 0.5f); }

    private TextView text(int sp, boolean bold) {
        TextView t = new TextView(this);
        t.setTextColor(Color.WHITE);
        t.setTextSize(sp);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    private Button pill(String label, int color) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(20));
        b.setBackground(g);
        b.setPadding(dp(14), 0, dp(14), 0);
        return b;
    }

    private Button round(String label, int color, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(Color.WHITE);
        b.setTextSize(12);
        b.setPadding(0, 0, 0, 0);
        b.setSingleLine(true);
        b.setAllCaps(false);
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(color);
        b.setBackground(g);
        b.setOnClickListener(l);
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(dp(52), dp(52));
        p.setMargins(dp(4), 0, dp(4), 0);
        b.setLayoutParams(p);
        return b;
    }

    private void setRoundColor(Button b, int color) {
        GradientDrawable g = new GradientDrawable();
        g.setShape(GradientDrawable.OVAL);
        g.setColor(color);
        b.setBackground(g);
    }

    // ---------- Settings ----------

    private void loadSettings() {
        ai.key = prefs.getString("key", "");
        ai.chatUrl = prefs.getString("url", "https://api.openai.com/v1/chat/completions");
        ai.model = prefs.getString("model", "gpt-4o-mini");
    }

    private void applyAudioSettings() {
        if (live != null) live.setVolume(prefs.getInt("volume", 100) / 100f, prefs.getBoolean("backchannels", true));
        setVolumeControlStream(android.media.AudioManager.STREAM_VOICE_CALL);
    }

    private void openAppSettings() {
        Intent i = new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:" + getPackageName()));
        startActivity(i);
    }

    private static final String[][] PERMISSION_GROUPS = {
            {"Microphone", "To hear you on calls", Manifest.permission.RECORD_AUDIO},
            {"Camera", "Your picture-in-picture and recording face clips", Manifest.permission.CAMERA},
            {"Location", "Weather where you are", Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_FINE_LOCATION},
            {"Calendar", "Read and add events", Manifest.permission.READ_CALENDAR, Manifest.permission.WRITE_CALENDAR},
            {"Photos and videos", "Share pictures and videos with her", "android.permission.READ_MEDIA_IMAGES", "android.permission.READ_MEDIA_VIDEO"},
            {"Music and audio", "Share audio files with her", "android.permission.READ_MEDIA_AUDIO"},
            {"Notifications", "Let her alert you", "android.permission.POST_NOTIFICATIONS"},
    };

    private String[] groupPerms(String[] g) {
        List<String> out = new ArrayList<>();
        for (int i = 2; i < g.length; i++) {
            String p = g[i];
            if (p.startsWith("android.permission.READ_MEDIA") || p.equals("android.permission.POST_NOTIFICATIONS")) {
                if (android.os.Build.VERSION.SDK_INT < 33) {
                    if (p.startsWith("android.permission.READ_MEDIA") && !out.contains(Manifest.permission.READ_EXTERNAL_STORAGE))
                        out.add(Manifest.permission.READ_EXTERNAL_STORAGE);
                    continue;
                }
            }
            out.add(p);
        }
        return out.toArray(new String[0]);
    }

    private boolean granted(String[] perms) {
        for (String p : perms) if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    private TextView header(LinearLayout form, String title) {
        TextView h = new TextView(this);
        h.setText(title);
        h.setTextSize(13);
        h.setAllCaps(true);
        h.setTypeface(Typeface.DEFAULT_BOLD);
        h.setTextColor(0xFF2D7FF9);
        h.setPadding(0, dp(22), 0, dp(6));
        form.addView(h);
        return h;
    }

    private TextView note(LinearLayout form, String text) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(12);
        t.setTextColor(0xFF666666);
        form.addView(t);
        return t;
    }

    private android.widget.SeekBar slider(LinearLayout form, String label, int max, int value, java.util.function.IntFunction<String> show,
                                          java.util.function.IntConsumer onChange) {
        TextView l = new TextView(this);
        l.setTextColor(0xFF222222);
        l.setText(label + ": " + show.apply(value));
        form.addView(l);
        android.widget.SeekBar sb = new android.widget.SeekBar(this);
        sb.setMax(max);
        sb.setProgress(value);
        sb.setOnSeekBarChangeListener(new android.widget.SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(android.widget.SeekBar b, int v, boolean user) {
                l.setText(label + ": " + show.apply(v));
                if (user && onChange != null) onChange.accept(v);
            }
            @Override public void onStartTrackingTouch(android.widget.SeekBar b) {}
            @Override public void onStopTrackingTouch(android.widget.SeekBar b) {}
        });
        form.addView(sb);
        return sb;
    }

    private android.widget.Switch toggleRow(LinearLayout form, String label, boolean on) {
        android.widget.Switch sw = new android.widget.Switch(this);
        sw.setText(label);
        sw.setTextColor(0xFF222222);
        sw.setChecked(on);
        sw.setPadding(0, dp(8), 0, dp(8));
        form.addView(sw);
        return sw;
    }

    /** Full-screen settings: persona and voice, volume, permissions, agency, AI, accounts, files. */
    private void settings() {
        android.app.Dialog dlg = new android.app.Dialog(this, android.R.style.Theme_Material_Light_NoActionBar);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(0xFFF4F5F7);

        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(12), dp(10), dp(12), dp(10));
        bar.setBackgroundColor(Color.WHITE);
        Button cancel = pill("Cancel", 0xFF8E8E93);
        bar.addView(cancel);
        TextView title = new TextView(this);
        title.setText("Settings");
        title.setTextSize(19);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(0xFF111111);
        title.setGravity(Gravity.CENTER);
        bar.addView(title, new LinearLayout.LayoutParams(0, -2, 1f));
        Button save = pill("Save", 0xFF2D7FF9);
        bar.addView(save);
        page.addView(bar);

        LinearLayout form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        form.setPadding(dp(20), 0, dp(20), dp(40));
        ScrollView sv = new ScrollView(this);
        sv.addView(form);
        page.addView(sv, new LinearLayout.LayoutParams(-1, 0, 1f));

        // Persona and voice
        header(form, "Voice and name");
        EditText name = field(form, "Name", prefs.getString("name", "Emma"), false);
        TextView vl = new TextView(this);
        vl.setText("Voice");
        vl.setTextColor(0xFF222222);
        form.addView(vl);
        Spinner voice = new Spinner(this);
        ArrayList<String> voices = live.voiceNames();
        voices.add(0, "(phone default)");
        voice.setAdapter(new ArrayAdapter<>(this, android.R.layout.simple_spinner_dropdown_item, voices));
        int sel = voices.indexOf(prefs.getString("voice", ""));
        if (sel > 0) voice.setSelection(sel);
        form.addView(voice);
        note(form, "AI voices sound most natural and need your AI key. Male voices are listed first.");
        int[] rate = {Math.round(prefs.getFloat("rate", 1.0f) * 10)};
        slider(form, "Speaking speed", 15, rate[0] - 5, v -> String.format(java.util.Locale.US, "%.1fx", (v + 5) / 10f), v -> rate[0] = v + 5);
        android.widget.Switch bc = toggleRow(form, "Little reactions while you talk (mm-hm, yeah)", prefs.getBoolean("backchannels", true));
        Button test = pill("Test the voice", 0xFF34C759);
        form.addView(test);

        // Volume
        header(form, "Volume");
        int[] vol = {prefs.getInt("volume", 100)};
        slider(form, "Voice volume", 100, vol[0], v -> v + "%", v -> vol[0] = v);
        android.media.AudioManager am = (android.media.AudioManager) getSystemService(AUDIO_SERVICE);
        int callMax = am.getStreamMaxVolume(android.media.AudioManager.STREAM_VOICE_CALL);
        slider(form, "Call volume (phone)", callMax, am.getStreamVolume(android.media.AudioManager.STREAM_VOICE_CALL),
                v -> Math.round(100f * v / Math.max(1, callMax)) + "%",
                v -> am.setStreamVolume(android.media.AudioManager.STREAM_VOICE_CALL, v, 0));
        int mediaMax = am.getStreamMaxVolume(android.media.AudioManager.STREAM_MUSIC);
        slider(form, "Media volume (videos, previews)", mediaMax, am.getStreamVolume(android.media.AudioManager.STREAM_MUSIC),
                v -> Math.round(100f * v / Math.max(1, mediaMax)) + "%",
                v -> am.setStreamVolume(android.media.AudioManager.STREAM_MUSIC, v, 0));
        test.setOnClickListener(v -> {
            prefs.edit().putInt("volume", vol[0]).putBoolean("backchannels", bc.isChecked()).apply();
            applyAudioSettings();
            String vn = voice.getSelectedItemPosition() > 0 ? (String) voice.getSelectedItem() : "";
            live.setVoice(vn, rate[0] / 10f);
            live.preview("Hi, I'm " + name.getText().toString().trim() + ". This is how I sound.");
        });

        // Permissions
        header(form, "Permissions");
        LinearLayout permRows = new LinearLayout(this);
        permRows.setOrientation(LinearLayout.VERTICAL);
        form.addView(permRows);
        refreshPermissions = () -> runOnUiThread(() -> {
            permRows.removeAllViews();
            for (String[] g : PERMISSION_GROUPS) {
                String[] perms = groupPerms(g);
                if (perms.length == 0) continue;
                LinearLayout row = new LinearLayout(this);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setPadding(0, dp(6), 0, dp(6));
                LinearLayout txt = new LinearLayout(this);
                txt.setOrientation(LinearLayout.VERTICAL);
                TextView t = new TextView(this);
                t.setText(g[0]);
                t.setTextColor(0xFF111111);
                t.setTextSize(15);
                txt.addView(t);
                TextView d = new TextView(this);
                d.setText(g[1]);
                d.setTextSize(12);
                d.setTextColor(0xFF777777);
                txt.addView(d);
                row.addView(txt, new LinearLayout.LayoutParams(0, -2, 1f));
                boolean ok = granted(perms);
                Button b = pill(ok ? "Allowed" : "Allow", ok ? 0xFF34C759 : 0xFF2D7FF9);
                b.setEnabled(!ok);
                b.setOnClickListener(v -> requestPermissions(perms, PERMS_SETTINGS));
                row.addView(b, new LinearLayout.LayoutParams(-2, dp(38)));
                permRows.addView(row);
            }
        });
        refreshPermissions.run();
        Button appSettings = pill("Open Android app settings", 0xFF8E8E93);
        appSettings.setOnClickListener(v -> openAppSettings());
        form.addView(appSettings);

        // Agency
        header(form, "What the AI can do on its own");
        note(form, "Off means she tells you what she'll do and waits for your yes.");
        android.widget.Switch runCode = toggleRow(form, "Write and run code in her workspace", prefs.getBoolean("allow_run_code", true));
        android.widget.Switch autoCal = toggleRow(form, "Add calendar events without asking", prefs.getBoolean("auto_calendar", false));
        android.widget.Switch autoMail = toggleRow(form, "Send email without asking", prefs.getBoolean("auto_email", false));
        android.widget.Switch autoGh = toggleRow(form, "Commit to GitHub and file issues without asking", prefs.getBoolean("auto_github", false));

        // AI
        header(form, "AI service");
        EditText key = field(form, "API key (OpenAI-compatible)", prefs.getString("key", ""), true);
        EditText url = field(form, "Chat URL", prefs.getString("url", "https://api.openai.com/v1/chat/completions"), false);
        EditText model = field(form, "Model (a vision model like gpt-4o-mini can see photos)", prefs.getString("model", "gpt-4o-mini"), false);

        // Accounts
        header(form, "Accounts");
        EditText gem = field(form, "Gemini API key (optional, lets her ask Gemini)", prefs.getString("gemini_key", ""), true);
        EditText gh = field(form, "GitHub token", prefs.getString("github_token", ""), true);
        EditText mailUser = field(form, "Email address", prefs.getString("mail_user", ""), false);
        EditText mailPass = field(form, "Email app password (Gmail: Google Account > Security > App passwords)", prefs.getString("mail_pass", ""), true);
        EditText mailHost = field(form, "Email provider domain", prefs.getString("mail_host", "gmail.com"), false);

        // Files
        header(form, "Workspace");
        TextView files = note(form, "");
        Runnable countFiles = () -> {
            int[] n = {0};
            long[] bytes = {0};
            countTree(tools.workspace(), n, bytes);
            files.setText(n[0] + " files, " + (bytes[0] / 1024) + " KB: code it wrote and media you shared.");
        };
        countFiles.run();
        LinearLayout fileButtons = new LinearLayout(this);
        Button seeFiles = pill("See files", 0xFF2D7FF9);
        seeFiles.setOnClickListener(v -> showCode("Workspace", "", tools.run("list_files", "{}")));
        fileButtons.addView(seeFiles);
        Button clear = pill("Clear workspace", 0xFFFF3B30);
        clear.setOnClickListener(v -> new AlertDialog.Builder(this).setMessage("Delete everything in the workspace?")
                .setPositiveButton("Delete", (d2, w2) -> { deleteTree(tools.workspace()); countFiles.run(); })
                .setNegativeButton("Keep", null).show());
        fileButtons.addView(clear);
        form.addView(fileButtons);

        cancel.setOnClickListener(v -> dlg.dismiss());
        save.setOnClickListener(v -> {
            String vn = voice.getSelectedItemPosition() > 0 ? (String) voice.getSelectedItem() : "";
            String newName = name.getText().toString().trim().isEmpty() ? "Emma" : name.getText().toString().trim();
            boolean renamed = !newName.equals(prefs.getString("name", "Emma"));
            float r = rate[0] / 10f;
            prefs.edit()
                    .putString("name", newName)
                    .putString("voice", vn)
                    .putFloat("rate", r)
                    .putInt("volume", vol[0])
                    .putBoolean("backchannels", bc.isChecked())
                    .putBoolean("allow_run_code", runCode.isChecked())
                    .putBoolean("auto_calendar", autoCal.isChecked())
                    .putBoolean("auto_email", autoMail.isChecked())
                    .putBoolean("auto_github", autoGh.isChecked())
                    .putString("key", key.getText().toString().trim())
                    .putString("url", url.getText().toString().trim())
                    .putString("model", model.getText().toString().trim())
                    .putString("github_token", gh.getText().toString().trim())
                    .putString("gemini_key", gem.getText().toString().trim())
                    .putString("mail_user", mailUser.getText().toString().trim())
                    .putString("mail_pass", mailPass.getText().toString().trim())
                    .putString("mail_host", mailHost.getText().toString().trim().isEmpty() ? "gmail.com" : mailHost.getText().toString().trim())
                    .apply();
            loadSettings();
            learnGitHub(false);
            live.setVoice(vn, r);
            if (renamed) {
                live.shutdown();
                setRoundColor(callButton, 0xFF34C759);
                callButton.setText("Call");
                newConversation();
            }
            applyAudioSettings();
            status("Settings saved");
            dlg.dismiss();
        });
        dlg.setOnDismissListener(d -> refreshPermissions = null);
        dlg.setContentView(page);
        dlg.show();
    }

    private static void countTree(File dir, int[] n, long[] bytes) {
        File[] kids = dir.listFiles();
        if (kids == null) return;
        for (File k : kids) {
            if (k.isDirectory()) countTree(k, n, bytes);
            else { n[0]++; bytes[0] += k.length(); }
        }
    }

    private static void deleteTree(File dir) {
        File[] kids = dir.listFiles();
        if (kids == null) return;
        for (File k : kids) {
            if (k.isDirectory()) deleteTree(k);
            k.delete();
        }
    }

    private EditText field(LinearLayout form, String label, String value, boolean secret) {
        TextView l = new TextView(this);
        l.setText(label);
        form.addView(l);
        EditText e = new EditText(this);
        e.setText(value);
        e.setSingleLine(true);
        if (secret) e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        form.addView(e);
        return e;
    }

    // ---------- Call ----------

    private void toggle() {
        if (live.isRunning()) {
            live.stop();
            String thisCall = transcript.substring(Math.min(callStartIndex, transcript.length()));
            learner.execute(() -> brain.learnFromCall(ai, thisCall));
            self.stop();
            caption.setText("");
            setRoundColor(callButton, 0xFF34C759);
            callButton.setText("Call");
            return;
        }
        if (!clip("listen.mp4").exists() && !prefs.getBoolean("asked_clips", false)) {
            prefs.edit().putBoolean("asked_clips", true).apply();
            new AlertDialog.Builder(this).setTitle("Give her your face")
                    .setMessage("A photo can only blink. Record two 10-second selfie videos and she uses your real face: first one listening (look at the camera, relaxed, nod a little, mouth closed), then one talking.")
                    .setPositiveButton("Record now", (d, w) -> {
                        recordClip(CLIP_LISTEN);
                    })
                    .setNegativeButton("Call with the photo", (d, w) -> toggle()).show();
            return;
        }
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            List<String> want = new ArrayList<>();
            for (String p : new String[]{Manifest.permission.RECORD_AUDIO, Manifest.permission.CAMERA,
                    Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.READ_CALENDAR,
                    Manifest.permission.WRITE_CALENDAR})
                if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) want.add(p);
            requestPermissions(want.toArray(new String[0]), PERMS);
            return;
        }
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) self.start();
        live.setVoice(prefs.getString("voice", ""), prefs.getFloat("rate", 1.0f));
        callStartIndex = transcript.length();
        live.start();
        setRoundColor(callButton, 0xFFFF3B30);
        callButton.setText("End");
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        if (code == PERMS_SETTINGS) {
            if (pendingClip != 0 && checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
                int c = pendingClip;
                pendingClip = 0;
                recordClip(c);
                return;
            }
            pendingClip = 0;
            for (int i = 0; i < perms.length; i++)
                if (results[i] != PackageManager.PERMISSION_GRANTED && !shouldShowRequestPermissionRationale(perms[i])) {
                    status("Turn it on in App settings");
                    openAppSettings();
                    break;
                }
            if (refreshPermissions != null) refreshPermissions.run();
            return;
        }
        if (code != PERMS) return;
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) toggle();
        else status("The microphone is needed to talk");
    }

    // ---------- Face ----------

    private File clip(String name) { return new File(getFilesDir(), name); }

    private void loadFace() {
        useVideo = videoFace.load(clip("listen.mp4"), clip("talk.mp4"));
        videoFace.setVisibility(useVideo ? View.VISIBLE : View.GONE);
        photoFace.setVisibility(useVideo ? View.GONE : View.VISIBLE);
        File photo = clip("face.jpg");
        if (!useVideo && photo.exists()) photoFace.setPhoto(decode(photo.getPath()));
    }

    private void faceMenu() {
        String[] items = {
                "Record listening clip (10 sec: look at the camera, relaxed, nod a little, blink, mouth closed)",
                "Record talking clip (10 sec: talk naturally to the camera about anything)",
                "Pick listening clip from gallery",
                "Pick talking clip from gallery",
                "Use a photo instead",
                "Remove video face"};
        new AlertDialog.Builder(this).setTitle("Live face").setItems(items, (d, which) -> {
            if (which == 0) recordClip(CLIP_LISTEN);
            else if (which == 1) recordClip(CLIP_TALK);
            else if (which == 2) pickClip(CLIP_LISTEN);
            else if (which == 3) pickClip(CLIP_TALK);
            else if (which == 4) {
                Intent i = new Intent(Intent.ACTION_GET_CONTENT);
                i.setType("image/*");
                startActivityForResult(Intent.createChooser(i, "Choose a face photo"), PICK_PHOTO);
            } else {
                clip("listen.mp4").delete();
                clip("talk.mp4").delete();
                loadFace();
            }
        }).show();
    }

    private void recordClip(int which) {
        Intent capture = new Intent(MediaStore.ACTION_VIDEO_CAPTURE);
        capture.putExtra(MediaStore.EXTRA_DURATION_LIMIT, 10);
        capture.putExtra(MediaStore.EXTRA_VIDEO_QUALITY, 1);
        capture.putExtra("android.intent.extras.CAMERA_FACING", 1);
        capture.putExtra("android.intent.extras.LENS_FACING_FRONT", 1);
        capture.putExtra("android.intent.extra.USE_FRONT_CAMERA", true);
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
            pendingClip = which;
            requestPermissions(new String[]{Manifest.permission.CAMERA}, PERMS_SETTINGS);
            return;
        }
        try {
            startActivityForResult(capture, which);   // straight to the camera, no file picker
        } catch (Exception e) {
            status("Couldn't open the camera, pick a video instead");
            pickClip(which);
        }
    }

    private int pendingClip = 0;

    private void pickClip(int which) {
        Intent pick = new Intent(Intent.ACTION_GET_CONTENT);
        pick.setType("video/*");
        startActivityForResult(Intent.createChooser(pick, which == CLIP_LISTEN ? "Listening clip" : "Talking clip"), which);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result == RESULT_OK && data != null && request >= ADD_IMAGE && request <= ADD_FILE) { handleShared(request, data); return; }
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        String target = request == PICK_PHOTO ? "face.jpg" : request == CLIP_LISTEN ? "listen.mp4" : request == CLIP_TALK ? "talk.mp4" : null;
        if (target == null) return;
        if (!copy(data.getData(), clip(target))) { status("Couldn't open that file"); return; }
        if (request == PICK_PHOTO) {
            clip("listen.mp4").delete();
            clip("talk.mp4").delete();
        }
        loadFace();
        if (request == CLIP_LISTEN && !clip("talk.mp4").exists())
            new AlertDialog.Builder(this).setTitle("Now the talking clip")
                    .setMessage("10 seconds. Look at the camera and talk naturally about anything. Show your teeth when you speak. This is the clip she moves her mouth with.")
                    .setPositiveButton("Record", (d, w) -> recordClip(CLIP_TALK)).setNegativeButton("Later", null).show();
        else status(clip("talk.mp4").exists() && clip("listen.mp4").exists() ? "She has your face now" : "Face updated");
    }

    private boolean copy(Uri uri, File out) {
        try (InputStream in = getContentResolver().openInputStream(uri); FileOutputStream o = new FileOutputStream(out)) {
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) o.write(buf, 0, n);
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    private static Bitmap decode(String path) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFile(path, o);
        int sample = 1;
        while (Math.max(o.outWidth, o.outHeight) / sample > 2000) sample *= 2;
        o = new BitmapFactory.Options();
        o.inSampleSize = sample;
        return BitmapFactory.decodeFile(path, o);
    }

    // ---------- Avatar (drives whichever face is showing) ----------

    @Override public void setMood(int mood) {
        photoFace.setMood(mood);
        if (!live.isRunning()) return;
        status(mood == FaceView.LISTENING ? "Listening" : mood == FaceView.THINKING ? "Thinking..."
                : mood == FaceView.SPEAKING ? "Speaking" : "");
    }

    @Override public void nod() { photoFace.nod(); }

    @Override public void setTalking(boolean talking) {
        runOnUiThread(() -> {
            photoFace.setTalking(talking);
            if (useVideo) videoFace.setTalking(talking);
        });
    }

    @Override public void setWord(String word) { photoFace.setWord(word); }

    // ---------- Ui ----------

    @Override
    public void caption(String who, String text) {
        runOnUiThread(() -> {
            transcript.append(transcript.length() > 0 ? "\n\n" : "").append(who).append(": ").append(text);
            logEntry(new Entry(who, "text", text, ""));
            if ("You".equals(who)) {
                youSaid.setText(text);
                youSaid.removeCallbacks(clearYou);
                youSaid.postDelayed(clearYou, 5000);
            }
        });
    }

    private final Runnable clearYou = () -> youSaid.setText("");

    @Override
    public void liveCaption(String text) {
        runOnUiThread(() -> caption.setText(text));
    }

    @Override
    public void status(String text) {
        runOnUiThread(() -> status.setText(text));
    }

    @Override
    public void showCode(String filename, String language, String code) {
        logEntry(new Entry(prefs.getString("name", "Emma"), "code", code, filename));
        runOnUiThread(() -> {
            codeTitle.setText(filename);
            codeText.setText(code);
            codePanel.setVisibility(View.VISIBLE);
        });
    }

    // ---------- Sharing photos, videos, audio and files with her ----------

    private void addMenu() {
        String[] items = {"Photo", "Video", "Audio", "File (code, text, notes)", "Take a photo now"};
        new AlertDialog.Builder(this).setTitle("Share with " + prefs.getString("name", "Emma"))
                .setItems(items, (d, which) -> {
                    switch (which) {
                        case 0: pick("image/*", ADD_IMAGE); break;
                        case 1: pick("video/*", ADD_VIDEO); break;
                        case 2: pick("audio/*", ADD_AUDIO); break;
                        case 3: pick("*/*", ADD_FILE); break;
                        default:
                            if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
                                requestPermissions(new String[]{Manifest.permission.CAMERA}, PERMS_SETTINGS);
                                return;
                            }
                            startActivityForResult(new Intent(MediaStore.ACTION_IMAGE_CAPTURE), ADD_IMAGE);
                    }
                }).show();
    }

    private void pick(String type, int code) {
        Intent i = new Intent(Intent.ACTION_GET_CONTENT);
        i.setType(type);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        startActivityForResult(Intent.createChooser(i, "Choose"), code);
    }

    /** Handles a shared item off the main thread, then tells her about it. */
    private void handleShared(int code, Intent data) {
        String extra = input.getText().toString().trim();
        input.setText("");
        status("Getting it ready...");
        learner.execute(() -> {
            try {
                String what;
                if (code == ADD_IMAGE) {
                    Bitmap bmp = null;
                    String fname = "photo-" + System.currentTimeMillis() + ".jpg";
                    if (data.getData() != null) bmp = decodeUri(data.getData(), 1024);
                    else if (data.getExtras() != null) bmp = (Bitmap) data.getExtras().get("data");
                    if (bmp == null) throw new Exception("couldn't open that picture");
                    byte[] jpg = jpeg(bmp, 82);
                    saveMedia(fname, jpg);
                    logEntry(new Entry("You", "image", extra, new File(new File(tools.workspace(), "media"), fname).getAbsolutePath()));
                    ai.attachImage("data:image/jpeg;base64," + android.util.Base64.encodeToString(jpg, android.util.Base64.NO_WRAP));
                    what = "I'm sharing a photo with you (saved as media/" + fname + ").";
                } else if (code == ADD_VIDEO) {
                    Uri uri = data.getData();
                    String fname = displayName(uri, "video.mp4");
                    android.media.MediaMetadataRetriever mr = new android.media.MediaMetadataRetriever();
                    mr.setDataSource(this, uri);
                    long ms = 0;
                    try { ms = Long.parseLong(mr.extractMetadata(android.media.MediaMetadataRetriever.METADATA_KEY_DURATION)); } catch (Exception ignored) {}
                    int frames = 0;
                    for (int k = 1; k <= 4; k++) {
                        Bitmap f = mr.getFrameAtTime(ms * 1000L * (2 * k - 1) / 8, android.media.MediaMetadataRetriever.OPTION_CLOSEST_SYNC);
                        if (f == null) continue;
                        ai.attachImage("data:image/jpeg;base64," + android.util.Base64.encodeToString(jpeg(scale(f, 640), 75), android.util.Base64.NO_WRAP));
                        frames++;
                    }
                    mr.release();
                    byte[] bytes = readUri(uri, 24 * 1024 * 1024);
                    String heard = "";
                    if (bytes != null) {
                        saveMedia(fname, bytes);
                        if (ai.configured()) {
                            status("Listening to the video...");
                            try { heard = ai.transcribeFile(bytes, "video.mp4", "video/mp4"); } catch (Exception ignored) {}
                        }
                    }
                    if (!heard.isEmpty()) ai.attachText("What's said in the video: " + heard);
                    what = "I'm sharing a video (" + (ms / 1000) + " seconds, " + frames + " frames attached"
                            + (heard.isEmpty() ? "" : ", with its audio transcribed") + ").";
                } else if (code == ADD_AUDIO) {
                    Uri uri = data.getData();
                    String fname = displayName(uri, "audio.m4a");
                    byte[] bytes = readUri(uri, 24 * 1024 * 1024);
                    if (bytes == null) throw new Exception("that audio is over 24 MB");
                    saveMedia(fname, bytes);
                    if (!ai.configured()) throw new Exception("add an AI key in Settings so she can listen to audio");
                    status("Listening to it...");
                    String mime = getContentResolver().getType(uri);
                    String heard = ai.transcribeFile(bytes, fname, mime == null ? "audio/mpeg" : mime);
                    ai.attachText("Transcript of the audio file " + fname + ": " + heard);
                    what = "I'm sharing an audio recording, " + fname + ".";
                } else {
                    Uri uri = data.getData();
                    String fname = displayName(uri, "file.txt");
                    byte[] bytes = readUri(uri, 2 * 1024 * 1024);
                    if (bytes == null) throw new Exception("that file is over 2 MB");
                    File dest = new File(tools.workspace(), fname);
                    try (FileOutputStream o = new FileOutputStream(dest)) { o.write(bytes); }
                    String text = new String(bytes, java.nio.charset.StandardCharsets.UTF_8);
                    if (text.length() > 30000) text = text.substring(0, 30000) + "\n[truncated]";
                    ai.attachText("File " + fname + " (saved in your workspace):\n" + text);
                    what = "I'm sharing a file, " + fname + ".";
                }
                String msg = extra.isEmpty() ? what + " Take a look." : what + " " + extra;
                runOnUiThread(() -> {
                    status("Shared");
                    live.typed(msg);
                });
            } catch (Exception e) {
                status("Couldn't share it: " + e.getMessage());
            }
        });
    }

    private void saveMedia(String name, byte[] bytes) throws Exception {
        File dir = new File(tools.workspace(), "media");
        dir.mkdirs();
        try (FileOutputStream o = new FileOutputStream(new File(dir, name))) { o.write(bytes); }
    }

    private String displayName(Uri uri, String fallback) {
        try (android.database.Cursor c = getContentResolver().query(uri, new String[]{android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                String n = c.getString(0);
                if (n != null && !n.isEmpty()) return n.replaceAll("[^A-Za-z0-9._ -]", "_");
            }
        } catch (Exception ignored) {
        }
        return fallback;
    }

    private byte[] readUri(Uri uri, int max) throws Exception {
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
                if (out.size() > max) return null;
            }
            return out.toByteArray();
        }
    }

    private Bitmap decodeUri(Uri uri, int maxSide) throws Exception {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        try (InputStream in = getContentResolver().openInputStream(uri)) { BitmapFactory.decodeStream(in, null, o); }
        int sample = 1;
        while (Math.max(o.outWidth, o.outHeight) / (sample * 2) >= maxSide) sample *= 2;
        BitmapFactory.Options o2 = new BitmapFactory.Options();
        o2.inSampleSize = sample;
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            Bitmap b = BitmapFactory.decodeStream(in, null, o2);
            return b == null ? null : scale(b, maxSide);
        }
    }

    private static Bitmap scale(Bitmap b, int maxSide) {
        int m = Math.max(b.getWidth(), b.getHeight());
        if (m <= maxSide) return b;
        float f = (float) maxSide / m;
        return Bitmap.createScaledBitmap(b, Math.round(b.getWidth() * f), Math.round(b.getHeight() * f), true);
    }

    private static byte[] jpeg(Bitmap b, int q) {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        b.compress(Bitmap.CompressFormat.JPEG, q, out);
        return out.toByteArray();
    }

    // ---------- Running code ----------

    @Override
    public String runJavaScript(String code) {
        final String[] result = {"No result."};
        java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
        String wrapped = "(function(){var __o=[];var __s=function(x){try{return typeof x==='object'?JSON.stringify(x):String(x)}catch(e){return String(x)}};"
                + "var __l=console.log;console.log=function(){__o.push(Array.prototype.map.call(arguments,__s).join(' '))};"
                + "console.error=console.warn=console.log;"
                + "try{var __r=(0,eval)(" + org.json.JSONObject.quote(code) + ");if(__r!==undefined)__o.push('=> '+__s(__r))}"
                + "catch(e){__o.push('Error: '+e)}console.log=__l;return __o.join('\\n')})()";
        runOnUiThread(() -> {
            if (jsView == null) {
                jsView = new android.webkit.WebView(this);
                jsView.getSettings().setJavaScriptEnabled(true);
                jsView.loadData("<html></html>", "text/html", "UTF-8");
            }
            jsView.evaluateJavascript(wrapped, value -> {
                try { result[0] = new org.json.JSONArray("[" + value + "]").optString(0, "null"); }
                catch (Exception e) { result[0] = String.valueOf(value); }
                done.countDown();
            });
        });
        try {
            if (!done.await(20, java.util.concurrent.TimeUnit.SECONDS)) return "Timed out after 20 seconds.";
        } catch (InterruptedException e) {
            return "Interrupted.";
        }
        String r = result[0].isEmpty() ? "(ran, printed nothing)" : result[0];
        return r.length() > 6000 ? r.substring(0, 6000) + "\n[truncated]" : r;
    }

    @Override
    public void previewHtml(File file) {
        runOnUiThread(() -> {
            previewView.loadUrl(Uri.fromFile(file).toString());
            previewPanel.setVisibility(View.VISIBLE);
        });
    }

    // ---------- Chat screen: everything said, code and pictures, all copyable ----------

    private static final class Entry {
        final String who, kind, text, extra;   // kind: text | code | image
        Entry(String who, String kind, String text, String extra) { this.who = who; this.kind = kind; this.text = text; this.extra = extra; }
    }

    private final List<Entry> chatLog = new ArrayList<>();
    private LinearLayout chatList;
    private ScrollView chatScroll;

    private void logEntry(Entry e) {
        runOnUiThread(() -> {
            chatLog.add(e);
            if (chatList != null) {
                chatList.addView(entryView(e));
                chatScroll.post(() -> chatScroll.fullScroll(View.FOCUS_DOWN));
            }
        });
    }

    private void copyText(String label, String text) {
        android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        cm.setPrimaryClip(android.content.ClipData.newPlainText(label, text));
        android.widget.Toast.makeText(this, "Copied", android.widget.Toast.LENGTH_SHORT).show();
    }

    private View entryView(Entry e) {
        boolean me = "You".equals(e.who);
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setGravity(me ? Gravity.END : Gravity.START);
        wrap.setPadding(0, dp(6), 0, dp(6));
        TextView who = new TextView(this);
        who.setText(e.who);
        who.setTextSize(11);
        who.setTextColor(0xFF888888);
        who.setPadding(dp(6), 0, dp(6), dp(2));
        wrap.addView(who);

        if ("code".equals(e.kind)) {
            LinearLayout box = new LinearLayout(this);
            box.setOrientation(LinearLayout.VERTICAL);
            GradientDrawable bg = new GradientDrawable();
            bg.setColor(0xFF1E1E1E);
            bg.setCornerRadius(dp(12));
            box.setBackground(bg);
            box.setPadding(dp(12), dp(8), dp(12), dp(12));
            LinearLayout head = new LinearLayout(this);
            head.setGravity(Gravity.CENTER_VERTICAL);
            TextView fn = new TextView(this);
            fn.setText(e.extra);
            fn.setTextColor(0xFF9CDCFE);
            fn.setTextSize(12);
            head.addView(fn, new LinearLayout.LayoutParams(0, -2, 1f));
            Button copy = pill("Copy", 0xFF2D7FF9);
            copy.setOnClickListener(v -> copyText(e.extra, e.text));
            head.addView(copy, new LinearLayout.LayoutParams(-2, dp(34)));
            box.addView(head);
            TextView code = new TextView(this);
            code.setText(e.text);
            code.setTypeface(Typeface.MONOSPACE);
            code.setTextSize(12);
            code.setTextColor(0xFFE6E6E6);
            code.setTextIsSelectable(true);
            android.widget.HorizontalScrollView hs = new android.widget.HorizontalScrollView(this);
            hs.addView(code);
            box.addView(hs);
            wrap.addView(box, new LinearLayout.LayoutParams(-1, -2));
            return wrap;
        }

        if ("image".equals(e.kind)) {
            ImageView iv = new ImageView(this);
            iv.setAdjustViewBounds(true);
            iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
            Bitmap b = BitmapFactory.decodeFile(e.extra);
            if (b != null) iv.setImageBitmap(scale(b, 900));
            iv.setOnClickListener(v -> showImageFull(new File(e.extra), e.text));
            wrap.addView(iv, new LinearLayout.LayoutParams(dp(260), -2));
            if (!e.text.isEmpty()) {
                TextView cap = new TextView(this);
                cap.setText(e.text);
                cap.setTextSize(12);
                cap.setTextColor(0xFF555555);
                cap.setTextIsSelectable(true);
                wrap.addView(cap);
            }
            return wrap;
        }

        TextView t = new TextView(this);
        t.setText(e.text);
        t.setTextSize(15);
        t.setTextIsSelectable(true);
        t.setTextColor(me ? Color.WHITE : 0xFF111111);
        t.setPadding(dp(14), dp(10), dp(14), dp(10));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(me ? 0xFF2D7FF9 : 0xFFE9E9EB);
        bg.setCornerRadius(dp(18));
        t.setBackground(bg);
        t.setOnLongClickListener(v -> { copyText("message", e.text); return true; });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
        t.setMaxWidth(getResources().getDisplayMetrics().widthPixels * 4 / 5);
        wrap.addView(t, lp);
        return wrap;
    }

    private void showChat() {
        android.app.Dialog dlg = new android.app.Dialog(this, android.R.style.Theme_Material_Light_NoActionBar);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(Color.WHITE);

        LinearLayout bar = new LinearLayout(this);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(12), dp(10), dp(12), dp(10));
        bar.setBackgroundColor(0xFFF4F5F7);
        Button close = pill("Close", 0xFF8E8E93);
        close.setOnClickListener(v -> dlg.dismiss());
        bar.addView(close);
        TextView title = new TextView(this);
        title.setText("Chat");
        title.setTextSize(19);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setTextColor(0xFF111111);
        title.setGravity(Gravity.CENTER);
        bar.addView(title, new LinearLayout.LayoutParams(0, -2, 1f));
        Button copyAll = pill("Copy all", 0xFF2D7FF9);
        copyAll.setOnClickListener(v -> copyText("conversation", transcript.toString()));
        bar.addView(copyAll);
        page.addView(bar);

        chatScroll = new ScrollView(this);
        chatList = new LinearLayout(this);
        chatList.setOrientation(LinearLayout.VERTICAL);
        chatList.setPadding(dp(12), dp(8), dp(12), dp(8));
        chatScroll.addView(chatList);
        page.addView(chatScroll, new LinearLayout.LayoutParams(-1, 0, 1f));
        if (chatLog.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("Talk or type and everything shows up here: what you said, what " + prefs.getString("name", "Emma")
                    + " said, code and pictures. Long-press a message to copy it. Ask for a sketch, draft or blueprint and it appears here.");
            empty.setTextColor(0xFF888888);
            empty.setPadding(dp(8), dp(20), dp(8), dp(20));
            chatList.addView(empty);
        }
        for (Entry e : chatLog) chatList.addView(entryView(e));
        chatScroll.post(() -> chatScroll.fullScroll(View.FOCUS_DOWN));

        LinearLayout row = new LinearLayout(this);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(8), dp(6), dp(8), dp(10));
        row.setBackgroundColor(0xFFF4F5F7);
        Button add = pill("+", 0xFF8E8E93);
        add.setOnClickListener(v -> addMenu());
        row.addView(add);
        EditText box = new EditText(this);
        box.setHint("Message");
        box.setMaxLines(5);
        row.addView(box, new LinearLayout.LayoutParams(0, -2, 1f));
        Button send = pill("Send", 0xFF2D7FF9);
        send.setOnClickListener(v -> {
            String msg = box.getText().toString().trim();
            if (msg.isEmpty()) return;
            box.setText("");
            live.typed(msg);
        });
        row.addView(send);
        page.addView(row);

        dlg.setOnDismissListener(d -> { chatList = null; chatScroll = null; });
        dlg.setContentView(page);
        dlg.getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        dlg.show();
    }

    private void showImageFull(File f, String caption) {
        android.app.Dialog dlg = new android.app.Dialog(this, android.R.style.Theme_Black_NoTitleBar_Fullscreen);
        FrameLayout box = new FrameLayout(this);
        ImageView iv = new ImageView(this);
        iv.setScaleType(ImageView.ScaleType.FIT_CENTER);
        iv.setImageBitmap(BitmapFactory.decodeFile(f.getAbsolutePath()));
        box.addView(iv, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout btns = new LinearLayout(this);
        btns.setPadding(dp(10), dp(10), dp(10), dp(10));
        Button save = pill("Save to Gallery", 0xCC2D7FF9);
        save.setOnClickListener(v -> saveToGallery(f));
        btns.addView(save);
        Button share = pill("Share", 0xCC34C759);
        share.setOnClickListener(v -> {
            try {
                File out = new File(getExternalCacheDir(), f.getName());
                java.nio.file.Files.copy(f.toPath(), out.toPath(), java.nio.file.StandardCopyOption.REPLACE_EXISTING);
                Uri uri = Uri.fromFile(out);
                android.os.StrictMode.setVmPolicy(new android.os.StrictMode.VmPolicy.Builder().build());
                Intent s = new Intent(Intent.ACTION_SEND).setType("image/png").putExtra(Intent.EXTRA_STREAM, uri);
                startActivity(Intent.createChooser(s, "Share"));
            } catch (Exception e) { status("Couldn't share: " + e.getMessage()); }
        });
        btns.addView(share);
        Button close = pill("Close", 0xCC000000);
        close.setOnClickListener(v -> dlg.dismiss());
        btns.addView(close);
        box.addView(btns, new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL));
        dlg.setContentView(box);
        dlg.show();
    }

    private void saveToGallery(File f) {
        try {
            android.content.ContentValues cv = new android.content.ContentValues();
            cv.put(MediaStore.Images.Media.DISPLAY_NAME, f.getName());
            cv.put(MediaStore.Images.Media.MIME_TYPE, f.getName().endsWith(".png") ? "image/png" : "image/jpeg");
            if (android.os.Build.VERSION.SDK_INT >= 29) cv.put(MediaStore.Images.Media.RELATIVE_PATH, "Pictures/AIDoors9");
            Uri uri = getContentResolver().insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, cv);
            try (java.io.OutputStream o = getContentResolver().openOutputStream(uri)) {
                o.write(java.nio.file.Files.readAllBytes(f.toPath()));
            }
            android.widget.Toast.makeText(this, "Saved to Pictures/AIDoors9", android.widget.Toast.LENGTH_SHORT).show();
        } catch (Exception e) {
            status("Couldn't save: " + e.getMessage());
        }
    }

    @Override
    public void showImage(File f, String caption) {
        logEntry(new Entry(prefs.getString("name", "Emma"), "image", caption == null ? "" : caption, f.getAbsolutePath()));
        runOnUiThread(() -> showImageFull(f, caption));
    }

    @Override
    public String look(String camera, String question) throws Exception {
        if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED)
            return "Camera permission is off. Ask the user to allow it in Settings.";
        if (!ai.configured()) return "No AI key, so I can't see.";
        boolean back = !"front".equalsIgnoreCase(camera);
        status("Looking...");
        boolean selfWasOn = live != null && live.isRunning();
        runOnUiThread(() -> self.stop());
        Thread.sleep(300);
        byte[] jpg;
        try {
            jpg = snap(back);
        } finally {
            if (selfWasOn) runOnUiThread(() -> self.start());
        }
        if (jpg == null) return "The camera didn't give a picture.";
        Bitmap b = BitmapFactory.decodeByteArray(jpg, 0, jpg.length);
        if (b == null) return "The camera didn't give a picture.";
        Bitmap s = scale(b, 1280);
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        s.compress(Bitmap.CompressFormat.JPEG, 82, out);
        File dir = new File(tools.workspace(), "images");
        dir.mkdirs();
        File f = new File(dir, "look-" + System.currentTimeMillis() + ".jpg");
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(out.toByteArray()); }
        logEntry(new Entry(prefs.getString("name", "Emma"), "image", "What I saw (" + (back ? "back" : "front") + " camera)", f.getAbsolutePath()));
        String d = ai.see("data:image/jpeg;base64," + android.util.Base64.encodeToString(out.toByteArray(), android.util.Base64.NO_WRAP),
                question == null || question.isEmpty() ? "What do you see?" : question);
        status("");
        return "Through the " + (back ? "back" : "front") + " camera you see: " + d;
    }

    @SuppressWarnings("deprecation")
    private byte[] snap(boolean back) throws Exception {
        android.hardware.Camera.CameraInfo info = new android.hardware.Camera.CameraInfo();
        int id = -1;
        int want = back ? android.hardware.Camera.CameraInfo.CAMERA_FACING_BACK : android.hardware.Camera.CameraInfo.CAMERA_FACING_FRONT;
        for (int i = 0; i < android.hardware.Camera.getNumberOfCameras(); i++) {
            android.hardware.Camera.getCameraInfo(i, info);
            if (info.facing == want) { id = i; break; }
        }
        if (id < 0) return null;
        android.hardware.Camera.getCameraInfo(id, info);
        android.hardware.Camera cam = android.hardware.Camera.open(id);
        android.graphics.SurfaceTexture st = new android.graphics.SurfaceTexture(42);
        try {
            android.hardware.Camera.Parameters p = cam.getParameters();
            android.hardware.Camera.Size best = null;
            for (android.hardware.Camera.Size z : p.getSupportedPictureSizes())
                if (z.width <= 2000 && (best == null || z.width > best.width)) best = z;
            if (best != null) p.setPictureSize(best.width, best.height);
            p.setRotation(info.orientation);
            if (p.getSupportedFocusModes().contains(android.hardware.Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE))
                p.setFocusMode(android.hardware.Camera.Parameters.FOCUS_MODE_CONTINUOUS_PICTURE);
            cam.setParameters(p);
            cam.setPreviewTexture(st);
            cam.startPreview();
            Thread.sleep(900);
            final byte[][] res = new byte[1][];
            java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
            cam.takePicture(null, null, (data, c) -> { res[0] = data; done.countDown(); });
            done.await(6, java.util.concurrent.TimeUnit.SECONDS);
            return res[0];
        } finally {
            try { cam.stopPreview(); } catch (Exception ignored) {}
            cam.release();
            st.release();
        }
    }

    @Override
    public String askAi(String which, String question) throws Exception {
        String w = which == null ? "" : which.toLowerCase(java.util.Locale.ROOT);
        if (w.contains("gemini")) {
            String gk = prefs.getString("gemini_key", "").trim();
            if (gk.isEmpty()) return "No Gemini key. The user can add one in Settings (free at aistudio.google.com).";
            status("Asking Gemini...");
            java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(
                    "https://generativelanguage.googleapis.com/v1beta/models/gemini-2.5-flash:generateContent").openConnection();
            c.setConnectTimeout(15000);
            c.setReadTimeout(90000);
            c.setRequestMethod("POST");
            c.setDoOutput(true);
            c.setRequestProperty("Content-Type", "application/json");
            c.setRequestProperty("x-goog-api-key", gk);
            org.json.JSONObject body = new org.json.JSONObject().put("contents", new org.json.JSONArray().put(
                    new org.json.JSONObject().put("parts", new org.json.JSONArray().put(new org.json.JSONObject().put("text", question)))));
            try (java.io.OutputStream o = c.getOutputStream()) { o.write(body.toString().getBytes("UTF-8")); }
            int code = c.getResponseCode();
            java.io.InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
            String text = new String(readAll(in), "UTF-8");
            status("");
            if (code >= 400) return "Gemini error " + code + ": " + (text.length() > 200 ? text.substring(0, 200) : text);
            org.json.JSONArray parts = new org.json.JSONObject(text).getJSONArray("candidates").getJSONObject(0)
                    .getJSONObject("content").getJSONArray("parts");
            StringBuilder sb = new StringBuilder();
            for (int i = 0; i < parts.length(); i++) sb.append(parts.getJSONObject(i).optString("text"));
            logEntry(new Entry("Gemini", "text", sb.toString(), ""));
            return "Gemini says: " + sb;
        }
        if (!ai.configured()) return "No OpenAI key, so I can't reach ChatGPT.";
        status("Asking ChatGPT...");
        String r = ai.askChatGpt(question);
        status("");
        logEntry(new Entry("ChatGPT", "text", r, ""));
        return "ChatGPT says: " + r;
    }

    private static byte[] readAll(java.io.InputStream in) throws java.io.IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        if (in == null) return new byte[0];
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        in.close();
        return out.toByteArray();
    }

    @Override
    public String createImage(String prompt, String style, String size) throws Exception {
        if (!ai.configured()) return "No AI key yet, so I can't draw. Add one in Settings.";
        String styled;
        switch (style == null ? "" : style.toLowerCase(java.util.Locale.ROOT)) {
            case "sketch": styled = "Loose pencil sketch on white paper, hand-drawn lines and light shading: " + prompt; break;
            case "draft": styled = "Rough concept draft, marker and pencil, annotated with short handwritten labels: " + prompt; break;
            case "blueprint": styled = "Technical blueprint: white precise line drawing on deep blue grid paper, dimension lines, labels, top and side views: " + prompt; break;
            case "diagram": styled = "Clean labeled diagram, flat colors, white background: " + prompt; break;
            default: styled = prompt;
        }
        status("Drawing...");
        byte[] png = ai.image(styled, size == null || size.isEmpty() ? "1024x1024" : size);
        File dir = new File(tools.workspace(), "images");
        dir.mkdirs();
        File f = new File(dir, (style == null || style.isEmpty() ? "image" : style) + "-" + System.currentTimeMillis() + ".png");
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(png); }
        showImage(f, prompt);
        status("Done");
        return "Shown on screen and in the chat, saved as images/" + f.getName() + ". Say in a sentence what you drew.";
    }

    private void showTranscript() {
        TextView t = new TextView(this);
        t.setPadding(dp(20), dp(10), dp(20), dp(10));
        t.setTextIsSelectable(true);
        t.setText(transcript.length() == 0 ? "Nothing yet." : transcript);
        ScrollView sv = new ScrollView(this);
        sv.addView(t);
        new AlertDialog.Builder(this).setTitle("Conversation").setView(sv).setPositiveButton("Close", null).show();
    }

    @Override
    protected void onPause() {
        super.onPause();
        self.stop();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (refreshPermissions != null) refreshPermissions.run();
        if (live != null && live.isRunning() && checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED)
            self.start();
    }

    @Override
    protected void onDestroy() {
        live.shutdown();
        videoFace.release();
        super.onDestroy();
    }
}
