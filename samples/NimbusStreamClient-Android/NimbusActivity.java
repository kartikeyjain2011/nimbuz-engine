// MIT License
//
// Copyright (c) 2025 NimbusPlay. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

package com.nimbusplay.stream;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.Toast;

/**
 * NimbusActivity — Android streaming client activity.
 *
 * Provides a SurfaceView for video rendering and forwards touch events
 * to the native NimbusStream SDK via JNI.
 */
public class NimbusActivity extends Activity implements SurfaceHolder.Callback {

    private static final String TAG = "NimbusActivity";

    // Load native library
    static {
        System.loadLibrary("NimbusStreamClient");
    }

    // JNI native methods
    private native boolean nativeInit(String serverAddress, int port, String passphrase);
    private native boolean nativeConnect();
    private native void nativeDisconnect();
    private native void nativeOnSurfaceCreated(Object surface);
    private native void nativeOnSurfaceChanged(int width, int height);
    private native void nativeOnTouchEvent(int action, int pointerId, float x, float y, float pressure);

    private SurfaceView mSurfaceView;
    private EditText mServerInput;
    private Button mConnectButton;
    private boolean mConnected = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        // Fullscreen immersive mode
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().setFlags(
            WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON,
            WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
        );

        // Build UI programmatically
        FrameLayout rootLayout = new FrameLayout(this);

        // Video surface (fills entire screen)
        mSurfaceView = new SurfaceView(this);
        mSurfaceView.getHolder().addCallback(this);
        rootLayout.addView(mSurfaceView,
            new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT));

        // Connection controls overlay (top of screen)
        LinearLayout controlsLayout = new LinearLayout(this);
        controlsLayout.setOrientation(LinearLayout.HORIZONTAL);
        controlsLayout.setPadding(16, 16, 16, 16);

        mServerInput = new EditText(this);
        mServerInput.setHint("Server address (e.g., 192.168.1.100)");
        mServerInput.setSingleLine(true);
        mServerInput.setTextSize(14);
        LinearLayout.LayoutParams inputParams = new LinearLayout.LayoutParams(
            0, LinearLayout.LayoutParams.WRAP_CONTENT, 1.0f);
        controlsLayout.addView(mServerInput, inputParams);

        mConnectButton = new Button(this);
        mConnectButton.setText("Connect");
        mConnectButton.setOnClickListener(this::onConnectClicked);
        controlsLayout.addView(mConnectButton);

        FrameLayout.LayoutParams controlsParams = new FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.WRAP_CONTENT);
        rootLayout.addView(controlsLayout, controlsParams);

        setContentView(rootLayout);
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        if (mConnected) {
            nativeDisconnect();
            mConnected = false;
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        // Keep connection alive during brief pauses (e.g., notification shade)
        // Disconnect on longer pauses handled by onDestroy
    }

    // ========================================================================
    // Connection handling
    // ========================================================================

    private void onConnectClicked(View v) {
        if (mConnected) {
            // Disconnect
            nativeDisconnect();
            mConnected = false;
            mConnectButton.setText("Connect");
            mServerInput.setEnabled(true);

            // Show controls overlay
            mServerInput.setVisibility(View.VISIBLE);
            Toast.makeText(this, "Disconnected", Toast.LENGTH_SHORT).show();
        } else {
            // Connect
            String serverAddress = mServerInput.getText().toString().trim();
            if (serverAddress.isEmpty()) {
                Toast.makeText(this, "Enter a server address", Toast.LENGTH_SHORT).show();
                return;
            }

            int port = 1235; // Default port
            String passphrase = ""; // No encryption by default

            // Parse port from address if specified (e.g., "192.168.1.100:1235")
            if (serverAddress.contains(":")) {
                String[] parts = serverAddress.split(":");
                serverAddress = parts[0];
                try {
                    port = Integer.parseInt(parts[1]);
                } catch (NumberFormatException e) {
                    Log.w(TAG, "Invalid port in address, using default");
                }
            }

            if (nativeInit(serverAddress, port, passphrase)) {
                if (nativeConnect()) {
                    mConnected = true;
                    mConnectButton.setText("Disconnect");
                    mServerInput.setEnabled(false);

                    // Hide controls overlay for immersive gaming
                    mServerInput.setVisibility(View.GONE);
                    Toast.makeText(this, "Connected to " + serverAddress, Toast.LENGTH_SHORT).show();

                    // Enter immersive mode
                    enterImmersiveMode();
                } else {
                    Toast.makeText(this, "Connection failed", Toast.LENGTH_SHORT).show();
                    nativeDisconnect();
                }
            } else {
                Toast.makeText(this, "Initialization failed", Toast.LENGTH_SHORT).show();
            }
        }
    }

    private void enterImmersiveMode() {
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
            | View.SYSTEM_UI_FLAG_FULLSCREEN
            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
        );
    }

    // ========================================================================
    // SurfaceHolder.Callback — video rendering surface lifecycle
    // ========================================================================

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        Log.i(TAG, "surfaceCreated");
        nativeOnSurfaceCreated(holder.getSurface());
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        Log.i(TAG, "surfaceChanged: " + width + "x" + height);
        nativeOnSurfaceChanged(width, height);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        Log.i(TAG, "surfaceDestroyed");
        // Native side will release the ANativeWindow reference
    }

    // ========================================================================
    // Touch event forwarding
    // ========================================================================

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (!mConnected) {
            return super.onTouchEvent(event);
        }

        int action = event.getActionMasked();
        int pointerIndex = event.getActionIndex();
        int pointerId = event.getPointerId(pointerIndex);

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                nativeOnTouchEvent(action, pointerId,
                    event.getX(pointerIndex), event.getY(pointerIndex),
                    event.getPressure(pointerIndex));
                break;

            case MotionEvent.ACTION_MOVE:
                // Send all active pointers on move
                for (int i = 0; i < event.getPointerCount(); i++) {
                    nativeOnTouchEvent(action, event.getPointerId(i),
                        event.getX(i), event.getY(i),
                        event.getPressure(i));
                }
                break;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL:
                nativeOnTouchEvent(action, pointerId,
                    event.getX(pointerIndex), event.getY(pointerIndex),
                    event.getPressure(pointerIndex));
                break;
        }

        return true;
    }
}
