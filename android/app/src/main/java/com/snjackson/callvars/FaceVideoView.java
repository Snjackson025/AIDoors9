package com.snjackson.callvars;

import android.content.Context;
import android.graphics.Matrix;
import android.graphics.SurfaceTexture;
import android.media.MediaPlayer;
import android.view.Surface;
import android.view.TextureView;
import android.widget.FrameLayout;

import java.io.File;

/**
 * A live face made from two looping clips of the user: one listening, one
 * talking. It crossfades to the talking clip while the AI speaks.
 */
final class FaceVideoView extends FrameLayout {
    private final Loop listen, talk;
    private boolean talking;

    FaceVideoView(Context c) {
        super(c);
        listen = new Loop(c);
        talk = new Loop(c);
        addView(listen.view, new LayoutParams(-1, -1));
        addView(talk.view, new LayoutParams(-1, -1));
        talk.view.setAlpha(0f);
    }

    boolean load(File listenClip, File talkClip) {
        if (!listenClip.exists()) return false;
        listen.set(listenClip);
        talk.set(talkClip.exists() ? talkClip : listenClip);
        return true;
    }

    void setTalking(boolean t) {
        if (t == talking) return;
        talking = t;
        if (t) talk.restart();
        talk.view.animate().alpha(t ? 1f : 0f).setDuration(t ? 140 : 260).start();
    }

    void release() {
        listen.release();
        talk.release();
    }

    private static final class Loop implements TextureView.SurfaceTextureListener {
        final TextureView view;
        private MediaPlayer player;
        private File file;
        private Surface surface;

        Loop(Context c) {
            view = new TextureView(c);
            view.setSurfaceTextureListener(this);
        }

        void set(File f) {
            file = f;
            if (surface != null) start();
        }

        void restart() {
            if (player != null) try { player.seekTo(0); } catch (Exception ignored) {}
        }

        private void start() {
            release();
            if (file == null || surface == null) return;
            try {
                player = new MediaPlayer();
                player.setDataSource(file.getPath());
                player.setSurface(surface);
                player.setLooping(true);
                player.setVolume(0f, 0f);
                player.setOnVideoSizeChangedListener((mp, w, h) -> view.post(() -> fill(w, h)));
                player.setOnPreparedListener(MediaPlayer::start);
                player.prepareAsync();
            } catch (Exception e) {
                release();
            }
        }

        /** Center-crop the clip to fill the screen. */
        private void fill(int vw, int vh) {
            int w = view.getWidth(), h = view.getHeight();
            if (vw <= 0 || vh <= 0 || w <= 0 || h <= 0) return;
            float scale = Math.max((float) w / vw, (float) h / vh);
            Matrix m = new Matrix();
            m.setScale(vw * scale / w, vh * scale / h, w / 2f, h / 2f);
            view.setTransform(m);
        }

        void release() {
            if (player != null) {
                try { player.release(); } catch (Exception ignored) {}
                player = null;
            }
        }

        @Override public void onSurfaceTextureAvailable(SurfaceTexture st, int w, int h) {
            surface = new Surface(st);
            start();
        }

        @Override public void onSurfaceTextureSizeChanged(SurfaceTexture st, int w, int h) {}

        @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture st) {
            release();
            if (surface != null) surface.release();
            surface = null;
            return true;
        }

        @Override public void onSurfaceTextureUpdated(SurfaceTexture st) {}
    }
}
