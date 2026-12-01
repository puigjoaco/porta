package com.limelight.porta;

import static com.limelight.porta.PortaViews.*;

import android.content.Context;
import android.graphics.Color;
import android.text.Editable;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.view.*;
import android.widget.*;
import androidx.core.view.ViewCompat;
import androidx.core.view.accessibility.AccessibilityNodeInfoCompat;
import com.google.android.material.button.MaterialButton;
import com.limelight.R;
import com.limelight.nvstream.http.ComputerDetails;
import java.util.*;

/** Narrow layout is one page scroll: selected device first, device list below. */
public final class PortaHomeView extends LinearLayout {
    public interface Actions {
        String name(ComputerDetails host);
        void primary(ComputerDetails host, MaterialButton button);
        void more(View anchor, ComputerDetails host);
        void add();
        void settings();
    }
    private final Actions actions;
    private final HomeState state = new HomeState();
    private final List<ComputerDetails> hosts = new ArrayList<>();
    private final ScrollView scroll;
    private final LinearLayout hero, rows;
    private final EditText search;
    private final TextView title, status, last, help;
    private final MaterialButton primary;
    private final PortaDoorView door;
    private ComputerDetails selected;
    private final Map<String, HostRow> hostRows = new HashMap<>();
    private TextView rowHeading;

