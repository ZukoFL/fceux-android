package org.fceux.android;

import android.os.Bundle;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.WindowManager;

import org.libsdl.app.SDL;
import org.libsdl.app.SDLControllerManager;
import org.qtproject.qt.android.bindings.QtActivity;

import java.io.File;

/**
 * The Qt program, with SDL next to it for sound and gamepads. SDL normally brings
 * its own activity; here only its helper classes are used and Qt owns the window.
 */
public class FceuxActivity extends QtActivity {
    static {
        // Has to be loaded from Java, otherwise SDL never sees the Java VM
        System.loadLibrary("SDL2");
    }

    @Override
    public void onCreate(Bundle state) {
        SDL.setupJNI();
        SDL.initialize();
        SDL.setContext(this);

        final File root = Storage.root(this);
        setenv("FCEUX_ANDROID_STORAGE", root.getAbsolutePath());
        setenv("FCEUX_CONFIG_DIR", new File(root, "FCEUX").getAbsolutePath());

        super.onCreate(state);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private static void setenv(String name, String value) {
        try {
            Os.setenv(name, value, true);
        } catch (ErrnoException e) {
            Log.e("fceux", "setenv " + name, e);
        }
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        final int device = event.getDeviceId();

        if (SDLControllerManager.isDeviceSDLJoystick(device)) {
            final int code = event.getKeyCode();

            if (event.getAction() == KeyEvent.ACTION_DOWN) {
                if (SDLControllerManager.onNativePadDown(device, code) == 0) {
                    return true;
                }
            } else if (event.getAction() == KeyEvent.ACTION_UP) {
                if (SDLControllerManager.onNativePadUp(device, code) == 0) {
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event.isFromSource(InputDevice.SOURCE_JOYSTICK)
                && SDLControllerManager.handleJoystickMotionEvent(event)) {
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }
}
