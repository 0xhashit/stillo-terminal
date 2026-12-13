#ifndef STILLO_TERMINAL_H
#define STILLO_TERMINAL_H

/* Stillo Terminal: tabs of split panes of VTE terminals, with a tab strip in the title bar, a status bar at the
 * bottom, find, a command palette, an overview of tabs and panes, saved layouts and colour themes.
 *
 * Structure: a Win holds a GtkStack of Tabs. A Tab's content is a tree of GtkPaned widgets whose leaves are Pane
 * frames; each Pane owns one VteTerminal and the shell running in it. */

#include <gtk/gtk.h>
#include <vte/vte.h>

typedef struct Win Win;
typedef struct Tab Tab;
typedef struct Pane Pane;

struct Pane {
    Tab *tab;
    GtkWidget *frame;  /* the leaf in the split tree: an overlay with the terminal and its scrollbar */
    VteTerminal *term;
    GtkWidget *scrollbar;
    GtkWidget *size_badge; /* "120 × 34" shown briefly while resizing */
    guint size_badge_timeout;
    GPid pid;          /* the shell (or the command) started in the pane; 0 until it runs */
    char *cwd;         /* last known working directory */
    char *job;         /* the foreground program when it is not the shell, such as "vim" or "make" */
    char *job_args;    /* its command line, for the status bar and the close warning */
    gint64 job_since;  /* monotonic time the job started */
    char *git_branch;  /* branch of the repository at cwd, or NULL */
    gboolean git_dirty;
    char *git_for;     /* the cwd git_branch was read for */
    gint64 git_read;
    gint64 last_bell;
    gboolean exited;
};

struct Tab {
    Win *win;
    GtkWidget *page;     /* the stack child: holds the root of the split tree */
    GtkWidget *button;   /* the tab in the strip */
    GtkWidget *label, *dot, *close;
    Pane *active;
    Pane *zoomed;
    GList *panes;        /* of Pane, in creation order */
    char *custom_title;  /* set by Rename Tab */
    char *shown_title;
};

struct Win {
    GtkApplicationWindow *window;
    GtkWidget *header, *strip, *tabs_box, *add_tab, *single_title;
    GtkWidget *stack, *overlay;
    GtkWidget *search_revealer, *search_entry, *search_case, *search_regex, *search_status;
    GtkWidget *status_bar, *status_left, *status_right;
    guint status_fit;  /* idle that rebuilds the status bar after its width changed */
    GtkWidget *history_button;
    GtkWidget *popup;        /* the open palette, overview or sheet, if any */
    GList *tabs;             /* of Tab, in strip order */
    Tab *current;
    gboolean leader_armed;
    guint leader_timeout;
    guint tick;
    gboolean command_mode;   /* started with -e: closes when the command ends and reports its status */
    gboolean saves_session;  /* this window is part of the restorable session */
    gboolean closing;
};

/* ---- main.c: shared state ---- */
extern GSettings *term_prefs;      /* org.stillo.terminal */
extern GSettings *desktop_prefs;   /* org.stillo.desktop, or NULL when Stillo's desktop schema is missing */
extern GSettings *interface_prefs; /* org.gnome.desktop.interface */
extern GtkApplication *term_app;
extern int term_exit_status;
extern double term_font_scale;     /* Ctrl+plus/minus, per run, on top of the configured font */

/* ---- window.c ---- */
Win *win_new(gboolean saves_session);
Tab *win_add_tab(Win *w, const char *cwd, char **command);
void win_show_tab(Win *w, Tab *t);
void win_close_tab(Win *w, Tab *t, gboolean ask);
void win_tab_emptied(Tab *t);       /* the last pane of a tab ended */
void win_refresh(Win *w);           /* titles, status bar */
void win_refresh_status(Win *w);
void win_apply_prefs(Win *w);
void win_present(Win *w);
GList *win_all(void);
Pane *win_active_pane(Win *w);
void win_request_close(Win *w);
gboolean win_confirm_replace(Win *w);
void win_save_session_soon(void);
void win_open_search(Win *w);
void win_notify(Win *w, const char *id, const char *title, const char *body);
gboolean win_run_action(Win *w, const char *action);

