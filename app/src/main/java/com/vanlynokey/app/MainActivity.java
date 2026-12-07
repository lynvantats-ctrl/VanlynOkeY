package com.vanlynokey.app;

import android.Manifest;
import android.app.Activity;
import android.content.ContentUris;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.media.MediaPlayer;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.MediaStore;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.io.IOException;
import java.util.ArrayList;

public class MainActivity extends Activity {
    private static final int REQ_AUDIO = 41;
    private LinearLayout songContainer;
    private TextView status;
    private MediaPlayer player;
    private final ArrayList<Song> songs = new ArrayList<>();

    static class Song {
        long id;
        String title;
        String artist;
        Uri uri;
        Song(long id, String title, String artist, Uri uri) {
            this.id=id; this.title=title; this.artist=artist; this.uri=uri;
        }
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        showHome();
        if (hasAudioPermission()) loadSongs();
        else requestAudioPermission();
    }

    private boolean hasAudioPermission() {
        String permission = Build.VERSION.SDK_INT >= 33
                ? Manifest.permission.READ_MEDIA_AUDIO
                : Manifest.permission.READ_EXTERNAL_STORAGE;
        return checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED;
    }

    private void requestAudioPermission() {
        String permission = Build.VERSION.SDK_INT >= 33
                ? Manifest.permission.READ_MEDIA_AUDIO
                : Manifest.permission.READ_EXTERNAL_STORAGE;
        requestPermissions(new String[]{permission}, REQ_AUDIO);
    }

    @Override public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode == REQ_AUDIO) {
            if (results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) loadSongs();
            else status.setText("Allow audio access to show music stored on this phone.");
        }
    }

    private void showHome() {
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(22), dp(20), dp(16));
        page.setBackgroundColor(0xFF08091D);

        TextView brand = new TextView(this);
        brand.setText("VanlynOkeY");
        brand.setTextColor(0xFFFFB51B);
        brand.setTextSize(30);
        brand.setGravity(Gravity.CENTER);
        brand.setTypeface(null, 1);
        page.addView(brand, new LinearLayout.LayoutParams(-1, dp(48)));

        TextView tagline = new TextView(this);
        tagline.setText("YOUR MUSIC • YOUR KARAOKE");
        tagline.setTextColor(0xFF24CFFF);
        tagline.setTextSize(12);
        tagline.setGravity(Gravity.CENTER);
        page.addView(tagline, new LinearLayout.LayoutParams(-1, dp(28)));

        status = new TextView(this);
        status.setText("Offline library is ready to scan.");
        status.setTextColor(0xFFE6E8F4);
        status.setTextSize(14);
        status.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(-1, dp(46));
        sp.topMargin = dp(8);
        page.addView(status, sp);

        Button scan = new Button(this);
        scan.setText("SCAN MY OFFLINE SONGS");
        scan.setOnClickListener(v -> {
            if (hasAudioPermission()) loadSongs(); else requestAudioPermission();
        });
        page.addView(scan, new LinearLayout.LayoutParams(-1, dp(52)));

        TextView online = new TextView(this);
        online.setText("ONLINE MUSIC\nOnline catalogue and streaming can be connected when a permitted music service/API is configured.");
        online.setTextColor(0xFFB9C8E8);
        online.setTextSize(14);
        online.setGravity(Gravity.CENTER);
        online.setPadding(dp(12), dp(16), dp(12), dp(16));
        LinearLayout.LayoutParams op = new LinearLayout.LayoutParams(-1, dp(104));
        op.topMargin = dp(10);
        page.addView(online, op);

        TextView heading = new TextView(this);
        heading.setText("ON THIS DEVICE");
        heading.setTextColor(0xFFFF4DA6);
        heading.setTextSize(16);
        heading.setTypeface(null, 1);
        LinearLayout.LayoutParams hp = new LinearLayout.LayoutParams(-1, dp(40));
        hp.topMargin = dp(12);
        page.addView(heading, hp);

        ScrollView scroll = new ScrollView(this);
        songContainer = new LinearLayout(this);
        songContainer.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(songContainer);
        page.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(page);
    }

    private void loadSongs() {
        songs.clear();
        songContainer.removeAllViews();
        Uri collection = MediaStore.Audio.Media.EXTERNAL_CONTENT_URI;
        String[] projection = { MediaStore.Audio.Media._ID, MediaStore.Audio.Media.TITLE,
                MediaStore.Audio.Media.ARTIST };
        String selection = MediaStore.Audio.Media.IS_MUSIC + " != 0";
        try (Cursor cursor = getContentResolver().query(collection, projection, selection, null,
                MediaStore.Audio.Media.TITLE + " ASC")) {
            if (cursor != null) {
                int idCol = cursor.getColumnIndexOrThrow(MediaStore.Audio.Media._ID);
                int titleCol = cursor.getColumnIndexOrThrow(MediaStore.Audio.Media.TITLE);
                int artistCol = cursor.getColumnIndexOrThrow(MediaStore.Audio.Media.ARTIST);
                while (cursor.moveToNext()) {
                    long id = cursor.getLong(idCol);
                    String title = cursor.getString(titleCol);
                    String artist = cursor.getString(artistCol);
                    Uri uri = ContentUris.withAppendedId(collection, id);
                    songs.add(new Song(id, title == null ? "Unknown title" : title,
                            artist == null ? "Unknown artist" : artist, uri));
                }
            }
        } catch (Exception e) {
            status.setText("Could not read this device's music: " + e.getMessage());
            return;
        }
        status.setText(songs.size() + " offline song(s) found on this device.");
        if (songs.isEmpty()) {
            TextView empty = new TextView(this);
            empty.setText("No local music found. Add audio files to your phone, then scan again.");
            empty.setTextColor(0xFFE6E8F4);
            empty.setPadding(0, dp(12), 0, dp(12));
            songContainer.addView(empty);
        } else {
            for (Song song : songs) {
                TextView item = new TextView(this);
                item.setText("♫  " + song.title + "\n     " + song.artist);
                item.setTextColor(0xFFFFFFFF);
                item.setTextSize(15);
                item.setPadding(dp(12), dp(12), dp(12), dp(12));
                item.setBackgroundColor(0xFF151936);
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
                lp.bottomMargin = dp(6);
                songContainer.addView(item, lp);
                item.setOnClickListener(v -> play(song));
            }
        }
    }

    private void play(Song song) {
        stopPlayer();
        try {
            player = new MediaPlayer();
            player.setDataSource(this, song.uri);
            player.setOnPreparedListener(mp -> {
                mp.start();
                status.setText("Now playing: " + song.title);
            });
            player.setOnCompletionListener(mp -> status.setText("Finished: " + song.title));
            player.setOnErrorListener((mp, what, extra) -> {
                status.setText("Unable to play this audio file.");
                stopPlayer();
                return true;
            });
            player.prepareAsync();
        } catch (IOException | IllegalArgumentException e) {
            status.setText("Playback error: " + e.getMessage());
            stopPlayer();
        }
    }

    private void stopPlayer() {
        if (player != null) {
            try { if (player.isPlaying()) player.stop(); } catch (Exception ignored) {}
            player.release();
            player = null;
        }
    }

    private int dp(int value) {
        return (int)(value * getResources().getDisplayMetrics().density + 0.5f);
    }

    @Override protected void onDestroy() {
        stopPlayer();
        super.onDestroy();
    }
              }
                                                     
