package com.snjackson.callvars;

import android.Manifest;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.location.Location;
import android.location.LocationManager;
import android.net.Uri;
import android.provider.CalendarContract;
import android.util.Base64;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.time.LocalDateTime;
import java.time.ZoneId;
import java.util.Date;
import java.util.Locale;
import java.util.Properties;
import java.util.TimeZone;

import javax.mail.Address;
import javax.mail.Folder;
import javax.mail.Message;
import javax.mail.Multipart;
import javax.mail.Part;
import javax.mail.Session;
import javax.mail.Store;
import javax.mail.Transport;
import javax.mail.internet.InternetAddress;
import javax.mail.internet.MimeMessage;
import javax.mail.search.FlagTerm;
import javax.mail.search.FromStringTerm;
import javax.mail.search.OrTerm;
import javax.mail.search.SearchTerm;
import javax.mail.search.SubjectTerm;

/** The things the AI can do: code, weather, calendar, email, GitHub, and the Call_Vars engine. */
final class Tools {
    interface CodeSink {
        void showCode(String filename, String language, String code);
        /** Runs JavaScript in a sandboxed web view and returns what it logged. */
        String runJavaScript(String code);
        /** Shows an HTML file from the workspace full screen. */
        void previewHtml(File file);
        /** Shows a picture on screen and in the chat. */
        void showImage(File file, String caption);
        /** Draws a picture with the AI image model, shows it, and returns a note for the AI. */
        String createImage(String prompt, String style, String size) throws Exception;
        /** Takes a picture with the front or back camera and describes it. */
        String look(String camera, String question) throws Exception;
        /** Asks another AI (chatgpt or gemini). */
        String askAi(String which, String question) throws Exception;
    }

    private final Context ctx;
    private final SharedPreferences prefs;
    private final CodeSink codeSink;
    private String githubLogin;
    Brain brain;

    Tools(Context ctx, SharedPreferences prefs, CodeSink codeSink) {
        this.ctx = ctx;
        this.prefs = prefs;
        this.codeSink = codeSink;
    }

    // ---------- Schema ----------

