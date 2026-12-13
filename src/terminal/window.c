#define _GNU_SOURCE
#include "terminal.h"
#include <signal.h>
#include <string.h>

/* PCRE2 flags for find, as in pane.c. */
#define PCRE2_CASELESS 0x00000008u
#define PCRE2_MULTILINE 0x00000400u
#define PCRE2_UTF 0x00080000u

static GList *windows; /* of Win */
static guint session_timer;

GList *win_all(void) { return windows; }

static void style(GtkWidget *w, const char *klass, gboolean on) {
    GtkStyleContext *c = gtk_widget_get_style_context(w);
    if (on) gtk_style_context_add_class(c, klass);
    else gtk_style_context_remove_class(c, klass);
}

static GtkWidget *icon_button(const char *icon, const char *tooltip, const char *accessible) {
    GtkWidget *b = gtk_button_new_from_icon_name(icon, GTK_ICON_SIZE_BUTTON);
    gtk_widget_set_tooltip_text(b, tooltip);
    atk_object_set_name(gtk_widget_get_accessible(b), accessible);
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    return b;
}

Pane *win_active_pane(Win *w) {
    return w->current ? w->current->active : NULL;
}

/* ---- session saving, debounced ---- */

static gboolean save_now(gpointer unused) {
    (void)unused;
    session_timer = 0;
    session_save();
    return G_SOURCE_REMOVE;
}

void win_save_session_soon(void) {
    if (session_timer) g_source_remove(session_timer);
    session_timer = g_timeout_add_seconds(2, save_now, NULL);
}

/* ---- notifications ---- */

void win_notify(Win *w, const char *id, const char *title, const char *body) {
    (void)w;
    GNotification *n = g_notification_new(title);
    g_notification_set_body(n, body);
    g_autoptr(GIcon) icon = g_themed_icon_new("org.stillo.Terminal");
    g_notification_set_icon(n, icon);
    g_notification_set_default_action(n, "app.present");
    g_application_send_notification(G_APPLICATION(term_app), id, n);
    g_object_unref(n);
}

/* ---- titles and the status bar ---- */

static char *elapsed(gint64 since) {
    gint64 s = (g_get_monotonic_time() - since) / G_USEC_PER_SEC;
    if (s < 60) return g_strdup_printf("%" G_GINT64_FORMAT "s", s);
    if (s < 3600) return g_strdup_printf("%" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT, s / 60, s % 60);
    return g_strdup_printf("%" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT, s / 3600, s / 60 % 60, s % 60);
}

static gboolean item_on(const char *id) {
    g_auto(GStrv) hidden = g_settings_get_strv(term_prefs, "status-hidden");
    return !g_strv_contains((const char *const *)hidden, id);
}

/* The shell of the pane, such as "zsh", shown while nothing else runs. */
static char *shell_name(Pane *p) {
    char *comm = NULL;
    if (p->pid > 0) {
        g_autofree char *path = g_strdup_printf("/proc/%d/comm", (int)p->pid);
        if (g_file_get_contents(path, &comm, NULL, NULL)) g_strstrip(comm);
    }
    if (comm && *comm && *comm != '-') return comm;
    g_free(comm);
    const char *shell = g_getenv("SHELL");
    return g_path_get_basename(shell && *shell ? shell : "sh");
}

static char *user_host(void) {
    g_autofree char *host = g_strdup(g_get_host_name());
    char *dot = strchr(host, '.');
    if (dot) *dot = '\0';
    return g_strdup_printf("%s@%s", g_get_user_name(), host);
}

static char *clock_text(void) {
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    return g_date_time_format(now, "%H:%M");
}

static void open_folder(GtkButton *b, Win *w) {
    (void)b;
    Pane *p = win_active_pane(w);
    if (!p) return;
    g_autofree char *uri = g_filename_to_uri(pane_cwd(p), NULL, NULL);
    if (uri) gtk_show_uri_on_window(GTK_WINDOW(w->window), uri, GDK_CURRENT_TIME, NULL);
}

static void run_from_pill(GtkButton *b, Win *w) {
    win_run_action(w, g_object_get_data(G_OBJECT(b), "stillo-action"));
}

static GtkWidget *pill(GtkWidget *box, const char *icon, const char *text, const char *klass, const char *tooltip) {
    GtkWidget *b = gtk_button_new();
    gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(b, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "status-pill");
    g_auto(GStrv) classes = g_strsplit(klass ? klass : "", " ", -1);
    for (guint i = 0; classes[i]; i++)
        if (*classes[i]) gtk_style_context_add_class(gtk_widget_get_style_context(b), classes[i]);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    if (icon) {
        GtkWidget *image = gtk_image_new_from_icon_name(icon, GTK_ICON_SIZE_MENU);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 12);
        gtk_box_pack_start(GTK_BOX(row), image, FALSE, FALSE, 0);
    }
    GtkWidget *label = gtk_label_new(text);
    /* Only the folder shortens; other items are left out whole when the bar is too narrow (fit_status). */
    if (klass && g_str_has_prefix(klass, "folder")) {
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_START);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 48);
    }
    static const char *drop_order[] = {"hint", "host", "clock", "size", "tabs", "battery", "panes", "git", NULL};
    for (int i = 0; klass && drop_order[i]; i++)
        if (g_str_has_prefix(klass, drop_order[i])) g_object_set_data(G_OBJECT(b), "stillo-drop", GINT_TO_POINTER(100 - i));
    gtk_box_pack_start(GTK_BOX(row), label, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), row);
    if (tooltip) gtk_widget_set_tooltip_text(b, tooltip);
    g_autofree char *name = g_strdup_printf("%s%s%s", tooltip ? tooltip : "", tooltip ? ": " : "", text);
    atk_object_set_name(gtk_widget_get_accessible(b), name);
    gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
    gtk_widget_show_all(b);
    return b;
}

static const char *battery_icon(int pct, gboolean charging) {
    if (charging) return pct >= 95 ? "battery-full-charged-symbolic" : "battery-good-charging-symbolic";
    return pct >= 80 ? "battery-full-symbolic" : pct >= 40 ? "battery-good-symbolic"
         : pct >= 15 ? "battery-low-symbolic" : "battery-caution-symbolic";
}

static gboolean battery(int *pct, gboolean *charging) {
    g_autoptr(GDir) dir = g_dir_open("/sys/class/power_supply", 0, NULL);
    const char *name;
    while (dir && (name = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(name, "BAT")) continue;
        g_autofree char *cap_path = g_build_filename("/sys/class/power_supply", name, "capacity", NULL);
        g_autofree char *status_path = g_build_filename("/sys/class/power_supply", name, "status", NULL);
        g_autofree char *cap = NULL, *status = NULL;
        if (!g_file_get_contents(cap_path, &cap, NULL, NULL)) continue;
        g_file_get_contents(status_path, &status, NULL, NULL);
        *pct = atoi(cap);
        *charging = status && (g_str_has_prefix(status, "Charging") || g_str_has_prefix(status, "Full"));
        return TRUE;
    }
    return FALSE;
}

static void clear_box(GtkWidget *box) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList *l = kids; l; l = l->next) gtk_widget_destroy(l->data);
    g_list_free(kids);
}

/* A signature of what the bar shows, so that a refresh that changes nothing does not rebuild it (and lose a
 * hover or a tooltip that is open). */
