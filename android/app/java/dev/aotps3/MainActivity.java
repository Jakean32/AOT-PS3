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
 * The prerelease shell.
 *
 * <p>Three actions: open a PS3 ISO and build an analysis pack on the phone,
 * open a decrypted EBOOT.ELF and analyse that, or open a PS3 firmware package
 * and list what it contains. None of them runs a game: the compiler back end
 * that turns PPU code into ARM64 code is not written yet. The app says that on
 * screen instead of pretending.
 */
public final class MainActivity extends Activity {
    private static final int REQUEST_ISO = 1;
    private static final int REQUEST_ELF = 2;
    private static final int REQUEST_PUP = 3;

    static {
        System.loadLibrary("aotps3_app");
    }

    private TextView status;

    private native String nativeVersion();

    private native String nativeBuildPack(int fd, String outDir);

    private native String nativeBuildPackFromElf(int fd, String outDir);

    private native String nativeInspectFirmware(int fd);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView heading = new TextView(this);
        heading.setText("AOT-PS3 pre-release");
        heading.setTextSize(26);
        root.addView(heading);

        TextView version = new TextView(this);
        version.setText(nativeVersion());
        version.setTextSize(12);
        root.addView(version);

        root.addView(makeButton("Choose a PS3 ISO", REQUEST_ISO));
        root.addView(makeButton("Choose a decrypted EBOOT.ELF", REQUEST_ELF));
        root.addView(makeButton("Open PS3 firmware (.PUP)", REQUEST_PUP));

        status = new TextView(this);
        status.setText("No file selected.\n\n"
                + "This build reads a disc image, finds EBOOT.BIN, parses the\n"
                + "ELF image and writes an analysis pack on the phone.\n\n"
                + "It cannot play the game. The compiler back end that turns\n"
                + "PS3 code into ARM64 code is not in this prerelease, and no\n"
                + "Sony keys are included.\n");
        status.setTextIsSelectable(true);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(status);
        root.addView(scroll, new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT));

        setContentView(root);
    }

    private Button makeButton(String label, final int requestCode) {
        Button button = new Button(this);
        button.setText(label);
        button.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View view) {
                pickFile(requestCode);
            }
        });
        return button;
    }

    private void pickFile(int requestCode) {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, requestCode);
        } catch (android.content.ActivityNotFoundException error) {
            status.setText("No file picker on this device.");
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null) {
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
            final String outDir = getFilesDir().getAbsolutePath();
            status.setText("Working. Large images take a few seconds.");
            switch (requestCode) {
                case REQUEST_ISO:
                    status.setText(nativeBuildPack(fd, outDir));
                    break;
                case REQUEST_ELF:
                    status.setText(nativeBuildPackFromElf(fd, outDir));
                    break;
                case REQUEST_PUP:
                    status.setText(nativeInspectFirmware(fd));
                    break;
                default:
                    status.setText("Unknown request.");
                    break;
            }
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
