set -e
BT=$(ls -d $ANDROID_HOME/build-tools/* | sort -V | tail -1)
JAR=$ANDROID_HOME/platforms/android-35/android.jar
STRIP=$ANDROID_NDK_LATEST_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip
mkdir -p apk/lib/arm64-v8a apk/classes apk/assets
cp -r data apk/assets/
cp build/libmain.so build/libportraitbake.so /tmp/sdl3/lib/libSDL3.so apk/lib/arm64-v8a/
$STRIP apk/lib/arm64-v8a/*.so
cat > apk/AndroidManifest.xml << 'XML'
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="org.smashengine.android" android:versionCode="1" android:versionName="0.1">
  <application android:label="smashengine" android:debuggable="true" android:extractNativeLibs="true">
    <activity android:name="org.smashengine.android.GameActivity" android:theme="@android:style/Theme.NoTitleBar.Fullscreen" android:exported="true"
        android:screenOrientation="sensorLandscape"
        android:configChanges="orientation|screenSize|screenLayout|keyboard|keyboardHidden|navigation|uiMode">
      <intent-filter>
        <action android:name="android.intent.action.MAIN"/>
        <category android:name="android.intent.category.LAUNCHER"/>
      </intent-filter>
    </activity>
    <activity android:name="org.smashengine.android.LogActivity" android:exported="true" android:label="smash log" android:taskAffinity="">
      <intent-filter>
        <action android:name="android.intent.action.MAIN"/>
        <category android:name="android.intent.category.LAUNCHER"/>
      </intent-filter>
    </activity>
    <activity android:name="org.smashengine.android.BakeActivity" android:exported="true" android:label="smash bake" android:process=":bake" android:taskAffinity=""
        android:theme="@android:style/Theme.NoTitleBar.Fullscreen" android:screenOrientation="sensorLandscape"
        android:configChanges="orientation|screenSize|screenLayout|keyboard|keyboardHidden|navigation|uiMode">
      <intent-filter>
        <action android:name="android.intent.action.MAIN"/>
        <category android:name="android.intent.category.LAUNCHER"/>
      </intent-filter>
    </activity>
  </application>
</manifest>
XML
javac --release 11 -classpath $JAR -d apk/classes /tmp/SDL/android-project/app/src/main/java/org/libsdl/app/*.java .github/LogActivity.java .github/GameActivity.java .github/TouchControls.java .github/SmashPad.java .github/Assets.java .github/BakeActivity.java
$BT/d8 --min-api 33 --lib $JAR --output apk $(find apk/classes -name '*.class')
$BT/aapt2 link -o apk/u.apk -I $JAR --manifest apk/AndroidManifest.xml -A apk/assets --min-sdk-version 33 --target-sdk-version 34
(cd apk && zip -qr u.apk classes.dex lib)
$BT/zipalign -p 4 apk/u.apk smashengine.apk
[ -f apk/k.jks ] || keytool -genkeypair -keystore apk/k.jks -storepass android -keypass android -alias a -keyalg RSA -validity 10000 -dname CN=debug
$BT/apksigner sign --ks apk/k.jks --ks-pass pass:android smashengine.apk
