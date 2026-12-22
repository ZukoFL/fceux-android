package org.fceux.android;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Build;
import android.os.Environment;

import java.io.File;

/** Where the files of the emulator live. */
final class Storage {
    private Storage() {}

    /** True when ordinary files on the phone can be read and written, as on a PC. */
    static boolean hasFullAccess(Context context) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return context.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    static File root(Context context) {
        if (hasFullAccess(context)) {
            return Environment.getExternalStorageDirectory();
        }
        File dir = context.getExternalFilesDir(null);
        return (dir != null) ? dir : context.getFilesDir();
    }
}