static char *status_signature(Win *w, Pane *p) {
    GString *s = g_string_new(NULL);
    g_string_append_printf(s, "%d|", w->leader_armed);
    if (p) {
        g_string_append_printf(s, "%s|%s|%d|%s|%s|", pane_cwd(p), p->git_branch ? p->git_branch : "", p->git_dirty,
                               p->job ? p->job : "", p->job_args ? p->job_args : "");
        if (p->job) {
            g_autofree char *t = elapsed(p->job_since);
            g_string_append(s, t);
        }
        g_string_append_printf(s, "|%u|%d|%ld|%ld", g_list_length(p->tab->panes), p->tab->zoomed != NULL,
                               vte_terminal_get_column_count(p->term), vte_terminal_get_row_count(p->term));
        g_string_append_printf(s, "|%d", g_list_index(p->tab->panes, p));
    }
    int pct = 0;
    gboolean charging = FALSE;
    if (battery(&pct, &charging)) g_string_append_printf(s, "|b%d%d", pct, charging);
    g_autofree char *clock = clock_text();
    g_string_append_printf(s, "|%s|%u|%d|", clock, g_list_length(w->tabs), p ? g_list_index(w->tabs, p->tab) : -1);
    g_auto(GStrv) hidden = g_settings_get_strv(term_prefs, "status-hidden");
    for (guint i = 0; hidden[i]; i++) g_string_append(s, hidden[i]);
    return g_string_free(s, FALSE);
}

static int natural_width(GtkWidget *box) {
    int total = 0, n = 0;
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList *l = kids; l; l = l->next) {
        if (!gtk_widget_get_visible(l->data)) continue;
        int min = 0, nat = 0;
        gtk_widget_get_preferred_width(l->data, &min, &nat);
        total += g_object_get_data(l->data, "stillo-drop") ? nat : min;
        n++;
    }
    g_list_free(kids);
    return total + (n > 1 ? (n - 1) * gtk_box_get_spacing(GTK_BOX(box)) : 0);
}

/* Leave out the least useful items until the bar fits: the hint first, the git branch last. */
static void fit_status(Win *w) {
    int width = gtk_widget_get_allocated_width(w->status_bar);
    if (width <= 1) return;
    GtkStyleContext *ctx = gtk_widget_get_style_context(w->status_bar);
    GtkBorder pad;
    gtk_style_context_get_padding(ctx, gtk_style_context_get_state(ctx), &pad);
    int avail = width - pad.left - pad.right - 12;
    for (;;) {
        if (natural_width(w->status_left) + natural_width(w->status_right) <= avail) return;
        GtkWidget *drop = NULL;
        int best = 0;
        GtkWidget *sides[] = {w->status_left, w->status_right};
        for (int s = 0; s < 2; s++) {
            GList *kids = gtk_container_get_children(GTK_CONTAINER(sides[s]));
            for (GList *l = kids; l; l = l->next) {
                int rank = GPOINTER_TO_INT(g_object_get_data(l->data, "stillo-drop"));
                if (gtk_widget_get_visible(l->data) && rank > best) best = rank, drop = l->data;
            }
            g_list_free(kids);
        }
        if (!drop) return;
        gtk_widget_hide(drop);
    }
}

static gboolean status_refit(gpointer data) {
    Win *w = data;
    w->status_fit = 0;
    win_refresh_status(w);
    return G_SOURCE_REMOVE;
}

static void status_resized(GtkWidget *bar, GdkRectangle *a, Win *w) {
    int last = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(bar), "stillo-width"));
    if (last == a->width) return;
    g_object_set_data(G_OBJECT(bar), "stillo-width", GINT_TO_POINTER(a->width));
    /* Rebuild on the next refresh with every item, then leave out what does not fit. */
    g_object_set_data(G_OBJECT(bar), "stillo-signature", NULL);
    if (!w->status_fit) w->status_fit = g_idle_add(status_refit, w);
}

void win_refresh_status(Win *w) {
    gboolean shown = g_settings_get_boolean(term_prefs, "status-bar") && !w->command_mode;
    gtk_widget_set_visible(w->status_bar, shown || w->leader_armed);
    if (!shown && !w->leader_armed) return;
    Pane *p = win_active_pane(w);
    g_autofree char *sig = status_signature(w, p);
    const char *last = g_object_get_data(G_OBJECT(w->status_bar), "stillo-signature");
    if (g_strcmp0(sig, last) == 0) return;
    g_object_set_data_full(G_OBJECT(w->status_bar), "stillo-signature", g_strdup(sig), g_free);
    clear_box(w->status_left);
    clear_box(w->status_right);
    if (p && p->job && g_str_equal(p->job, "ssh") && item_on("ssh")) {
        g_autofree char *title = pane_title(p);
        const char *host = g_str_has_prefix(title, "ssh ") ? title + 4 : "remote";
        pill(w->status_left, "network-server-symbolic", host, "ssh", "SSH session");
    } else if (p && item_on("command")) {
        if (p->job) {
            g_autofree char *t = elapsed(p->job_since);
            g_autofree char *text = g_strdup_printf("%s  %s", p->job, t);
            GtkWidget *b = pill(w->status_left, "media-playback-start-symbolic", text, "program running", "Running");
            if (p->job_args) gtk_widget_set_tooltip_text(b, p->job_args);
        } else {
            g_autofree char *shell = shell_name(p);
            pill(w->status_left, "utilities-terminal-symbolic", shell, "program", "Shell, ready");
        }
    }
    if (p && item_on("folder")) {
        g_autofree char *path = pane_short_cwd(pane_cwd(p), 3);
        GtkWidget *b = pill(w->status_left, "folder-symbolic", path, "folder", "Open folder");
        gtk_widget_set_tooltip_text(b, pane_cwd(p));
        g_signal_connect(b, "clicked", G_CALLBACK(open_folder), w);
    }
    if (p && p->git_branch && item_on("git")) {
        g_autofree char *text = g_strdup_printf("%s%s", p->git_branch, p->git_dirty ? " •" : "");
        pill(w->status_left, "stillo-terminal-branch-symbolic", text, p->git_dirty ? "git-dirty" : "git",
             p->git_dirty ? "Git branch, with changes" : "Git branch");
    }
    if (w->leader_armed) {
        g_autofree char *leader = g_settings_get_string(term_prefs, "leader-key");
        g_autofree char *label = accel_label(leader);
        g_autofree char *text = g_strdup_printf("%s  then a key · Esc cancels", label ? label : "Leader");
        pill(w->status_right, "input-keyboard-symbolic", text, "leader", NULL);
    }
    if (p && g_list_length(w->tabs) > 1 && item_on("tabs")) {
        g_autofree char *text = g_strdup_printf("Tab %d of %u", g_list_index(w->tabs, p->tab) + 1, g_list_length(w->tabs));
        GtkWidget *b = pill(w->status_right, "view-paged-symbolic", text, "tabs", "Overview of tabs and panes");
        g_object_set_data(G_OBJECT(b), "stillo-action", "overview");
        g_signal_connect(b, "clicked", G_CALLBACK(run_from_pill), w);
    }
    if (p && g_list_length(p->tab->panes) > 1 && item_on("panes")) {
        GList *order = pane_tree_order(p->tab);
        g_autofree char *text = g_strdup_printf("Pane %d of %u%s", g_list_index(order, p) + 1,
                                                g_list_length(p->tab->panes), p->tab->zoomed ? " · Zoomed" : "");
        g_list_free(order);
        GtkWidget *b = pill(w->status_right, "view-grid-symbolic", text, p->tab->zoomed ? "panes zoomed" : "panes", NULL);
        g_object_set_data(G_OBJECT(b), "stillo-action", "zoom-pane");
        g_signal_connect(b, "clicked", G_CALLBACK(run_from_pill), w);
        gtk_widget_set_tooltip_text(b, p->tab->zoomed ? "Show all panes" : "Zoom this pane");
    }
    if (p && item_on("size")) {
        g_autofree char *text = g_strdup_printf("%ld × %ld", vte_terminal_get_column_count(p->term),
                                                vte_terminal_get_row_count(p->term));
        pill(w->status_right, NULL, text, "size", "Columns × rows");
    }
    int pct = 0;
    gboolean charging = FALSE;
    if (item_on("battery") && battery(&pct, &charging)) {
        g_autofree char *text = g_strdup_printf("%d%%", pct);
        pill(w->status_right, battery_icon(pct, charging), text, pct < 15 && !charging ? "battery low" : "battery",
             charging ? "Battery, charging" : "Battery");
    }
    if (item_on("host")) {
        g_autofree char *text = user_host();
        pill(w->status_right, "computer-symbolic", text, "host", "User and computer");
    }
    if (item_on("clock")) {
        g_autofree char *text = clock_text();
        pill(w->status_right, "preferences-system-time-symbolic", text, "clock", "Time");
    }
    if (item_on("hint")) {
        const Action *a = action_find("command-palette");
        g_autofree char *accel = action_accel(a);
        g_autofree char *label = accel_label(accel);
        g_autofree char *text = g_strdup_printf("%s%sCommands", label ? label : "", label ? "  " : "");
        GtkWidget *b = pill(w->status_right, NULL, text, "hint", "Command palette");
        g_object_set_data(G_OBJECT(b), "stillo-action", "command-palette");
        g_signal_connect(b, "clicked", G_CALLBACK(run_from_pill), w);
    }
    fit_status(w);
}

