#include "terminal.h"

/* Every command of the terminal, with its default shortcut and its key after the leader (Ctrl+B by default, as
 * in tmux and traa.sh). The user's shortcuts in org.stillo.terminal "shortcuts" replace the defaults. */
static const Action actions[] = {
    {"new-tab", "New Tab", "Tabs", "<Control><Shift>t", "c", "open add"},
    {"new-window", "New Window", "Tabs", "<Control><Shift>n", NULL, "open"},
    {"close", "Close Pane or Tab", "Tabs", "<Control><Shift>w", "x", "kill exit"},
    {"close-tab", "Close Tab", "Tabs", NULL, "ampersand", "kill exit"},
    {"next-tab", "Next Tab", "Tabs", "<Control>Page_Down", "n", "switch"},
    {"prev-tab", "Previous Tab", "Tabs", "<Control>Page_Up", "p", "switch"},
    {"move-tab-left", "Move Tab Left", "Tabs", "<Control><Shift>Page_Up", NULL, "reorder"},
    {"move-tab-right", "Move Tab Right", "Tabs", "<Control><Shift>Page_Down", NULL, "reorder"},
    {"rename-tab", "Rename Tab…", "Tabs", NULL, "comma", "title name"},
    {"tab-1", "Go to Tab 1", "Tabs", "<Alt>1", "1", "switch number"},
    {"tab-2", "Go to Tab 2", "Tabs", "<Alt>2", "2", "switch number"},
    {"tab-3", "Go to Tab 3", "Tabs", "<Alt>3", "3", "switch number"},
    {"tab-4", "Go to Tab 4", "Tabs", "<Alt>4", "4", "switch number"},
    {"tab-5", "Go to Tab 5", "Tabs", "<Alt>5", "5", "switch number"},
    {"tab-6", "Go to Tab 6", "Tabs", "<Alt>6", "6", "switch number"},
    {"tab-7", "Go to Tab 7", "Tabs", "<Alt>7", "7", "switch number"},
    {"tab-8", "Go to Tab 8", "Tabs", "<Alt>8", "8", "switch number"},
    {"tab-9", "Go to Last Tab", "Tabs", "<Alt>9", "9", "switch number"},
    {"split-right", "Split Right", "Panes", "<Control><Shift>d", "percent", "vertical side by side pane"},
    {"split-down", "Split Down", "Panes", "<Control><Shift>e", "quotedbl", "horizontal stacked pane"},
    {"pane-next", "Next Pane", "Panes", NULL, "o", "focus cycle"},
    {"pane-left", "Pane Left", "Panes", "<Alt>Left", "h", "focus"},
    {"pane-down", "Pane Below", "Panes", "<Alt>Down", "j", "focus"},
    {"pane-up", "Pane Above", "Panes", "<Alt>Up", "k", "focus"},
    {"pane-right", "Pane Right", "Panes", "<Alt>Right", "l", "focus"},
    {"zoom-pane", "Zoom Pane", "Panes", "<Control><Shift>z", "z", "maximize focus full"},
    {"equalize", "Equalize Panes", "Panes", NULL, "equal", "even sizes balance"},
    {"copy", "Copy", "Edit", "<Control><Shift>c", NULL, "clipboard"},
    {"paste", "Paste", "Edit", "<Control><Shift>v", NULL, "clipboard"},
    {"select-all", "Select All", "Edit", "<Control><Shift>a", NULL, "selection"},
    {"find", "Find…", "Edit", "<Control><Shift>f", "slash", "search"},
    {"find-next", "Find Next", "Edit", "<Control><Shift>g", NULL, "search"},
    {"find-prev", "Find Previous", "Edit", "<Control><Shift>h", NULL, "search"},
    {"clear", "Clear Scrollback", "Edit", "<Control><Shift>k", NULL, "reset history"},
    {"reset", "Reset Terminal", "Edit", NULL, NULL, "clear"},
    {"clipboard-history", "Clipboard History", "Edit", NULL, NULL, "paste GPaste CopyQ"},
    {"font-bigger", "Make Text Bigger", "View", "<Control>plus", NULL, "zoom font size increase"},
    {"font-smaller", "Make Text Smaller", "View", "<Control>minus", NULL, "zoom font size decrease"},
    {"font-reset", "Actual Text Size", "View", "<Control>0", NULL, "zoom font size reset"},
    {"fullscreen", "Full Screen", "View", "F11", NULL, "maximize"},
    {"toggle-status-bar", "Show or Hide Status Bar", "View", NULL, "b", "bottom bar"},
    {"next-theme", "Next Theme", "View", NULL, "t", "colors appearance cycle"},
    {"overview", "Overview of Tabs and Panes", "Windows", "<Control><Shift>o", "w", "sessions previews grid"},
    {"layouts", "Layouts…", "Windows", "<Control><Shift>l", "L", "saved arrangement restore"},
    {"save-layout", "Save Layout…", "Windows", NULL, "s", "store arrangement"},
    {"command-palette", "Command Palette", "Windows", "<Control><Shift>p", "colon", "commands run actions"},
    {"shortcuts", "Keyboard Shortcuts", "Windows", "<Control><Shift>question", "question", "cheat sheet keys help"},
    {"preferences", "Terminal Settings", "Windows", "<Control>comma", NULL, "preferences options"},
    {"quit", "Quit", "Windows", "<Control><Shift>q", NULL, "exit close all"},
};

const Action *action_list(guint *count) {
    if (count) *count = G_N_ELEMENTS(actions);
    return actions;
}

