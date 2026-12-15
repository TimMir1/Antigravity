package com.timmir.antigravity;
import android.app.Activity;
import android.graphics.*;
import android.opengl.GLUtils;
import android.os.Bundle;
import android.media.*;
import java.io.InputStream;

public class Main extends Activity {
  static {
    System.loadLibrary("openxr_loader");
    System.loadLibrary("solar");
  }
  native void runXR();
  native void stopXR();
  Thread render;
  AudioTrack tone;
  protected void onCreate(Bundle b) {
    super.onCreate(b);
    getWindow().addFlags(128);
    render = new Thread(() -> {
      runXR();
      runOnUiThread(this::finish);
    }, "Antigravity");
    render.start();
  }
  protected void onDestroy() {
    stopXR();
    try {
      render.join(1500);
    } catch (InterruptedException ignored) {
    }
    if (tone != null)
      tone.release();
    super.onDestroy();
  }
  protected void onPause() {
    super.onPause();
    if (tone != null)
      tone.pause();
  }
  int prefs(int v) {
    android.content.SharedPreferences p = getPreferences(0);
    if (v >= 0)
      p.edit().putInt("view", v).apply();
    return p.getInt("view", 7);
  }
  synchronized void sound(float pan) {
    if (pan > 1) {
      if (tone != null)
        tone.pause();
      return;
    }
    if (tone == null) {
      int n = 48000;
      short[] wave = new short[n];
      for (int i = 0; i < n; i++) {
        double t = Math.PI * i / 12000;
        wave[i] =
            (short) (780 * Math.sin(110 * t) + 340 * Math.sin(165 * t) + 160 * Math.sin(221 * t));
      }
      tone = new AudioTrack(AudioManager.STREAM_MUSIC, 24000, AudioFormat.CHANNEL_OUT_MONO,
          AudioFormat.ENCODING_PCM_16BIT, n * 2, AudioTrack.MODE_STATIC);
      tone.write(wave, 0, n);
      tone.setLoopPoints(0, n, -1);
    }
    tone.setStereoVolume(.55f - .4f * pan, .55f + .4f * pan);
    if (tone.getPlayState() != AudioTrack.PLAYSTATE_PLAYING)
      tone.play();
  }
  void texture(String name) throws Exception {
    Bitmap b;
    if (name.startsWith("@")) {
      String[] lines = name.substring(1).split("\\|");
      b = Bitmap.createBitmap(768, 128 * lines.length, Bitmap.Config.ARGB_8888);
      Canvas c = new Canvas(b);
      Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
      p.setColor(0xe609182b);
      c.drawRoundRect(2, 2, 766, b.getHeight() - 2, 38, 38, p);
      p.setTextAlign(Paint.Align.CENTER);
      p.setTypeface(Typeface.create("sans-serif-medium", 0));
      for (int i = 0; i < lines.length; i++) {
        p.setTextSize(69);
        p.setTextSize(Math.min(69, 69 * 700 / Math.max(1, p.measureText(lines[i]))));
        p.setColor(i == 0 ? 0xff7feaff : 0xfff3f7ff);
        c.drawText(lines[i], 384, i * 128 + 64 - (p.descent() + p.ascent()) / 2, p);
      }
    } else
      try (InputStream s = getAssets().open(name)) {
        BitmapFactory.Options opts = new BitmapFactory.Options();
        opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
        b = BitmapFactory.decodeStream(s, null, opts);
      }
    GLUtils.texImage2D(3553, 0, b, 0);
    b.recycle();
  }
}