static gboolean tab_busy(Tab *t) {
    for (GList *l = t->panes; l; l = l->next)
        if (pane_busy(l->data)) return TRUE;
    return FALSE;
}

void win_refresh(Win *w) {
    if (w->closing) return;
    gboolean single = g_list_length(w->tabs) == 1 && !g_settings_get_boolean(term_prefs, "tabs-always");
    style(w->strip, "single", single);
    int index = 0;
    for (GList *l = w->tabs; l; l = l->next, index++) {
        Tab *t = l->data;
        g_autofree char *title = t->custom_title ? g_strdup(t->custom_title)
                               : t->active ? pane_title(t->active) : g_strdup("Terminal");
        if (g_strcmp0(title, t->shown_title) != 0) {
            gtk_label_set_text(GTK_LABEL(t->label), title);
            g_free(t->shown_title);
            t->shown_title = g_strdup(title);
        }
        if (t->active) {
            g_autofree char *tip = g_strdup_printf("%s\n%s", title, pane_cwd(t->active));
            gtk_widget_set_tooltip_text(t->button, tip);
        }
        gboolean busy = tab_busy(t);
        gtk_widget_set_visible(t->dot, busy);
        style(t->button, "busy", busy);
        style(t->button, "current", t == w->current);
        style(t->button, "split", g_list_length(t->panes) > 1);
        g_autofree char *name = g_strdup_printf("Tab %d, %s%s", index + 1, title, busy ? ", running" : "");
        atk_object_set_name(gtk_widget_get_accessible(t->button), name);
        if (t == w->current) {
            g_autofree char *window_title = g_strdup_printf("%s — Terminal", title);
            gtk_window_set_title(GTK_WINDOW(w->window), window_title);
        }
    }
    win_refresh_status(w);
}

static gboolean tick(gpointer data) {
    Win *w = data;
    for (GList *l = w->tabs; l; l = l->next) {
        Tab *t = l->data;
        for (GList *m = t->panes; m; m = m->next) pane_update_info(m->data);
    }
    win_refresh(w);
    return G_SOURCE_CONTINUE;
}

/* ---- tabs ---- */

/* A picture of the tab being left, for the overview: hidden tabs are not drawn. */
static void remember_picture(Tab *t) {
    GtkAllocation a;
    gtk_widget_get_allocation(t->page, &a);
    if (a.width < 8 || a.height < 8 || !gtk_widget_is_drawable(t->page)) return;
    double scale = MIN(1.0, 640.0 / a.width);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)(a.width * scale), (int)(a.height * scale));
    cairo_t *cr = cairo_create(s);
    cairo_scale(cr, scale, scale);
    gtk_widget_draw(t->page, cr);
    cairo_destroy(cr);
    g_object_set_data_full(G_OBJECT(t->page), "stillo-thumb", s, (GDestroyNotify)cairo_surface_destroy);
}

void win_show_tab(Win *w, Tab *t) {
    if (!t) return;
    if (w->current && w->current != t && g_list_find(w->tabs, w->current)) remember_picture(w->current);
    w->current = t;
    gtk_stack_set_visible_child(GTK_STACK(w->stack), t->page);
    style(t->button, "attention", FALSE);
    if (t->active) {
        gtk_widget_grab_focus(GTK_WIDGET(t->active->term));
        pane_update_info(t->active);
    }
    win_refresh(w);
}

static Tab *tab_of_button(Win *w, GtkWidget *button) {
    for (GList *l = w->tabs; l; l = l->next)
        if (((Tab *)l->data)->button == button) return l->data;
    return NULL;
}

static gboolean tab_pressed(GtkWidget *button, GdkEventButton *event, Win *w) {
    Tab *t = tab_of_button(w, button);
    if (!t) return FALSE;
    if (event->button == GDK_BUTTON_MIDDLE && event->type == GDK_BUTTON_PRESS) {
        win_close_tab(w, t, TRUE);
        return TRUE;
    }
    if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_2BUTTON_PRESS) {
        overlay_rename_tab(w, t);
        return TRUE;
    }
    if (event->button == GDK_BUTTON_PRIMARY && event->type == GDK_BUTTON_PRESS) {
        win_show_tab(w, t);
        return FALSE;
    }
    return FALSE;
}

static void tab_close_clicked(GtkButton *b, Win *w) {
    Tab *t = tab_of_button(w, g_object_get_data(G_OBJECT(b), "stillo-tab-button"));
    if (t) win_close_tab(w, t, TRUE);
}

/* Drag a tab sideways to reorder it. */
static gboolean tab_motion(GtkWidget *button, GdkEventMotion *event, Win *w) {
    if (!(event->state & GDK_BUTTON1_MASK)) return FALSE;
    Tab *t = tab_of_button(w, button);
    if (!t || g_list_length(w->tabs) < 2) return FALSE;
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(button, w->tabs_box, (int)event->x, (int)event->y, &x, &y);
    int index = 0, target = -1;
    for (GList *l = w->tabs; l; l = l->next, index++) {
        GtkAllocation a;
        gtk_widget_get_allocation(((Tab *)l->data)->button, &a);
        GtkAllocation box;
        gtk_widget_get_allocation(w->tabs_box, &box);
        int left = a.x - box.x;
        if (x >= left && x < left + a.width) target = index;
    }
    int current = g_list_index(w->tabs, t);
    if (target < 0 || target == current) return FALSE;
    w->tabs = g_list_remove(w->tabs, t);
    w->tabs = g_list_insert(w->tabs, t, target);
    gtk_box_reorder_child(GTK_BOX(w->tabs_box), t->button, target);
    win_save_session_soon();
    return FALSE;
}

