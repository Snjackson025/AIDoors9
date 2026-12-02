package com.snjackson.callvars;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/** Chat and speech-to-text with any OpenAI-compatible service. */
final class AiClient {
    String key = "", chatUrl = "https://api.openai.com/v1/chat/completions", model = "gpt-4o-mini",
           sttModel = "whisper-1";
    private final List<JSONObject> history = new ArrayList<>();
    private String systemPrompt = "";

    boolean configured() { return key != null && !key.trim().isEmpty(); }

    synchronized void setSystemPrompt(String prompt) {
        systemPrompt = prompt;
    }

    synchronized void reset() { history.clear(); }

    Tools tools;
    Brain brain;

    /** A one-off completion with no history or tools. */
    String complete(String system, String user) throws Exception {
        JSONArray messages = new JSONArray().put(msg("system", system)).put(msg("user", user));
        JSONObject body = new JSONObject().put("model", model).put("messages", messages);
        String response = post(chatUrl, "application/json", body.toString().getBytes(StandardCharsets.UTF_8));
        JSONObject m = new JSONObject(response).getJSONArray("choices").getJSONObject(0).getJSONObject("message");
        return m.isNull("content") ? "" : m.optString("content", "");
    }

    /** Looks at one picture and answers a question about it. */
    String see(String dataUrl, String question) throws Exception {
        JSONArray content = new JSONArray()
                .put(new JSONObject().put("type", "text").put("text", question))
                .put(new JSONObject().put("type", "image_url").put("image_url", new JSONObject().put("url", dataUrl).put("detail", "high")));
        JSONArray messages = new JSONArray()
                .put(msg("system", "Describe what the camera sees plainly and concretely: the place, objects, people (without guessing identity), text you can read, lighting, anything notable. Answer the question if one is asked."))
                .put(new JSONObject().put("role", "user").put("content", content));
        JSONObject body = new JSONObject().put("model", model).put("messages", messages);
        JSONObject m = new JSONObject(post(chatUrl, "application/json", body.toString().getBytes(StandardCharsets.UTF_8)))
                .getJSONArray("choices").getJSONObject(0).getJSONObject("message");
        return m.isNull("content") ? "" : m.optString("content", "");
    }

    /** Asks ChatGPT (OpenAI) directly, with a stronger model, for a second opinion. */
    String askChatGpt(String question) throws Exception {
        JSONArray messages = new JSONArray().put(msg("user", question));
        JSONObject body = new JSONObject().put("model", "gpt-4o").put("messages", messages);
        String url = chatUrl.contains("openai.com") ? chatUrl : "https://api.openai.com/v1/chat/completions";
        JSONObject m = new JSONObject(post(url, "application/json", body.toString().getBytes(StandardCharsets.UTF_8)))
                .getJSONArray("choices").getJSONObject(0).getJSONObject("message");
        return m.isNull("content") ? "" : m.optString("content", "");
    }

    private final List<JSONObject> pendingImages = new ArrayList<>();
    private final StringBuilder pendingText = new StringBuilder();

    /** Attaches a picture (data: URL) to the next message. */
    synchronized void attachImage(String dataUrl) {
        try {
            pendingImages.add(new JSONObject().put("type", "image_url")
                    .put("image_url", new JSONObject().put("url", dataUrl).put("detail", "low")));
        } catch (Exception ignored) {
        }
    }

    /** Attaches text (a transcript, a file) to the next message. */
    synchronized void attachText(String text) { pendingText.append(text).append("\n\n"); }

    synchronized boolean hasAttachments() { return !pendingImages.isEmpty() || pendingText.length() > 0; }

    interface ToolNotice { void using(String toolName); }
    ToolNotice notice;

    synchronized String ask(String userText) throws Exception {
        int mark = history.size();
        int images = pendingImages.size();
        String fullText = pendingText.length() > 0 ? pendingText + userText : userText;
        if (images > 0) {
            JSONArray parts = new JSONArray().put(new JSONObject().put("type", "text").put("text", fullText));
            for (JSONObject img : pendingImages) parts.put(img);
            history.add(new JSONObject().put("role", "user").put("content", parts));
        } else history.add(msg("user", fullText));
        pendingImages.clear();
        pendingText.setLength(0);
        try {
            for (int round = 0; round < 16; round++) {
                JSONArray messages = new JSONArray();
                String now = new java.text.SimpleDateFormat("EEEE, MMMM d, yyyy, h:mm a z", java.util.Locale.US)
                        .format(new java.util.Date());
                messages.put(msg("system", systemPrompt + " Right now it is " + now + "."
                        + (tools != null ? tools.agencyNote() : "")
                        + (brain != null ? brain.promptSection() : "")));
                int from = Math.max(0, history.size() - 40);
                while (from > 0 && from < history.size() && !"user".equals(history.get(from).optString("role"))) from--;
                for (int i = from; i < history.size(); i++) messages.put(history.get(i));
                JSONObject body = new JSONObject().put("model", model).put("messages", messages);
                if (tools != null) body.put("tools", tools.schema());
                String response = post(chatUrl, "application/json", body.toString().getBytes(StandardCharsets.UTF_8));
                JSONObject message = new JSONObject(response).getJSONArray("choices").getJSONObject(0).getJSONObject("message");
                JSONArray calls = message.optJSONArray("tool_calls");
                if (calls != null && calls.length() > 0 && tools != null) {
                    JSONObject keep = new JSONObject().put("role", "assistant").put("tool_calls", calls);
                    keep.put("content", message.isNull("content") ? JSONObject.NULL : message.optString("content"));
                    history.add(keep);
                    for (int i = 0; i < calls.length(); i++) {
                        JSONObject call = calls.getJSONObject(i);
                        JSONObject f = call.getJSONObject("function");
                        if (notice != null) notice.using(f.optString("name"));
                        String result = tools.run(f.optString("name"), f.optString("arguments", "{}"));
                        history.add(new JSONObject().put("role", "tool").put("tool_call_id", call.getString("id")).put("content", result));
                    }
                    continue;
                }
                String reply = message.isNull("content") ? "" : message.optString("content", "").trim();
                if (reply.isEmpty()) reply = "Done.";
                history.add(msg("assistant", reply));
                // Keep later requests small: the pictures were seen once, a note stays.
                if (images > 0) history.set(mark, msg("user", fullText + " [shared " + images + " picture(s)]"));
                return reply;
            }
            String reply = "That took more steps than I expected. Want me to try again?";
            history.add(msg("assistant", reply));
            return reply;
        } catch (Exception e) {
            while (history.size() > mark) history.remove(history.size() - 1);
            throw e;
        }
    }

