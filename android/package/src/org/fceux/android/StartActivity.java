package org.fceux.android;

import android.Manifest;
import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.Locale;

/**
 * Asks for access to files before the emulator starts, because the location of
 * its folder depends on the answer.
 */
public class StartActivity extends Activity {
    private boolean started;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);

        if (Storage.hasFullAccess(this)) {
            startEmulator();
            return;
        }
        final boolean uk = Locale.getDefault().getLanguage().equals("uk");
        final int pad = Math.round(24 * getResources().getDisplayMetrics().density);

        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER);
        box.setPadding(pad, pad, pad, pad);

        TextView text = new TextView(this);
        text.setText(uk ? R.string.storage_explanation_uk : R.string.storage_explanation);
        text.setTextSize(17);
        box.addView(text);

        Button allow = new Button(this);
        allow.setText(uk ? R.string.storage_allow_uk : R.string.storage_allow);
        allow.setOnClickListener(v -> askForAccess());
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        params.topMargin = pad;
        box.addView(allow, params);

        Button skip = new Button(this);
        skip.setText(uk ? R.string.storage_skip_uk : R.string.storage_skip);
        skip.setOnClickListener(v -> startEmulator());
        box.addView(skip, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT));

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.addView(box);
        setContentView(scroll);
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Back from the system settings
        if (Storage.hasFullAccess(this)) {
            startEmulator();
        }
    }

    private void askForAccess() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                        Uri.parse("package:" + getPackageName())));
            } catch (ActivityNotFoundException e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            // onResume runs again once the question has been answered
            requestPermissions(new String[] {
                    Manifest.permission.READ_EXTERNAL_STORAGE,
                    Manifest.permission.WRITE_EXTERNAL_STORAGE }, 1);
        }
    }

    private void startEmulator() {
        if (started) {
            return;
        }
        started = true;
        startActivity(new Intent(this, FceuxActivity.class));
        finish();
    }
}