    JSONArray schema() throws Exception {
        JSONArray t = new JSONArray();
        t.put(fn("show_code", "Show code you wrote on the user's screen and save it. Always use this for code; never read code aloud.",
                props("filename", str("File name, like app.py"), "language", str("Language"), "code", str("The complete code")),
                "filename", "language", "code"));
        t.put(fn("create_image", "Draw a picture and show it to the user: example images, sketches, rough drafts, blueprints, "
                        + "diagrams, mockups. Use whenever they ask to see, draw, sketch, design or visualize something.",
                props("prompt", str("Detailed description of what to draw"),
                        "style", str("One of: sketch, draft, blueprint, diagram, photo, illustration"),
                        "size", str("1024x1024 (square), 1536x1024 (wide) or 1024x1536 (tall)")),
                "prompt"));
        t.put(fn("look_around", "See the user's surroundings right now through the phone's camera (back camera = what the phone points at, "
                        + "front = the user and the room behind them). Use when they ask what you see, to read something, or about their environment.",
                props("camera", str("back or front"), "question", str("What to look for, optional")), (String[]) null));
        t.put(fn("where_am_i", "The phone's GPS position (from satellites), accuracy and street address.", props(), (String[]) null));
        t.put(fn("ask_ai", "Ask another AI for a second opinion or help: chatgpt (OpenAI) or gemini (Google). Say whose answer it is.",
                props("which", str("chatgpt or gemini"), "question", str("The full question, with any context it needs")),
                "which", "question"));
        t.put(fn("show_image", "Show a picture from the workspace (like media/photo.jpg or images/x.png) on screen again.",
                props("path", str("Path inside the workspace")), "path"));
        t.put(fn("write_file", "Create or overwrite a file in your code workspace on the phone (code, notes, HTML, JSON). Shows it on screen.",
                props("path", str("Path inside the workspace, like game/index.html"), "content", str("The complete file content")),
                "path", "content"));
        t.put(fn("read_file", "Read a file from your code workspace, including media the user shared (under media/).",
                props("path", str("Path inside the workspace")), "path"));
        t.put(fn("list_files", "List the files in your code workspace and the media the user shared.", props(), (String[]) null));
        t.put(fn("delete_file", "Delete a file from your code workspace.", props("path", str("Path inside the workspace")), "path"));
        t.put(fn("run_javascript", "Run JavaScript on the phone and get back what it logs with console.log and its last value. "
                        + "Use it to test code you write, do math, or process data. Give code, or a path to a .js file in the workspace.",
                props("code", str("JavaScript to run"), "path", str("Or a .js file in the workspace")), (String[]) null));
        t.put(fn("preview_html", "Open an HTML file from the workspace full screen so the user can see and use what you built.",
                props("path", str("Path of the .html file")), "path"));
        t.put(fn("get_weather", "Current weather and 3-day forecast. Leave city empty for where the user is.",
                props("city", str("City name, or empty for the user's location")), (String[]) null));
        t.put(fn("list_calendar_events", "Events on the user's phone calendars (includes synced Google calendars).",
                props("days_ahead", num("How many days from now, 1 to 31"), "days_back", num("Days in the past to include, usually 0")),
                (String[]) null));
        t.put(fn("create_calendar_event", "Add an event to the user's calendar. Read it back and get a yes first, then call with confirmed=true.",
                props("title", str("Title"), "start", str("Local start time, ISO like 2026-12-03T15:00"),
                        "end", str("Local end time, ISO"), "location", str("Place, optional"),
                        "confirmed", bool("True only after the user said yes")),
                "title", "start", "end", "confirmed"));
        t.put(fn("list_emails", "Recent emails in the user's inbox.",
                props("count", num("How many, up to 15"), "unread_only", bool("Only unread"), "search", str("Optional sender or subject text")),
                (String[]) null));
        t.put(fn("send_email", "Send an email from the user's account. Read the recipient, subject and body back and get a yes first, then call with confirmed=true.",
                props("to", str("Recipient address"), "subject", str("Subject"), "body", str("Body text"),
                        "confirmed", bool("True only after the user said yes")),
                "to", "subject", "body", "confirmed"));
        t.put(fn("github", "Work with the user's GitHub. Actions: list_repos, list_issues, create_issue, list_pulls, read_file, write_file. "
                        + "For create_issue and write_file, say what you'll do and get a yes first, then call with confirmed=true.",
                props("action", str("list_repos, list_issues, create_issue, list_pulls, read_file, write_file"),
                        "repo", str("Repo name or owner/name"), "path", str("File path for read_file or write_file"),
                        "branch", str("Branch, optional"), "title", str("Issue title"), "body", str("Issue body"),
                        "content", str("Full file content for write_file"), "message", str("Commit message"),
                        "confirmed", bool("True only after the user said yes")),
                "action"));
        t.put(fn("remember", "Save a lasting fact about the user so you know it in future calls.",
                props("fact", str("One short sentence, like: Saul likes short, direct answers")), "fact"));
        t.put(fn("forget", "Forget remembered facts that contain this text, when the user asks.",
                props("text", str("Words in the fact to forget")), "text"));
        t.put(fn("call_vars_solve", "Solve triangle equations with the Call_Vars engine: goals c (hypotenuse from a,b), area (from base,height), perimeter (from a,b,c).",
                props("goal", str("c, area or perimeter"), "variables", new JSONObject().put("type", "object")
                        .put("description", "Known values, like {\"a\":3,\"b\":4}").put("additionalProperties", new JSONObject().put("type", "number"))),
                "goal", "variables"));
        return t;
    }

    private static JSONObject fn(String name, String desc, JSONObject props, String... required) throws Exception {
        JSONObject params = new JSONObject().put("type", "object").put("properties", props);
        if (required != null) params.put("required", new JSONArray(java.util.Arrays.asList(required)));
        return new JSONObject().put("type", "function")
                .put("function", new JSONObject().put("name", name).put("description", desc).put("parameters", params));
    }

    private static JSONObject props(Object... kv) throws Exception {
        JSONObject o = new JSONObject();
        for (int i = 0; i + 1 < kv.length; i += 2) o.put((String) kv[i], kv[i + 1]);
        return o;
    }

