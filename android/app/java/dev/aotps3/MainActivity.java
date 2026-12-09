// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

package dev.aotps3;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.IOException;

/**
 * The app shell. It opens a PS3 disc image that the user picks and shows what is
 * inside it: title id, title, version. It cannot start the game yet: the AOT
 * compiler that turns a title into native code is not finished, so no pack
 * exists to load.
 */
public final class MainActivity extends Activity {
    private static final int REQUEST_OPEN_ISO = 1;

    static {
        System.loadLibrary("aotps3_app");
    }

    private TextView status;
    private Button choose;

    private native String nativeVersion();

    private native String nativeProbeIso(int fd);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView heading = new TextView(this);
        heading.setText("AOT-PS3");
        heading.setTextSize(28);
        root.addView(heading);

        TextView version = new TextView(this);
        version.setText(nativeVersion());
        version.setTextSize(12);
        root.addView(version);

        choose = new Button(this);
        choose.setText("Choose a PS3 ISO");
        choose.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                pickImage();
            }
        });
        root.addView(choose);

        status = new TextView(this);
        status.setText("No image selected.\n\nThis is the engine shell. It reads a\n"
                + "disc image and reports the title. It does not\n"
                + "emulate and it cannot play the game yet.");
        status.setTextIsSelectable(true);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(status);
        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));

        setContentView(root);
    }

    private void pickImage() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQUEST_OPEN_ISO);
        } catch (android.content.ActivityNotFoundException error) {
            status.setText("No file picker on this device.");
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQUEST_OPEN_ISO || resultCode != RESULT_OK || data == null) {
            return;
        }
        Uri uri = data.getData();
        if (uri == null) {
            return;
        }

        ParcelFileDescriptor descriptor = null;
        try {
            descriptor = getContentResolver().openFileDescriptor(uri, "r");
            if (descriptor == null) {
                status.setText("Cannot open this file.");
                return;
            }
            // detachFd() hands ownership to the native side, which closes it.
            int fd = descriptor.detachFd();
            descriptor = null;
            status.setText(nativeProbeIso(fd));
        } catch (IOException | SecurityException error) {
            status.setText("Cannot read this file:\n" + error.getMessage());
        } finally {
            if (descriptor != null) {
                try {
                    descriptor.close();
                } catch (IOException ignored) {
                    // Nothing useful to do while closing a descriptor.
                }
            }
        }
    }
}