Tab *win_add_tab(Win *w, const char *cwd, char **command) {
    Tab *t = g_new0(Tab, 1);
    t->win = w;
    t->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(t->page), "stillo-tab-page");
    t->button = gtk_event_box_new();
    gtk_widget_add_events(t->button, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_MOTION_MASK);
    gtk_style_context_add_class(gtk_widget_get_style_context(t->button), "stillo-tab");
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    t->dot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_halign(t->dot, GTK_ALIGN_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(t->dot), "busy-dot");
    gtk_widget_set_valign(t->dot, GTK_ALIGN_CENTER);
    gtk_widget_set_no_show_all(t->dot, TRUE);
    gtk_widget_set_tooltip_text(t->dot, "A program is running");
    t->label = gtk_label_new("Terminal");
    gtk_label_set_ellipsize(GTK_LABEL(t->label), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(t->label), 4);
    gtk_label_set_max_width_chars(GTK_LABEL(t->label), 30);
    gtk_widget_set_hexpand(t->label, TRUE);
    t->close = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
    gtk_button_set_relief(GTK_BUTTON(t->close), GTK_RELIEF_NONE);
    gtk_widget_set_focus_on_click(t->close, FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(t->close), "tab-close");
    gtk_widget_set_tooltip_text(t->close, "Close Tab");
    atk_object_set_name(gtk_widget_get_accessible(t->close), "Close tab");
    gtk_widget_set_valign(t->close, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(t->close), "stillo-tab-button", t->button);
    g_signal_connect(t->close, "clicked", G_CALLBACK(tab_close_clicked), w);
    gtk_box_pack_start(GTK_BOX(row), t->label, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row), t->close, FALSE, FALSE, 0);
    /* The busy dot sits opposite the close button, so the title stays centred. */
    GtkWidget *balance = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_size_request(balance, 18, -1);
    gtk_box_set_center_widget(GTK_BOX(balance), t->dot);
    gtk_box_pack_start(GTK_BOX(row), balance, FALSE, FALSE, 0);
    gtk_box_reorder_child(GTK_BOX(row), balance, 0);
    gtk_label_set_xalign(GTK_LABEL(t->label), 0.5);
    gtk_container_add(GTK_CONTAINER(t->button), row);
    g_signal_connect(t->button, "button-press-event", G_CALLBACK(tab_pressed), w);
    g_signal_connect(t->button, "motion-notify-event", G_CALLBACK(tab_motion), w);
    /* New tabs open beside the current one, as in Safari. */
    int at = w->current ? g_list_index(w->tabs, w->current) + 1 : (int)g_list_length(w->tabs);
    w->tabs = g_list_insert(w->tabs, t, at);
    gtk_box_pack_start(GTK_BOX(w->tabs_box), t->button, TRUE, TRUE, 0);
    gtk_box_reorder_child(GTK_BOX(w->tabs_box), t->button, at);
    gtk_widget_show_all(t->button);
    gtk_container_add(GTK_CONTAINER(w->stack), t->page);
    gtk_widget_show(t->page);
    if (cwd || command || !g_object_get_data(G_OBJECT(w->window), "stillo-empty-tab")) {
        Pane *p = pane_new(t, cwd, command);
        gtk_box_pack_start(GTK_BOX(t->page), p->frame, TRUE, TRUE, 0);
        t->active = p;
    }
    win_show_tab(w, t);
    win_save_session_soon();
    return t;
}

static void tab_free(Tab *t) {
    g_list_free(t->panes);
    g_free(t->custom_title);
    g_free(t->shown_title);
    g_free(t);
}

static void remove_tab(Win *w, Tab *t) {
    int index = g_list_index(w->tabs, t);
    w->tabs = g_list_remove(w->tabs, t);
    for (GList *l = t->panes; l; l = l->next) {
        Pane *p = l->data;
        if (!p->exited && p->pid > 0) kill(p->pid, SIGHUP);
        p->exited = TRUE;
    }
    gtk_widget_destroy(t->button);
    gtk_widget_destroy(t->page);
    if (w->current == t) w->current = NULL;
    tab_free(t);
    if (!w->tabs) {
        /* The last tab ended: the window goes too, and is not part of the session any more. */
        w->closing = TRUE;
        session_save();
        gtk_widget_destroy(GTK_WIDGET(w->window));
        return;
    }
    if (!w->current) win_show_tab(w, g_list_nth_data(w->tabs, index > 0 ? index - 1 : 0));
    else win_refresh(w);
    win_save_session_soon();
}

void win_tab_emptied(Tab *t) {
    remove_tab(t->win, t);
}

static GString *busy_list(GList *tabs) {
    GString *s = g_string_new(NULL);
    for (GList *l = tabs; l; l = l->next) {
        Tab *t = l->data;
        for (GList *m = t->panes; m; m = m->next) {
            Pane *p = m->data;
            if (!pane_busy(p)) continue;
            g_autofree char *where = pane_short_cwd(pane_cwd(p), 2);
            g_string_append_printf(s, "%s• %s in %s", s->len ? "\n" : "", p->job_args ? p->job_args : p->job, where);
        }
    }
    return s;
}

static gboolean confirm(Win *w, const char *title, GString *busy, const char *button) {
    if (!busy->len || !g_settings_get_boolean(term_prefs, "confirm-close")) return TRUE;
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(w->window), GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT,
                                               GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", title);
    g_autofree char *text = g_strdup_printf("These programs are still running and will be stopped:\n%s", busy->str);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", text);
    gtk_dialog_add_button(GTK_DIALOG(dialog), "Cancel", GTK_RESPONSE_CANCEL);
    GtkWidget *ok = gtk_dialog_add_button(GTK_DIALOG(dialog), button, GTK_RESPONSE_ACCEPT);
    gtk_style_context_add_class(gtk_widget_get_style_context(ok), "destructive-action");
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    return response == GTK_RESPONSE_ACCEPT;
}

/* Before a layout replaces the tabs: asks when programs are still running in them. */
gboolean win_confirm_replace(Win *w) {
    g_autoptr(GString) busy = busy_list(w->tabs);
    return confirm(w, "Replace the open tabs?", busy, "Replace");
}

void win_close_tab(Win *w, Tab *t, gboolean ask) {
    if (ask) {
        GList one = {t, NULL, NULL};
        g_autoptr(GString) busy = busy_list(&one);
        if (!confirm(w, "Close this tab?", busy, "Close Tab")) return;
    }
    remove_tab(w, t);
}

static int session_windows_open(void) {
    int n = 0;
    for (GList *l = windows; l; l = l->next) {
        Win *o = l->data;
        if (o->saves_session && !o->closing) n++;
    }
    return n;
}

void win_request_close(Win *w) {
    g_autoptr(GString) busy = busy_list(w->tabs);
    if (!confirm(w, g_list_length(w->tabs) > 1 ? "Close this window and its tabs?" : "Close this window?", busy,
                 "Close Window"))
        return;
    /* Closing the last window keeps its tabs for next time; closing one of several forgets it. */
    if (!(w->saves_session && session_windows_open() == 1)) w->closing = TRUE;
    session_save();
    w->closing = TRUE;
    gtk_widget_destroy(GTK_WIDGET(w->window));
}

static gboolean delete_event(GtkWidget *widget, GdkEvent *event, Win *w) {
    (void)widget; (void)event;
    win_request_close(w);
    return TRUE;
}

