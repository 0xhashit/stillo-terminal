#include "terminal.h"
#include "../core/palette.h"

/* Stillo Terminal's own look, on top of the Stillo GTK theme: tabs in the title bar, a quiet status bar of small
 * pills, frosted cards for the palette and overview. Colours are Stillo's (blue accent on neutral grey) and are
 * written out here, so that the terminal looks the same under another GTK theme. */

static const char css[] =
"@define-color st_on_accent %s;\n"
"@define-color st_bg %s;\n@define-color st_surface %s;\n@define-color st_view %s;\n@define-color st_ink %s;\n"
"@define-color st_muted %s;\n@define-color st_accent %s;\n@define-color st_raised %s;\n@define-color st_orange %s;\n"
"@define-color st_green %s;\n@define-color st_red %s;\n@define-color st_purple %s;\n"
/* title bar */
"window.stillo-terminal headerbar.stillo-terminal-bar { min-height: 42px; padding: 0 8px 0 10px; }\n"
"window.stillo-terminal .stillo-tab-strip { margin: 0 10px; }\n"
"window.stillo-terminal headerbar.stillo-terminal-bar button.bar-tool {\n"
"  min-width: 28px; min-height: 28px; padding: 0; border: none; border-radius: 8px;\n"
"  background: none; box-shadow: none; color: alpha(@st_ink, 0.78); }\n"
"window.stillo-terminal headerbar.stillo-terminal-bar button.bar-tool:hover {\n"
"  background-color: alpha(@st_ink, 0.08); color: @st_ink; }\n"
"window.stillo-terminal headerbar.stillo-terminal-bar button.bar-tool:checked { background-color: alpha(@st_ink, 0.12); }\n"
"window.stillo-terminal headerbar.stillo-terminal-bar box.bar-tools { margin-right: 6px; }\n"
"window.stillo-terminal .stillo-tab {\n"
"  min-height: 28px; padding: 0 6px; border-radius: 8px; color: @st_muted;\n"
"  transition: background-color 140ms ease-out, color 140ms ease-out, box-shadow 140ms ease-out; }\n"
"window.stillo-terminal .stillo-tab:hover { background-color: alpha(@st_ink, 0.06); color: @st_ink; }\n"
"window.stillo-terminal .stillo-tab.current {\n"
"  background-color: @st_raised; color: @st_ink;\n"
"  box-shadow: 0 1px 2px alpha(black, 0.22), inset 0 1px alpha(white, 0.07), 0 0 0 1px alpha(@st_ink, 0.06); }\n"
"window.stillo-terminal .stillo-tab label { font-weight: 500; }\n"
"window.stillo-terminal .stillo-tab.current label { font-weight: 600; }\n"
"window.stillo-terminal .stillo-tab.attention label { color: @st_accent; }\n"
"window.stillo-terminal .stillo-tab .tab-close {\n"
"  min-width: 18px; min-height: 18px; padding: 0; margin: 0; border-radius: 50%%; border: none;\n"
"  background: none; box-shadow: none; opacity: 0; transition: opacity 120ms ease-out; }\n"
"window.stillo-terminal .stillo-tab:hover .tab-close, window.stillo-terminal .stillo-tab.current .tab-close { opacity: 0.75; }\n"
"window.stillo-terminal .stillo-tab .tab-close:hover { opacity: 1; background-color: alpha(@st_ink, 0.12); }\n"
"window.stillo-terminal .stillo-tab .tab-close image { -gtk-icon-transform: scale(0.8); }\n"
"window.stillo-terminal .busy-dot {\n"
"  min-width: 7px; min-height: 7px; border-radius: 50%%; background-color: @st_accent;\n"
"  animation: stillo-pulse 1.6s ease-in-out infinite; }\n"
"@keyframes stillo-pulse { 0%% { opacity: 1; } 50%% { opacity: 0.35; } 100%% { opacity: 1; } }\n"
/* one tab: it reads as the window title */
"window.stillo-terminal .stillo-tab-strip.single .stillo-tab,\n"
"window.stillo-terminal .stillo-tab-strip.single .stillo-tab:hover {\n"
"  background: none; box-shadow: none; color: @st_ink; }\n"
"window.stillo-terminal .stillo-tab-strip.single .stillo-tab label { font-weight: 700; }\n"
"window.stillo-terminal .stillo-tab-strip.single .stillo-tab .tab-close { opacity: 0; }\n"
"window.stillo-terminal .stillo-tab-strip button.add-tab {\n"
"  min-width: 26px; min-height: 26px; padding: 0; border-radius: 50%%; border: none;\n"
"  background: none; box-shadow: none; color: @st_muted; }\n"
"window.stillo-terminal .stillo-tab-strip button.add-tab:hover { background-color: alpha(@st_ink, 0.08); color: @st_ink; }\n"
/* find bar */
"window.stillo-terminal .stillo-find-bar {\n"
"  padding: 6px 10px; background-color: @st_surface; box-shadow: inset 0 -1px alpha(@st_ink, 0.10); }\n"
"window.stillo-terminal .stillo-find-bar entry.error { color: @st_red; }\n"
"window.stillo-terminal .stillo-find-bar togglebutton, window.stillo-terminal .stillo-find-bar button.toggle {\n"
"  font-family: monospace; font-weight: 600; min-width: 26px; padding: 2px 6px; }\n"
/* panes */
"window.stillo-terminal vte-terminal { padding: 6px 10px; }\n"
"window.stillo-terminal .stillo-tab-page paned > separator {\n"
"  min-width: 1px; min-height: 1px; background-color: alpha(@st_ink, 0.16); background-image: none; }\n"
"window.stillo-terminal .stillo-tab-page.split .stillo-pane { border: 1px solid transparent; }\n"
"window.stillo-terminal .stillo-tab-page.split .stillo-pane.active { border-color: alpha(@st_accent, 0.55); }\n"
"window.stillo-terminal .stillo-tab-page.zoomed .stillo-pane.active { border-color: transparent; }\n"
"window.stillo-terminal .stillo-pane.dim scrolledwindow { opacity: 0.74; }\n"
"window.stillo-terminal .stillo-size-badge {\n"
"  padding: 5px 12px; border-radius: 9px; background-color: alpha(black, 0.62); color: white;\n"
"  font-weight: 600; font-feature-settings: \"tnum\"; }\n"
/* status bar */
"window.stillo-terminal .stillo-status-bar {\n"
"  min-height: 36px; padding: 0 10px; background-color: @st_surface;\n"
"  box-shadow: inset 0 1px alpha(@st_ink, 0.10); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill {\n"
"  min-height: 24px; padding: 0 11px; margin: 6px 0; border-radius: 12px; border: none;\n"
"  background-color: alpha(@st_ink, 0.07); background-image: none; box-shadow: inset 0 0 0 1px alpha(@st_ink, 0.05);\n"
"  color: @st_ink; font-size: 0.9em; font-weight: 500; font-feature-settings: \"tnum\"; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill image { color: @st_muted; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill:hover { background-color: alpha(@st_ink, 0.12); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.program { background-color: alpha(@st_accent, 0.15); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.program image { color: @st_accent; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.program.running {\n"
"  background-color: @st_accent; color: @st_on_accent; box-shadow: 0 1px 2px alpha(black, 0.20); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.program.running image { color: @st_on_accent; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.folder image { color: @st_accent; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.git { background-color: alpha(@st_green, 0.15); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.git image { color: @st_green; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.git-dirty { background-color: alpha(@st_orange, 0.17); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.git-dirty image { color: @st_orange; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.ssh {\n"
"  background-color: @st_purple; color: white; font-weight: 600; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.ssh image { color: white; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.host image { color: @st_purple; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.leader {\n"
"  background-color: @st_accent; color: @st_on_accent; font-weight: 600; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.leader image { color: @st_on_accent; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.zoomed { background-color: alpha(@st_accent, 0.15); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.zoomed image { color: @st_accent; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.low { background-color: alpha(@st_red, 0.17); }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.low image { color: @st_red; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.hint {\n"
"  background: none; box-shadow: none; color: @st_muted; font-weight: 400; }\n"
"window.stillo-terminal .stillo-status-bar button.status-pill.hint:hover { background-color: alpha(@st_ink, 0.07); color: @st_ink; }\n"
/* frosted, see-through windows */
"window.stillo-terminal.translucent, window.stillo-terminal.translucent.background { background-color: transparent; }\n"
"window.stillo-terminal.translucent headerbar.stillo-terminal-bar { background-color: alpha(@st_surface, 0.80); }\n"
"window.stillo-terminal.translucent .stillo-status-bar, window.stillo-terminal.translucent .stillo-find-bar {\n"
"  background-color: alpha(@st_surface, 0.80); }\n"
/* sheets: palette, overview, layouts, shortcuts */
"window.stillo-terminal .stillo-scrim { background-color: alpha(black, 0.30); }\n"
"window.stillo-terminal .stillo-card {\n"
"  padding: 12px; border-radius: 14px; background-color: alpha(@st_surface, 0.97); color: @st_ink;\n"
"  border: 1px solid alpha(@st_ink, 0.10);\n"
"  box-shadow: 0 18px 48px alpha(black, 0.42), 0 2px 8px alpha(black, 0.24), inset 0 1px alpha(white, 0.06); }\n"
"window.stillo-terminal .stillo-card .card-heading { padding: 2px 4px 10px; }\n"
"window.stillo-terminal .stillo-card .card-title { font-weight: 700; font-size: 1.12em; }\n"
"window.stillo-terminal .stillo-card .card-hint { color: @st_muted; font-size: 0.9em; }\n"
"window.stillo-terminal .stillo-card .card-footer { padding-top: 10px; }\n"
"window.stillo-terminal .stillo-card entry.palette-entry { min-height: 34px; font-size: 1.12em; margin-bottom: 8px; }\n"
"window.stillo-terminal .stillo-card list, window.stillo-terminal .stillo-card list row { background: none; }\n"
"window.stillo-terminal .stillo-card list row { border-radius: 8px; padding: 0; }\n"
"window.stillo-terminal .stillo-card list row:selected { background-color: @st_accent; color: @st_on_accent; }\n"
"window.stillo-terminal .stillo-card list row:selected .palette-detail { color: alpha(@st_on_accent, 0.8); }\n"
"window.stillo-terminal .stillo-card .palette-row { padding: 0 10px; min-height: 34px; }\n"
"window.stillo-terminal .stillo-card .layout-row { padding: 8px 10px; }\n"
"window.stillo-terminal .stillo-card .palette-detail { color: @st_muted; font-size: 0.9em; }\n"
"window.stillo-terminal .stillo-card .layout-name { font-weight: 600; }\n"
"window.stillo-terminal .keycap {\n"
"  padding: 0 6px; border-radius: 5px; font-size: 0.82em; font-weight: 500;\n"
"  background-color: alpha(@st_ink, 0.08); border: 1px solid alpha(@st_ink, 0.12); border-bottom-width: 2px; }\n"
"window.stillo-terminal list row:selected .keycap { background-color: alpha(white, 0.18); border-color: alpha(white, 0.25); }\n"
"window.stillo-terminal .shortcut-group-title { font-weight: 700; color: @st_muted; font-size: 0.86em; padding: 4px 2px 6px; }\n"
"window.stillo-terminal .shortcut-row { padding: 3px 2px; }\n"
"window.stillo-terminal .shortcut-columns flowboxchild { padding: 4px 8px; }\n"
"window.stillo-terminal .overview-grid { padding: 10px; }\n"
"window.stillo-terminal .overview-grid flowboxchild, window.stillo-terminal .overview-grid flowboxchild:selected {\n"
"  background: none; padding: 6px; border-radius: 12px; outline: none; }\n"
"window.stillo-terminal .overview-thumb {\n"
"  border-radius: 10px; border: 2px solid transparent; background-color: @st_view;\n"
"  box-shadow: 0 4px 14px alpha(black, 0.30), 0 0 0 1px alpha(@st_ink, 0.10); }\n"
"window.stillo-terminal .overview-thumb.current { border-color: alpha(@st_accent, 0.45); }\n"
"window.stillo-terminal flowboxchild:selected .overview-thumb, window.stillo-terminal flowboxchild:hover .overview-thumb {\n"
"  border-color: @st_accent; box-shadow: 0 0 0 4px alpha(@st_accent, 0.30), 0 6px 18px alpha(black, 0.32); }\n"
"window.stillo-terminal .overview-title { font-weight: 600; }\n"
"window.stillo-terminal .overview-detail { color: @st_muted; font-size: 0.88em; }\n"
"window.stillo-terminal button.overview-close {\n"
"  min-width: 20px; min-height: 20px; padding: 0; margin: -6px; border-radius: 50%%;\n"
"  background-color: alpha(mix(@st_surface, black, 0.2), 0.95); border: 1px solid alpha(@st_ink, 0.15);\n"
"  box-shadow: 0 1px 3px alpha(black, 0.3); opacity: 0; }\n"
"window.stillo-terminal flowboxchild:hover button.overview-close, window.stillo-terminal flowboxchild:selected button.overview-close { opacity: 1; }\n"
"window.stillo-terminal .layout-diagram { color: @st_ink; }\n"
"window.stillo-terminal list row:selected .layout-diagram { color: @st_on_accent; }\n";

