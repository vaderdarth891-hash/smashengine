package org.smashengine.android;
import android.app.Activity;
import android.content.*;
import android.os.Bundle;
import android.text.Editable;
import android.text.TextWatcher;
import android.widget.*;
import java.io.*;
import java.util.*;

public class LogActivity extends Activity {
    final List<String> lines = new ArrayList<>();
    String shown = "";
    TextView text;

    void read(Reader in) throws IOException {
        BufferedReader r = new BufferedReader(in);
        for (String l; (l = r.readLine()) != null; )
            if (!l.startsWith("stutter") && !l.contains("ged_boost")) lines.add(l);
    }
    void show(String q) {
        StringBuilder s = new StringBuilder();
        for (String l : lines)
            if (l.toLowerCase().contains(q.toLowerCase())) s.append(l).append('\n');
        shown = s.toString();
        text.setText(shown);
    }
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        try {
            read(new InputStreamReader(new ProcessBuilder("logcat", "-d", "-t", "400").start().getInputStream()));
            lines.add("--- game output ---");
            read(new FileReader(new File(getFilesDir(), "stderr.txt")));
            lines.add("--- bake output ---");
            read(new FileReader(new File(getFilesDir(), "bake.txt")));
        } catch (Exception e) { lines.add(e.toString()); }
        EditText find = new EditText(this);
        find.setHint("Search");
        find.setSingleLine(true);
        find.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            public void onTextChanged(CharSequence s, int a, int b, int c) { show(s.toString()); }
            public void afterTextChanged(Editable e) {}
        });
        Button copy = new Button(this);
        copy.setText("Copy shown lines");
        copy.setOnClickListener(v -> ((ClipboardManager) getSystemService(CLIPBOARD_SERVICE))
            .setPrimaryClip(ClipData.newPlainText("log", shown)));
        text = new TextView(this);
        text.setTextSize(13);
        text.setTextIsSelectable(true);
        ScrollView scroll = new ScrollView(this);
        scroll.addView(text);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setFitsSystemWindows(true);
        box.addView(find);
        box.addView(copy);
        box.addView(scroll);
        setContentView(box);
        show("");
    }
}