const Action *action_find(const char *id) {
    for (guint i = 0; id && i < G_N_ELEMENTS(actions); i++)
        if (g_str_equal(actions[i].id, id)) return &actions[i];
    return NULL;
}

char *action_accel(const Action *a) {
    g_autoptr(GVariant) map = g_settings_get_value(term_prefs, "shortcuts");
    const char *custom = NULL;
    if (g_variant_lookup(map, a->id, "&s", &custom)) return g_strdup(custom);
    return g_strdup(a->accel);
}

char *accel_label(const char *accel) {
    if (!accel || !*accel) return NULL;
    guint key = 0;
    GdkModifierType mods = 0;
    gtk_accelerator_parse(accel, &key, &mods);
    if (!key) return g_strdup(accel);
    /* Ctrl+Shift+T, in the order people say it, rather than GTK's Shift+Ctrl+T. */
    GString *s = g_string_new(NULL);
    if (mods & GDK_CONTROL_MASK) g_string_append(s, "Ctrl+");
    if (mods & GDK_MOD1_MASK) g_string_append(s, "Alt+");
    if (mods & GDK_SHIFT_MASK) g_string_append(s, "Shift+");
    if (mods & (GDK_SUPER_MASK | GDK_MOD4_MASK)) g_string_append(s, "Super+");
    g_autofree char *name = gtk_accelerator_get_label(key, 0);
    if (key == GDK_KEY_question) g_string_assign(s, "Ctrl+?"), name[0] = 0;
    g_string_append(s, name);
    return g_string_free(s, FALSE);
}

static guint normal_key(guint keyval) {
    switch (keyval) {
    case GDK_KEY_KP_Add: return GDK_KEY_plus;
    case GDK_KEY_KP_Subtract: return GDK_KEY_minus;
    case GDK_KEY_KP_0: return GDK_KEY_0;
    case GDK_KEY_ISO_Left_Tab: return GDK_KEY_Tab;
    default: return gdk_keyval_to_lower(keyval);
    }
}

/* Whether a key press is the accelerator. A shortcut for a symbol typed with Shift (Ctrl+plus on a US layout is
 * Ctrl+Shift+=) also matches with Shift held, and Ctrl+equal stands in for Ctrl+plus. */
static gboolean matches(GdkEventKey *event, const char *accel) {
    if (!accel || !*accel) return FALSE;
    guint key = 0;
    GdkModifierType mods = 0;
    gtk_accelerator_parse(accel, &key, &mods);
    if (!key) return FALSE;
    GdkModifierType state = event->state & gtk_accelerator_get_default_mod_mask();
    guint pressed = normal_key(event->keyval);
    key = normal_key(key);
    /* On layouts where the shifted digit row gives symbols, Alt+1 arrives as Alt+1 already; Ctrl+Shift+T
     * arrives as T, lowered above. */
    if (pressed == key && state == mods) return TRUE;
    gboolean symbol = !g_unichar_isalpha(gdk_keyval_to_unicode(key));
    if (symbol && pressed == key && state == (mods | GDK_SHIFT_MASK)) return TRUE;
    if (key == GDK_KEY_plus && pressed == GDK_KEY_equal && (state & ~GDK_SHIFT_MASK) == mods) return TRUE;
    /* Hardware keycode fallback, so that Ctrl+Shift+T still works on a Cyrillic or Greek layout. */
    GdkKeymap *keymap = gdk_keymap_get_for_display(gdk_display_get_default());
    GdkKeymapKey *keys = NULL;
    gint n = 0;
    gboolean hit = FALSE;
    gunichar typed = gdk_keyval_to_unicode(pressed);
    if (state == mods && key < 0x80 && g_ascii_isalpha((char)key) && pressed != key && typed >= 0x80 &&
        gdk_keymap_get_entries_for_keyval(keymap, key, &keys, &n)) {
        for (gint i = 0; i < n; i++)
            if (keys[i].keycode == event->hardware_keycode && keys[i].group == 0) hit = TRUE;
        g_free(keys);
    }
    return hit;
}

const char *action_for_key(GdkEventKey *event) {
    g_autoptr(GVariant) map = g_settings_get_value(term_prefs, "shortcuts");
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        const char *accel = actions[i].accel;
        const char *custom = NULL;
        if (g_variant_lookup(map, actions[i].id, "&s", &custom)) accel = custom;
        if (matches(event, accel)) return actions[i].id;
        /* Ctrl+= and the keypad keys for the text size, as other terminals accept. */
        if (!custom && g_str_equal(actions[i].id, "font-bigger") && matches(event, "<Control>equal"))
            return actions[i].id;
    }
    return NULL;
}

gboolean action_is_leader(GdkEventKey *event) {
    g_autofree char *leader = g_settings_get_string(term_prefs, "leader-key");
    return *leader && matches(event, leader);
}

const char *action_for_leader_key(GdkEventKey *event) {
    GdkModifierType state = event->state & gtk_accelerator_get_default_mod_mask() & ~GDK_SHIFT_MASK;
    if (state) return NULL;
    /* Shift matters for letters only: "L" (layouts) is not "l" (pane right). */
    for (guint i = 0; i < G_N_ELEMENTS(actions); i++) {
        if (!actions[i].leader) continue;
        guint key = gdk_keyval_from_name(actions[i].leader);
        if (key == event->keyval) return actions[i].id;
        if (key == GDK_KEY_Tab && event->keyval == GDK_KEY_ISO_Left_Tab) return actions[i].id;
    }
    if (event->keyval == GDK_KEY_Tab) return "next-tab";
    if (event->keyval == GDK_KEY_0) return "tab-1";
    return NULL;
}
