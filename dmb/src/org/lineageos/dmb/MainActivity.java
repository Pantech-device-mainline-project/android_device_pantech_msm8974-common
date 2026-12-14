/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

package org.lineageos.dmb;

import android.app.PictureInPictureParams;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Rect;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.util.Log;
import android.util.Rational;
import android.view.Menu;
import android.view.MenuItem;
import android.view.OrientationEventListener;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.annotation.NonNull;
import androidx.appcompat.app.AlertDialog;
import androidx.appcompat.app.AppCompatActivity;
import androidx.recyclerview.widget.LinearLayoutManager;
import androidx.recyclerview.widget.RecyclerView;

import com.google.android.material.appbar.MaterialToolbar;
import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.floatingactionbutton.ExtendedFloatingActionButton;
import com.google.android.material.progressindicator.CircularProgressIndicator;
import com.google.android.material.progressindicator.LinearProgressIndicator;
import com.google.android.material.snackbar.Snackbar;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

/**
 * The one screen: the video card on top, the now playing card and the
 * channel list below; full screen in landscape and picture-in-picture when
 * left while a TV service plays.
 */
public class MainActivity extends AppCompatActivity implements PlaybackSession.Callback,
        SurfaceHolder.Callback, AudioManager.OnAudioFocusChangeListener {
    private static final String TAG = "Dmb";

    private static final int SCAN_TIMEOUT_MS = 3000;
    private static final long SIGNAL_POLL_MS = 1000;
    /** Polls without lock before "no signal" shows. */
    private static final int NO_SIGNAL_POLLS = 3;
    /** Polls in the "no signal" state between automatic retries. */
    private static final int RETRY_POLLS = 10;
    /** Without picture or sound by then, the channel does not play. */
    private static final long PLAY_TIMEOUT_MS = 15000;
    private static final long OVERLAY_HIDE_MS = 3500;

    private enum State { IDLE, CONNECTING, PLAYING, NO_SIGNAL, TUNER_ERROR, PLAY_ERROR, STOPPED }

    private final Handler mHandler = new Handler(Looper.getMainLooper());
    private final Tuner mTuner = new Tuner();
    private ChannelStore mStore;
    private AudioManager mAudioManager;
    private AudioFocusRequest mFocusRequest;

    private final List<Channel> mChannels = new ArrayList<>();
    private Channel mCurrent;
    private boolean mFileMode;
    private PlaybackSession mSession;
    /** Bumped on every start and stop: results of older ones are ignored. */
    private int mGeneration;
    private State mState = State.IDLE;
    private int mNoSignalPolls;
    private boolean mSignalPending;
    private boolean mResumed;
    private int mForcedOrientation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
    private boolean mFullscreen;
    private OrientationEventListener mOrientationListener;

    private volatile boolean mScanCancelled;
    private AlertDialog mScanDialog;

    // Views
    private View mAppBar;
    private MaterialToolbar mToolbar;
    private MaterialCardView mVideoCard;
    private VideoContainer mVideoContainer;
    private SurfaceView mSurfaceView;
    private RadioVisualView mRadioVisual;
    private TextView mRadioLabel;
    private View mStatusView;
    private CircularProgressIndicator mStatusProgress;
    private ImageView mStatusIcon;
    private TextView mStatusText;
    private TextView mStatusSummary;
    private MaterialButton mStatusButton;
    private View mOverlay;
    private TextView mOverlayTitle;
    private SignalBarsView mOverlaySignal;
    private MaterialButton mOverlayFullscreen;
    private MaterialCardView mInfoCard;
    private TextView mNowTitle;
    private TextView mNowSubtitle;
    private TextView mNowWarning;
    private SignalBarsView mSignalBars;
    private View mListFrame;
    private RecyclerView mList;
    private View mEmptyView;
    private ExtendedFloatingActionButton mFab;
    private ChannelAdapter mAdapter;
    private int mCardRadius;
    private int mMargin;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);
        mTuner.setCasDir(new File(getFilesDir(), "cas").getPath());
        mStore = new ChannelStore(this);
        mAudioManager = getSystemService(AudioManager.class);
        mCardRadius = getResources().getDimensionPixelSize(R.dimen.dmb_card_radius);
        mMargin = getResources().getDimensionPixelSize(R.dimen.dmb_margin);

        mAppBar = findViewById(R.id.app_bar);
        mToolbar = findViewById(R.id.toolbar);
        setSupportActionBar(mToolbar);
        mVideoCard = findViewById(R.id.video_card);
        mVideoContainer = findViewById(R.id.video_container);
        mSurfaceView = findViewById(R.id.video_surface);
        mRadioVisual = findViewById(R.id.radio_visual);
        mRadioLabel = findViewById(R.id.radio_label);
        mStatusView = findViewById(R.id.status_view);
        mStatusProgress = findViewById(R.id.status_progress);
        mStatusIcon = findViewById(R.id.status_icon);
        mStatusText = findViewById(R.id.status_text);
        mStatusSummary = findViewById(R.id.status_summary);
        mStatusButton = findViewById(R.id.status_button);
        mOverlay = findViewById(R.id.overlay);
        mOverlayTitle = findViewById(R.id.overlay_title);
        mOverlaySignal = findViewById(R.id.overlay_signal);
        mOverlayFullscreen = findViewById(R.id.overlay_fullscreen);
        mInfoCard = findViewById(R.id.info_card);
        mNowTitle = findViewById(R.id.now_title);
        mNowSubtitle = findViewById(R.id.now_subtitle);
        mNowWarning = findViewById(R.id.now_warning);
        mSignalBars = findViewById(R.id.signal_bars);
        mListFrame = findViewById(R.id.list_frame);
        mList = findViewById(R.id.channel_list);
        mEmptyView = findViewById(R.id.empty_view);
        mFab = findViewById(R.id.fab_scan);

        mSurfaceView.getHolder().addCallback(this);
        mOrientationListener = new OrientationEventListener(this) {
            @Override
            public void onOrientationChanged(int degrees) {
                onDeviceOrientation(degrees);
            }
        };
        mVideoContainer.setOnClickListener(v -> toggleOverlay());
        mStatusButton.setOnClickListener(v -> retry());
        findViewById(R.id.overlay_prev).setOnClickListener(v -> stepChannel(-1));
        findViewById(R.id.overlay_next).setOnClickListener(v -> stepChannel(1));
        mOverlayFullscreen.setOnClickListener(v -> toggleFullscreen());
        mFab.setOnClickListener(v -> startScan());

        mAdapter = new ChannelAdapter(this::play);
        mList.setLayoutManager(new LinearLayoutManager(this));
        mList.setAdapter(mAdapter);
        mList.addOnScrollListener(new RecyclerView.OnScrollListener() {
            @Override
            public void onScrolled(@NonNull RecyclerView rv, int dx, int dy) {
                if (dy > 0) {
                    mFab.shrink();
                } else if (dy < 0) {
                    mFab.extend();
                }
            }
        });

        mSignalBars.setLevel(-1);
        mOverlaySignal.setLevel(-1);
        setChannels(mStore.load());
        String last = mStore.getLastChannelKey();
        for (Channel c : mChannels) {
            if (c.key().equals(last)) {
                mCurrent = c;
            }
        }
        if (mCurrent == null && !mChannels.isEmpty()) {
            mCurrent = mChannels.get(0);
        }
        updateNowPlaying();
        setState(State.IDLE);
        applyLayoutMode();
    }

    @Override
    protected void onResume() {
        super.onResume();
        mResumed = true;
        // Back from the background (or the first start): play the last channel again
        if (mOrientationListener.canDetectOrientation()) {
            mOrientationListener.enable();
        }
        if (mSession == null && mScanDialog == null && mCurrent != null && !mFileMode) {
            play(mCurrent);
        }
    }

    @Override
    protected void onPause() {
        super.onPause();
        mResumed = false;
        mOrientationListener.disable();
        // In picture-in-picture the activity is paused but still plays
        if (!isInPictureInPictureMode()) {
            stopEverything();
        }
    }

    @Override
    protected void onStop() {
        super.onStop();
        // The picture-in-picture window was closed, or the app left
        stopEverything();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        stopEverything();
    }

    /** Stops the playback, a scan in progress, and powers the tuner off. */
    private void stopEverything() {
        mScanCancelled = true;
        if (mScanDialog != null) {
            mScanDialog.dismiss();
            mScanDialog = null;
        }
        stopPlayback();
        mTuner.execute(mTuner::close);
        if (mFileMode) {
            mFileMode = false;
            updateNowPlaying();
        }
        if (mState != State.TUNER_ERROR) {
            setState(State.IDLE);
        }
        updatePipParams();
    }

    // ---- Menu ----

    @Override
    public boolean onCreateOptionsMenu(Menu menu) {
        getMenuInflater().inflate(R.menu.main, menu);
        menu.findItem(R.id.action_test_file).setVisible(Build.IS_DEBUGGABLE);
        return true;
    }

    @Override
    public boolean onOptionsItemSelected(MenuItem item) {
        if (item.getItemId() == R.id.action_scan) {
            startScan();
            return true;
        } else if (item.getItemId() == R.id.action_test_file) {
            playTestFile();
            return true;
        }
        return super.onOptionsItemSelected(item);
    }

    private void snack(CharSequence text, int duration) {
        Snackbar bar = Snackbar.make(findViewById(R.id.root), text, duration);
        if (mFab.getVisibility() == View.VISIBLE) {
            bar.setAnchorView(mFab);
        }
        bar.show();
    }

    private void snack(int text, int duration) {
        snack(getText(text), duration);
    }

    // ---- Channels ----

    private void setChannels(List<Channel> channels) {
        mChannels.clear();
        mChannels.addAll(channels);
        mAdapter.setChannels(mChannels);
        mAdapter.setCurrent(mFileMode ? null : mCurrent);
        mEmptyView.setVisibility(mChannels.isEmpty() ? View.VISIBLE : View.GONE);
        mList.setVisibility(mChannels.isEmpty() ? View.GONE : View.VISIBLE);
    }

    private void stepChannel(int step) {
        showOverlay();
        if (mChannels.isEmpty()) {
            return;
        }
        int index = mCurrent == null ? -1 : indexOf(mCurrent);
        int n = mChannels.size();
        int next = index < 0 ? 0 : ((index + step) % n + n) % n;
        play(mChannels.get(next));
    }

    private int indexOf(Channel channel) {
        for (int i = 0; i < mChannels.size(); i++) {
            if (mChannels.get(i).key().equals(channel.key())) {
                return i;
            }
        }
        return -1;
    }

    private void updateNowPlaying() {
        String title;
        String subtitle = null;
        boolean radio = false;
        if (mFileMode) {
            title = getString(R.string.test_file_title);
            subtitle = "dmb_test";
        } else if (mCurrent != null) {
            title = mCurrent.label;
            subtitle = (mCurrent.ensemble.isEmpty() ? "" : mCurrent.ensemble + " · ")
                    + Channel.describeFrequency(mCurrent.freqKhz);
            radio = !mCurrent.isTv();
        } else {
            title = getString(R.string.now_playing_none);
        }
        mNowTitle.setText(title);
        mNowSubtitle.setText(subtitle);
        mNowSubtitle.setVisibility(subtitle == null ? View.GONE : View.VISIBLE);
        mOverlayTitle.setText(title);
        mRadioLabel.setText(title);
        mRadioVisual.setVisibility(radio ? View.VISIBLE : View.GONE);
        mRadioLabel.setVisibility(radio ? View.VISIBLE : View.GONE);
        mAdapter.setCurrent(mFileMode ? null : mCurrent);
    }

    // ---- Playback ----

    private void play(Channel channel) {
        stopPlayback();
        mFileMode = false;
        mCurrent = channel;
        mStore.setLastChannelKey(channel.key());
        updateNowPlaying();
        PlaybackSession session = startSession(channel.isTv());
        int gen = mGeneration;
        Log.i(TAG, "Play " + channel.label + " " + channel.freqKhz + " kHz subch "
                + channel.subchId + " type " + channel.type + " " + channel.bitrateKbps + " kbit/s");
        mTuner.execute(() -> {
            mTuner.stopService();
            if (!mTuner.ensureOpen()) {
                post(gen, () -> setState(State.TUNER_ERROR));
                return;
            }
            boolean ok = TdmbNative.start(channel.freqKhz, channel.subchId, channel.type,
                    channel.bitrateKbps, session);
            Log.i(TAG, "start: " + ok);
            if (!ok) {
                post(gen, () -> setState(State.PLAY_ERROR));
            }
        });
        startSignalPolling();
    }

    private void playTestFile() {
        // The app's own external folder needs no storage permission:
        // /sdcard/Android/data/org.lineageos.dmb/files/dmb_test.{ts,mp2}
        File dir = getExternalFilesDir(null);
        File file = new File(dir, "dmb_test.ts");
        if (!file.canRead()) {
            File mp2 = new File(dir, "dmb_test.mp2");
            if (mp2.canRead()) {
                file = mp2;
            }
        }
        String path = file.getPath();
        if (!new File(path).canRead()) {
            snack(getString(R.string.test_file_missing, path),
                    Snackbar.LENGTH_LONG);
            return;
        }
        stopPlayback();
        mFileMode = true;
        updateNowPlaying();
        // The test files are recorded TS (DMB video); an .mp2 is a DAB radio one
        int type = path.endsWith(".mp2") ? Channel.TYPE_RADIO : Channel.TYPE_TV;
        PlaybackSession session = startSession(type == Channel.TYPE_TV);
        int gen = mGeneration;
        mTuner.execute(() -> {
            mTuner.stopService();
            boolean ok = mTuner.libraryAvailable() && TdmbNative.startFile(path, type, session);
            Log.i(TAG, "startFile " + path + ": " + ok);
            if (!ok) {
                post(gen, () -> setState(State.PLAY_ERROR));
            }
        });
        mSignalBars.setLevel(-1);
        mOverlaySignal.setLevel(-1);
    }

    private PlaybackSession startSession(boolean tv) {
        mGeneration++;
        mNoSignalPolls = 0;
        requestAudioFocus();
        SurfaceHolder holder = mSurfaceView.getHolder();
        android.view.Surface surface = holder.getSurface();
        PlaybackSession session = new PlaybackSession(tv,
                surface != null && surface.isValid() ? surface : null, mHandler, this);
        mSession = session;
        setState(State.CONNECTING);
        mHandler.removeCallbacks(mPlayTimeout);
        mHandler.postDelayed(mPlayTimeout, PLAY_TIMEOUT_MS);
        mSurfaceView.setKeepScreenOn(true);
        updatePipParams();
        return session;
    }

    /** Stops the service; the tuner stays powered for the next one. */
    private void stopPlayback() {
        mGeneration++;
        mHandler.removeCallbacks(mPlayTimeout);
        mHandler.removeCallbacks(mSignalPoll);
        mSignalPending = false;
        PlaybackSession session = mSession;
        mSession = null;
        if (session != null) {
            mTuner.execute(() -> {
                mTuner.stopService();
                session.release();
            });
            abandonAudioFocus();
        }
        mRadioVisual.setAnimating(false);
        mSurfaceView.setKeepScreenOn(false);
        mNowWarning.setVisibility(View.GONE);
    }

    private void retry() {
        if (mFileMode) {
            playTestFile();
        } else if (mCurrent != null) {
            play(mCurrent);
        } else if (mChannels.isEmpty()) {
            startScan();
        }
    }

    /** Runs r on the main thread if no start or stop happened since gen. */
    private void post(int gen, Runnable r) {
        mHandler.post(() -> {
            if (gen == mGeneration) {
                r.run();
            }
        });
    }

    private final Runnable mPlayTimeout = () -> {
        if (mState == State.CONNECTING) {
            setState(State.PLAY_ERROR);
        }
    };

    // ---- PlaybackSession.Callback ----

    @Override
    public void onVideoSize(PlaybackSession session, int width, int height) {
        if (session != mSession) {
            return;
        }
        mVideoContainer.setVideoAspect(width / (float) height);
        updatePipParams();
    }

    @Override
    public void onPlaying(PlaybackSession session) {
        if (session != mSession) {
            return;
        }
        mHandler.removeCallbacks(mPlayTimeout);
        if (mState != State.NO_SIGNAL) {
            setState(State.PLAYING);
        }
        mRadioVisual.setAnimating(true);
        updatePipParams();
    }

    @Override
    public void onPlaybackError(PlaybackSession session, int code, String message) {
        if (session != mSession) {
            return;
        }
        switch (code) {
            case 1:
                if (!mFileMode) {
                    mNoSignalPolls = NO_SIGNAL_POLLS;
                    setState(State.NO_SIGNAL);
                }
                break;
            case 3:
                snack(R.string.audio_error, Snackbar.LENGTH_LONG);
                break;
            default:
                // Stream errors are common on a weak signal: the timeout judges
                Log.w(TAG, "Stream error: " + message);
                break;
        }
    }

    // ---- Signal ----

    private void startSignalPolling() {
        mHandler.removeCallbacks(mSignalPoll);
        mSignalPending = false;
        mHandler.postDelayed(mSignalPoll, SIGNAL_POLL_MS);
    }

    private final Runnable mSignalPoll = new Runnable() {
        @Override
        public void run() {
            if (mSession == null || mFileMode) {
                return;
            }
            if (!mSignalPending) {
                mSignalPending = true;
                int gen = mGeneration;
                mTuner.execute(() -> {
                    int[] s = mTuner.signal();
                    post(gen, () -> {
                        mSignalPending = false;
                        onSignal(s);
                    });
                });
            }
            mHandler.postDelayed(this, SIGNAL_POLL_MS);
        }
    };

    /** {locked, pcber, rsber, rssi, level, dropped} */
    private void onSignal(int[] s) {
        if (s == null) {
            return;
        }
        boolean locked = s[0] != 0;
        int level = locked ? s[4] : 0;
        mSignalBars.setLevel(level);
        mOverlaySignal.setLevel(level);
        if (!locked || level == 0) {
            mNoSignalPolls++;
            if (mNoSignalPolls >= NO_SIGNAL_POLLS && mState != State.NO_SIGNAL) {
                setState(State.NO_SIGNAL);
            } else if (mState == State.NO_SIGNAL
                    && (mNoSignalPolls - NO_SIGNAL_POLLS) % RETRY_POLLS == RETRY_POLLS - 1) {
                Log.i(TAG, "No signal, tuning again");
                int polls = mNoSignalPolls;
                retry();
                mNoSignalPolls = polls;
                setState(State.NO_SIGNAL);
            }
            mNowWarning.setVisibility(View.GONE);
        } else {
            mNoSignalPolls = 0;
            if (mState == State.NO_SIGNAL) {
                setState(State.CONNECTING);
                mHandler.removeCallbacks(mPlayTimeout);
                mHandler.postDelayed(mPlayTimeout, PLAY_TIMEOUT_MS);
            }
            mNowWarning.setVisibility(level <= 1 ? View.VISIBLE : View.GONE);
        }
    }

    // ---- State of the video area ----

    private void setState(State state) {
        mState = state;
        boolean progress = false;
        int icon = 0;
        CharSequence text = null;
        CharSequence summary = null;
        int button = 0;
        switch (state) {
            case IDLE:
                text = mChannels.isEmpty() ? getString(R.string.empty_title)
                        : mCurrent == null ? getString(R.string.select_channel) : null;
                if (mCurrent != null && !mChannels.isEmpty()) {
                    icon = R.drawable.ic_play;
                    button = R.string.play;
                } else if (mChannels.isEmpty()) {
                    button = R.string.scan_channels;
                }
                break;
            case CONNECTING:
                progress = true;
                text = getString(R.string.connecting);
                break;
            case PLAYING:
                break;
            case NO_SIGNAL:
                icon = R.drawable.ic_antenna;
                text = getString(R.string.no_signal);
                summary = getString(R.string.no_signal_summary);
                button = R.string.retry;
                break;
            case TUNER_ERROR:
                icon = R.drawable.ic_warning;
                text = getString(R.string.tuner_error);
                summary = getString(R.string.tuner_error_summary);
                button = R.string.retry;
                mSignalBars.setLevel(-1);
                mOverlaySignal.setLevel(-1);
                break;
            case PLAY_ERROR:
                icon = R.drawable.ic_warning;
                text = getString(R.string.play_error);
                button = R.string.retry;
                break;
            case STOPPED:
                icon = R.drawable.ic_play;
                text = getString(R.string.stopped);
                button = R.string.play;
                break;
        }
        boolean any = progress || icon != 0 || text != null || button != 0;
        mStatusView.setVisibility(any ? View.VISIBLE : View.GONE);
        mStatusProgress.setVisibility(progress ? View.VISIBLE : View.GONE);
        mStatusIcon.setVisibility(icon != 0 ? View.VISIBLE : View.GONE);
        if (icon != 0) {
            mStatusIcon.setImageResource(icon);
        }
        mStatusText.setVisibility(text != null ? View.VISIBLE : View.GONE);
        mStatusText.setText(text);
        mStatusSummary.setVisibility(summary != null && !isInPictureInPictureMode()
                ? View.VISIBLE : View.GONE);
        mStatusSummary.setText(summary);
        mStatusButton.setVisibility(button != 0 && !isInPictureInPictureMode()
                ? View.VISIBLE : View.GONE);
        if (button != 0) {
            mStatusButton.setText(button);
        }
        // The rings of the radio visual are hidden behind a status
        boolean radio = !mFileMode && mCurrent != null && !mCurrent.isTv();
        mRadioLabel.setVisibility(radio && !any ? View.VISIBLE : View.GONE);
    }

    // ---- Overlay controls ----

    private final Runnable mHideOverlay = this::hideOverlay;

    private void toggleOverlay() {
        if (isInPictureInPictureMode()) {
            return;
        }
        if (mOverlay.getVisibility() == View.VISIBLE) {
            hideOverlay();
        } else {
            showOverlay();
        }
    }

    private void showOverlay() {
        if (isInPictureInPictureMode()) {
            return;
        }
        mOverlay.setVisibility(View.VISIBLE);
        mOverlay.animate().alpha(1f).setDuration(150).start();
        mHandler.removeCallbacks(mHideOverlay);
        mHandler.postDelayed(mHideOverlay, OVERLAY_HIDE_MS);
    }

    private void hideOverlay() {
        mHandler.removeCallbacks(mHideOverlay);
        mOverlay.animate().alpha(0f).setDuration(150)
                .withEndAction(() -> mOverlay.setVisibility(View.GONE)).start();
    }

    // ---- Full screen and picture-in-picture ----

    /**
     * The button forces an orientation; the sensor takes over again once the
     * phone is held that way (with auto-rotate on).
     */
    private void toggleFullscreen() {
        mForcedOrientation = mFullscreen ? ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                : ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        setRequestedOrientation(mForcedOrientation);
    }

    private void onDeviceOrientation(int degrees) {
        if (mForcedOrientation == ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
                || degrees == OrientationEventListener.ORIENTATION_UNKNOWN) {
            return;
        }
        boolean portrait = degrees < 30 || degrees > 330;
        boolean landscape = (degrees > 60 && degrees < 120) || (degrees > 240 && degrees < 300);
        boolean held = mForcedOrientation == ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                ? portrait : landscape;
        if (held && Settings.System.getInt(getContentResolver(),
                Settings.System.ACCELEROMETER_ROTATION, 0) == 1) {
            mForcedOrientation = ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
            setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
        }
    }

    @Override
    public void onBackPressed() {
        if (mFullscreen && !isInMultiWindowMode()) {
            toggleFullscreen();
            return;
        }
        super.onBackPressed();
    }

    @Override
    public void onConfigurationChanged(@NonNull Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        applyLayoutMode();
    }

    @Override
    public void onPictureInPictureModeChanged(boolean inPip, @NonNull Configuration newConfig) {
        super.onPictureInPictureModeChanged(inPip, newConfig);
        if (inPip) {
            mHandler.removeCallbacks(mHideOverlay);
            mOverlay.setVisibility(View.GONE);
        }
        applyLayoutMode();
        setState(mState);
        if (!inPip && !mResumed && !isFinishing()) {
            // Closed from the picture-in-picture window: onStop follows and stops
            Log.d(TAG, "Left picture-in-picture");
        }
    }

    /** Normal, full screen (landscape) or picture-in-picture. */
    private void applyLayoutMode() {
        boolean pip = isInPictureInPictureMode();
        boolean landscape = getResources().getConfiguration().orientation
                == Configuration.ORIENTATION_LANDSCAPE;
        boolean fullscreen = !pip && landscape && !isInMultiWindowMode();
        mFullscreen = fullscreen;
        boolean videoOnly = pip || fullscreen;

        int others = videoOnly ? View.GONE : View.VISIBLE;
        mAppBar.setVisibility(others);
        mInfoCard.setVisibility(others);
        mListFrame.setVisibility(others);
        mFab.setVisibility(others);

        LinearLayout.LayoutParams lp = (LinearLayout.LayoutParams) mVideoCard.getLayoutParams();
        lp.height = videoOnly ? 0 : ViewGroup.LayoutParams.WRAP_CONTENT;
        lp.weight = videoOnly ? 1f : 0f;
        lp.leftMargin = lp.rightMargin = videoOnly ? 0 : mMargin;
        mVideoCard.setLayoutParams(lp);
        mVideoCard.setRadius(videoOnly ? 0 : mCardRadius);
        ViewGroup.LayoutParams vlp = mVideoContainer.getLayoutParams();
        vlp.height = videoOnly ? ViewGroup.LayoutParams.MATCH_PARENT
                : ViewGroup.LayoutParams.WRAP_CONTENT;
        mVideoContainer.setLayoutParams(vlp);
        mVideoContainer.setFill(videoOnly);

        mOverlayFullscreen.setIconResource(fullscreen ? R.drawable.ic_fullscreen_exit
                : R.drawable.ic_fullscreen);
        mOverlayFullscreen.setContentDescription(getString(fullscreen
                ? R.string.exit_fullscreen : R.string.fullscreen));
        mOverlayFullscreen.setVisibility(isInMultiWindowMode() ? View.GONE : View.VISIBLE);

        getWindow().setDecorFitsSystemWindows(!fullscreen);
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller != null) {
            if (fullscreen) {
                controller.hide(WindowInsets.Type.systemBars());
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            } else {
                controller.show(WindowInsets.Type.systemBars());
            }
        }
    }

    /** Auto-enter picture-in-picture only while a picture plays. */
    private void updatePipParams() {
        boolean video = mSession != null && mSession.isTv() && mState != State.TUNER_ERROR;
        float aspect = mVideoContainer.getVideoAspect();
        aspect = Math.max(1f / 2.39f, Math.min(2.39f, aspect));
        PictureInPictureParams.Builder b = new PictureInPictureParams.Builder()
                .setAspectRatio(new Rational(Math.round(aspect * 1000), 1000))
                .setAutoEnterEnabled(video)
                .setSeamlessResizeEnabled(true);
        Rect hint = new Rect();
        if (mSurfaceView.getGlobalVisibleRect(hint)) {
            b.setSourceRectHint(hint);
        }
        try {
            setPictureInPictureParams(b.build());
        } catch (IllegalArgumentException | IllegalStateException e) {
            Log.w(TAG, "PiP params", e);
        }
    }

    // ---- Surface ----

    @Override
    public void surfaceCreated(@NonNull SurfaceHolder holder) {
        if (mSession != null) {
            mSession.setSurface(holder.getSurface());
        }
    }

    @Override
    public void surfaceChanged(@NonNull SurfaceHolder holder, int format, int w, int h) {
        updatePipParams();
    }

    @Override
    public void surfaceDestroyed(@NonNull SurfaceHolder holder) {
        if (mSession != null) {
            mSession.setSurface(null);
        }
    }

    // ---- Audio focus ----

    private void requestAudioFocus() {
        if (mFocusRequest == null) {
            mFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(new AudioAttributes.Builder()
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                            .build())
                    .setOnAudioFocusChangeListener(this, mHandler)
                    .setWillPauseWhenDucked(false)
                    .build();
        }
        int r = mAudioManager.requestAudioFocus(mFocusRequest);
        if (r != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) {
            Log.w(TAG, "Audio focus not granted: " + r);
        }
    }

    private void abandonAudioFocus() {
        if (mFocusRequest != null) {
            mAudioManager.abandonAudioFocusRequest(mFocusRequest);
        }
    }

    @Override
    public void onAudioFocusChange(int change) {
        PlaybackSession s = mSession;
        switch (change) {
            case AudioManager.AUDIOFOCUS_GAIN:
                if (s != null) {
                    s.setVolume(1f);
                }
                break;
            case AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK:
                if (s != null) {
                    s.setVolume(0.2f);
                }
                break;
            case AudioManager.AUDIOFOCUS_LOSS_TRANSIENT:
                if (s != null) {
                    s.setVolume(0f);
                }
                break;
            case AudioManager.AUDIOFOCUS_LOSS:
                // Another player took over: stop, keep the tuner for a quick restart
                stopPlayback();
                setState(State.STOPPED);
                updatePipParams();
                break;
        }
    }

    // ---- Channel scan ----

    private void startScan() {
        if (mScanDialog != null) {
            return;
        }
        stopPlayback();
        mFileMode = false;
        updateNowPlaying();
        setState(State.IDLE);
        mScanCancelled = false;

        View view = getLayoutInflater().inflate(R.layout.scan_dialog, null);
        TextView status = view.findViewById(R.id.scan_status);
        LinearProgressIndicator progress = view.findViewById(R.id.scan_progress);
        TextView found = view.findViewById(R.id.scan_found);
        mScanDialog = new MaterialAlertDialogBuilder(this)
                .setTitle(R.string.scan_title)
                .setIcon(R.drawable.ic_antenna)
                .setView(view)
                .setCancelable(false)
                .setNegativeButton(R.string.cancel, (d, w) -> mScanCancelled = true)
                .create();
        mScanDialog.show();

        int total = Channel.FREQUENCIES_KHZ.length;
        List<Channel> previous = new ArrayList<>(mChannels);
        mTuner.execute(() -> {
            mTuner.stopService();
            if (!mTuner.ensureOpen()) {
                mHandler.post(() -> finishScan(null, previous, true));
                return;
            }
            List<TdmbNative.Ensemble> ensembles = new ArrayList<>();
            int services = 0;
            for (int i = 0; i < total && !mScanCancelled; i++) {
                int freq = Channel.FREQUENCIES_KHZ[i];
                int step = i;
                int soFar = services;
                mHandler.post(() -> {
                    status.setText(getString(R.string.scan_progress,
                            Channel.describeFrequency(freq), step + 1, total));
                    progress.setIndeterminate(false);
                    progress.setProgressCompat(step * 100 / total, true);
                    found.setText(getString(R.string.scan_found_so_far, soFar));
                });
                TdmbNative.Ensemble e = TdmbNative.scan(freq, SCAN_TIMEOUT_MS);
                if (e != null && e.services != null && e.services.length > 0) {
                    if (e.freqKhz == 0) {
                        e.freqKhz = freq;
                    }
                    ensembles.add(e);
                    services += ChannelStore.fromEnsembles(List.of(e)).size();
                    Log.i(TAG, "Scan " + freq + ": " + Channel.decodeLabel(e.label) + ", "
                            + e.services.length + " services");
                }
            }
            mTuner.stopService();
            List<Channel> result = ChannelStore.fromEnsembles(ensembles);
            boolean cancelled = mScanCancelled;
            mHandler.post(() -> {
                if (cancelled && result.isEmpty()) {
                    finishScan(previous, previous, false);
                    snack(R.string.scan_cancelled, Snackbar.LENGTH_SHORT);
                } else {
                    finishScan(result, previous, false);
                }
            });
        });
    }

    private void finishScan(List<Channel> result, List<Channel> previous, boolean tunerError) {
        if (mScanDialog != null) {
            mScanDialog.dismiss();
            mScanDialog = null;
        }
        if (tunerError) {
            setState(State.TUNER_ERROR);
            return;
        }
        if (result != previous) {
            if (result.isEmpty()) {
                snack(previous.isEmpty() ? R.string.scan_none
                        : R.string.scan_none_keep, Snackbar.LENGTH_LONG);
            } else {
                mStore.save(result);
                setChannels(result);
                snack(getString(R.string.scan_done, result.size()),
                        Snackbar.LENGTH_SHORT);
                if (mCurrent == null || indexOf(mCurrent) < 0) {
                    mCurrent = result.get(0);
                }
            }
        }
        updateNowPlaying();
        if (mCurrent != null && mResumed && indexOf(mCurrent) >= 0) {
            play(mChannels.get(indexOf(mCurrent)));
        } else {
            setState(State.IDLE);
        }
    }
}
