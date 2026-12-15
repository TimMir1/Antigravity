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
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioManager;
import android.media.AudioTrack;
import android.opengl.GLUtils;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import java.io.InputStream;
import java.util.Locale;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("openxr_loader");
        System.loadLibrary("solarsystem");
    }

    native void runXR();
    native void stopXR();

    private Thread renderThread;
    private AudioTrack ambientTrack;
    private AudioTrack chimeTrack;
    private AudioTrack clickTrack;
    private TextToSpeech tts;
    private volatile boolean ttsReady = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().addFlags(128); // FLAG_KEEP_SCREEN_ON

        if (checkSelfPermission("com.oculus.permission.HAND_TRACKING") != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[]{"com.oculus.permission.HAND_TRACKING"}, 101);
        }

        try {
            tts = new TextToSpeech(getApplicationContext(), status -> {
                if (status == TextToSpeech.SUCCESS && tts != null) {
                    int res = tts.setLanguage(new Locale("ru", "RU"));
                    if (res != TextToSpeech.LANG_MISSING_DATA && res != TextToSpeech.LANG_NOT_SUPPORTED) {
                        tts.setSpeechRate(1.02f);
                        tts.setPitch(0.98f);
                        ttsReady = true;
                    }
                }
            });
        } catch (Throwable ignored) {
        }

        initSfxTracks();

        renderThread = new Thread(() -> {
            runXR();
            runOnUiThread(this::finish);
        }, "SolarSystem3DXR");
        renderThread.start();
    }

    private void initSfxTracks() {
        try {
            AudioAttributes attrs = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                .build();
            AudioFormat fmt = new AudioFormat.Builder()
                .setSampleRate(24000)
                .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                .build();

            // Harmonic cosmic selection chime (0.28s)
            int nChime = 6720;
            short[] wChime = new short[nChime];
            for (int i = 0; i < nChime; i++) {
                double t = i / 24000.0;
                double env = Math.exp(-t * 11.0) * Math.min(1.0, i / 120.0);
                double sig = Math.sin(2.0 * Math.PI * 528.0 * t) * 0.55
                           + Math.sin(2.0 * Math.PI * 792.0 * t) * 0.30
                           + Math.sin(2.0 * Math.PI * 1056.0 * t) * 0.15;
                wChime[i] = (short) (sig * env * 3600);
            }
            chimeTrack = new AudioTrack(attrs, fmt, nChime * 2, AudioTrack.MODE_STATIC, AudioManager.AUDIO_SESSION_ID_GENERATE);
            chimeTrack.write(wChime, 0, nChime);

            // Soft holographic button click (0.07s)
            int nClick = 1680;
            short[] wClick = new short[nClick];
            for (int i = 0; i < nClick; i++) {
                double t = i / 24000.0;
                double env = Math.exp(-t * 48.0);
                double sig = Math.sin(2.0 * Math.PI * 880.0 * t) * 0.7
                           + Math.sin(2.0 * Math.PI * 1320.0 * t) * 0.3;
                wClick[i] = (short) (sig * env * 2800);
            }
            clickTrack = new AudioTrack(attrs, fmt, nClick * 2, AudioTrack.MODE_STATIC, AudioManager.AUDIO_SESSION_ID_GENERATE);
            clickTrack.write(wClick, 0, nClick);
        } catch (Throwable ignored) {
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        if (ambientTrack != null && ambientTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
            ambientTrack.pause();
        }
        if (tts != null && ttsReady) {
            try {
                tts.stop();
            } catch (Throwable ignored) {
            }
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
        if (chimeTrack != null) {
            chimeTrack.release();
            chimeTrack = null;
        }
        if (clickTrack != null) {
            clickTrack.release();
            clickTrack = null;
        }
        if (tts != null) {
            try {
                tts.stop();
                tts.shutdown();
            } catch (Throwable ignored) {
            }
            tts = null;
        }
        super.onDestroy();
    }

    int prefs(int v) {
        SharedPreferences p = getPreferences(0);
        if (v >= 0) {
            p.edit().putInt("cfg3", v).apply();
        }
        // Default: bit0=Passthrough(1), bit1=Labels(2), bit2=Orbits(4), bit3=AutoReturn(8), bit4=Sound(16), bit5=Voice(32)
        // Default ON: Passthrough + Labels + Orbits + AutoReturn + Sound + Voice = 63
        return p.getInt("cfg3", 63);
    }

    void speak(String text) {
        if (!ttsReady || tts == null || text == null) return;
        try {
            if (text.isEmpty()) {
                tts.stop();
            } else {
                tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "planet_info");
            }
        } catch (Throwable ignored) {
        }
    }

    synchronized void sfx(int kind) {
        try {
            AudioTrack tr = (kind == 1) ? chimeTrack : clickTrack;
            if (tr != null) {
                if (tr.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
                    tr.stop();
                }
                tr.reloadStaticData();
                tr.play();
            }
        } catch (Throwable ignored) {
        }
    }

    synchronized void sound(float pan) {
        if (pan > 1.5f) {
            if (ambientTrack != null && ambientTrack.getPlayState() == AudioTrack.PLAYSTATE_PLAYING) {
                ambientTrack.pause();
            }
            return;
        }
        if (ambientTrack == null) {
            int n = 72000;
            short[] wave = new short[n];
            for (int i = 0; i < n; i++) {
                double t = 2.0 * Math.PI * i / n;
                double env = 0.84 + 0.16 * Math.sin(t);
                double sig = 520 * Math.sin(55 * t)
                           + 320 * Math.sin(82.5 * t)
                           + 240 * Math.sin(110 * t)
                           + 140 * Math.sin(165 * t)
                           + 80 * Math.sin(220 * t);
                wave[i] = (short) (env * sig);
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
        float left = Math.max(0.04f, Math.min(0.85f, 0.36f - 0.25f * pan));
        float right = Math.max(0.04f, Math.min(0.85f, 0.36f + 0.25f * pan));
        ambientTrack.setStereoVolume(left, right);
        if (ambientTrack.getPlayState() != AudioTrack.PLAYSTATE_PLAYING) {
            ambientTrack.play();
        }
    }

    void texture(String name) throws Exception {
        Bitmap b;
        if (name.startsWith("@")) {
            String raw = name.substring(1);
            boolean accentGold = false;
            if (raw.startsWith("!")) {
                accentGold = true;
                raw = raw.substring(1);
            }
            String[] lines = raw.split("\\|");
            int w = (lines.length >= 3) ? 960 : 832;
            int rowH = (lines.length >= 4) ? 108 : 122;
            int h = rowH * lines.length + 20;
            b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
            Canvas c = new Canvas(b);
            Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            float rad = lines.length == 1 ? 54f : 38f;

            int bgTop = accentGold ? 0xf42a1d0a : 0xf4081b33;
            int bgBot = accentGold ? 0xf2120b04 : 0xf2040a18;
            p.setShader(new LinearGradient(0, 0, w, h, bgTop, bgBot, Shader.TileMode.CLAMP));
            c.drawRoundRect(6, 6, w - 6, h - 6, rad, rad, p);
            p.setShader(null);

            p.setColor(accentGold ? 0xd8ffc254 : 0xb858e2ff);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(3.8f);
            c.drawRoundRect(6, 6, w - 6, h - 6, rad, rad, p);

            p.setStyle(Paint.Style.FILL);
            if (lines.length > 1) {
                p.setColor(0x5556c8f5);
                c.drawLine(54, rowH + 8, w - 54, rowH + 8, p);
                p.setColor(0xffffb84d);
                c.drawRoundRect(w / 2f - 54, rowH + 5, w / 2f + 54, rowH + 11, 3, 3, p);
            }

            p.setTextAlign(Paint.Align.CENTER);
            p.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
            for (int i = 0; i < lines.length; i++) {
                float baseSize = (i == 0) ? (lines.length == 1 ? 62f : 66f) : (i == 1 ? 50f : 44f);
                p.setTextSize(baseSize);
                float measured = Math.max(1f, p.measureText(lines[i]));
                if (measured > w - 80) {
                    p.setTextSize(baseSize * (w - 80) / measured);
                }
                if (i == 0) {
                    p.setColor(accentGold ? 0xffffdf8e : 0xff92f2ff);
                } else if (i == 1) {
                    p.setColor(0xfff5f9ff);
                } else if (i == 2) {
                    p.setColor(0xffffd88a);
                } else {
                    p.setColor(0xffb9e8ff);
                }
                float cy = 10 + i * rowH + rowH * 0.5f - (p.descent() + p.ascent()) * 0.5f;
                c.drawText(lines[i], w * 0.5f, cy, p);
            }
        } else {
            try (InputStream s = getAssets().open(name)) {
                BitmapFactory.Options opts = new BitmapFactory.Options();
                opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                b = BitmapFactory.decodeStream(s, null, opts);
            }
        }
        GLUtils.texImage2D(3553, 0, b, 0);
        b.recycle();
    }
}
