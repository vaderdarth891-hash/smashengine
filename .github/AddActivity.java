package org.smashengine.android;
import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.widget.TextView;
import java.io.*;
import java.nio.file.*;

public class AddActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), 1);
    }
    @Override protected void onActivityResult(int q, int r, Intent d) {
        if (d == null) { finish(); return; }
        Uri u = d.getData();
        TextView t = new TextView(this);
        t.setPadding(60, 120, 60, 60);
        t.setText("Copying...");
        setContentView(t);
        new Thread(() -> {
            String msg;
            try {
                Cursor c = getContentResolver().query(u, null, null, null, null);
                c.moveToFirst();
                String name = c.getString(c.getColumnIndexOrThrow(OpenableColumns.DISPLAY_NAME));
                c.close();
                File dir = new File(getFilesDir(), "games");
                dir.mkdirs();
                File out = new File(dir, name);
                try (InputStream in = getContentResolver().openInputStream(u)) {
                    Files.copy(in, out.toPath(), StandardCopyOption.REPLACE_EXISTING);
                }
                try (FileWriter w = new FileWriter(new File(getFilesDir(), "library.txt"), true)) {
                    w.write("source\t" + out.getAbsolutePath() + "\n");
                }
                msg = "Added " + name + ". Now open smashengine.";
            } catch (Exception e) { msg = e.toString(); }
            final String m = msg;
            runOnUiThread(() -> t.setText(m));
        }).start();
    }
}
