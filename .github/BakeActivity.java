package org.smashengine.android;
import org.libsdl.app.SDLActivity;

public class BakeActivity extends SDLActivity {
    @Override protected void onCreate(android.os.Bundle b) {
        Assets.unpack(this, "data");
        super.onCreate(b);
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
    @Override protected String[] getLibraries() { return new String[] { "SDL3", "portraitbake" }; }
    @Override protected String[] getArguments() {
        String f = getFilesDir().getAbsolutePath();
        return new String[] { "--out", f + "/cache/prep", "--cache-dir", f + "/cache", "--library", f + "/library.txt",
            "--games", "ssb64", "--fighters", "all", "--costumes", "0",
            "--jobs", "1", "--threads", "2", "--import-threads", "1" };
    }
}
