package com.snjackson.callvars;

import java.util.Arrays;

/**
 * Turn-taking for a live conversation: voice activity, backchannel moments,
 * end of turn, and barge-in. Same logic as TurnTaker in VoiceAgent.h.
 */
final class TurnTaker {
    static final int NONE = 0, USER_STARTED = 1, BACKCHANNEL = 2, USER_FINISHED = 3, BARGE_IN = 4;
    static final int SAMPLE_RATE = 16000;

    int endOfTurnMs = 650, backchannelGapMs = 240, backchannelMinTalkMs = 1600,
        backchannelCooldownMs = 4500, bargeInMs = 220, minUtteranceMs = 300;
    double speechAboveNoiseDb = 12, bargeInExtraDb = 10;

    private double level = -90, noise = -60, echo = -60;
    private boolean talking, gapUsed;
    private int onsetMs, talkMs, silentMs, agentMs, sinceBackchannel = 1 << 20;
    private short[] preRoll = new short[0];
    private short[] utt = new short[SAMPLE_RATE * 4];
    private int uttLen;

    int feed(short[] s, int n, boolean agentSpeaking) {
        if (n <= 0) return NONE;
        double sum = 0;
        for (int i = 0; i < n; i++) sum += (double) s[i] * s[i];
        double rms = Math.sqrt(sum / n) / 32768.0;
        level = 20.0 * Math.log10(rms + 1e-9);
        int ms = n * 1000 / SAMPLE_RATE;

        if (level < noise) noise = noise * 0.7 + level * 0.3;
        else if (!talking) noise += 0.02 * ms / 20.0;
        if (noise < -90) noise = -90;

        boolean loud = level > noise + speechAboveNoiseDb && level > -55.0;
        if (agentSpeaking) {
            if (agentMs < 400) echo = agentMs == 0 ? level : Math.max(echo, level);
            else if (level < echo) echo = echo * 0.95 + level * 0.05;
            else if (onsetMs == 0) echo += 0.05;
            agentMs += ms;
        } else {
            agentMs = 0;
            echo = noise;
        }
        boolean veryLoud = loud && agentMs >= 400 && level > echo + bargeInExtraDb;

        int keep = SAMPLE_RATE * 3 / 10;
        int newLen = Math.min(keep, preRoll.length + n);
        short[] pr = new short[newLen];
        int fromS = Math.min(n, newLen), fromOld = newLen - fromS;
        System.arraycopy(preRoll, preRoll.length - fromOld, pr, 0, fromOld);
        System.arraycopy(s, n - fromS, pr, fromOld, fromS);
        preRoll = pr;

        if (sinceBackchannel < 1000000) sinceBackchannel += ms;

        if (!talking) {
            if (agentSpeaking) {
                onsetMs = veryLoud ? onsetMs + ms : 0;
                if (onsetMs >= bargeInMs) { begin(); return BARGE_IN; }
                return NONE;
            }
            onsetMs = loud ? onsetMs + ms : 0;
            if (onsetMs >= 60) { begin(); return USER_STARTED; }
            return NONE;
        }

        append(s, n);
        if (loud) {
            talkMs += silentMs + ms;
            silentMs = 0;
            gapUsed = false;
            return NONE;
        }
        silentMs += ms;
        if (silentMs >= endOfTurnMs) {
            talking = false;
            onsetMs = 0;
            if (talkMs >= minUtteranceMs) return USER_FINISHED;
            uttLen = 0;
            return NONE;
        }
        if (!gapUsed && silentMs >= backchannelGapMs && talkMs >= backchannelMinTalkMs
                && sinceBackchannel >= backchannelCooldownMs && !agentSpeaking) {
            gapUsed = true;
            sinceBackchannel = 0;
            return BACKCHANNEL;
        }
        return NONE;
    }

    boolean userTalking() { return talking; }
    double levelDb() { return level; }

    short[] takeUtterance() {
        short[] out = Arrays.copyOf(utt, uttLen);
        uttLen = 0;
        return out;
    }

    private void begin() {
        talking = true;
        gapUsed = false;
        talkMs = onsetMs;
        silentMs = 0;
        uttLen = 0;
        append(preRoll, preRoll.length);
    }

    private void append(short[] s, int n) {
        if (uttLen + n > utt.length) utt = Arrays.copyOf(utt, Math.max(utt.length * 2, uttLen + n));
        System.arraycopy(s, 0, utt, uttLen, n);
        uttLen += n;
    }
}