static GtkCssProvider *provider;

static void load(void) {
    gboolean dark = desktop_is_dark();
    const FgPalette *p = fg_palette_current(interface_prefs);
    g_autofree char *text = g_strdup_printf(css, fg_palette_color(p, dark, FG_TONE_ON_ACCENT),
        fg_palette_or(p, dark, FG_TONE_BACKGROUND, dark ? "#1e1e20" : "#f5f5f7"), fg_palette_or(p, dark, FG_TONE_SURFACE, dark ? "#2c2c2e" : "#ececee"), fg_palette_or(p, dark, FG_TONE_VIEW, dark ? "#252527" : "#ffffff"),
        fg_palette_or(p, dark, FG_TONE_INK, dark ? "#f2f2f7" : "#1d1d1f"), fg_palette_or(p, dark, FG_TONE_MUTED, dark ? "#a1a1a6" : "#6e6e73"), fg_palette_or(p, dark, FG_TONE_ACCENT, dark ? "#0a84ff" : "#007aff"),
        p != &fg_palettes[0] && dark ? "mix(@st_surface, @st_ink, 0.13)" : dark ? "#48484b" : "#ffffff", dark ? "#ff9f0a" : "#c96a00", dark ? "#30d158" : "#248a3d",
        dark ? "#ff6961" : "#d70015", dark ? "#bf5af2" : "#8944ab");
    g_autoptr(GError) error = NULL;
    if (!gtk_css_provider_load_from_data(provider, text, -1, &error))
        g_warning("Stillo Terminal style: %s", error->message);
}

static void scheme_changed(GSettings *s, const char *key, gpointer unused) {
    (void)s; (void)key; (void)unused;
    load();
}

void style_install(void) {
    provider = gtk_css_provider_new();
    load();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    if (interface_prefs) {
        g_signal_connect(interface_prefs, "changed::color-scheme", G_CALLBACK(scheme_changed), NULL);
        g_signal_connect(interface_prefs, "changed::gtk-theme", G_CALLBACK(scheme_changed), NULL);
    }
    /* The branch icon of the status bar ships with the terminal. */
    gtk_icon_theme_append_search_path(gtk_icon_theme_get_default(), STILLO_TERMINAL_ICONS);
}
