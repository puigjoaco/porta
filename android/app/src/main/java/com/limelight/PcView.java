package com.limelight;

import static com.limelight.porta.PortaViews.*;

import android.Manifest;
import android.app.Service;
import android.content.*;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.os.*;
import android.preference.PreferenceManager;
import android.view.*;
import android.widget.*;

import androidx.activity.OnBackPressedCallback;
import androidx.appcompat.app.AppCompatActivity;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.loadingindicator.LoadingIndicator;
import com.google.android.material.snackbar.Snackbar;
import com.google.android.material.textfield.*;
import com.limelight.binding.PlatformBinding;
import com.limelight.binding.crypto.AndroidCryptoProvider;
import com.limelight.computers.*;
import com.limelight.grid.assets.DiskAssetLoader;
import com.limelight.nvstream.http.*;
import com.limelight.nvstream.http.PairingManager.PairState;
import com.limelight.nvstream.wol.WakeOnLanSender;
import com.limelight.porta.*;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.preferences.AddComputerManually;
import com.limelight.preferences.StreamSettings;
import com.limelight.utils.ServerHelper;
import com.limelight.utils.ShortcutHelper;
import com.limelight.utils.UiHelper;

import org.xmlpull.v1.XmlPullParserException;

import java.io.*;
import java.net.UnknownHostException;
import java.util.*;
import java.util.function.BooleanSupplier;

