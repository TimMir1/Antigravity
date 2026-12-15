package com.antigravity.solarsystem;

import android.app.Activity;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.opengl.GLUtils;
import android.os.Bundle;
import java.io.InputStream;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("openxr_loader");
        System.loadLibrary("solarsystem");
    }

    native void runXR();
    native void stopXR();

    private Thread renderThread;
    private AudioTrack ambientTrack;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(128); // FLAG_KEEP_SCREEN_ON

        if (checkSelfPermission("com.oculus.permission.HAND_TRACKING") != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{"com.oculus.permission.HAND_TRACKING"}, 101);
        }

        renderThread = new Thread(() -> {
            runXR();
            runOnUiThread(this::finish);
        }, "SolarSystem3DXR");
        renderThread.start();
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (ambientTrack != null && ambientTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
            ambientTrack.pause();
        }
    }

    @Override
    protected void onDestroy() {
        stopXR();
        if (renderThread != null) {
            try {
                renderThread.join(1500);
            } catch (InterruptedException ignored) {
            }
        }
        if (ambientTrack != null) {
            ambientTrack.release();
            ambientTrack = null;
        }
        super.onDestroy();
    }

    int prefs(int v) {
        SharedPreferences p = getPreferences(0);
        if (v >= 0) {
            p.edit().putInt("cfg", v).apply();
        }
        // Default: bit0=Passthrough(1), bit1=Labels(2), bit2=Orbits(4), bit3=AutoReturn(8), bit4=Sound(16) -> 1+2+4+8 = 15
        return p.getInt("cfg", 15);
    }

    synchronized void sound(float pan) {
        if (pan > 1.5f) {
            if (ambientTrack != null && ambientTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
                ambientTrack.pause();
            }
            return;
        }
        if (ambientTrack == null) {
            int n = 48000;
            short[] wave = new short[n];
            for (int i = 0; i < n; i++) {
                double t = 2.0 * Math.PI * i / n;
                double env = 0.85 + 0.15 * Math.sin(t);
                wave[i] = (short) (env * (620 * Math.sin(55 * t) + 360 * Math.sin(110 * t) + 210 * Math.sin(165 * t) + 110 * Math.sin(220 * t)));
            }
            ambientTrack = new AudioTrack(
                AudioManager.STREAM_MUSIC,
                24000,
                AudioFormat.CHANNEL_OUT_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                n * 2,
                AudioTrack.MODE_STATIC
            );
            ambientTrack.write(wave, 0, n);
            ambientTrack.setLoopPoints(0, n, -1);
        }
        float left = Math.max(0.05f, Math.min(1.0f, 0.50f - 0.35f * pan));
        float right = Math.max(0.05f, Math.min(1.0f, 0.50f + 0.35f * pan));
        ambientTrack.setStereoVolume(left, right);
        if (ambientTrack.getPlayState() != AudioTrack.PLAYSTATE_PLAYING) {
            ambientTrack.play();
        }
    }

    void texture(String name) throws Exception {
        Bitmap b;
        if (name.startsWith("@")) {
            String[] lines = name.substring(1).split("\\|");
            int w = 832;
            int rowH = 124;
            int h = rowH * lines.length + 16;
            b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(b);
            Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            float rad = lines.length == 1 ? 52f : 36f;

            p.setShader(new LinearGradient(0, 0, w, h, 0xf2091d34, 0xf0050b1c, Shader.TileMode.CLAMP));
            c.drawRoundRect(6, 6, w - 6, h - 6, rad, rad, p);
            p.setShader(null);

            p.setColor(0xb05ce1ff);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(3.5f);
            c.drawRoundRect(6, 6, w - 6, h - 6, rad, rad, p);

            p.setStyle(Paint.Style.FILL);
            if (lines.length > 1) {
                p.setColor(0x5556c8f5);
                c.drawLine(56, rowH + 6, w - 56, rowH + 6, p);
                p.setColor(0xffffb84d);
                c.drawRoundRect(w / 2f - 48, rowH + 3, w / 2f + 48, rowH + 9, 3, 3, p);
            }

            p.setTextAlign(Paint.Align.CENTER);
            p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            for (int i = 0; i < lines.length; i++) {
                float baseSize = (i == 0) ? 66f : 52f;
                p.setTextSize(baseSize);
                float measured = Math.max(1f, p.measureText(lines[i]));
                if (measured > w - 84) {
                    p.setTextSize(baseSize * (w - 84) / measured);
                }
                if (i == 0) {
                    p.setColor(0xff8ef0ff);
                } else if (i == 1) {
                    p.setColor(0xfff4f8ff);
                } else {
                    p.setColor(0xffffd78a);
                }
                float cy = 8 + i * rowH + rowH * 0.5f - (p.descent() + p.ascent()) * 0.5f;
                c.drawText(lines[i], w * 0.5f, cy, p);
            }
        } else {
            try (InputStream s = getAssets().open(name)) {
                BitmapFactory.Options opts = new BitmapFactory.Options();
                opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                b = BitmapFactory.decodeStream(s, null, opts);
            }
        }
        GLUtils.texImage2D(3553, 0, b, 0); // GL_TEXTURE_2D
        b.recycle();
    }
}