static void destroyed(GtkWidget *widget, Win *w) {
    (void)widget;
    windows = g_list_remove(windows, w);
    if (w->tick) g_source_remove(w->tick);
    if (w->leader_timeout) g_source_remove(w->leader_timeout);
    if (w->status_fit) g_source_remove(w->status_fit);
    for (GList *l = w->tabs; l; l = l->next) {
        Tab *t = l->data;
        for (GList *m = t->panes; m; m = m->next) {
            Pane *p = m->data;
            if (!p->exited && p->pid > 0) kill(p->pid, SIGHUP);
            p->exited = TRUE;
        }
        tab_free(t);
    }
    g_list_free(w->tabs);
    g_free(w);
}

/* ---- find ---- */

static void search_update(Win *w, gboolean backwards) {
    Pane *p = win_active_pane(w);
    if (!p) return;
    const char *text = gtk_entry_get_text(GTK_ENTRY(w->search_entry));
    if (!*text) {
        vte_terminal_search_set_regex(p->term, NULL, 0);
        gtk_label_set_text(GTK_LABEL(w->search_status), "");
        style(w->search_entry, "error", FALSE);
        return;
    }
    gboolean regex = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->search_regex));
    gboolean match_case = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->search_case));
    g_autofree char *pattern = regex ? g_strdup(text) : g_regex_escape_string(text, -1);
    guint32 flags = PCRE2_MULTILINE | PCRE2_UTF | (match_case ? 0 : PCRE2_CASELESS);
    g_autoptr(GError) error = NULL;
    VteRegex *re = vte_regex_new_for_search(pattern, -1, flags, &error);
    if (!re) {
        gtk_label_set_text(GTK_LABEL(w->search_status), "Invalid pattern");
        style(w->search_entry, "error", TRUE);
        return;
    }
    vte_terminal_search_set_regex(p->term, re, 0);
    vte_regex_unref(re);
    vte_terminal_search_set_wrap_around(p->term, TRUE);
    gboolean found = backwards ? vte_terminal_search_find_previous(p->term) : vte_terminal_search_find_next(p->term);
    gtk_label_set_text(GTK_LABEL(w->search_status), found ? "" : "Not found");
    style(w->search_entry, "error", !found);
}

static void search_changed(GtkSearchEntry *entry, Win *w) {
    (void)entry;
    search_update(w, TRUE);
}

static void search_option(GtkToggleButton *b, Win *w) {
    (void)b;
    search_update(w, TRUE);
}

static void search_prev(GtkButton *b, Win *w) { (void)b; search_update(w, TRUE); }
static void search_next(GtkButton *b, Win *w) { (void)b; search_update(w, FALSE); }

static void search_close(Win *w) {
    gtk_revealer_set_reveal_child(GTK_REVEALER(w->search_revealer), FALSE);
    Pane *p = win_active_pane(w);
    if (p) {
        vte_terminal_search_set_regex(p->term, NULL, 0);
        vte_terminal_unselect_all(p->term);
        gtk_widget_grab_focus(GTK_WIDGET(p->term));
    }
}

static gboolean search_key(GtkWidget *entry, GdkEventKey *event, Win *w) {
    (void)entry;
    if (event->keyval == GDK_KEY_Escape) {
        search_close(w);
        return TRUE;
    }
    if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
        search_update(w, (event->state & GDK_SHIFT_MASK) == 0);
        return TRUE;
    }
    return FALSE;
}

void win_open_search(Win *w) {
    gtk_revealer_set_reveal_child(GTK_REVEALER(w->search_revealer), TRUE);
    Pane *p = win_active_pane(w);
    if (p && vte_terminal_get_has_selection(p->term)) {
        g_autofree char *sel = vte_terminal_get_text_selected(p->term, VTE_FORMAT_TEXT);
        if (sel && !strchr(sel, '\n')) gtk_entry_set_text(GTK_ENTRY(w->search_entry), sel);
    }
    gtk_widget_grab_focus(w->search_entry);
    gtk_editable_select_region(GTK_EDITABLE(w->search_entry), 0, -1);
}

static GtkWidget *search_bar(Win *w) {
    w->search_revealer = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(w->search_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(w->search_revealer), 160);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "stillo-find-bar");
    w->search_entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(w->search_entry), "Find in terminal");
    gtk_entry_set_width_chars(GTK_ENTRY(w->search_entry), 28);
    atk_object_set_name(gtk_widget_get_accessible(w->search_entry), "Find in terminal");
    w->search_case = gtk_toggle_button_new_with_label("Aa");
    gtk_widget_set_tooltip_text(w->search_case, "Match case");
    atk_object_set_name(gtk_widget_get_accessible(w->search_case), "Match case");
    w->search_regex = gtk_toggle_button_new_with_label(".*");
    gtk_widget_set_tooltip_text(w->search_regex, "Regular expression");
    atk_object_set_name(gtk_widget_get_accessible(w->search_regex), "Regular expression");
    GtkWidget *nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(nav), "linked");
    GtkWidget *up = icon_button("go-up-symbolic", "Previous match (Shift+Enter)", "Previous match");
    GtkWidget *down = icon_button("go-down-symbolic", "Next match (Enter)", "Next match");
    gtk_box_pack_start(GTK_BOX(nav), up, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(nav), down, FALSE, FALSE, 0);
    w->search_status = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->search_status), "dim-label");
    GtkWidget *done = gtk_button_new_with_label("Done");
    gtk_style_context_add_class(gtk_widget_get_style_context(done), "flat");
    for (GtkWidget **b = (GtkWidget *[]){w->search_case, w->search_regex, NULL}; *b; b++) {
        gtk_style_context_add_class(gtk_widget_get_style_context(*b), "flat");
        gtk_widget_set_focus_on_click(*b, FALSE);
        g_signal_connect(*b, "toggled", G_CALLBACK(search_option), w);
    }
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(bar), spacer, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar), w->search_status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), w->search_entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), w->search_case, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), w->search_regex, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), nav, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), done, FALSE, FALSE, 0);
    g_signal_connect(w->search_entry, "search-changed", G_CALLBACK(search_changed), w);
    g_signal_connect(w->search_entry, "key-press-event", G_CALLBACK(search_key), w);
    g_signal_connect(up, "clicked", G_CALLBACK(search_prev), w);
    g_signal_connect(down, "clicked", G_CALLBACK(search_next), w);
    g_signal_connect_swapped(done, "clicked", G_CALLBACK(search_close), w);
    gtk_container_add(GTK_CONTAINER(w->search_revealer), bar);
    return w->search_revealer;
}

/* ---- actions ---- */

static void font_scale(double factor) {
    term_font_scale = factor ? CLAMP(term_font_scale * factor, 0.5, 4.0) : 1.0;
    for (GList *l = windows; l; l = l->next)
        for (GList *t = ((Win *)l->data)->tabs; t; t = t->next)
            for (GList *p = ((Tab *)t->data)->panes; p; p = p->next)
                vte_terminal_set_font_scale(((Pane *)p->data)->term, term_font_scale);
}

static void open_preferences(Win *w) {
    g_autoptr(GError) error = NULL;
    char *argv[] = {"stillo-settings", "--page", "terminal", NULL};
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &error)) {
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(w->window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO,
                                                   GTK_BUTTONS_CLOSE, "Terminal settings live in Stillo Settings");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
            "Stillo Settings could not be opened (%s). The options can also be changed with gsettings, under "
            "org.stillo.terminal.", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }
}

