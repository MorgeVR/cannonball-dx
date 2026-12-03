package com.morgevr.cannonballdx;

import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.util.Log;

import java.io.File;

import org.libsdl.app.SDLActivity;

/**
 * CannonBall DX for Meta Quest. SDL runs the game (audio, input, timing);
 * the native code renders to the headset through OpenXR.
 *
 * The game keeps its files in a "CannonBallDX" folder in the headset's
 * shared storage, so ROMs and the cabinet model can be copied there with
 * any file manager or WinSCP. That needs "All files access", asked for
 * once per installed version; without it the app's private folder
 * (Android/data/...) is used instead.
 */
public class CannonballActivity extends SDLActivity {
    private static final String TAG = "CannonBallDX";

    @Override
    protected String[] getLibraries() {
        // Last entry holds SDL_main.
        return new String[] { "SDL2", "cannonball-dx" };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        askForFilesAccess();
    }

    @Override
    protected void onResume() {
        super.onResume();
        makeSharedFolders();
    }

    /** Create CannonBallDX and CannonBallDX/roms as soon as access is allowed. */
    private void makeSharedFolders() {
        if (Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager()) return;
        File roms = new File(Environment.getExternalStorageDirectory(), "CannonBallDX/roms");
        if (!roms.isDirectory() && !roms.mkdirs()) Log.w(TAG, "Cannot create " + roms);
    }

    private void askForFilesAccess() {
        if (Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager()) return;
        SharedPreferences prefs = getSharedPreferences("cannonball", MODE_PRIVATE);
        String key = "asked_files_access_" + BuildConfig.VERSION_CODE;
        if (prefs.getBoolean(key, false)) return;
        prefs.edit().putBoolean(key, true).apply();
        try {
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + getPackageName()));
            startActivity(intent);
        } catch (Exception e) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            } catch (Exception e2) {
                Log.w(TAG, "Cannot open the All files access setting", e2);
            }
        }
    }
}