    public PortaHomeView(Context c, Actions actions) {
        super(c);
        this.actions = actions;
        setOrientation(VERTICAL);
        setBackgroundColor(color(c, R.color.porta_background));
        setClipChildren(false);
        LinearLayout bar = row(c);
        bar.setPadding(dp(c, 16), 0, dp(c, 10), 0);
        bar.addView(image(c, R.drawable.porta_mark, 17, 22));
        TextView brand = text(c, "Porta", 18, true);
        LinearLayout.LayoutParams brandLp = new LinearLayout.LayoutParams(0, -2, 1);
        brandLp.leftMargin = dp(c, 10);
        bar.addView(brand, brandLp);
        MaterialButton add = iconButton(c, R.drawable.porta_v3_plus, R.string.porta_add);
        add.setOnClickListener(v -> actions.add());
        bar.addView(add, size(c, 48, 48));
        MaterialButton settings = iconButton(c, R.drawable.porta_v3_gear, R.string.porta_settings);
        settings.setOnClickListener(v -> actions.settings());
        bar.addView(settings, size(c, 48, 48));
        addView(bar, size(c, -1, 56));
        scroll = new ScrollView(c);
        scroll.setFillViewport(true);
        scroll.setClipChildren(false);
        scroll.setClipToPadding(false);
        scroll.setPadding(dp(c, 12), 0, dp(c, 12), dp(c, 16));
        addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        LinearLayout page = column(c);
        page.setClipChildren(false);
        scroll.addView(page, new ScrollView.LayoutParams(-1, -2));
        hero = column(c);
        hero.setClipChildren(false);
        hero.setClipToPadding(false);
        hero.setGravity(Gravity.CENTER_HORIZONTAL);
        hero.setPadding(dp(c, 16), dp(c, 14), dp(c, 16), dp(c, 22));
        hero.setBackground(panel(c, R.color.porta_hero, 24));
        page.addView(hero, size(c, -1, -2));
        door = new PortaDoorView(c, false);
        hero.addView(door, size(c, -1, 200));
        title = text(c, "", 42, true);
        title.setGravity(Gravity.CENTER);
        title.setMaxLines(3);
        LinearLayout.LayoutParams titleLp = size(c, -1, -2);
        titleLp.topMargin = dp(c, -14);
        hero.addView(title, titleLp);
        status = text(c, "", 14, false);
        status.setTextColor(color(c, R.color.porta_on_surface_variant));
        status.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams statusLp = size(c, -2, -2);
        statusLp.topMargin = dp(c, 10);
        hero.addView(status, statusLp);
        help = text(c, c.getString(R.string.porta_empty_help), 15, false);
        help.setGravity(Gravity.CENTER);
        help.setTextColor(color(c, R.color.porta_on_surface_variant));
        LinearLayout.LayoutParams helpLp = size(c, -1, -2);
        helpLp.topMargin = dp(c, 12);
        hero.addView(help, helpLp);
        primary = button(c, R.string.porta_connect, true);
        LinearLayout.LayoutParams actionLp = size(c, -1, 52);
        actionLp.topMargin = dp(c, 24);
        hero.addView(primary, actionLp);
        primary.setOnClickListener(v -> {
            if (selected == null)
                actions.add();
            else
                actions.primary(selected, primary);
        });
        last = text(c, "", 13, false);
        last.setTextColor(color(c, R.color.porta_tertiary_text));
        last.setGravity(Gravity.CENTER);
        LinearLayout.LayoutParams lastLp = size(c, -1, -2);
        lastLp.topMargin = dp(c, 16);
        hero.addView(last, lastLp);
        LinearLayout list = column(c);
        list.setPadding(dp(c, 12), dp(c, 12), dp(c, 12), dp(c, 12));
        list.setBackground(panel(c, R.color.porta_surface_container, 24));
        LinearLayout.LayoutParams listLp = size(c, -1, -2);
        listLp.topMargin = dp(c, 12);
        page.addView(list, listLp);
        search = new EditText(c);
        search.setSingleLine(true);
        search.setTextSize(14.5f);
        search.setTypeface(title.getTypeface());
        search.setTextColor(color(c, R.color.porta_on_surface));
        search.setHintTextColor(color(c, R.color.porta_tertiary_text));
        search.setHint(R.string.porta_search);
        search.setContentDescription(c.getString(R.string.porta_search));
        search.setPadding(dp(c, 14), 0, dp(c, 14), 0);
        search.setBackground(background(c, R.color.porta_surface_container_high, 12));
        android.graphics.drawable.Drawable searchIcon =
                androidx.appcompat.content.res.AppCompatResources
                        .getDrawable(c, R.drawable.porta_v3_search)
                        .mutate();
        searchIcon.setTint(color(c, R.color.porta_tertiary_text));
        searchIcon.setBounds(0, 0, dp(c, 18), dp(c, 18));
        search.setCompoundDrawablesRelative(searchIcon, null, null, null);
        search.setCompoundDrawablePadding(dp(c, 10));
        list.addView(search, size(c, -1, 42));
        rows = column(c);
        list.addView(rows, size(c, -1, -2));
        ViewCompat.setAccessibilityDelegate(
                rows, new androidx.core.view.AccessibilityDelegateCompat() {
                    @Override
                    public void onInitializeAccessibilityNodeInfo(
                            View view, AccessibilityNodeInfoCompat info) {
                        super.onInitializeAccessibilityNodeInfo(view, info);
                        info.setCollectionInfo(
                                AccessibilityNodeInfoCompat.CollectionInfoCompat.obtain(
                                        hosts.size(), 1, false));
                    }
                });
        search.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) {
                renderRows();
            }
            public void afterTextChanged(Editable e) {}
        });
        search.setOnFocusChangeListener((v, focused) -> {
            android.graphics.drawable.GradientDrawable bg =
                    background(c, R.color.porta_surface_container_high, 12);
            if (focused)
                bg.setStroke(dp(c, 1.5f), color(c, R.color.porta_primary));
            search.setBackground(bg);
        });
        setFocusable(true);
        update(Collections.emptyList(), null);
    }

    public void update(List<ComputerDetails> values, String initialSelection) {
        if (state.selectedId() == null && initialSelection != null)
            state.select(initialSelection);
        hosts.clear();
        hosts.addAll(values);
        hosts.sort(ComputerPresentation.ORDER);
        ComputerDetails next = state.selection(hosts);
        boolean same = selected != null && next != null && Objects.equals(selected.uuid, next.uuid);
        selected = next;
        renderHero(same);
        renderRows();
    }
    public void showWaking(String uuid) {
        state.markWaking(uuid, android.os.SystemClock.uptimeMillis());
        renderHero(true);
        renderRows();
        removeCallbacks(wakeExpiry);
        postDelayed(wakeExpiry, 30000);
    }
    public void cancelWaking(String uuid) {
        state.cancelWaking(uuid);
        renderHero(true);
        renderRows();
    }
    private final Runnable wakeExpiry = () -> {
        renderHero(true);
        renderRows();
    };
    private boolean waking(ComputerDetails host) {
        return state.waking(host, android.os.SystemClock.uptimeMillis());
    }
    public String selectedId() {
        return state.selectedId();
    }
    public PortaDoorView door() {
        return door;
    }
    public MaterialButton primaryButton() {
        return primary;
    }
    private void renderHero(boolean animateDoor) {
        Context c = getContext();
        boolean empty = selected == null;
        String name = empty ? c.getString(R.string.porta_empty) : actions.name(selected);
        title.setText(name);
        title.setTextSize(empty || name.length() > 18 ? 28 : 42);
        door.setState(empty                ? DoorState.SEARCH
                        : waking(selected) ? DoorState.WAKING
                                           : DoorState.forComputer(selected),
                animateDoor);
        status.setVisibility(empty ? GONE : VISIBLE);
        if (!empty) {
            status.setText(waking(selected) ? c.getString(R.string.porta_waking)
                                            : statusLabel(c, selected));
            statusIndicator(status, selected);
        }
        help.setVisibility(empty ? VISIBLE : GONE);
        boolean online = !empty
                && ComputerPresentation.status(selected) == ComputerPresentation.Status.ONLINE;
        int label = empty ? R.string.porta_add
                : ComputerPresentation.status(selected) == ComputerPresentation.Status.OFFLINE
                ? R.string.porta_wake
                : ComputerPresentation.status(selected) == ComputerPresentation.Status.UNPAIRED
                ? R.string.porta_pair
                : R.string.porta_connect;
        primary.setText(c.getString(label) + (online ? "  →" : ""));
        primary.setEnabled(empty || !ConnectSheet.waitingForDiscovery(selected));
        if (!empty && selected.state == ComputerDetails.State.OFFLINE)
            primary.setEnabled(ComputerPresentation.hasMac(selected));
        primary.setBackgroundTintList(android.content.res.ColorStateList.valueOf(
                color(c, online ? R.color.porta_primary : R.color.porta_solid)));
        primary.setTextColor(color(c, online ? R.color.porta_on_primary : R.color.porta_on_solid));
        if (!empty && waking(selected)) {
            primary.setEnabled(false);
            primary.setText(R.string.porta_waking);
        }
        last.setVisibility(empty || selected.lastUsed <= 0 ? GONE : VISIBLE);
        if (!empty)
            last.setText(
                    c.getString(R.string.porta_last_connection, lastUsed(c, selected.lastUsed)));
    }
    private void select(ComputerDetails host) {
        state.select(host.uuid);
        selected = host;
        renderHero(false);
        renderRows();
        hero.animate().cancel();
        if (!reducedMotion(getContext())) {
            hero.setAlpha(0);
            hero.setTranslationY(dp(getContext(), 6));
            hero.animate().alpha(1).translationY(0).setDuration(450).start();
        } else {
            hero.setAlpha(1);
            hero.setTranslationY(0);
        }
        if (reducedMotion(getContext()))
            scroll.scrollTo(0, 0);
        else
            scroll.smoothScrollTo(0, 0);
    }
    private void renderRows() {
        Context c = getContext();
        if (rowHeading == null) {
            rowHeading = text(c, c.getString(R.string.porta_computers), 12, true);
            rowHeading.setTextColor(color(c, R.color.porta_tertiary_text));
            rowHeading.setPadding(dp(c, 10), dp(c, 16), 0, dp(c, 8));
        }
        List<View> desired = new ArrayList<>();
        desired.add(rowHeading);
        Set<String> present = new HashSet<>();
        for (ComputerDetails host : hosts) present.add(host.uuid);
        hostRows.keySet().retainAll(present);
        List<ComputerDetails> shown =
                HomeState.filter(hosts, search.getText().toString(), actions::name);
        if (hosts.isEmpty()) {
            for (int n = 0; n < 4; n++) {
                LinearLayout row = row(c);
                row.setPadding(dp(c, 12), dp(c, 8), dp(c, 10), dp(c, 8));
                PortaDoorView small = new PortaDoorView(c, true);
                small.setState(DoorState.DASHED, false);
                row.addView(small, size(c, 30, 40));
                LinearLayout bars = column(c);
                LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, -2, 1);
                blp.leftMargin = dp(c, 13);
                row.addView(bars, blp);
                for (int width : new int[] {150, 95}) {
                    View line = new SkeletonBar(c);
                    bars.addView(line, size(c, width, 9));
                    space(bars, 7);
                }
                row.setLayoutParams(size(c, -1, 60));
                desired.add(row);
            }
        } else if (shown.isEmpty()) {
            TextView no =
                    text(c, c.getString(R.string.porta_no_results, search.getText()), 14, false);
            no.setTextColor(color(c, R.color.porta_tertiary_text));
            no.setPadding(dp(c, 10), dp(c, 24), dp(c, 10), dp(c, 24));
            desired.add(no);
        } else {
            for (ComputerDetails host : shown) {
                HostRow row = hostRows.get(host.uuid);
                if (row == null) {
                    row = new HostRow(c);
                    hostRows.put(host.uuid, row);
                }
                row.bind(host);
                desired.add(row);
            }
        }
        for (int n = rows.getChildCount() - 1; n >= 0; n--)
            if (!desired.contains(rows.getChildAt(n))) rows.removeViewAt(n);
        for (View child : desired)
            if (child.getParent() == null) rows.addView(child);
        boolean ordered = true;
        for (int n = 0; n < desired.size(); n++)
            if (rows.getChildAt(n) != desired.get(n)) ordered = false;
        if (!ordered) {
            // bringChildToFront changes order without detaching keyboard/TalkBack targets.
            for (View child : desired) rows.bringChildToFront(child);
            rows.requestLayout();
        }
    }

    private final class HostRow extends LinearLayout {
        private ComputerDetails host;
        private final PortaDoorView small;
        private final TextView name, stateText;
        private final MaterialButton action, more;
        HostRow(Context c) {
            super(c);
            setOrientation(HORIZONTAL);
            setGravity(Gravity.CENTER_VERTICAL);
            setLayoutParams(size(c, -1, -2));
            setPadding(dp(c, 12), dp(c, 8), dp(c, 10), dp(c, 8));
            setMinimumHeight(dp(c, 60));
            setFocusable(true);
            small = new PortaDoorView(c, true);
            addView(small, size(c, 30, 40));
            LinearLayout labels = column(c);
            LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(0, -2, 1);
            llp.leftMargin = dp(c, 13);
            llp.rightMargin = dp(c, 6);
            addView(labels, llp);
            name = text(c, "", 14, true);
            name.setTextSize(14.5f);
            name.setSingleLine(true);
            name.setEllipsize(TextUtils.TruncateAt.END);
            labels.addView(name);
            stateText = text(c, "", 12, false);
            stateText.setTextSize(12.5f);
            stateText.setTextColor(color(c, R.color.porta_on_surface_variant));
            stateText.setSingleLine(true);
            stateText.setEllipsize(TextUtils.TruncateAt.END);
            labels.addView(stateText);
            action = button(c, R.string.porta_connect, false);
            action.setTextSize(12.5f);
            action.setCornerRadius(dp(c, 9));
            action.setStrokeWidth(0);
            action.setMinimumWidth(0);
            action.setMinWidth(0);
            action.setPadding(dp(c, 11), 0, dp(c, 11), 0);
            action.setMinHeight(0);
            action.setMinimumHeight(0);
            action.setInsetTop(dp(c, 7));
            action.setInsetBottom(dp(c, 7));
            action.setOnClickListener(v -> {
                select(host);
                actions.primary(host, primary);
            });
            addView(action, size(c, -2, 44));
            more = iconButton(c, R.drawable.ic_porta_more, R.string.porta_more);
            more.setPadding(0, 0, 0, 0);
            more.setIconSize(dp(c, 16));
            more.setOnClickListener(v -> actions.more(v, host));
            addView(more, size(c, 32, 44));
            setOnClickListener(v -> select(host));
            setOnLongClickListener(v -> {
                actions.more(v, host);
                return true;
            });
        }
        void bind(ComputerDetails current) {
            host = current;
            Context c = getContext();
            boolean chosen = Objects.equals(state.selectedId(), host.uuid);
            setSelected(chosen);
            setBackground(chosen ? panel(c, R.color.porta_surface_container_high, 14)
                                 : background(c, android.R.color.transparent, 14));
            if (chosen) {
                android.graphics.drawable.GradientDrawable glow =
                        new android.graphics.drawable.GradientDrawable(
                                android.graphics.drawable.GradientDrawable.Orientation.LEFT_RIGHT,
                                new int[] {0x29FF5A1F, 0x00FF5A1F});
                glow.setGradientType(android.graphics.drawable.GradientDrawable.RADIAL_GRADIENT);
                glow.setGradientCenter(0, .5f);
                glow.setGradientRadius(dp(c, 220));
                glow.setCornerRadius(dp(c, 14));
                setBackground(new android.graphics.drawable.LayerDrawable(
                        new android.graphics.drawable.Drawable[] {getBackground(), glow}));
            }
            small.setState(waking(host) ? DoorState.WAKING : DoorState.forComputer(host), false);
            name.setText(actions.name(host));
            stateText.setText(waking(host) ? c.getString(R.string.porta_waking) : statusLabel(c, host));
            statusIndicator(stateText, host);
            action.setText(waking(host) ? R.string.porta_waking
                    : host.state == ComputerDetails.State.OFFLINE ? R.string.porta_wake
                    : ComputerPresentation.status(host) == ComputerPresentation.Status.UNPAIRED
                    ? R.string.porta_pair : R.string.porta_connect);
            action.setBackgroundTintList(android.content.res.ColorStateList.valueOf(chosen
                    ? color(c, R.color.porta_surface_container_highest) : Color.TRANSPARENT));
            action.setEnabled(!waking(host) && !ConnectSheet.waitingForDiscovery(host)
                    && (host.state != ComputerDetails.State.OFFLINE || ComputerPresentation.hasMac(host)));
            action.setContentDescription(action.getText() + ", " + actions.name(host));
            more.setContentDescription(c.getString(R.string.porta_more) + ", " + actions.name(host));
            setContentDescription(accessibilityDescription(c, host, actions.name(host)));
        }
    }
    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(wakeExpiry);
        hero.animate().cancel();
        super.onDetachedFromWindow();
    }
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        // Buttons and the search field own their keys. Shortcuts apply only to a focused row.
        View focused = findFocus();
        if (focused instanceof HostRow) {
            HostRow row = (HostRow) focused;
            int key = e.getKeyCode();
            int delta = key == KeyEvent.KEYCODE_DPAD_DOWN ? 1
                    : key == KeyEvent.KEYCODE_DPAD_UP ? -1 : 0;
            if (key == KeyEvent.KEYCODE_ENTER || delta != 0) {
                if (e.getAction() == KeyEvent.ACTION_DOWN) {
                    if (key == KeyEvent.KEYCODE_ENTER) {
                        if (e.getRepeatCount() == 0 && row.action.isEnabled())
                            row.action.performClick();
                    } else {
                        List<ComputerDetails> shown =
                                HomeState.filter(hosts, search.getText().toString(), actions::name);
                        int at = shown.indexOf(row.host);
                        if (at >= 0) {
                            ComputerDetails next = shown.get(
                                    Math.max(0, Math.min(shown.size() - 1, at + delta)));
                            select(next);
                            hostRows.get(next.uuid).requestFocus();
                        }
                    }
                }
                return true;
            }
        }
        return super.dispatchKeyEvent(e);
    }
}