static void next_theme(void) {
    g_autofree char *id = g_settings_get_string(term_prefs, "theme");
    guint n = theme_count(), at = 0;
    for (guint i = 0; i < n; i++)
        if (g_str_equal(theme_at(i)->id, id)) at = i;
    g_settings_set_string(term_prefs, "theme", theme_at((at + 1) % n)->id);
}

gboolean win_run_action(Win *w, const char *id) {
    if (!id) return FALSE;
    Pane *p = win_active_pane(w);
    Tab *t = w->current;
#define IS(name) g_str_equal(id, name)
    if (IS("new-tab")) win_add_tab(w, p ? pane_cwd(p) : NULL, NULL);
    else if (IS("new-window")) {
        Win *n = win_new(!w->command_mode || w->saves_session);
        win_add_tab(n, p ? pane_cwd(p) : NULL, NULL);
        win_present(n);
    } else if (IS("close")) {
        if (!p) return TRUE;
        if (pane_busy(p)) {
            g_autoptr(GString) busy = g_string_new(NULL);
            g_autofree char *where = pane_short_cwd(pane_cwd(p), 2);
            g_string_append_printf(busy, "• %s in %s", p->job_args ? p->job_args : p->job, where);
            if (!confirm(w, "Close this pane?", busy, "Close")) return TRUE;
        }
        pane_close(p);
    } else if (IS("close-tab")) { if (t) win_close_tab(w, t, TRUE); }
    else if (IS("next-tab") || IS("prev-tab")) {
        int n = g_list_length(w->tabs), i = g_list_index(w->tabs, t) + (IS("next-tab") ? 1 : -1);
        win_show_tab(w, g_list_nth_data(w->tabs, (i % n + n) % n));
    } else if (IS("move-tab-left") || IS("move-tab-right")) {
        int i = g_list_index(w->tabs, t), j = i + (IS("move-tab-right") ? 1 : -1);
        if (j < 0 || j >= (int)g_list_length(w->tabs)) return TRUE;
        w->tabs = g_list_remove(w->tabs, t);
        w->tabs = g_list_insert(w->tabs, t, j);
        gtk_box_reorder_child(GTK_BOX(w->tabs_box), t->button, j);
        win_save_session_soon();
    } else if (g_str_has_prefix(id, "tab-")) {
        int n = atoi(id + 4);
        win_show_tab(w, n == 9 ? g_list_last(w->tabs)->data : g_list_nth_data(w->tabs, n - 1));
    } else if (IS("rename-tab")) { if (t) overlay_rename_tab(w, t); }
    else if (IS("split-right")) { if (p) pane_split(p, GTK_ORIENTATION_HORIZONTAL, NULL); }
    else if (IS("split-down")) { if (p) pane_split(p, GTK_ORIENTATION_VERTICAL, NULL); }
    else if (IS("pane-next")) { if (t) pane_focus_next(t, 1); }
    else if (IS("pane-left")) { if (t) pane_focus_direction(t, GTK_DIR_LEFT); }
    else if (IS("pane-right")) { if (t) pane_focus_direction(t, GTK_DIR_RIGHT); }
    else if (IS("pane-up")) { if (t) pane_focus_direction(t, GTK_DIR_UP); }
    else if (IS("pane-down")) { if (t) pane_focus_direction(t, GTK_DIR_DOWN); }
    else if (IS("zoom-pane")) { if (t) pane_toggle_zoom(t); win_refresh(w); }
    else if (IS("equalize")) { if (t) pane_equalize(t); }
    else if (IS("copy")) { if (p) pane_copy(p); }
    else if (IS("paste")) { if (p) pane_paste(p); }
    else if (IS("select-all")) { if (p) vte_terminal_select_all(p->term); }
    else if (IS("find")) win_open_search(w);
    else if (IS("find-next")) { win_open_search(w); search_update(w, FALSE); }
    else if (IS("find-prev")) { win_open_search(w); search_update(w, TRUE); }
    else if (IS("clear")) {
        if (p) {
            vte_terminal_reset(p->term, TRUE, TRUE);
            vte_terminal_feed_child(p->term, "\x0c", 1); /* Ctrl+L: the shell draws its prompt again */
        }
    } else if (IS("reset")) { if (p) vte_terminal_reset(p->term, TRUE, FALSE); }
    else if (IS("clipboard-history")) { if (desktop_prefs) fg_history_launch(GTK_WINDOW(w->window), desktop_prefs); }
    else if (IS("font-bigger")) font_scale(1.1);
    else if (IS("font-smaller")) font_scale(1 / 1.1);
    else if (IS("font-reset")) font_scale(0);
    else if (IS("fullscreen")) {
        GdkWindow *gw = gtk_widget_get_window(GTK_WIDGET(w->window));
        if (gw && (gdk_window_get_state(gw) & GDK_WINDOW_STATE_FULLSCREEN)) gtk_window_unfullscreen(GTK_WINDOW(w->window));
        else gtk_window_fullscreen(GTK_WINDOW(w->window));
    } else if (IS("toggle-status-bar"))
        g_settings_set_boolean(term_prefs, "status-bar", !g_settings_get_boolean(term_prefs, "status-bar"));
    else if (IS("next-theme")) next_theme();
    else if (IS("overview")) overlay_overview(w);
    else if (IS("layouts")) overlay_layouts(w, FALSE);
    else if (IS("save-layout")) overlay_layouts(w, TRUE);
    else if (IS("command-palette")) overlay_palette(w);
    else if (IS("shortcuts")) overlay_shortcuts(w);
    else if (IS("preferences")) open_preferences(w);
    else if (IS("quit")) {
        g_autoptr(GString) busy = g_string_new(NULL);
        for (GList *l = windows; l; l = l->next) {
            g_autoptr(GString) part = busy_list(((Win *)l->data)->tabs);
            if (part->len) g_string_append_printf(busy, "%s%s", busy->len ? "\n" : "", part->str);
        }
        if (!confirm(w, "Quit Terminal?", busy, "Quit")) return TRUE;
        session_save();
        GList *all = g_list_copy(windows);
        for (GList *l = all; l; l = l->next) {
            ((Win *)l->data)->closing = TRUE;
            gtk_widget_destroy(GTK_WIDGET(((Win *)l->data)->window));
        }
        g_list_free(all);
    } else return FALSE;
#undef IS
    return TRUE;
}

static void action_activated(GSimpleAction *action, GVariant *param, Win *w) {
    (void)param;
    win_run_action(w, g_action_get_name(G_ACTION(action)));
}

static void theme_state(GSimpleAction *action, GVariant *value, gpointer unused) {
    (void)unused;
    g_settings_set_string(term_prefs, "theme", g_variant_get_string(value, NULL));
    g_simple_action_set_state(action, value);
}

/* ---- keys ---- */

static gboolean leader_expired(gpointer data) {
    Win *w = data;
    w->leader_armed = FALSE;
    w->leader_timeout = 0;
    win_refresh_status(w);
    return G_SOURCE_REMOVE;
}

static void arm_leader(Win *w, gboolean on) {
    w->leader_armed = on;
    if (w->leader_timeout) g_source_remove(w->leader_timeout);
    w->leader_timeout = on ? g_timeout_add(2500, leader_expired, w) : 0;
    win_refresh_status(w);
}

