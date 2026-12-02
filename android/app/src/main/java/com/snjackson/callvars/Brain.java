package com.snjackson.callvars;

import android.content.Context;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * What the AI knows: built-in knowledge about the user and their work, what it
 * learned from their GitHub, and facts it remembers from conversations.
 */
final class Brain {
    private static final int MAX_FACTS = 120;
    private final File file;
    private final String knowledge;
    private final List<String> facts = new ArrayList<>();
    private String github = "";
    private long githubAt;

    Brain(Context ctx) {
        file = new File(ctx.getFilesDir(), "brain.json");
        knowledge = asset(ctx, "knowledge.md");
        load();
    }

    synchronized String promptSection() {
        StringBuilder sb = new StringBuilder("\n\nWhat you know (use it naturally, never recite it):\n").append(knowledge);
        if (!github.isEmpty()) sb.append("\nThe user's GitHub projects:\n").append(github);
        if (!facts.isEmpty()) {
            sb.append("\nThings you remember about the user:\n");
            for (String f : facts) sb.append("- ").append(f).append('\n');
        }
        sb.append("\nWhen you learn something lasting about the user (a preference, a person in their life, a goal, a "
                + "project detail), save it with the remember tool. If they ask you to forget something, use forget.");
        return sb.toString();
    }

    synchronized List<String> facts() { return new ArrayList<>(facts); }

    synchronized String githubSummary() { return github; }

    synchronized boolean githubStale() { return System.currentTimeMillis() - githubAt > 24 * 3600 * 1000L; }

    synchronized String remember(String fact) {
        fact = fact == null ? "" : fact.trim();
        if (fact.isEmpty()) return "Nothing to remember.";
        String low = fact.toLowerCase(Locale.ROOT);
        for (String f : facts) if (f.toLowerCase(Locale.ROOT).equals(low)) return "Already known.";
        facts.add(fact);
        while (facts.size() > MAX_FACTS) facts.remove(0);
        save();
        return "Remembered.";
    }

    synchronized String forget(String text) {
        String low = text == null ? "" : text.toLowerCase(Locale.ROOT).trim();
        if (low.isEmpty()) return "Forget what?";
        int before = facts.size();
        facts.removeIf(f -> f.toLowerCase(Locale.ROOT).contains(low));
        save();
        return before == facts.size() ? "I didn't have anything like that." : "Forgotten (" + (before - facts.size()) + ").";
    }

    synchronized void replaceFacts(List<String> newFacts) {
        facts.clear();
        for (String f : newFacts) if (!f.trim().isEmpty()) facts.add(f.trim());
        save();
    }

    synchronized void setGithub(String summary) {
        github = summary == null ? "" : summary;
        githubAt = System.currentTimeMillis();
        save();
    }

    /** Learns the user's repos (names, languages, descriptions, README openings) with their token. */
    String learnFromGitHub(Tools tools) {
        try {
            JSONArray repos = new JSONArray(tools.githubGet("/user/repos?affiliation=owner&sort=pushed&per_page=100"));
            StringBuilder sb = new StringBuilder();
            int readmes = 0;
            for (int i = 0; i < repos.length(); i++) {
                JSONObject r = repos.getJSONObject(i);
                String name = r.getString("name");
                sb.append("- ").append(name);
                if (!r.isNull("language")) sb.append(" (").append(r.getString("language")).append(")");
                if (!r.isNull("description") && !r.getString("description").trim().isEmpty())
                    sb.append(": ").append(r.getString("description").trim());
                if (readmes < 25 && !r.optBoolean("fork")) {
                    try {
                        String md = tools.githubRaw("/repos/" + r.getString("full_name") + "/readme");
                        md = md.replaceAll("(?s)```.*?```", " ").replaceAll("[#*>`_\\[\\]|-]", " ").replaceAll("\\s+", " ").trim();
                        if (!md.isEmpty()) sb.append(" | README: ").append(md.length() > 220 ? md.substring(0, 220) + "..." : md);
                        readmes++;
                    } catch (Exception ignored) {
                    }
                }
                sb.append('\n');
            }
            setGithub(sb.toString());
            return "Learned " + repos.length() + " repos from GitHub.";
        } catch (Exception e) {
            return "GitHub: " + e.getMessage();
        }
    }

    /** After a call, asks the model which lasting facts about the user came up, and keeps them. */
    void learnFromCall(AiClient ai, String transcript) {
        if (!ai.configured() || transcript.length() < 80) return;
        try {
            String known = String.join("\n", facts());
            String out = ai.complete(
                    "You extract lasting facts about the user from a conversation: preferences, people in their life, goals, "
                            + "projects, how they like to be helped. Skip small talk, one-off requests, and anything already known. "
                            + "Answer with only a JSON array of short sentences, or [] when there is nothing new.",
                    "Already known:\n" + known + "\n\nConversation:\n" + transcript);
            int a = out.indexOf('['), b = out.lastIndexOf(']');
            if (a < 0 || b <= a) return;
            JSONArray arr = new JSONArray(out.substring(a, b + 1));
            for (int i = 0; i < arr.length() && i < 10; i++) remember(arr.optString(i));
        } catch (Exception ignored) {
        }
    }

    private void load() {
        try {
            if (!file.exists()) return;
            JSONObject o = new JSONObject(new String(java.nio.file.Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8));
            JSONArray f = o.optJSONArray("facts");
            for (int i = 0; f != null && i < f.length(); i++) facts.add(f.getString(i));
            github = o.optString("github", "");
            githubAt = o.optLong("github_at", 0);
        } catch (Exception ignored) {
        }
    }

    private void save() {
        try (FileOutputStream o = new FileOutputStream(file)) {
            JSONObject j = new JSONObject().put("facts", new JSONArray(facts)).put("github", github).put("github_at", githubAt);
            o.write(j.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }
    }

    private static String asset(Context ctx, String name) {
        try (InputStream in = ctx.getAssets().open(name)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toString("UTF-8");
        } catch (Exception e) {
            return "";
        }
    }
}