    /** After an interruption, keep only what was actually heard of the last reply. */
    synchronized void markLastReplyCut(String heardPart) {
        if (history.isEmpty()) return;
        JSONObject last = history.get(history.size() - 1);
        if (!"assistant".equals(last.optString("role"))) return;
        history.set(history.size() - 1, msg("assistant", (heardPart.isEmpty() ? "" : heardPart + " ") + "[cut off]"));
    }

    String transcribe(byte[] wav) throws Exception { return transcribeFile(wav, "turn.wav", "audio/wav"); }

    String transcribeFile(byte[] data, String filename, String mime) throws Exception {
        String url = chatUrl.contains("/chat/completions")
                ? chatUrl.replace("/chat/completions", "/audio/transcriptions")
                : chatUrl;
        String boundary = "----callvars" + System.nanoTime();
        ByteArrayOutputStream b = new ByteArrayOutputStream();
        String head = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"model\"\r\n\r\n" + sttModel + "\r\n"
                + "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" + filename + "\"\r\n"
                + "Content-Type: " + mime + "\r\n\r\n";
        b.write(head.getBytes(StandardCharsets.UTF_8));
        b.write(data);
        b.write(("\r\n--" + boundary + "--\r\n").getBytes(StandardCharsets.UTF_8));
        String response = post(url, "multipart/form-data; boundary=" + boundary, b.toByteArray());
        return new JSONObject(response).optString("text", "").trim();
    }

    /** Draws an image (OpenAI-compatible /images/generations). Returns PNG bytes. */
    byte[] image(String prompt, String size) throws Exception {
        String url = chatUrl.contains("/chat/completions") ? chatUrl.replace("/chat/completions", "/images/generations") : chatUrl;
        JSONObject body = new JSONObject().put("model", "gpt-image-1").put("prompt", prompt).put("size", size).put("n", 1);
        JSONObject r = new JSONObject(post(url, "application/json", body.toString().getBytes(StandardCharsets.UTF_8)));
        JSONObject d = r.getJSONArray("data").getJSONObject(0);
        if (d.has("b64_json")) return android.util.Base64.decode(d.getString("b64_json"), android.util.Base64.DEFAULT);
        try (InputStream in = new URL(d.getString("url")).openStream()) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    /** Natural AI speech (OpenAI-compatible /audio/speech). Returns mp3 bytes. */
    byte[] speech(String text, String voice) throws Exception {
        String url = chatUrl.contains("/chat/completions") ? chatUrl.replace("/chat/completions", "/audio/speech") : chatUrl;
        JSONObject body = new JSONObject().put("model", "gpt-4o-mini-tts").put("voice", voice)
                .put("input", text).put("response_format", "mp3")
                .put("instructions", "Speak casually and warmly, like a friend on a video call.");
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(60000);
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setRequestProperty("Content-Type", "application/json");
        c.setRequestProperty("Authorization", "Bearer " + key.trim());
        try (OutputStream o = c.getOutputStream()) { o.write(body.toString().getBytes(StandardCharsets.UTF_8)); }
        int code = c.getResponseCode();
        InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream();
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        if (in != null) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            in.close();
        }
        if (code >= 400) throw new Exception("HTTP " + code);
        return out.toByteArray();
    }

    private String post(String url, String contentType, byte[] body) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(120000);
        c.setRequestMethod("POST");
        c.setDoOutput(true);
        c.setRequestProperty("Content-Type", contentType);
        c.setRequestProperty("Authorization", "Bearer " + key.trim());
        try (OutputStream o = c.getOutputStream()) { o.write(body); }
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
        if (code >= 400) throw new Exception("HTTP " + code + ": " + (text.length() > 200 ? text.substring(0, 200) : text));
        return text;
    }

    private static JSONObject msg(String role, String content) {
        try {
            return new JSONObject().put("role", role).put("content", content);
        } catch (Exception e) {
            throw new RuntimeException(e);
        }
    }

    static byte[] wav(short[] pcm, int rate) {
        int bytes = pcm.length * 2;
        byte[] out = new byte[44 + bytes];
        java.nio.ByteBuffer bb = java.nio.ByteBuffer.wrap(out).order(java.nio.ByteOrder.LITTLE_ENDIAN);
        bb.put("RIFF".getBytes()).putInt(36 + bytes).put("WAVE".getBytes())
          .put("fmt ".getBytes()).putInt(16).putShort((short) 1).putShort((short) 1).putInt(rate)
          .putInt(rate * 2).putShort((short) 2).putShort((short) 16)
          .put("data".getBytes()).putInt(bytes);
        for (short s : pcm) bb.putShort(s);
        return out;
    }
}