static gboolean key_pressed(GtkWidget *widget, GdkEventKey *event, Win *w) {
    (void)widget;
    if (gdk_keyval_is_lower(event->keyval) == FALSE && event->is_modifier) return FALSE;
    if (event->is_modifier) return FALSE;
    if (w->popup) return overlay_key(w, event); /* the palette, overview or sheet; else the field gets the key */
    if (w->leader_armed) {
        if (event->keyval == GDK_KEY_Escape) {
            arm_leader(w, FALSE);
            return TRUE;
        }
        if (action_is_leader(event)) {
            /* Leader twice sends the key itself, so Ctrl+B still reaches tmux or the shell. */
            arm_leader(w, FALSE);
            Pane *p = win_active_pane(w);
            gunichar c = gdk_keyval_to_unicode(gdk_keyval_to_lower(event->keyval));
            if (p && (event->state & GDK_CONTROL_MASK) && c >= 'a' && c <= 'z') {
                char ctrl = (char)(c - 'a' + 1);
                vte_terminal_feed_child(p->term, &ctrl, 1);
            }
            return TRUE;
        }
        const char *id = action_for_leader_key(event);
        arm_leader(w, FALSE);
        if (id) win_run_action(w, id);
        return TRUE;
    }
    GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(w->window));
    gboolean in_terminal = focus && VTE_IS_TERMINAL(focus);
    if (in_terminal && action_is_leader(event)) {
        arm_leader(w, TRUE);
        return TRUE;
    }
    const char *id = action_for_key(event);
    if (!id) return FALSE;
    /* In a text field, the field keeps its own editing keys. */
    if (!in_terminal && (g_str_equal(id, "copy") || g_str_equal(id, "paste") || g_str_equal(id, "select-all")))
        return FALSE;
    return win_run_action(w, id);
}

/* ---- the window ---- */

static void history_changed(Win *w) {
    g_auto(GStrv) command = desktop_prefs ? fg_history_from_settings(desktop_prefs, NULL) : NULL;
    gtk_widget_set_visible(w->history_button, command != NULL);
}

static void prefs_changed(GSettings *settings, const char *key, gpointer unused) {
    (void)settings; (void)unused;
    for (GList *l = windows; l; l = l->next) {
        Win *w = l->data;
        if (g_str_equal(key, "theme")) {
            g_autofree char *id = g_settings_get_string(term_prefs, "theme");
            GAction *a = g_action_map_lookup_action(G_ACTION_MAP(g_object_get_data(G_OBJECT(w->window), "stillo-actions")), "set-theme");
            if (a) g_simple_action_set_state(G_SIMPLE_ACTION(a), g_variant_new_string(id));
        }
        win_apply_prefs(w);
    }
}

void win_apply_prefs(Win *w) {
    double opacity = g_settings_get_double(term_prefs, "opacity");
    style(GTK_WIDGET(w->window), "translucent", opacity < 0.999);
    const Theme *th = theme_current();
    style(GTK_WIDGET(w->window), "terminal-dark", theme_is_dark(th));
    for (GList *t = w->tabs; t; t = t->next)
        for (GList *p = ((Tab *)t->data)->panes; p; p = p->next) pane_apply_prefs(p->data);
    for (GList *t = w->tabs; t; t = t->next)
        if (((Tab *)t->data)->active) {
            Tab *tab = t->data;
            gboolean dim = g_settings_get_boolean(term_prefs, "dim-inactive-panes") && g_list_length(tab->panes) > 1;
            for (GList *p = tab->panes; p; p = p->next)
                style(((Pane *)p->data)->frame, "dim", dim && p->data != tab->active);
        }
    g_object_set_data(G_OBJECT(w->status_bar), "stillo-signature", NULL);
    history_changed(w);
    win_refresh(w);
}

static GMenuModel *main_menu(void) {
    GMenu *menu = g_menu_new();
    const char *sections[][8] = {
        {"new-tab", "new-window", NULL},
        {"split-right", "split-down", "zoom-pane", "equalize", NULL},
        {"find", "overview", "layouts", "save-layout", "command-palette", NULL},
        {"shortcuts", "preferences", NULL},
    };
    for (guint s = 0; s < G_N_ELEMENTS(sections); s++) {
        GMenu *section = g_menu_new();
        for (guint i = 0; sections[s][i]; i++) {
            const Action *a = action_find(sections[s][i]);
            g_autofree char *detailed = g_strconcat("term.", a->id, NULL);
            GMenuItem *item = g_menu_item_new(a->label, detailed);
            g_autofree char *accel = action_accel(a);
            if (accel && *accel) g_menu_item_set_attribute(item, "accel", "s", accel);
            g_menu_append_item(section, item);
            g_object_unref(item);
        }
        if (s == 2) {
            GMenu *themes = g_menu_new();
            for (guint i = 0; i < theme_count(); i++) {
                const Theme *th = theme_at(i);
                g_autofree char *detailed = g_strdup_printf("term.set-theme::%s", th->id);
                g_menu_append(themes, i == 0 ? "Stillo (follows Light or Dark)" : th->name, detailed);
            }
            g_menu_append_submenu(section, "Theme", G_MENU_MODEL(themes));
            g_object_unref(themes);
        }
        g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
        g_object_unref(section);
    }
    return G_MENU_MODEL(menu);
}

static void paste_clicked(GtkButton *b, Win *w) { (void)b; win_run_action(w, "paste"); }
static void history_clicked(GtkButton *b, Win *w) { (void)b; win_run_action(w, "clipboard-history"); }
static void add_clicked(GtkButton *b, Win *w) { (void)b; win_run_action(w, "new-tab"); }
static void find_clicked(GtkButton *b, Win *w) {
    (void)b;
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(w->search_revealer))) search_close(w);
    else win_open_search(w);
}

static gboolean focus_in(GtkWidget *widget, GdkEvent *event, Win *w) {
    (void)widget; (void)event;
    history_changed(w);
    if (w->current) {
        GtkStyleContext *c = gtk_widget_get_style_context(w->current->button);
        gtk_style_context_remove_class(c, "attention");
    }
    return FALSE;
}

static gboolean strip_scroll(GtkWidget *widget, GdkEventScroll *event, Win *w) {
    (void)widget;
    if (event->direction == GDK_SCROLL_UP || event->direction == GDK_SCROLL_LEFT) win_run_action(w, "prev-tab");
    else if (event->direction == GDK_SCROLL_DOWN || event->direction == GDK_SCROLL_RIGHT) win_run_action(w, "next-tab");
    return TRUE;
}

/* Double-clicking the free part of the strip opens a new tab, as in Safari and GNOME Terminal. */
static gboolean strip_pressed(GtkWidget *widget, GdkEventButton *event, Win *w) {
    (void)widget;
    if (event->type == GDK_2BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY &&
        !gtk_style_context_has_class(gtk_widget_get_style_context(w->strip), "single")) {
        win_run_action(w, "new-tab");
        return TRUE;
    }
    return FALSE;
}