/* ---- pane.c ---- */
Pane *pane_new(Tab *t, const char *cwd, char **command);
void pane_split(Pane *p, GtkOrientation orientation, const char *cwd);
void pane_close(Pane *p);
void pane_focus(Pane *p);
void pane_focus_direction(Tab *t, GtkDirectionType dir);
void pane_focus_next(Tab *t, int step);
void pane_toggle_zoom(Tab *t);
void pane_update_info(Pane *p);     /* cwd, foreground job, git branch */
const char *pane_cwd(Pane *p);
char *pane_short_cwd(const char *cwd, int keep);
char *pane_title(Pane *p);
void pane_apply_prefs(Pane *p);
void pane_copy(Pane *p);
void pane_paste(Pane *p);
gboolean pane_busy(Pane *p);
void pane_equalize(Tab *t);
GtkWidget *tab_root_child(Tab *t);
GtkWidget *pane_paned_new(GtkOrientation orientation, double ratio);
double pane_paned_ratio(GtkWidget *paned);
GList *pane_tree_order(Tab *t);   /* panes in reading order; free the list only */

/* ---- layout.c: split trees as text, saved layouts and the last session ---- */
void layout_build(Tab *t, const char *spec, char **dirs);  /* fills an empty tab */
typedef struct {
    char *id, *name, *description;
    char **tabs;   /* tree specs, one per tab */
    gboolean user; /* saved by the user, so it can be removed */
} Layout;
GPtrArray *layout_list(void);                  /* of Layout*, built-in first */
void layout_free(gpointer l);
gboolean layout_apply(Win *w, const char *id); /* replaces the window's tabs */
gboolean layout_save(Win *w, const char *name, GError **error);
gboolean layout_remove(const char *id);
void session_save(void);
gboolean session_restore(void);                /* reopens the windows of the last run */

/* ---- overlays.c: command palette, overview, layout picker, shortcuts sheet ---- */
void overlay_palette(Win *w);
void overlay_overview(Win *w);
void overlay_layouts(Win *w, gboolean save);
void overlay_shortcuts(Win *w);
void overlay_close(Win *w);
gboolean overlay_key(Win *w, GdkEventKey *event); /* keys while a sheet is open, before its fields */
void overlay_rename_tab(Win *w, Tab *t);

/* ---- themes.c ---- */
typedef struct {
    const char *id, *name;
    const char *fg, *bg, *cursor, *selection;
    const char *ansi[16];
} Theme;
const Theme *theme_get(const char *id, gboolean dark_desktop);
const Theme *theme_at(guint i); /* NULL past the end; index 0 is the Stillo theme for the desktop's colours */
guint theme_count(void);
gboolean theme_is_dark(const Theme *th);
gboolean desktop_is_dark(void);
void theme_apply(VteTerminal *term, const Theme *th, double opacity);
const Theme *theme_current(void);

/* ---- actions.c: what the shortcuts, palette and menus run ---- */
typedef struct {
    const char *id;
    const char *label;
    const char *group;
    const char *accel;   /* default shortcut, or NULL */
    const char *leader;  /* key after the leader, such as "percent", or NULL */
    const char *keywords;
} Action;
const Action *action_list(guint *count);
const Action *action_find(const char *id);
char *action_accel(const Action *a);           /* the shortcut in effect (user's override or default) */
char *accel_label(const char *accel);          /* "Ctrl+Shift+T" */
const char *action_for_key(GdkEventKey *event);
const char *action_for_leader_key(GdkEventKey *event);
gboolean action_is_leader(GdkEventKey *event);

/* ---- style.c ---- */
void style_install(void);

/* clipboard-provider.c */
#include "clipboard-provider.h"

#endif
