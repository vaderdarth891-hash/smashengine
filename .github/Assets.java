package org.smashengine.android;
import android.content.Context;
import java.io.*;
import java.nio.file.*;

class Assets {
    static void unpack(Context c, String path) {
        try {
            String[] kids = c.getAssets().list(path);
            File out = new File(c.getFilesDir(), path);
            if (kids.length > 0) {
                out.mkdirs();
                for (String k : kids) unpack(c, path + "/" + k);
            } else {
                try (InputStream in = c.getAssets().open(path)) {
                    Files.copy(in, out.toPath(), StandardCopyOption.REPLACE_EXISTING);
                }
            }
        } catch (IOException e) { throw new UncheckedIOException(e); }
    }
}
