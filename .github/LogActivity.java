package org.smashengine.android;
import android.app.Activity;
import android.content.*;
import android.os.Bundle;
import android.widget.*;
import java.io.*;

public class LogActivity extends Activity {
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        StringBuilder s = new StringBuilder();
        try {
            Process p = new ProcessBuilder("logcat", "-d", "-t", "400", "-b", "main,system,crash")
                .redirectErrorStream(true).start();
            BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()));
            for (String l; (l = r.readLine()) != null; ) s.append(l).append('\n');
        } catch (Exception e) { s.append(e); }
        try (BufferedReader f = new BufferedReader(new FileReader(new File(getFilesDir(), "stderr.txt")))) { s.append("--- game output ---").append(System.lineSeparator()); for (String l; (l = f.readLine()) != null; ) s.append(l).append(System.lineSeparator()); } catch (Exception e) { s.append(e); }
        final String log = s.toString();
        Button copy = new Button(this);
        copy.setText("Copy log");
        copy.setOnClickListener(v -> ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE))
            .setPrimaryClip(ClipData.newPlainText("log", log)));
        TextView t = new TextView(this);
        t.setText(log);
        t.setTextSize(10);
        t.setTextIsSelectable(true);
        ScrollView sv = new ScrollView(this);
        sv.addView(t);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setFitsSystemWindows(true);
        box.addView(copy);
        box.addView(sv);
        setContentView(box);
    }
}
