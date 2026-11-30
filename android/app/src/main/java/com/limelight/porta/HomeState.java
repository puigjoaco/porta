package com.limelight.porta;

import com.limelight.nvstream.http.ComputerDetails;
import java.text.Normalizer;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.Function;

/** Selection is independent of the filter; discovery cannot steal the user's selection. */
public final class HomeState {
    private String selected;
    private final java.util.Map<String, Long> waking = new java.util.HashMap<>();
    public void markWaking(String uuid, long now) {
        waking.put(uuid, now + 30000);
    }
    public void cancelWaking(String uuid) {
        waking.remove(uuid);
    }
    public boolean waking(ComputerDetails host, long now) {
        Long until = waking.get(host.uuid);
        if (until == null)
            return false;
        if (host.state == ComputerDetails.State.ONLINE || now >= until) {
            waking.remove(host.uuid);
            return false;
        }
        return true;
    }
    public ComputerDetails selection(List<ComputerDetails> hosts) {
        for (ComputerDetails host : hosts)
            if (host.uuid != null && host.uuid.equals(selected))
                return host;
        ComputerDetails first = hosts.isEmpty() ? null : hosts.get(0);
        selected = first == null ? null : first.uuid;
        return first;
    }
    public void select(String uuid) {
        selected = uuid;
    }
    public String selectedId() {
        return selected;
    }
    public static String normalized(String text) {
        return Normalizer.normalize(text == null ? "" : text, Normalizer.Form.NFD)
                .replaceAll("\\p{M}", "")
                .toLowerCase(Locale.ROOT);
    }
    public static List<ComputerDetails> filter(
            List<ComputerDetails> hosts, String query, Function<ComputerDetails, String> name) {
        List<ComputerDetails> result = new ArrayList<>();
        String needle = normalized(query);
        for (ComputerDetails c : hosts)
            if (normalized(name.apply(c)).contains(needle))
                result.add(c);
        return result;
    }
}