    private static JSONObject str(String d) throws Exception { return new JSONObject().put("type", "string").put("description", d); }
    private static JSONObject num(String d) throws Exception { return new JSONObject().put("type", "number").put("description", d); }
    private static JSONObject bool(String d) throws Exception { return new JSONObject().put("type", "boolean").put("description", d); }

    // ---------- Dispatch ----------

    String run(String name, String argsJson) {
        try {
            JSONObject a = argsJson == null || argsJson.isEmpty() ? new JSONObject() : new JSONObject(argsJson);
            switch (name) {
                case "show_code": return showCode(a);
                case "look_around": return codeSink.look(a.optString("camera", "back"), a.optString("question", ""));
                case "where_am_i": return whereAmI();
                case "ask_ai": return codeSink.askAi(a.optString("which", "chatgpt"), a.getString("question"));
                case "create_image": return codeSink.createImage(a.getString("prompt"), a.optString("style", ""), a.optString("size", ""));
                case "show_image": {
                    File f = new File(workspace(), a.getString("path")).getCanonicalFile();
                    if (!f.getPath().startsWith(workspace().getCanonicalPath()) || !f.exists()) return "No such picture.";
                    codeSink.showImage(f, "");
                    return "Shown.";
                }
                case "write_file": return writeFile(a.getString("path"), a.optString("content", ""));
                case "read_file": return readFile(a.getString("path"));
                case "list_files": return listFiles();
                case "delete_file": return file(a.getString("path")).delete() ? "Deleted." : "No such file.";
                case "run_javascript": return runJs(a);
                case "preview_html": {
                    File f = file(a.getString("path"));
                    if (!f.exists()) return "No such file.";
                    codeSink.previewHtml(f);
                    return "Opened on screen. Tell the user what they're looking at.";
                }
                case "get_weather": return weather(a.optString("city", ""));
                case "list_calendar_events": return listEvents(a.optInt("days_ahead", 7), a.optInt("days_back", 0));
                case "create_calendar_event": return createEvent(a);
                case "list_emails": return listEmails(a.optInt("count", 5), a.optBoolean("unread_only", false), a.optString("search", ""));
                case "send_email": return sendEmail(a);
                case "github": return github(a);
                case "call_vars_solve": return solve(a);
                case "remember": return brain == null ? "No memory." : brain.remember(a.optString("fact"));
                case "forget": return brain == null ? "No memory." : brain.forget(a.optString("text"));
                default: return "Unknown tool " + name;
            }
        } catch (SecurityException e) {
            return "Permission denied on the phone. Tell the user to allow it when the app asks, or in Android settings.";
        } catch (Exception e) {
            return "Error: " + e.getMessage();
        }
    }

    // ---------- Code ----------

