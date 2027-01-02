package org.smashengine.android;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;
import android.widget.Toast;
import org.libsdl.app.SDLActivity;
import java.io.*;
import java.nio.file.*;

public class GameActivity extends SDLActivity {
    @Override protected void onCreate(android.os.Bundle b) {
        Assets.unpack(this, "data");
        super.onCreate(b);
        if (mLayout != null) TouchControls.attach(this, mLayout);
        if (b == null) bakeIfNeeded();
    }
    // Bake once for each new game list (library.txt). The stamp is written first, so a crashing bake can't loop.
    private void bakeIfNeeded() {
        try {
            File lib = new File(getFilesDir(), "library.txt"), stamp = new File(getFilesDir(), "baked-order.txt");
            if (!lib.exists()) return;
            byte[] now = (new String(Files.readAllBytes(lib.toPath()), "ISO-8859-1") + new File(getPackageCodePath()).lastModified()).getBytes("ISO-8859-1");
            if (stamp.exists() && java.util.Arrays.equals(now, Files.readAllBytes(stamp.toPath()))) return;
            Files.write(stamp.toPath(), now);
            startActivity(new Intent(this, BakeActivity.class));
        } catch (IOException e) { toast(e.toString()); }
    }
    @Override protected boolean onUnhandledMessage(int command, Object param) {
        if (command != 0x8000) return false;
        int game = (Integer) param;
        boolean folder = game == 2 || game == 4;
        Intent i = new Intent(folder ? Intent.ACTION_OPEN_DOCUMENT_TREE : Intent.ACTION_OPEN_DOCUMENT);
        if (!folder) i.addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        startActivityForResult(i, folder ? 0x5343 : 0x5342);
        return true;
    }
    @Override protected void onActivityResult(int q, int r, Intent d) {
        if (q != 0x5342 && q != 0x5343) { super.onActivityResult(q, r, d); return; }
        if (d == null || d.getData() == null) return;
        Uri u = d.getData();
        toast("Copying...");
        new Thread(() -> {
            try {
                Uri doc = q == 0x5343 ? DocumentsContract.buildDocumentUriUsingTree(u,
                    DocumentsContract.getTreeDocumentId(u)) : u;
                File out = copy(u, doc, new File(getFilesDir(), "games"), q == 0x5343);
                runOnUiThread(() -> SDLActivity.onNativeDropFile(out.getAbsolutePath()));
            } catch (Exception e) { toast(e.toString()); }
        }).start();
    }
    private File copy(Uri tree, Uri doc, File dir, boolean isTree) throws Exception {
        String name, type;
        try (Cursor c = getContentResolver().query(doc,
                new String[]{Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE}, null, null, null)) {
            c.moveToFirst();
            name = c.getString(0);
            type = c.getString(1);
        }
        dir.mkdirs();
        File out = new File(dir, name);
        if (isTree && Document.MIME_TYPE_DIR.equals(type)) {
            out.mkdirs();
            Uri kids = DocumentsContract.buildChildDocumentsUriUsingTree(tree, DocumentsContract.getDocumentId(doc));
            try (Cursor c = getContentResolver().query(kids, new String[]{Document.COLUMN_DOCUMENT_ID}, null, null, null)) {
                while (c.moveToNext())
                    copy(tree, DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)), out, true);
            }
        } else {
            try (InputStream in = getContentResolver().openInputStream(doc)) {
                Files.copy(in, out.toPath(), StandardCopyOption.REPLACE_EXISTING);
            }
        }
        return out;
    }
    private void toast(String s) {
        runOnUiThread(() -> Toast.makeText(this, s, Toast.LENGTH_LONG).show());
    }
    @Override public void onWindowFocusChanged(boolean focus) {
        super.onWindowFocusChanged(focus);
        if (focus) {
            getWindow().getInsetsController().setSystemBarsBehavior(
                android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            getWindow().getInsetsController().hide(android.view.WindowInsets.Type.systemBars());
        }
    }
}
