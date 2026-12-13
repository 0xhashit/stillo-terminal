#include "terminal.h"

/* Colour themes for the terminal's text. The window around it always keeps Stillo's look; "Stillo" follows the
 * desktop's light or dark style. The others are the themes traa.sh ships, with the same colours. */
static const Theme stillo_dark = {"stillo", "Stillo", "#f2f2f7", "#1c1c1e", "#0a84ff", "#264f78",
    {"#2c2c2e", "#ff6961", "#7ed991", "#ffd166", "#64a8ff", "#d3a2f2", "#6fd3e8", "#d1d1d6",
     "#636366", "#ff8a83", "#9ae6a9", "#ffdd8a", "#8cbfff", "#e0bdf7", "#93e1f0", "#ffffff"}};
static const Theme stillo_light = {"stillo", "Stillo", "#1d1d1f", "#ffffff", "#007aff", "#b3d7ff",
    {"#1d1d1f", "#c4302b", "#1f7a37", "#8a6100", "#0a5fc2", "#7a3fa8", "#0b6e80", "#8e8e93",
     "#48484a", "#d7383b", "#248a3d", "#9a6c00", "#0066d6", "#8944ab", "#0e7b8f", "#c7c7cc"}};

static const Theme themes[] = {
    {"catppuccin-mocha", "Catppuccin Mocha", "#cdd6f4", "#1e1e2e", "#f5e0dc", "#585b70", {"#45475a", "#f38ba8", "#a6e3a1", "#f9e2af", "#89b4fa", "#f5c2e7", "#94e2d5", "#bac2de", "#585b70", "#f38ba8", "#a6e3a1", "#f9e2af", "#89b4fa", "#f5c2e7", "#94e2d5", "#a6adc8"}},
    {"dracula", "Dracula", "#f8f8f2", "#282a36", "#f8f8f2", "#44475a", {"#21222c", "#ff5555", "#50fa7b", "#f1fa8c", "#bd93f9", "#ff79c6", "#8be9fd", "#f8f8f2", "#6272a4", "#ff6e6e", "#69ff94", "#ffffa5", "#d6acff", "#ff92df", "#a4ffff", "#ffffff"}},
    {"github-dark", "GitHub Dark", "#c9d1d9", "#0d1117", "#58a6ff", "#1f6feb", {"#484f58", "#ff7b72", "#3fb950", "#d29922", "#58a6ff", "#bc8cff", "#39c5cf", "#b1bac4", "#6e7681", "#ffa198", "#56d364", "#e3b341", "#79c0ff", "#d2a8ff", "#56d4dd", "#f0f6fc"}},
    {"gruvbox-dark", "Gruvbox Dark", "#ebdbb2", "#282828", "#ebdbb2", "#504945", {"#282828", "#cc241d", "#98971a", "#d79921", "#458588", "#b16286", "#689d6a", "#a89984", "#928374", "#fb4934", "#b8bb26", "#fabd2f", "#83a598", "#d3869b", "#8ec07c", "#ebdbb2"}},
    {"nord", "Nord", "#d8dee9", "#2e3440", "#d8dee9", "#434c5e", {"#3b4252", "#bf616a", "#a3be8c", "#ebcb8b", "#81a1c1", "#b48ead", "#88c0d0", "#e5e9f0", "#4c566a", "#bf616a", "#a3be8c", "#ebcb8b", "#81a1c1", "#b48ead", "#8fbcbb", "#eceff4"}},
    {"one-dark", "One Dark", "#abb2bf", "#282c34", "#528bff", "#3e4451", {"#282c34", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#abb2bf", "#5c6370", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#ffffff"}},
    {"rose-pine", "Rosé Pine", "#e0def4", "#191724", "#e0def4", "#26233a", {"#26233a", "#eb6f92", "#9ccfd8", "#f6c177", "#31748f", "#c4a7e7", "#ebbcba", "#e0def4", "#6e6a86", "#eb6f92", "#9ccfd8", "#f6c177", "#31748f", "#c4a7e7", "#ebbcba", "#e0def4"}},
    {"solarized-dark", "Solarized Dark", "#839496", "#002b36", "#839496", "#073642", {"#073642", "#dc322f", "#859900", "#b58900", "#268bd2", "#d33682", "#2aa198", "#eee8d5", "#002b36", "#cb4b16", "#586e75", "#657b83", "#839496", "#6c71c4", "#93a1a1", "#fdf6e3"}},
    {"solarized-light", "Solarized Light", "#657b83", "#fdf6e3", "#657b83", "#eee8d5", {"#073642", "#dc322f", "#859900", "#b58900", "#268bd2", "#d33682", "#2aa198", "#eee8d5", "#002b36", "#cb4b16", "#586e75", "#657b83", "#839496", "#6c71c4", "#93a1a1", "#fdf6e3"}},
    {"tokyo-night", "Tokyo Night", "#c0caf5", "#1a1b26", "#7dcfff", "#33467c", {"#15161e", "#f7768e", "#9ece6a", "#e0af68", "#7aa2f7", "#bb9af7", "#7dcfff", "#a9b1d6", "#414868", "#f7768e", "#9ece6a", "#e0af68", "#7aa2f7", "#bb9af7", "#7dcfff", "#c0caf5"}},
    {"traash-dark", "Traash Dark", "#e6f1ff", "#0b0f14", "#7dcfff", "#1e3a5f", {"#0b0f14", "#ff6b6b", "#69db7c", "#ffd43b", "#4dabf7", "#da77f2", "#3bc9db", "#ced4da", "#495057", "#ff8787", "#8ce99a", "#ffe066", "#74c0fc", "#e599f7", "#66d9e8", "#f8f9fa"}},
};

gboolean desktop_is_dark(void) {
    if (!interface_prefs) return TRUE;
    g_autofree char *scheme = g_settings_get_string(interface_prefs, "color-scheme");
    return !g_str_equal(scheme, "prefer-light");
}

const Theme *theme_get(const char *id, gboolean dark_desktop) {
    for (guint i = 0; id && i < G_N_ELEMENTS(themes); i++)
        if (g_str_equal(themes[i].id, id)) return &themes[i];
    return dark_desktop ? &stillo_dark : &stillo_light;
}

guint theme_count(void) { return G_N_ELEMENTS(themes) + 1; }

const Theme *theme_at(guint i) {
    if (i == 0) return desktop_is_dark() ? &stillo_dark : &stillo_light;
    return i - 1 < G_N_ELEMENTS(themes) ? &themes[i - 1] : NULL;
}

const Theme *theme_current(void) {
    g_autofree char *id = g_settings_get_string(term_prefs, "theme");
    return theme_get(id, desktop_is_dark());
}

static GdkRGBA rgba(const char *hex, double alpha) {
    GdkRGBA c;
    gdk_rgba_parse(&c, hex);
    c.alpha = alpha;
    return c;
}

gboolean theme_is_dark(const Theme *th) {
    GdkRGBA bg = rgba(th->bg, 1);
    return 0.2126 * bg.red + 0.7152 * bg.green + 0.0722 * bg.blue < 0.5;
}

void theme_apply(VteTerminal *term, const Theme *th, double opacity) {
    GdkRGBA fg = rgba(th->fg, 1), bg = rgba(th->bg, opacity), cursor = rgba(th->cursor, 1);
    GdkRGBA palette[16];
    for (guint i = 0; i < 16; i++) palette[i] = rgba(th->ansi[i], 1);
    vte_terminal_set_colors(term, &fg, &bg, palette, 16);
    vte_terminal_set_color_cursor(term, &cursor);
    GdkRGBA cursor_text = rgba(th->bg, 1);
    vte_terminal_set_color_cursor_foreground(term, &cursor_text);
    GdkRGBA selection = rgba(th->selection, 1);
    vte_terminal_set_color_highlight(term, &selection);
    vte_terminal_set_color_highlight_foreground(term, NULL);
}