    private String showCode(JSONObject a) throws Exception {
        String file = new File(a.optString("filename", "code.txt")).getName();
        String code = a.optString("code", "");
        File f = file(file);
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(code.getBytes(StandardCharsets.UTF_8)); }
        codeSink.showCode(file, a.optString("language", ""), code);
        return "Shown on screen and saved in the workspace as " + file + ". Tell the user briefly what it does; do not read it aloud.";
    }

    // ---------- Code workspace ----------

    File workspace() {
        File dir = ctx.getExternalFilesDir("workspace");
        if (dir == null) dir = new File(ctx.getFilesDir(), "workspace");
        dir.mkdirs();
        return dir;
    }

    private File file(String path) throws Exception {
        File root = workspace();
        File f = new File(root, path.replaceFirst("^/+", ""));
        if (!f.getCanonicalPath().startsWith(root.getCanonicalPath())) throw new Exception("That path is outside the workspace.");
        return f;
    }

    private String writeFile(String path, String content) throws Exception {
        File f = file(path);
        if (f.getParentFile() != null) f.getParentFile().mkdirs();
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(content.getBytes(StandardCharsets.UTF_8)); }
        codeSink.showCode(path, "", content);
        return "Saved " + path + " (" + content.length() + " chars).";
    }

    private String readFile(String path) throws Exception {
        File f = file(path);
        if (!f.isFile()) return "No such file.";
        if (f.length() > 400_000) return "That file is " + f.length() + " bytes, too big to read as text.";
        String text = new String(java.nio.file.Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
        return text.length() > 12000 ? text.substring(0, 12000) + "\n[truncated]" : text;
    }

    private String listFiles() {
        StringBuilder sb = new StringBuilder();
        list(workspace(), "", sb);
        return sb.length() == 0 ? "The workspace is empty." : sb.toString();
    }

    private void list(File dir, String prefix, StringBuilder sb) {
        File[] kids = dir.listFiles();
        if (kids == null) return;
        java.util.Arrays.sort(kids);
        for (File k : kids) {
            if (k.isDirectory()) list(k, prefix + k.getName() + "/", sb);
            else sb.append(prefix).append(k.getName()).append(" (").append(k.length()).append(" bytes)\n");
        }
    }

    private String runJs(JSONObject a) throws Exception {
        if (!prefs.getBoolean("allow_run_code", true)) return "Running code is turned off in Settings.";
        String code = a.optString("code", "");
        if (code.isEmpty() && !a.optString("path", "").isEmpty()) code = readFile(a.getString("path"));
        if (code.isEmpty()) return "No code given.";
        return codeSink.runJavaScript(code);
    }

    // ---------- Agency ----------

    private boolean approved(JSONObject a, String what) {
        return a.optBoolean("confirmed", false) || prefs.getBoolean("auto_" + what, false);
    }

    String agencyNote() {
        StringBuilder sb = new StringBuilder("\n\nApprovals: ");
        String[][] kinds = {{"calendar", "adding calendar events"}, {"email", "sending email"}, {"github", "filing GitHub issues and committing files"}};
        for (String[] k : kinds) {
            if (prefs.getBoolean("auto_" + k[0], false))
                sb.append("You may go ahead with ").append(k[1]).append(" without asking first (pass confirmed=true), then say what you did. ");
            else
                sb.append("Before ").append(k[1]).append(", say exactly what you'll do and wait for a yes. ");
        }
        sb.append(prefs.getBoolean("allow_run_code", true)
                ? "You have a code workspace on the phone: write files, run JavaScript to test them, and open HTML you build with "
                  + "preview_html. When asked to build something, work through it yourself step by step with these tools until it works. "
                : "Running code is turned off; you can still write files. ");
        return sb.toString();
    }

    // ---------- Weather (Open-Meteo, no key) ----------

    private String weather(String city) throws Exception {
        double lat, lon;
        String place;
        if (city != null && !city.trim().isEmpty()) {
            JSONObject g = new JSONObject(get("https://geocoding-api.open-meteo.com/v1/search?count=1&name="
                    + URLEncoder.encode(city.trim(), "UTF-8"), null));
            JSONArray r = g.optJSONArray("results");
            if (r == null || r.length() == 0) return "No place called " + city + " found.";
            JSONObject p = r.getJSONObject(0);
            lat = p.getDouble("latitude");
            lon = p.getDouble("longitude");
            place = p.optString("name") + ", " + p.optString("admin1", p.optString("country", ""));
        } else {
            Location l = lastLocation();
            if (l == null) return "The phone's location isn't available. Ask the user which city.";
            lat = l.getLatitude();
            lon = l.getLongitude();
            place = "the user's location";
        }
        boolean metric = !Locale.getDefault().getCountry().equals("US");
        String url = "https://api.open-meteo.com/v1/forecast?latitude=" + lat + "&longitude=" + lon
                + "&current=temperature_2m,apparent_temperature,weather_code,wind_speed_10m,relative_humidity_2m"
                + "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
                + "&forecast_days=3&timezone=auto"
                + (metric ? "" : "&temperature_unit=fahrenheit&wind_speed_unit=mph");
        return "Weather for " + place + " (weather_code is WMO: 0 clear, 1-3 partly cloudy to overcast, 45/48 fog, "
                + "51-57 drizzle, 61-67 rain, 71-77 snow, 80-82 showers, 85/86 snow showers, 95-99 thunderstorms): "
                + get(url, null);
    }

    @android.annotation.SuppressLint("MissingPermission")
    private String whereAmI() {
        if (ctx.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED
                && ctx.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) != PackageManager.PERMISSION_GRANTED)
            return "Location permission is off. Ask the user to turn it on in Settings.";
        LocationManager lm = (LocationManager) ctx.getSystemService(Context.LOCATION_SERVICE);
        Location fresh = null;
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            for (String p : new String[]{LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER}) {
                if (!lm.isProviderEnabled(p)) continue;
                final Location[] got = new Location[1];
                java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
                try {
                    lm.getCurrentLocation(p, null, ctx.getMainExecutor(), l -> { got[0] = l; done.countDown(); });
                    done.await(12, java.util.concurrent.TimeUnit.SECONDS);
                } catch (Exception ignored) {}
                if (got[0] != null) { fresh = got[0]; break; }
            }
        }
        Location l = fresh != null ? fresh : lastLocation();
        if (l == null) return "No position yet. Ask the user to turn on Location.";
        StringBuilder sb = new StringBuilder();
        sb.append(String.format(Locale.US, "Latitude %.5f, longitude %.5f, accurate to about %.0f m", l.getLatitude(), l.getLongitude(), l.getAccuracy()));
        if (l.hasAltitude()) sb.append(String.format(Locale.US, ", altitude %.0f m", l.getAltitude()));
        if (l.hasSpeed() && l.getSpeed() > 0.5f) sb.append(String.format(Locale.US, ", moving %.0f km/h", l.getSpeed() * 3.6));
        sb.append(", from ").append(l.getProvider()).append(".");
        try {
            java.util.List<android.location.Address> ad = new android.location.Geocoder(ctx, Locale.getDefault())
                    .getFromLocation(l.getLatitude(), l.getLongitude(), 1);
            if (ad != null && !ad.isEmpty()) sb.append(" Address: ").append(ad.get(0).getAddressLine(0)).append(".");
        } catch (Exception ignored) {}
        return sb.toString();
    }

    private Location lastLocation() {
        if (ctx.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) != PackageManager.PERMISSION_GRANTED) return null;
        LocationManager lm = (LocationManager) ctx.getSystemService(Context.LOCATION_SERVICE);
        Location best = null;
        for (String p : lm.getProviders(true)) {
            Location l = lm.getLastKnownLocation(p);
            if (l != null && (best == null || l.getTime() > best.getTime())) best = l;
        }
        return best;
    }

    // ---------- Calendar (phone calendars, incl. synced Google) ----------

    private String listEvents(int ahead, int back) {
        ahead = Math.max(1, Math.min(31, ahead));
        long now = System.currentTimeMillis();
        long from = now - Math.max(0, back) * 86400000L, to = now + ahead * 86400000L;
        Uri.Builder b = CalendarContract.Instances.CONTENT_URI.buildUpon();
        ContentUris.appendId(b, from);
        ContentUris.appendId(b, to);
        String[] cols = {CalendarContract.Instances.TITLE, CalendarContract.Instances.BEGIN, CalendarContract.Instances.END,
                CalendarContract.Instances.EVENT_LOCATION, CalendarContract.Instances.ALL_DAY};
        SimpleDateFormat f = new SimpleDateFormat("EEE MMM d, h:mm a", Locale.US);
        StringBuilder sb = new StringBuilder();
        int n = 0;
        try (Cursor c = ctx.getContentResolver().query(b.build(), cols, null, null, CalendarContract.Instances.BEGIN + " ASC")) {
            while (c != null && c.moveToNext() && n < 40) {
                n++;
                boolean allDay = c.getInt(4) == 1;
                sb.append("- ").append(c.getString(0)).append(" | ")
                  .append(allDay ? "all day " + new SimpleDateFormat("EEE MMM d", Locale.US).format(new Date(c.getLong(1)))
                                 : f.format(new Date(c.getLong(1))) + " to " + new SimpleDateFormat("h:mm a", Locale.US).format(new Date(c.getLong(2))));
                String loc = c.getString(3);
                if (loc != null && !loc.isEmpty()) sb.append(" | ").append(loc);
                sb.append('\n');
            }
        }
        return n == 0 ? "No events in that range." : sb.toString();
    }

    private String createEvent(JSONObject a) throws Exception {
        if (!approved(a, "calendar")) return "Not added. Read the event back to the user and get a yes first.";
        long calId = -1;
        String[] cols = {CalendarContract.Calendars._ID, CalendarContract.Calendars.IS_PRIMARY};
        try (Cursor c = ctx.getContentResolver().query(CalendarContract.Calendars.CONTENT_URI, cols,
                CalendarContract.Calendars.VISIBLE + "=1 AND " + CalendarContract.Calendars.CALENDAR_ACCESS_LEVEL + ">="
                        + CalendarContract.Calendars.CAL_ACCESS_CONTRIBUTOR, null, null)) {
            while (c != null && c.moveToNext()) {
                if (calId < 0 || c.getInt(1) == 1) calId = c.getLong(0);
                if (c.getInt(1) == 1) break;
            }
        }
        if (calId < 0) return "No writable calendar on this phone.";
        ZoneId zone = ZoneId.systemDefault();
        long start = LocalDateTime.parse(a.getString("start")).atZone(zone).toInstant().toEpochMilli();
        long end = LocalDateTime.parse(a.getString("end")).atZone(zone).toInstant().toEpochMilli();
        ContentValues v = new ContentValues();
        v.put(CalendarContract.Events.CALENDAR_ID, calId);
        v.put(CalendarContract.Events.TITLE, a.getString("title"));
        v.put(CalendarContract.Events.DTSTART, start);
        v.put(CalendarContract.Events.DTEND, end);
        v.put(CalendarContract.Events.EVENT_TIMEZONE, TimeZone.getDefault().getID());
        if (!a.optString("location").isEmpty()) v.put(CalendarContract.Events.EVENT_LOCATION, a.optString("location"));
        Uri u = ctx.getContentResolver().insert(CalendarContract.Events.CONTENT_URI, v);
        return u == null ? "The calendar refused the event." : "Added to the calendar.";
    }

    // ---------- Email (IMAP/SMTP, e.g. Gmail with an app password) ----------

    private Session mailSession(boolean smtp) {
        String host = prefs.getString("mail_host", "gmail.com");
        Properties p = new Properties();
        if (smtp) {
            p.put("mail.smtp.host", "smtp." + host);
            p.put("mail.smtp.port", "587");
            p.put("mail.smtp.auth", "true");
            p.put("mail.smtp.starttls.enable", "true");
        } else {
            p.put("mail.imaps.host", "imap." + host);
            p.put("mail.imaps.port", "993");
        }
        p.put("mail.imaps.timeout", "20000");
        p.put("mail.smtp.timeout", "20000");
        return Session.getInstance(p);
    }

    private String mailUser() { return prefs.getString("mail_user", "").trim(); }
    private String mailPass() { return prefs.getString("mail_pass", "").replace(" ", ""); }

    private String listEmails(int count, boolean unread, String search) throws Exception {
        if (mailUser().isEmpty() || mailPass().isEmpty())
            return "Email isn't set up. Tell the user to add their email address and an app password in Settings.";
        count = Math.max(1, Math.min(15, count));
        Store store = mailSession(false).getStore("imaps");
        store.connect("imap." + prefs.getString("mail_host", "gmail.com"), mailUser(), mailPass());
        try {
            Folder inbox = store.getFolder("INBOX");
            inbox.open(Folder.READ_ONLY);
            Message[] msgs;
            SearchTerm term = null;
            if (!search.isEmpty()) term = new OrTerm(new SubjectTerm(search), new FromStringTerm(search));
            if (unread) {
                SearchTerm u = new FlagTerm(new javax.mail.Flags(javax.mail.Flags.Flag.SEEN), false);
                term = term == null ? u : new javax.mail.search.AndTerm(term, u);
            }
            if (term != null) msgs = inbox.search(term);
            else {
                int total = inbox.getMessageCount();
                msgs = total == 0 ? new Message[0] : inbox.getMessages(Math.max(1, total - count + 1), total);
            }
            StringBuilder sb = new StringBuilder();
            SimpleDateFormat f = new SimpleDateFormat("EEE MMM d, h:mm a", Locale.US);
            int shown = 0;
            for (int i = msgs.length - 1; i >= 0 && shown < count; i--, shown++) {
                Message m = msgs[i];
                Address[] from = m.getFrom();
                sb.append("- From: ").append(from != null && from.length > 0 ? from[0].toString() : "?")
                  .append(" | ").append(m.getSentDate() != null ? f.format(m.getSentDate()) : "")
                  .append(" | Subject: ").append(m.getSubject()).append('\n');
                String text = textOf(m);
                if (text != null) {
                    text = text.replaceAll("\\s+", " ").trim();
                    sb.append("  ").append(text.length() > 300 ? text.substring(0, 300) + "..." : text).append('\n');
                }
            }
            inbox.close(false);
            return shown == 0 ? "No matching emails." : sb.toString();
        } finally {
            store.close();
        }
    }

    private static String textOf(Part p) throws Exception {
        if (p.isMimeType("text/plain")) return String.valueOf(p.getContent());
        if (p.isMimeType("text/html")) return String.valueOf(p.getContent()).replaceAll("<[^>]+>", " ");
        if (p.isMimeType("multipart/*")) {
            Multipart mp = (Multipart) p.getContent();
            String html = null;
            for (int i = 0; i < mp.getCount(); i++) {
                Part b = mp.getBodyPart(i);
                if (b.isMimeType("text/plain")) return String.valueOf(b.getContent());
                String t = textOf(b);
                if (t != null && html == null) html = t;
            }
            return html;
        }
        return null;
    }

    private String sendEmail(JSONObject a) throws Exception {
        if (!approved(a, "email")) return "Not sent. Read the email back to the user and get a yes first.";
        if (mailUser().isEmpty() || mailPass().isEmpty())
            return "Email isn't set up. Tell the user to add their email address and an app password in Settings.";
        Session s = mailSession(true);
        MimeMessage m = new MimeMessage(s);
        m.setFrom(new InternetAddress(mailUser()));
        m.setRecipients(Message.RecipientType.TO, InternetAddress.parse(a.getString("to")));
        m.setSubject(a.getString("subject"));
        m.setText(a.getString("body"));
        Transport.send(m, mailUser(), mailPass());
        return "Sent.";
    }

    // ---------- GitHub (personal access token) ----------

    String githubGet(String path) throws Exception { return gh("GET", path, null); }

    String githubRaw(String path) throws Exception { return gh("GET", path, null, "application/vnd.github.raw"); }

    private String gh(String method, String path, JSONObject body) throws Exception {
        return gh(method, path, body, "application/vnd.github+json");
    }

    private String gh(String method, String path, JSONObject body, String accept) throws Exception {
        String token = prefs.getString("github_token", "").trim();
        if (token.isEmpty()) throw new Exception("GitHub isn't set up. Tell the user to add a GitHub token in Settings.");
        HttpURLConnection c = (HttpURLConnection) new URL("https://api.github.com" + path).openConnection();
        c.setRequestMethod(method);
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestProperty("Authorization", "Bearer " + token);
        c.setRequestProperty("Accept", accept);
        c.setRequestProperty("User-Agent", "CallVarsAI14");
        if (body != null) {
            c.setDoOutput(true);
            c.setRequestProperty("Content-Type", "application/json");
            try (OutputStream o = c.getOutputStream()) { o.write(body.toString().getBytes(StandardCharsets.UTF_8)); }
        }
        return read(c);
    }

    private String repoPath(String repo) throws Exception {
        if (repo == null || repo.isEmpty()) throw new Exception("Which repo?");
        if (repo.contains("/")) return repo;
        if (githubLogin == null) githubLogin = new JSONObject(gh("GET", "/user", null)).getString("login");
        return githubLogin + "/" + repo;
    }

    private String github(JSONObject a) throws Exception {
        String action = a.optString("action");
        String branch = a.optString("branch", "");
        switch (action) {
            case "list_repos": {
                JSONArray r = new JSONArray(gh("GET", "/user/repos?sort=updated&per_page=40", null));
                StringBuilder sb = new StringBuilder();
                for (int i = 0; i < r.length(); i++) {
                    JSONObject o = r.getJSONObject(i);
                    sb.append("- ").append(o.getString("full_name")).append(o.optBoolean("private") ? " (private)" : "")
                      .append(" | updated ").append(o.optString("pushed_at")).append('\n');
                }
                return sb.toString();
            }
            case "list_issues":
            case "list_pulls": {
                String kind = action.equals("list_issues") ? "issues" : "pulls";
                JSONArray r = new JSONArray(gh("GET", "/repos/" + repoPath(a.optString("repo")) + "/" + kind + "?state=open&per_page=20", null));
                StringBuilder sb = new StringBuilder();
                for (int i = 0; i < r.length(); i++) {
                    JSONObject o = r.getJSONObject(i);
                    if (kind.equals("issues") && o.has("pull_request")) continue;
                    sb.append("- #").append(o.getInt("number")).append(' ').append(o.getString("title"))
                      .append(o.optBoolean("draft") ? " (draft)" : "").append('\n');
                }
                return sb.length() == 0 ? "None open." : sb.toString();
            }
            case "create_issue": {
                if (!approved(a, "github")) return "Not created. Tell the user what you'll file and get a yes first.";
                JSONObject o = new JSONObject(gh("POST", "/repos/" + repoPath(a.optString("repo")) + "/issues",
                        new JSONObject().put("title", a.getString("title")).put("body", a.optString("body", ""))));
                return "Created issue #" + o.getInt("number") + ": " + o.optString("html_url");
            }
            case "read_file": {
                String q = branch.isEmpty() ? "" : "?ref=" + URLEncoder.encode(branch, "UTF-8");
                JSONObject o = new JSONObject(gh("GET", "/repos/" + repoPath(a.optString("repo")) + "/contents/" + a.getString("path") + q, null));
                String text = new String(Base64.decode(o.optString("content", ""), Base64.DEFAULT), StandardCharsets.UTF_8);
                return text.length() > 8000 ? text.substring(0, 8000) + "\n[truncated]" : text;
            }
            case "write_file": {
                if (!approved(a, "github")) return "Not written. Tell the user which repo, file and branch, and get a yes first.";
                String rp = repoPath(a.optString("repo"));
                String path = a.getString("path");
                String sha = null;
                try {
                    String q = branch.isEmpty() ? "" : "?ref=" + URLEncoder.encode(branch, "UTF-8");
                    sha = new JSONObject(gh("GET", "/repos/" + rp + "/contents/" + path + q, null)).optString("sha", null);
                } catch (Exception ignored) {
                }
                JSONObject body = new JSONObject()
                        .put("message", a.optString("message", "Update " + path + " from AIDoors9 app"))
                        .put("content", Base64.encodeToString(a.getString("content").getBytes(StandardCharsets.UTF_8), Base64.NO_WRAP));
                if (sha != null) body.put("sha", sha);
                if (!branch.isEmpty()) body.put("branch", branch);
                JSONObject o = new JSONObject(gh("PUT", "/repos/" + rp + "/contents/" + path, body));
                return "Committed " + path + " to " + rp + ": " + o.getJSONObject("commit").optString("html_url");
            }
            default:
                return "Unknown GitHub action " + action;
        }
    }

    // ---------- Call_Vars engine ----------

    private String solve(JSONObject a) throws Exception {
        StringBuilder cmd = new StringBuilder("solve ").append(a.getString("goal"));
        JSONObject vars = a.optJSONObject("variables");
        if (vars != null) {
            JSONArray names = vars.names();
            for (int i = 0; names != null && i < names.length(); i++)
                cmd.append(' ').append(names.getString(i)).append('=').append(vars.getDouble(names.getString(i)));
        }
        String r = NativeEngine.solve(cmd.toString());
        return r.isEmpty() ? "Couldn't parse that." : r;
    }

    // ---------- HTTP ----------

    static String get(String url, String auth) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(20000);
        if (auth != null) c.setRequestProperty("Authorization", auth);
        return read(c);
    }

    private static String read(HttpURLConnection c) throws Exception {
        int code = c.getResponseCode();
        InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        if (in != null) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            in.close();
        }
        String text = out.toString("UTF-8");
        if (code >= 400) throw new Exception("HTTP " + code + ": " + (text.length() > 300 ? text.substring(0, 300) : text));
        return text;
    }
}