Win *win_new(gboolean saves_session) {
    Win *w = g_new0(Win, 1);
    w->saves_session = saves_session;
    w->window = GTK_APPLICATION_WINDOW(gtk_application_window_new(term_app));
    GtkWindow *window = GTK_WINDOW(w->window);
    gtk_window_set_title(window, "Terminal");
    gtk_window_set_icon_name(window, "org.stillo.Terminal");
    gtk_window_set_default_size(window, 860, 540);
    gtk_style_context_add_class(gtk_widget_get_style_context(GTK_WIDGET(window)), "stillo-terminal");
    GdkScreen *screen = gtk_widget_get_screen(GTK_WIDGET(window));
    GdkVisual *visual = gdk_screen_get_rgba_visual(screen);
    if (visual && gdk_screen_is_composited(screen)) gtk_widget_set_visual(GTK_WIDGET(window), visual);

    /* Actions, for the menu, the palette and the keys. */
    GSimpleActionGroup *group = g_simple_action_group_new();
    guint count = 0;
    const Action *list = action_list(&count);
    for (guint i = 0; i < count; i++) {
        GSimpleAction *a = g_simple_action_new(list[i].id, NULL);
        g_signal_connect(a, "activate", G_CALLBACK(action_activated), w);
        g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(a));
        g_object_unref(a);
    }
    g_autofree char *theme_id = g_settings_get_string(term_prefs, "theme");
    GSimpleAction *theme = g_simple_action_new_stateful("set-theme", G_VARIANT_TYPE_STRING, g_variant_new_string(theme_id));
    g_signal_connect(theme, "change-state", G_CALLBACK(theme_state), NULL);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(theme));
    g_object_unref(theme);
    gtk_widget_insert_action_group(GTK_WIDGET(window), "term", G_ACTION_GROUP(group));
    g_object_set_data_full(G_OBJECT(window), "stillo-actions", group, g_object_unref);

    /* Title bar: tabs in the middle, a few tools on the right, then the window controls. */
    w->header = gtk_header_bar_new();
    gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(w->header), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->header), "stillo-terminal-bar");
    w->strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->strip), "stillo-tab-strip");
    gtk_widget_set_hexpand(w->strip, TRUE);
    w->tabs_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_set_homogeneous(GTK_BOX(w->tabs_box), TRUE);
    gtk_widget_set_hexpand(w->tabs_box, TRUE);
    GtkWidget *events = gtk_event_box_new();
    gtk_widget_add_events(events, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_BUTTON_PRESS_MASK);
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(events), FALSE);
    gtk_container_add(GTK_CONTAINER(events), w->tabs_box);
    gtk_widget_set_hexpand(events, TRUE);
    g_signal_connect(events, "scroll-event", G_CALLBACK(strip_scroll), w);
    g_signal_connect(events, "button-press-event", G_CALLBACK(strip_pressed), w);
    w->add_tab = icon_button("list-add-symbolic", "New Tab (Ctrl+Shift+T)", "New tab");
    gtk_style_context_add_class(gtk_widget_get_style_context(w->add_tab), "add-tab");
    g_signal_connect(w->add_tab, "clicked", G_CALLBACK(add_clicked), w);
    gtk_box_pack_start(GTK_BOX(w->strip), events, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(w->strip), w->add_tab, FALSE, FALSE, 0);
    gtk_header_bar_set_custom_title(GTK_HEADER_BAR(w->header), w->strip);

    GtkWidget *menu = gtk_menu_button_new();
    gtk_button_set_image(GTK_BUTTON(menu), gtk_image_new_from_icon_name("open-menu-symbolic", GTK_ICON_SIZE_BUTTON));
    gtk_widget_set_tooltip_text(menu, "Terminal menu");
    atk_object_set_name(gtk_widget_get_accessible(menu), "Terminal menu");
    gtk_widget_set_focus_on_click(menu, FALSE);
    gtk_widget_set_valign(menu, GTK_ALIGN_CENTER);
    g_autoptr(GMenuModel) model = main_menu();
    gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu), model);
    gtk_menu_button_set_use_popover(GTK_MENU_BUTTON(menu), TRUE);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(w->header), menu);
    GtkWidget *tools = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(tools), "bar-tools");
    gtk_box_set_spacing(GTK_BOX(tools), 2);
    GtkWidget *find = icon_button("edit-find-symbolic", "Find (Ctrl+Shift+F)", "Find");
    GtkWidget *paste = icon_button("edit-paste-symbolic", "Paste (Ctrl+Shift+V)", "Paste");
    w->history_button = icon_button("document-open-recent-symbolic", "Clipboard history", "Clipboard history");
    gtk_widget_set_no_show_all(w->history_button, TRUE);
    g_signal_connect(find, "clicked", G_CALLBACK(find_clicked), w);
    g_signal_connect(paste, "clicked", G_CALLBACK(paste_clicked), w);
    g_signal_connect(w->history_button, "clicked", G_CALLBACK(history_clicked), w);
    for (GtkWidget **b = (GtkWidget *[]){menu, find, paste, w->history_button, NULL}; *b; b++)
        gtk_style_context_add_class(gtk_widget_get_style_context(*b), "bar-tool");
    gtk_box_pack_start(GTK_BOX(tools), find, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tools), paste, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tools), w->history_button, FALSE, FALSE, 0);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(w->header), tools);
    gtk_window_set_titlebar(window, w->header);

    /* Body: the find bar, the tabs (with room for the palette and overview on top), the status bar. */
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(body), search_bar(w), FALSE, FALSE, 0);
    w->overlay = gtk_overlay_new();
    w->stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(w->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(w->stack), 110);
    gtk_container_add(GTK_CONTAINER(w->overlay), w->stack);
    gtk_box_pack_start(GTK_BOX(body), w->overlay, TRUE, TRUE, 0);
    w->status_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(w->status_bar), "stillo-status-bar");
    w->status_left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    w->status_right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_pack_start(GTK_BOX(w->status_bar), w->status_left, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(w->status_bar), w->status_right, FALSE, FALSE, 0);
    gtk_widget_set_no_show_all(w->status_bar, TRUE);
    g_signal_connect(w->status_bar, "size-allocate", G_CALLBACK(status_resized), w);
    gtk_widget_show(w->status_left);
    gtk_widget_show(w->status_right);
    gtk_box_pack_end(GTK_BOX(body), w->status_bar, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(window), body);

    g_signal_connect(window, "key-press-event", G_CALLBACK(key_pressed), w);
    g_signal_connect(window, "delete-event", G_CALLBACK(delete_event), w);
    g_signal_connect(window, "destroy", G_CALLBACK(destroyed), w);
    g_signal_connect(window, "focus-in-event", G_CALLBACK(focus_in), w);
    static gboolean watching;
    if (!watching) {
        watching = TRUE;
        g_signal_connect(term_prefs, "changed", G_CALLBACK(prefs_changed), NULL);
        if (interface_prefs) {
            g_signal_connect(interface_prefs, "changed::color-scheme", G_CALLBACK(prefs_changed), NULL);
            g_signal_connect(interface_prefs, "changed::monospace-font-name", G_CALLBACK(prefs_changed), NULL);
        }
        if (desktop_prefs) {
            g_signal_connect(desktop_prefs, "changed::clipboard-history-provider", G_CALLBACK(prefs_changed), NULL);
            g_signal_connect(desktop_prefs, "changed::clipboard-history-command", G_CALLBACK(prefs_changed), NULL);
        }
    }
    windows = g_list_append(windows, w);
    gtk_widget_show_all(body);
    gtk_widget_show_all(w->header);
    win_apply_prefs(w);
    w->tick = g_timeout_add_seconds(1, tick, w);
    return w;
}

void win_present(Win *w) {
    gtk_widget_show(GTK_WIDGET(w->window));
    gtk_window_present(GTK_WINDOW(w->window));
    if (w->current && w->current->active) gtk_widget_grab_focus(GTK_WIDGET(w->current->active->term));
}
