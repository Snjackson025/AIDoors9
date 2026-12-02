package com.snjackson.callvars;

import android.app.Activity;
import android.graphics.Outline;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.view.Surface;
import android.view.TextureView;
import android.view.View;
import android.view.ViewOutlineProvider;

/** The small "you" window in the corner: the front camera, like a video call. */
@SuppressWarnings("deprecation")
final class SelfView extends TextureView implements TextureView.SurfaceTextureListener {
    private final Activity activity;
    private Camera camera;
    private boolean wanted;

    SelfView(Activity a) {
        super(a);
        activity = a;
        setSurfaceTextureListener(this);
        setOutlineProvider(new ViewOutlineProvider() {
            @Override public void getOutline(View v, Outline o) {
                o.setRoundRect(0, 0, v.getWidth(), v.getHeight(), 14 * v.getResources().getDisplayMetrics().density);
            }
        });
        setClipToOutline(true);
    }

    void start() {
        wanted = true;
        if (isAvailable()) open(getSurfaceTexture());
    }

    void stop() {
        wanted = false;
        close();
    }

    private void open(SurfaceTexture st) {
        if (camera != null || !wanted) return;
        try {
            int id = -1;
            Camera.CameraInfo info = new Camera.CameraInfo();
            for (int i = 0; i < Camera.getNumberOfCameras(); i++) {
                Camera.getCameraInfo(i, info);
                if (info.facing == Camera.CameraInfo.CAMERA_FACING_FRONT) { id = i; break; }
            }
            if (id < 0) return;
            Camera.getCameraInfo(id, info);
            camera = Camera.open(id);
            int rotation = activity.getWindowManager().getDefaultDisplay().getRotation();
            int degrees = rotation == Surface.ROTATION_90 ? 90 : rotation == Surface.ROTATION_180 ? 180
                    : rotation == Surface.ROTATION_270 ? 270 : 0;
            camera.setDisplayOrientation((360 - (info.orientation + degrees) % 360) % 360);
            camera.setPreviewTexture(st);
            camera.startPreview();
        } catch (Exception e) {
            close();
        }
    }

    private void close() {
        if (camera != null) {
            try { camera.stopPreview(); camera.release(); } catch (Exception ignored) {}
            camera = null;
        }
    }

    @Override public void onSurfaceTextureAvailable(SurfaceTexture st, int w, int h) { open(st); }
    @Override public void onSurfaceTextureSizeChanged(SurfaceTexture st, int w, int h) {}
    @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture st) { close(); return true; }
    @Override public void onSurfaceTextureUpdated(SurfaceTexture st) {}
}