/** Porta home. Discovery, pairing and launch continue through Moonlight's existing services. */
public class PcView extends AppCompatActivity {
    public static final String EXTRA_PAIR_UUID = "PortaPairUuid";
    private final List<ComputerDetails> computers = new ArrayList<>();
    private ComputerManagerService.ComputerManagerBinder managerBinder;
    private ShortcutHelper shortcutHelper;
    private boolean bound, runningPolling, inForeground, freezeUpdates;
    private volatile boolean pairing, pairingCancelled;
    private android.app.Dialog pinDialog;
    private LinearLayout pinContent;
    private String pinHostName;
    private MaterialButton pendingMic;
    private String pendingMicUuid;
    private PortaHomeView homeView;
    private PortaPortal homePortal;
    private FrameLayout homeRoot;
    private final ServiceConnection serviceConnection =
            new ServiceConnection() {
                @Override
                public void onServiceConnected(ComponentName name, IBinder binder) {
                    ComputerManagerService.ComputerManagerBinder local =
                            (ComputerManagerService.ComputerManagerBinder) binder;
                    new Thread(
                                    () -> {
                                        local.waitForReady();
                                        new AndroidCryptoProvider(PcView.this)
                                                .getClientCertificate();
                                        runOnUiThread(
                                                () -> {
                                                    if (isDestroyed()) return;
                                                    managerBinder = local;
                                                    startComputerUpdates();
                                                });
                                    },
                                    "Porta home ready")
                            .start();
                }

                @Override
                public void onServiceDisconnected(ComponentName name) {
                    managerBinder = null;
                    runningPolling = false;
                }
            };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        UiHelper.setLocale(this);
        PreferenceManager.setDefaultValues(this, R.xml.preferences, false);
        shortcutHelper = new ShortcutHelper(this);
        try (ComputerStore store = new ComputerStore(this)) {
            computers.addAll(store.db.getAllComputers());
        }
        initializeWithRenderer();
        bound =
                bindService(
                        new Intent(this, ComputerManagerService.class),
                        serviceConnection,
                        Service.BIND_AUTO_CREATE);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        String uuid = intent.getStringExtra(EXTRA_PAIR_UUID);
        if (uuid != null && managerBinder != null) {
            ComputerDetails host = managerBinder.getComputer(uuid);
            if (host != null) consumePairRequest(host);
        }
    }

    private void consumePairRequest(ComputerDetails host) {
        String uuid = getIntent().getStringExtra(EXTRA_PAIR_UUID);
        if (inForeground && !pairing && managerBinder != null && uuid != null
                && uuid.equals(host.uuid) && host.state == ComputerDetails.State.ONLINE) {
            getIntent().removeExtra(EXTRA_PAIR_UUID);
            doPair(host, true);
        }
    }

    private void initializeWithRenderer() {
        com.limelight.preferences.GlPreferences prefs =
                com.limelight.preferences.GlPreferences.readPreferences(this);
        if (prefs.savedFingerprint.equals(Build.FINGERPRINT) && !prefs.glRenderer.isEmpty()) {
            initializeViews();
            return;
        }
        android.opengl.GLSurfaceView gl = new android.opengl.GLSurfaceView(this);
        gl.setRenderer(
                new android.opengl.GLSurfaceView.Renderer() {
                    @Override
                    public void onSurfaceCreated(
                            javax.microedition.khronos.opengles.GL10 renderer,
                            javax.microedition.khronos.egl.EGLConfig config) {
                        prefs.glRenderer =
                                renderer.glGetString(
                                        javax.microedition.khronos.opengles.GL10.GL_RENDERER);
                        prefs.savedFingerprint = Build.FINGERPRINT;
                        prefs.writePreferences();
                        runOnUiThread(
                                () -> {
                                    if (!isDestroyed()) initializeViews();
                                });
                    }

                    @Override
                    public void onSurfaceChanged(
                            javax.microedition.khronos.opengles.GL10 renderer, int w, int h) {}

                    @Override
                    public void onDrawFrame(javax.microedition.khronos.opengles.GL10 renderer) {}
                });
        setContentView(gl);
    }

    // Keeps database ownership explicit for short-lived UI operations.
    private static final class ComputerStore implements AutoCloseable {
        final ComputerDatabaseManager db;

        ComputerStore(android.content.Context c) {
            db = new ComputerDatabaseManager(c);
        }

        @Override
        public void close() {
            db.close();
        }
    }

    @Override
    public void onConfigurationChanged(Configuration config) {
        super.onConfigurationChanged(config);
        recreate(); // Re-resolve DayNight resources, retaining hosts in the database.
    }

    private void initializeViews() {
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(color(this, R.color.porta_background));
        root.setOnApplyWindowInsetsListener(
                (v, insets) -> {
                    v.setPadding(
                            insets.getSystemWindowInsetLeft(),
                            insets.getSystemWindowInsetTop(),
                            insets.getSystemWindowInsetRight(),
                            insets.getSystemWindowInsetBottom());
                    return insets;
                });
        homeRoot = root;
        homeView = new PortaHomeView(this, new PortaHomeView.Actions() {
            @Override public String name(ComputerDetails host) { return displayName(host); }
            @Override public void primary(ComputerDetails host, MaterialButton button) {
                if (ComputerPresentation.status(host) == ComputerPresentation.Status.UNPAIRED) doPair(host);
                else connectDesktop(host, () -> PreferenceConfiguration.cameraEnabled(PcView.this), button, () -> {});
            }
            @Override public void more(View anchor, ComputerDetails host) { showComputerMenu(anchor, host); }
            @Override public void add() { showAdd(); }
            @Override public void settings() { startActivity(new Intent(PcView.this, StreamSettings.class)); }
        });
        root.addView(homeView, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        refreshPresentation();
    }

    private void refreshPresentation() {
        boolean paired =
                computers.stream()
                        .anyMatch(
                                c ->
                                        c.pairState == PairState.PAIRED
                                                || (c.state != ComputerDetails.State.ONLINE
                                                        && c.serverCert != null));
        if (paired)
            getSharedPreferences("porta_home", MODE_PRIVATE)
                    .edit()
                    .putBoolean("has_paired", true)
                    .apply();
        computers.sort(ComputerPresentation.ORDER);
        if (homeView != null && homePortal == null) {
            homeView.update(computers, getSharedPreferences("porta_home", MODE_PRIVATE).getString("selected", null));
        }
        androidx.fragment.app.Fragment sheet =
                getSupportFragmentManager().findFragmentByTag("connect");
        if (sheet instanceof ConnectSheet) ((ConnectSheet) sheet).refreshConnectionState();
    }

    private void startComputerUpdates() {
        if (managerBinder == null || runningPolling || !inForeground || pairing) return;
        freezeUpdates = false;
        runningPolling = true;
        managerBinder.startPolling(
                details -> {
                    if (!freezeUpdates)
                        runOnUiThread(
                                () -> {
                                    if (!isDestroyed()) updateComputer(details);
                                });
                    if (details.pairState == PairState.PAIRED)
                        shortcutHelper.createAppViewShortcutForOnlineHost(details);
                });
    }

    private void stopComputerUpdates() {
        if (managerBinder == null || !runningPolling) return;
        freezeUpdates = true;
        managerBinder.stopPolling();
        runningPolling = false;
    }

    @Override
    protected void onResume() {
        super.onResume();
        inForeground = true;
        UiHelper.showDecoderCrashDialog(this);
        refreshPresentation();
        startComputerUpdates();
    }

    @Override
    protected void onPause() {
        inForeground = false;
        if(homePortal!=null && homeRoot!=null){homeRoot.removeView(homePortal);homePortal=null;}
        if (homeView != null && homeView.selectedId() != null)
            getSharedPreferences("porta_home", MODE_PRIVATE).edit().putString("selected", homeView.selectedId()).apply();
        stopComputerUpdates();
        super.onPause();
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (pairing) cancelPairing();
    }

    @Override
    protected void onDestroy() {
        if (pairing) cancelPairing();
        if (pinDialog != null) pinDialog.dismiss();
        if (homePortal != null && homeRoot != null) homeRoot.removeView(homePortal);
        if (bound) unbindService(serviceConnection);
        super.onDestroy();
    }

    private void updateComputer(ComputerDetails details) {
        consumePairRequest(details);
        for (int i = 0; i < computers.size(); i++)
            if (Objects.equals(computers.get(i).uuid, details.uuid)) {
                details.lastUsed = Math.max(details.lastUsed, computers.get(i).lastUsed);
                computers.set(i, details);
                refreshPresentation();
                return;
            }
        computers.add(details);
        refreshPresentation();
    }

    public ComputerDetails getComputer(String uuid) {
        for (ComputerDetails c : computers) if (Objects.equals(uuid, c.uuid)) return c;
        return null;
    }

    public String displayName(ComputerDetails c) {
        return getSharedPreferences("porta_home", MODE_PRIVATE).getString("name_" + c.uuid, c.name);
    }

    private void openComputer(ComputerDetails c) {
        if (ComputerPresentation.status(c) == ComputerPresentation.Status.UNPAIRED) doPair(c);
        else if (homeView != null) connectDesktop(c, () -> PreferenceConfiguration.cameraEnabled(this), homeView.primaryButton(), () -> {});
    }

    private void showHomePortal(PortaPortal portal) {
        homePortal = portal;
        OnBackPressedCallback callback = new OnBackPressedCallback(true) {
            @Override public void handleOnBackPressed() {
                portal.cancel();
            }
        };
        getOnBackPressedDispatcher().addCallback(this, callback);
        portal.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener() {
            @Override public void onViewAttachedToWindow(View view) {}
            @Override public void onViewDetachedFromWindow(View view) {
                callback.remove();
                portal.removeOnAttachStateChangeListener(this);
            }
        });
        homeRoot.addView(portal, new FrameLayout.LayoutParams(-1, -1));
    }

    private void showAdd() {
        startActivity(new Intent(this, AddComputerManually.class));
    }

    public void showComputerMenu(View anchor, ComputerDetails c) {
        PopupMenu menu = new PopupMenu(this, anchor);
        menu.getMenu().add(0, 1, 0, R.string.porta_pair_again);
        if (ComputerPresentation.hasMac(c)) menu.getMenu().add(0, 2, 1, R.string.porta_wake);
        menu.getMenu().add(0, 3, 2, R.string.porta_rename);
        menu.getMenu().add(0, 6, 3, R.string.porta_remote_address);
        menu.getMenu().add(0, 4, 4, R.string.porta_remove);
        menu.getMenu().add(0, 5, 5, R.string.porta_apps);
        menu.getMenu().add(0, 7, 6, R.string.porta_mic).setCheckable(true).setChecked(microphoneEnabled(c.uuid));
        menu.setOnMenuItemClickListener(
                item -> {
                    switch (item.getItemId()) {
                        case 1:
                            doPair(c, true);
                            break;
                        case 2:
                            doWakeOnLan(c);
                            break;
                        case 3:
                            rename(c);
                            break;
                        case 4:
                            new MaterialAlertDialogBuilder(this)
                                    .setMessage(
                                            getString(
                                                    R.string.porta_remove_confirm, displayName(c)))
                                    .setNegativeButton(R.string.porta_cancel, null)
                                    .setPositiveButton(
                                            R.string.porta_remove, (d, w) -> removeComputer(c))
                                    .show();
                            break;
                        case 5:
                            doAppList(c, false, true);
                            break;
                        case 7:
                            toggleMicrophone(c.uuid, new MaterialButton(this));
                            break;
                        case 6:
                            showRemoteAddress(c);
                            break;
                    }
                    return true;
                });
        menu.show();
    }

    private void showRemoteAddress(ComputerDetails c) {
        ComputerDetails current = getComputer(c.uuid);
        if (current == null) return;
        TextInputLayout field = new TextInputLayout(this);
        field.setHint(getString(R.string.porta_remote_address_hint));
        TextInputEditText input = new TextInputEditText(field.getContext());
        input.setSingleLine(true);
        input.setInputType(android.text.InputType.TYPE_CLASS_TEXT
                | android.text.InputType.TYPE_TEXT_VARIATION_URI);
        if (current.remoteAddress != null) input.setText(current.remoteAddress.toString());
        field.addView(input);
        field.setPadding(dp(this, 24), dp(this, 8), dp(this, 24), 0);
        MaterialAlertDialogBuilder builder = new MaterialAlertDialogBuilder(this)
                .setTitle(R.string.porta_remote_address)
                .setView(field)
                .setNegativeButton(R.string.porta_cancel, null)
                .setPositiveButton(R.string.porta_save, null);
        if (current.remoteAddress != null) builder.setNeutralButton(R.string.porta_remove, null);
        androidx.appcompat.app.AlertDialog dialog = builder.create();
        dialog.setOnShowListener(d -> {
            TextView title = dialog.findViewById(androidx.appcompat.R.id.alertTitle);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && title != null) {
                title.setBreakStrategy(android.graphics.text.LineBreaker.BREAK_STRATEGY_BALANCED);
            }
            dialog.getButton(DialogInterface.BUTTON_POSITIVE).setOnClickListener(v -> {
                try {
                    ComputerDetails.AddressTuple address = RemoteAddress.parse(input.getText().toString());
                    saveRemoteAddress(c.uuid, address, dialog, field);
                } catch (RemoteAddress.InvalidAddressException e) {
                    field.setError(getString(e.localAddress
                            ? R.string.porta_remote_address_public
                            : R.string.porta_remote_address_invalid));
                }
            });
            if (current.remoteAddress != null) {
                dialog.getButton(DialogInterface.BUTTON_NEUTRAL).setOnClickListener(
                        v -> saveRemoteAddress(c.uuid, null, dialog, field));
            }
        });
        input.requestFocus();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        dialog.show();
    }

    private void saveRemoteAddress(String uuid, ComputerDetails.AddressTuple address,
            androidx.appcompat.app.AlertDialog dialog, TextInputLayout field) {
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        if (binder == null) {
            field.setError(getString(R.string.porta_remote_address_save_failed));
            return;
        }
        field.setError(null);
        dialog.setCancelable(false);
        for (int button : new int[]{DialogInterface.BUTTON_POSITIVE, DialogInterface.BUTTON_NEGATIVE,
                DialogInterface.BUTTON_NEUTRAL}) dialog.getButton(button).setEnabled(false);
        new Thread(() -> {
            boolean saved = binder.setRemoteAddress(uuid, address);
            runOnUiThread(() -> {
                if (isFinishing() || isDestroyed()) return;
                if (saved) dialog.dismiss();
                else {
                    dialog.setCancelable(true);
                    for (int button : new int[]{DialogInterface.BUTTON_POSITIVE, DialogInterface.BUTTON_NEGATIVE,
                            DialogInterface.BUTTON_NEUTRAL}) dialog.getButton(button).setEnabled(true);
                    field.setError(getString(R.string.porta_remote_address_save_failed));
                }
            });
        }, "Save Internet address").start();
    }

    private void rename(ComputerDetails c) {
        TextInputLayout field = new TextInputLayout(this);
        field.setHint(getString(R.string.porta_name));
        TextInputEditText input = new TextInputEditText(field.getContext());
        input.setSingleLine(true);
        input.setText(displayName(c));
        field.addView(input);
        int p = dp(this, 24);
        field.setPadding(p, dp(this, 8), p, 0);
        androidx.appcompat.app.AlertDialog dialog =
                new MaterialAlertDialogBuilder(this)
                        .setTitle(R.string.porta_rename)
                        .setView(field)
                        .setNegativeButton(R.string.porta_cancel, null)
                        .setPositiveButton(R.string.porta_save, null)
                        .create();
        dialog.setOnShowListener(
                d ->
                        dialog.getButton(-1)
                                .setOnClickListener(
                                        v -> {
                                            String name = input.getText().toString().trim();
                                            if (name.isEmpty()) {
                                                field.setError(getString(R.string.porta_name));
                                                return;
                                            }
                                            getSharedPreferences("porta_home", MODE_PRIVATE)
                                                    .edit()
                                                    .putString("name_" + c.uuid, name)
                                                    .apply();
                                            refreshPresentation();
                                            androidx.fragment.app.Fragment sheet =
                                                    getSupportFragmentManager()
                                                            .findFragmentByTag("connect");
                                            if (sheet instanceof ConnectSheet)
                                                ((ConnectSheet) sheet).refreshName();
                                            dialog.dismiss();
                                        }));
        input.requestFocus();
        dialog.getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_VISIBLE);
        dialog.show();
    }

    private void removeComputer(ComputerDetails c) {
        if (managerBinder == null) return;
        managerBinder.removeComputer(c);
        new DiskAssetLoader(this).deleteAssetsForComputer(c.uuid);
        shortcutHelper.disableComputerShortcut(c, getString(R.string.scut_deleted_pc));
        getSharedPreferences(AppView.HIDDEN_APPS_PREF_FILENAME, MODE_PRIVATE)
                .edit()
                .remove(c.uuid)
                .apply();
        getSharedPreferences("porta_home", MODE_PRIVATE)
                .edit()
                .remove("name_" + c.uuid)
                .remove("mic_" + c.uuid)
                .apply();
        androidx.fragment.app.Fragment sheet =
                getSupportFragmentManager().findFragmentByTag("connect");
        if (sheet instanceof ConnectSheet) ((ConnectSheet) sheet).dismiss();
        computers.removeIf(host -> Objects.equals(c.uuid, host.uuid));
        refreshPresentation();
    }

    public void doPair(final ComputerDetails computer) {
        doPair(computer, false);
    }

    private void doPair(final ComputerDetails computer, boolean force) {
        if (computer.state == ComputerDetails.State.OFFLINE || computer.activeAddress == null) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.pair_pc_offline),
                            Toast.LENGTH_SHORT)
                    .show();
            return;
        }
        if (managerBinder == null) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.error_manager_not_running),
                            Toast.LENGTH_LONG)
                    .show();
            return;
        }

        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        final int generation;
        synchronized (pairingLock) {
            if (pairing) return;
            generation = ++pairGeneration;
            pairing = true;
            pairingCancelled = false;
        }
        final Thread worker = new Thread(
                        new Runnable() {
                            @Override
                            public void run() {
                                NvHTTP httpConn;
                                String message;
                                boolean success = false;
                                java.security.cert.X509Certificate pairedCert = null;
                                try {
                                    if (generation != pairGeneration) return;
                                    // Waiting may block; only the UI thread may stop/start discovery.
                                    binder.waitForPollingStopped();
                                    if (generation != pairGeneration) return;

                                    httpConn =
                                            new NvHTTP(
                                                    ServerHelper.getCurrentAddressFromComputer(
                                                            computer),
                                                    computer.httpsPort,
                                                    binder.getUniqueId(),
                                                    computer.serverCert,
                                                    PlatformBinding.getCryptoProvider(PcView.this));
                                    httpConn.setDeviceName(com.limelight.utils.ClientDeviceName.read(PcView.this));
                                    if (!publishPairingHttp(generation, httpConn)) return;
                                    if (force) httpConn.unpair();
                                    if (httpConn.getPairState() == PairState.PAIRED) {
                                        // Already paired: return to the computer list.
                                        message = null;
                                        success = true;
                                    } else {
                                        final String pinStr = PairingManager.generatePinString();

                                        runOnUiThread(
                                                () -> {
                                                    if (generation == pairGeneration)
                                                        showPin(computer, pinStr);
                                                });

                                        PairingManager pm = httpConn.getPairingManager();

                                        PairState pairState =
                                                pm.pair(httpConn.getServerInfo(true), pinStr);
                                        if (pairState == PairState.PIN_WRONG) {
                                            message =
                                                    getResources()
                                                            .getString(R.string.pair_incorrect_pin);
                                        } else if (pairState == PairState.FAILED) {
                                            if (computer.runningGameId != 0) {
                                                message =
                                                        getResources()
                                                                .getString(R.string.pair_pc_ingame);
                                            } else {
                                                message =
                                                        getResources()
                                                                .getString(R.string.pair_fail);
                                            }
                                        } else if (pairState == PairState.ALREADY_IN_PROGRESS) {
                                            message =
                                                    getResources()
                                                            .getString(
                                                                    R.string
                                                                            .pair_already_in_progress);
                                        } else if (pairState == PairState.PAIRED) {
                                            // Keep pairing success on the home flow.
                                            message = null;
                                            success = true;

                                            pairedCert = pm.getPairedCert();
                                        } else {
                                            // Should be no other values
                                            message = null;
                                        }
                                    }
                                } catch (UnknownHostException e) {
                                    message = getResources().getString(R.string.error_unknown_host);
                                } catch (FileNotFoundException e) {
                                    message = getResources().getString(R.string.error_404);
                                } catch (XmlPullParserException | IOException e) {
                                    e.printStackTrace();
                                    message = e.getMessage();
                                }

                                final java.security.cert.X509Certificate certificate = pairedCert;
                                final String toastMessage = message;
                                final boolean toastSuccess = success;
                                runOnUiThread(
                                        new Runnable() {
                                            @Override
                                            public void run() {
                                                synchronized (pairingLock) {
                                                    if (generation != pairGeneration) return;
                                                    pairingHttp = null;
                                                    pairing = false;
                                                }
                                                if (isFinishing() || isDestroyed()) return;
                                                if (toastSuccess) {
                                                    if (certificate != null) {
                                                        ComputerDetails pairedComputer = binder.getComputer(computer.uuid);
                                                        if (pairedComputer != null) pairedComputer.serverCert = certificate;
                                                        binder.invalidateStateForComputer(computer.uuid);
                                                    }
                                                    computer.pairState = PairState.PAIRED;
                                                    getSharedPreferences("porta_home", MODE_PRIVATE)
                                                            .edit()
                                                            .putBoolean("has_paired", true)
                                                            .apply();
                                                    showPinSuccess();
                                                    updateComputer(computer);
                                                } else if (!pairingCancelled
                                                        && pinDialog != null
                                                        && pinDialog.isShowing()) {
                                                    showPinFailure(computer);
                                                } else if (toastMessage != null
                                                        && !pairingCancelled) {
                                                    Toast.makeText(
                                                                    PcView.this,
                                                                    toastMessage,
                                                                    Toast.LENGTH_LONG)
                                                            .show();
                                                }
                                                startComputerUpdates();
                                            }
                                        });
                            }
                        });
        // A startPolling() callback can re-enter doPair(). Let startup finish creating its
        // threads before stopping discovery, and discard cancelled generations on the UI thread.
        new Handler(Looper.getMainLooper()).post(() -> {
            if (generation != pairGeneration) return;
            stopComputerUpdates();
            worker.start();
        });
    }

    public void doWakeOnLan(final ComputerDetails computer) {
        if (computer.state == ComputerDetails.State.ONLINE) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.wol_pc_online),
                            Toast.LENGTH_SHORT)
                    .show();
            return;
        }

        if (computer.macAddress == null) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.wol_no_mac),
                            Toast.LENGTH_SHORT)
                    .show();
            return;
        }

        if(homeView!=null)homeView.showWaking(computer.uuid);
        new Thread(
                        new Runnable() {
                            @Override
                            public void run() {
                                String message;
                                boolean sent=false;
                                try {
                                    WakeOnLanSender.sendWolPacket(computer);
                                    sent=true;
                                    message = getResources().getString(R.string.wol_waking_msg);
                                } catch (IOException e) {
                                    message = getResources().getString(R.string.wol_fail);
                                }

                                final String toastMessage = message;
                                final boolean wakeSent=sent;
                                runOnUiThread(
                                        new Runnable() {
                                            @Override
                                            public void run() {
                                                if(!wakeSent && homeView!=null)homeView.cancelWaking(computer.uuid);
                                                Toast.makeText(
                                                                PcView.this,
                                                                toastMessage,
                                                                Toast.LENGTH_LONG)
                                                        .show();
                                            }
                                        });
                            }
                        })
                .start();
    }

    private void doAppList(ComputerDetails computer, boolean newlyPaired, boolean showHiddenGames) {
        if (computer.state == ComputerDetails.State.OFFLINE) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.error_pc_offline),
                            Toast.LENGTH_SHORT)
                    .show();
            return;
        }
        if (managerBinder == null) {
            Toast.makeText(
                            PcView.this,
                            getResources().getString(R.string.error_manager_not_running),
                            Toast.LENGTH_LONG)
                    .show();
            return;
        }

        Intent i = new Intent(this, AppView.class);
        i.putExtra(AppView.NAME_EXTRA, computer.name);
        i.putExtra(AppView.UUID_EXTRA, computer.uuid);
        i.putExtra(AppView.NEW_PAIR_EXTRA, newlyPaired);
        i.putExtra(AppView.SHOW_HIDDEN_APPS_EXTRA, showHiddenGames);
        startActivity(i);
    }

    private final Object pairingLock = new Object();
    private NvHTTP pairingHttp;
    private volatile int pairGeneration;

    boolean publishPairingHttp(int generation, NvHTTP http) {
        synchronized (pairingLock) {
            if (!pairingCancelled && generation == pairGeneration) {
                pairingHttp = http;
                return true;
            }
        }
        http.cancelPendingRequests();
        return false;
    }

    private void cancelPairing() {
        NvHTTP http;
        synchronized (pairingLock) {
            pairingCancelled = true;
            pairGeneration++;
            pairing = false;
            http = pairingHttp;
            pairingHttp = null;
        }
        if (http != null) http.cancelPendingRequests();
        if (pinDialog != null) pinDialog.dismiss();
        startComputerUpdates();
    }

    private void showPin(ComputerDetails c, String pin) {
        if (isFinishing() || isDestroyed() || pairingCancelled) return;
        pinHostName = displayName(c);
        pinContent = column(this);
        pinContent.setPadding(dp(this,20),dp(this,26),dp(this,20),dp(this,20));
        pinContent.setGravity(Gravity.CENTER_HORIZONTAL);
        PortaDoorView small = new PortaDoorView(this,true);
        small.setState(DoorState.LINKING,false);
        pinContent.addView(small,size(this,46,62));
        space(pinContent,16);
        TextView title = text(this,getString(R.string.porta_pin_title,displayName(c)),25,true);
        title.setGravity(Gravity.CENTER);pinContent.addView(title,size(this,-1,-2));
        space(pinContent,8);
        TextView help = text(this,getString(R.string.porta_pin_help,displayName(c)),15,false);
        help.setTextColor(color(this,R.color.porta_on_surface_variant));help.setGravity(Gravity.CENTER);
        pinContent.addView(help,size(this,-1,-2));
        space(pinContent,22);
        pinContent.addView(PairingViews.code(this,pin),size(this,-1,-2));
        space(pinContent,14);
        LinearLayout waiting = row(this);waiting.setGravity(Gravity.CENTER);
        waiting.addView(loading(this,16),size(this,16,16));
        TextView label = text(this,getString(R.string.porta_waiting_host,displayName(c)),14,false);
        label.setTextColor(color(this,R.color.porta_on_surface_variant));
        LinearLayout.LayoutParams labelLp=size(this,-2,-2);labelLp.leftMargin=dp(this,8);waiting.addView(label,labelLp);
        pinContent.addView(waiting,size(this,-1,-2));
        ScrollView scroll = new ScrollView(this);scroll.addView(pinContent);
        androidx.appcompat.app.AlertDialog dialog = new MaterialAlertDialogBuilder(this)
                .setBackground(panel(this,R.color.porta_surface_container,22)).setView(scroll)
                .setNegativeButton(R.string.porta_cancel,(d,w)->cancelPairing()).create();
        pinDialog=dialog;dialog.setOnCancelListener(d->cancelPairing());dialog.show();
    }

    private void showPinSuccess() {
        if (pinDialog == null || !pinDialog.isShowing()) return;
        pinDialog.dismiss();
        Toast.makeText(this,getString(R.string.porta_paired_toast, pinHostName),Toast.LENGTH_SHORT).show();
    }

    private void showPinFailure(ComputerDetails c) {
        if (pinContent == null) return;
        LinearLayout digits = (LinearLayout) pinContent.getChildAt(6);
        for(int i=0;i<digits.getChildCount();i++) digits.getChildAt(i).setBackground(PairingViews.digitBackground(this,true));
        ((TextView)pinContent.getChildAt(2)).setText(R.string.porta_pair_failed);
        View waiting=pinContent.getChildAt(8);waiting.setVisibility(View.GONE);
        MaterialButton retry=button(this,R.string.porta_retry,true);
        retry.setOnClickListener(v->{pinDialog.dismiss();doPair(c);});
        pinContent.addView(retry,size(this,-1,48));
    }

    public boolean microphoneEnabled(String uuid) {
        boolean enabled = PreferenceConfiguration.microphoneEnabled(this, uuid);
        return enabled
                && (Build.VERSION.SDK_INT < 23
                        || checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                                == PackageManager.PERMISSION_GRANTED);
    }

    public void toggleMicrophone(String uuid, MaterialButton tile) {
        if (!microphoneEnabled(uuid)
                && Build.VERSION.SDK_INT >= 23
                && checkSelfPermission(Manifest.permission.RECORD_AUDIO)
                        != PackageManager.PERMISSION_GRANTED) {
            pendingMic = tile;
            pendingMicUuid = uuid;
            requestPermissions(new String[] {Manifest.permission.RECORD_AUDIO}, 42);
            return;
        }
        setMicrophone(uuid, !microphoneEnabled(uuid));
        ConnectSheet.updateTile(tile, microphoneEnabled(uuid), false);
    }

    private void setMicrophone(String uuid, boolean enabled) {
        getSharedPreferences("porta_home", MODE_PRIVATE)
                .edit()
                .putBoolean("mic_" + uuid, enabled)
                .apply();
    }

    @Override
    public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(request, permissions, results);
        if (request == 42 && pendingMicUuid != null) {
            boolean allowed = results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED;
            setMicrophone(pendingMicUuid, allowed);
            if (pendingMic != null) ConnectSheet.updateTile(pendingMic, allowed, false);
            if (!allowed)
                Snackbar.make(
                                findViewById(android.R.id.content),
                                R.string.porta_mic_denied,
                                Snackbar.LENGTH_LONG)
                        .setAction(
                                R.string.porta_settings,
                                v ->
                                        startActivity(
                                                new Intent(
                                                        android.provider.Settings
                                                                .ACTION_APPLICATION_DETAILS_SETTINGS,
                                                        android.net.Uri.parse(
                                                                "package:" + getPackageName()))))
                        .show();
            pendingMic = null;
            pendingMicUuid = null;
        }
    }

    public void measureLatency(ComputerDetails c, java.util.function.Consumer<String> result) {
        ComputerDetails snapshot = new ComputerDetails(c);
        new Thread(
                        () -> {
                            String value = getString(R.string.porta_latency_unknown);
                            if (snapshot.activeAddress != null) {
                                long start = SystemClock.elapsedRealtime();
                                try (java.net.Socket socket = new java.net.Socket()) {
                                    socket.connect(
                                            new java.net.InetSocketAddress(
                                                    snapshot.activeAddress.address,
                                                    snapshot.activeAddress.port),
                                            3000);
                                    value =
                                            getString(
                                                    R.string.porta_latency,
                                                    SystemClock.elapsedRealtime() - start);
                                } catch (IOException ignored) {
                                }
                            }
                            String text = value;
                            runOnUiThread(
                                    () -> {
                                        if (!isDestroyed()) result.accept(text);
                                    });
                        },
                        "Porta latency")
                .start();
    }

    public void connectDesktop(
            ComputerDetails computer, BooleanSupplier camera, MaterialButton button, Runnable launched) {
        PortaPortal reuse = homePortal != null && homePortal.consumeRetry() ? homePortal : null;
        final ComputerManagerService.ComputerManagerBinder binder = managerBinder;
        if (binder == null) { if(reuse!=null)reuse.error(null);return; }
        ComputerDetails live = binder.getComputer(computer.uuid);
        if (live == null) { if(reuse!=null)reuse.error(null);return; }
        if (live.state == ComputerDetails.State.OFFLINE) {
            if(reuse!=null){reuse.error(null);return;}
            if (ComputerPresentation.hasMac(live)) doWakeOnLan(live);
            return;
        }
        if (live.state == ComputerDetails.State.UNKNOWN
                || live.pairState == null
                || live.activeAddress == null) {
            button.setEnabled(false);
            if(reuse!=null)reuse.error(null);
            return;
        }
        if (live.pairState != PairState.PAIRED) {
            if(reuse!=null){homeRoot.removeView(reuse);homePortal=null;}
            launched.run();
            doPair(live);
            return;
        }
        if (homePortal != null && !homePortal.isCancelled() && reuse == null) return;
        final PortaPortal portal;
        if (reuse != null) portal = reuse;
        else if (homeView != null && homeRoot != null) {
            portal = new PortaPortal(this, displayName(live), getString(routeLabel(live)),
                    homeView.door().openingIn(homeRoot),
                    () -> { homePortal = null; button.setEnabled(true); refreshPresentation(); },
                    () -> connectDesktop(computer, camera, button, launched));
            showHomePortal(portal);
        } else portal = null;
        button.setEnabled(false);
        ComputerDetails snapshot = new ComputerDetails(live);
        new Thread(
                        () -> {
                            try {
                                NvHTTP http =
                                        new NvHTTP(
                                                ServerHelper.getCurrentAddressFromComputer(
                                                        snapshot),
                                                snapshot.httpsPort,
                                                binder.getUniqueId(),
                                                snapshot.serverCert,
                                                PlatformBinding.getCryptoProvider(this));
                                NvApp desktop = null;
                                for (NvApp app : http.getAppList())
                                    if ("Desktop".equalsIgnoreCase(app.getAppName())) {
                                        desktop = app;
                                        break;
                                    }
                                NvApp selected = desktop;
                                runOnUiThread(
                                        () -> {
                                            if ((portal != null && (portal != homePortal || portal.isCancelled()))
                                                    || isDestroyed()
                                                    || !inForeground
                                                    || !button.isAttachedToWindow()
                                                    || managerBinder != binder) {
                                                button.setEnabled(true);
                                                return;
                                            }
                                            button.setEnabled(true);
                                            if (selected == null) {
                                                if (portal != null) { portal.error(getString(R.string.porta_desktop_missing)); return; }
                                                Snackbar.make(
                                                                findViewById(android.R.id.content),
                                                                R.string.porta_desktop_missing,
                                                                Snackbar.LENGTH_LONG)
                                                        .show();
                                                return;
                                            }
                                            Intent intent =
                                                    ServerHelper.createStartIntent(
                                                            this, selected, snapshot, binder);
                                            intent.putExtra("portaRoute", getString(routeLabel(snapshot)));
                                            intent.putExtra("phoneCameraRequested", camera.getAsBoolean());
                                            Runnable launch = () -> {
                                                if (isDestroyed() || !inForeground || managerBinder != binder
                                                        || !button.isAttachedToWindow()
                                                        || (portal != null && (portal != homePortal || portal.isCancelled()))) return;
                                                launched.run();
                                                if (portal != null) { homeRoot.removeView(portal); homePortal = null; }
                                                startActivity(intent);
                                                if (portal != null) overridePendingTransition(0,0);
                                            };
                                            if (portal == null) launch.run(); else portal.whenOpened(launch);
                                        });
                            } catch (IOException | XmlPullParserException e) {
                                runOnUiThread(
                                        () -> {
                                            if (!isDestroyed() && button.isAttachedToWindow()) {
                                                button.setEnabled(true);
                                                if (portal != null) {
                                                    if (portal == homePortal && !portal.isCancelled()) portal.error(null);
                                                    return;
                                                }
                                                Snackbar.make(
                                                                findViewById(android.R.id.content),
                                                                R.string.porta_connect_failed,
                                                                Snackbar.LENGTH_LONG)
                                                        .show();
                                            }
                                        });
                            }
                        },
                        "Porta Desktop")
                .start();
    }

    // Legacy grid adapter is retained for upstream compatibility, but is no longer used by home.
    public static class ComputerObject {
        public ComputerDetails details;

        public ComputerObject(ComputerDetails details) {
            if (details == null) throw new IllegalArgumentException("details");
            this.details = details;
        }

        @Override
        public String toString() {
            return details.name;
        }
    }
}
