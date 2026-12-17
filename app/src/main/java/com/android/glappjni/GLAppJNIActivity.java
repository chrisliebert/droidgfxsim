// Copyright (C) 2017 Chris Liebert

package com.android.glappjni;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.content.res.AssetManager;
import android.util.Log;


public class GLAppJNIActivity extends Activity {

    boolean stopped = false;
    GLAppJNIView mView;
    Bundle bundle = null;

    @Override protected void onCreate(Bundle icicle) {
        super.onCreate(icicle);
        bundle = icicle;
        // Opt-in automated walk-through of the scene presets and the shadows toggle, used by the
        // emulator test job: adb shell am start ... --ef ci_autocycle 10
        GLAppJNILib.setAutoCycle(getIntent().getFloatExtra("ci_autocycle", 0f));
        mView = new GLAppJNIView(getApplication());
        setContentView(mView);
    }

    @Override protected void onDestroy() {
        super.onDestroy();
        mView.onDestroy();
    }

    @Override protected void onStop() {
        super.onStop();
        if(!stopped) {
            onDestroy();
            Log.i("Activity", "Stopping activity");
            stopped = true;
        }
    }

    @Override protected void onResume() {
        if(stopped) {
            mView = null;
            onCreate(bundle);
            stopped = false;
        }
        super.onResume();
        mView.onResume();
    }
}
