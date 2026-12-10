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

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * The prerelease shell.
 *
 * <p>Actions: load a keys file, open a PS3 ISO and build an analysis pack,
 * open an EBOOT.BIN or EBOOT.ELF, list a firmware package, or install a
 * firmware package (extract every segment and decrypt each SELF with the keys
 * the user loaded).
 *
 * <p>It still cannot play a game: there is no PPU to ARM64 translation and no
 * RSX backend. The app says that on screen instead of pretending.
 */
public final class MainActivity extends Activity {
    private static final int REQUEST_ISO = 1;
    private static final int REQUEST_ELF = 2;
    private static final int REQUEST_PUP_INFO = 3;
    private static final int REQUEST_PUP_INSTALL = 4;
    private static final int REQUEST_KEYS = 5;

    private static final String KEYS_FILE = "keys.txt";
    private static final long MAX_KEYS_BYTES = 65536;

    static {
        System.loadLibrary("aotps3_app");
    }

    private TextView status;

    private native String nativeVersion();

    private native String nativeBuildPack(int fd, String outDir, String keysPath);

    private native String nativeBuildPackFromElf(int fd, String outDir, String keysPath);

    private native String nativeInspectFirmware(int fd);

    private native String nativeInstallFirmware(int fd, String outDir, String keysPath);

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

        root.addView(makeButton("Load your keys file (keys.txt)", REQUEST_KEYS));
        root.addView(makeButton("Choose a PS3 ISO", REQUEST_ISO));
        root.addView(makeButton("Choose EBOOT.BIN or EBOOT.ELF", REQUEST_ELF));
        root.addView(makeButton("Install firmware (.PUP)", REQUEST_PUP_INSTALL));
        root.addView(makeButton("List firmware contents (.PUP)", REQUEST_PUP_INFO));

        status = new TextView(this);
        status.setText("No file selected.\n\n"
                + "Load a keys file with 'erk' and 'riv' to decrypt your own\n"
                + "SELF files. The keys stay on this phone, in this app.\n\n"
                + "The app reads a disc image, decrypts EBOOT.BIN when keys are\n"
                + "loaded, and writes an analysis pack on the phone.\n\n"
                + "It cannot play the game. The compiler back end that turns\n"
                + "PS3 code into ARM64 code is not in this prerelease.\n");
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

    /** Path of the keys file, or an empty string when the user has none. */
    private String keysPath() {
        File file = new File(getFilesDir(), KEYS_FILE);
        return file.isFile() ? file.getAbsolutePath() : "";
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

        if (requestCode == REQUEST_KEYS) {
            importKeys(uri);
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
            final String keys = keysPath();
            status.setText("Working. Large files take a few seconds.");
            switch (requestCode) {
                case REQUEST_ISO:
                    status.setText(nativeBuildPack(fd, outDir, keys));
                    break;
                case REQUEST_ELF:
                    status.setText(nativeBuildPackFromElf(fd, outDir, keys));
                    break;
                case REQUEST_PUP_INFO:
                    status.setText(nativeInspectFirmware(fd));
                    break;
                case REQUEST_PUP_INSTALL:
                    status.setText(nativeInstallFirmware(fd, outDir, keys));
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

    /** Copies the chosen key file into the app's private directory. */
    private void importKeys(Uri uri) {
        File target = new File(getFilesDir(), KEYS_FILE);
        File temp = new File(getFilesDir(), KEYS_FILE + ".tmp");
        long total = 0;
        boolean tooLarge = false;
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(temp)) {
            if (in == null) {
                status.setText("Cannot open this keys file.");
                return;
            }
            byte[] buffer = new byte[4096];
            int count;
            while ((count = in.read(buffer)) > 0) {
                total += count;
                if (total > MAX_KEYS_BYTES) {
                    tooLarge = true;
                    break;
                }
                out.write(buffer, 0, count);
            }
        } catch (IOException | SecurityException error) {
            status.setText("Cannot save this keys file:\n" + error.getMessage());
            return;
        }

        // Do not leave a half-written or oversized key file behind.
        if (tooLarge || total == 0 || !temp.renameTo(target)) {
            //noinspection ResultOfMethodCallIgnored
            temp.delete();
            status.setText(tooLarge ? "This keys file is too large." : "Nothing was saved.");
            return;
        }
        status.setText("Keys file saved: " + total + " bytes.\n\n"
                + "It stays in this app's private storage. The app needs\n"
                + "the 'erk' and 'riv' values. A file without both is\n"
                + "refused when you open a game.\n");
    }
}
