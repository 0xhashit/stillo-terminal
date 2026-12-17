#define _GNU_SOURCE
#include "terminal.h"
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* PCRE2 flags, which VTE's regex API takes; defined here so that the terminal does not link PCRE2 itself. */
#define PCRE2_CASELESS 0x00000008u
#define PCRE2_MULTILINE 0x00000400u
#define PCRE2_UTF 0x00080000u

static const char url_pattern[] =
    "(?:https?|ftp|file)://[^\\s<>\"'`(){}\\[\\]]+[^\\s<>\"'`(){}\\[\\].,;:!?]"
    "|(?:www\\.)[A-Za-z0-9-]+\\.[A-Za-z0-9.-]+[^\\s<>\"'`(){}\\[\\].,;:!?]*";

static void style(GtkWidget *w, const char *klass, gboolean on) {
    GtkStyleContext *c = gtk_widget_get_style_context(w);
    if (on) gtk_style_context_add_class(c, klass);
    else gtk_style_context_remove_class(c, klass);
}

GtkWidget *tab_root_child(Tab *t) {
    GList *kids = gtk_container_get_children(GTK_CONTAINER(t->page));
    GtkWidget *root = kids ? kids->data : NULL;
    g_list_free(kids);
    return root;
}

/* ---- information about what runs in the pane ---- */

static char *read_link(const char *path) {
    char buf[4096];
    ssize_t n = readlink(path, buf, sizeof buf - 1);
    if (n <= 0) return NULL;
    buf[n] = 0;
    return g_strdup(buf);
}

static char *proc_file(int pid, const char *name, gsize *len) {
    g_autofree char *path = g_strdup_printf("/proc/%d/%s", pid, name);
    char *data = NULL;
    if (!g_file_get_contents(path, &data, len, NULL)) return NULL;
    return data;
}

const char *pane_cwd(Pane *p) {
    return p->cwd ? p->cwd : g_get_home_dir();
}

char *pane_short_cwd(const char *cwd, int keep) {
    if (!cwd) return g_strdup("~");
    const char *home = g_get_home_dir();
    g_autofree char *path = NULL;
    if (home && g_str_has_prefix(cwd, home) && (cwd[strlen(home)] == '/' || cwd[strlen(home)] == 0))
        path = g_strconcat("~", cwd + strlen(home), NULL);
    else path = g_strdup(cwd);
    if (keep <= 0) return g_steal_pointer(&path);
    g_auto(GStrv) parts = g_strsplit(path, "/", -1);
    guint n = g_strv_length(parts);
    guint real = 0;
    for (guint i = 0; i < n; i++) if (*parts[i]) real++;
    if (real <= (guint)keep + 1) return g_steal_pointer(&path);
    GString *out = g_string_new("…");
    guint skip = real - keep, seen = 0;
    for (guint i = 0; i < n; i++) {
        if (!*parts[i]) continue;
        if (seen++ < skip) continue;
        g_string_append_c(out, '/');
        g_string_append(out, parts[i]);
    }
    return g_string_free(out, FALSE);
}

/* The branch of the repository holding cwd, read from .git/HEAD without running git. */
static char *git_head(const char *cwd, char **gitdir_out) {
    g_autofree char *dir = g_strdup(cwd);
    while (dir && *dir) {
        g_autofree char *dotgit = g_build_filename(dir, ".git", NULL);
        g_autofree char *gitdir = NULL;
        if (g_file_test(dotgit, G_FILE_TEST_IS_DIR)) gitdir = g_strdup(dotgit);
        else if (g_file_test(dotgit, G_FILE_TEST_IS_REGULAR)) {
            g_autofree char *text = NULL;
            if (g_file_get_contents(dotgit, &text, NULL, NULL) && g_str_has_prefix(text, "gitdir:")) {
                g_strstrip(text);
                const char *target = g_strstrip(text + 7);
                gitdir = g_path_is_absolute(target) ? g_strdup(target) : g_build_filename(dir, target, NULL);
            }
        }
        if (gitdir) {
            g_autofree char *head_path = g_build_filename(gitdir, "HEAD", NULL);
            g_autofree char *head = NULL;
            if (!g_file_get_contents(head_path, &head, NULL, NULL)) return NULL;
            g_strstrip(head);
            if (gitdir_out) *gitdir_out = g_strdup(dir);
            if (g_str_has_prefix(head, "ref: refs/heads/")) return g_strdup(head + 16);
            if (g_str_has_prefix(head, "ref: ")) return g_strdup(head + 5);
            return g_strndup(head, 7);
        }
        if (g_str_equal(dir, "/")) break;
        char *parent = g_path_get_dirname(dir);
        g_free(dir);
        dir = parent;
    }
    return NULL;
}

static void git_status_done(GObject *source, GAsyncResult *res, gpointer data) {
    GWeakRef *ref = data;
    GtkWidget *frame = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    g_autofree char *out = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, &out, NULL, NULL);
    if (!frame) return;
    Pane *p = g_object_get_data(G_OBJECT(frame), "stillo-pane");
    if (p && ok) {
        gboolean dirty = out && *out;
        if (dirty != p->git_dirty) {
            p->git_dirty = dirty;
            win_refresh_status(p->tab->win);
        }
    }
    g_object_unref(frame);
}

static void git_status(Pane *p, const char *top) {
    g_autoptr(GError) error = NULL;
    GSubprocess *proc = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error,
                                         "git", "-C", top, "--no-optional-locks", "status", "--porcelain",
                                         "--untracked-files=no", NULL);
    if (!proc) return;
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, p->frame);
    g_subprocess_communicate_utf8_async(proc, NULL, NULL, git_status_done, ref);
    g_object_unref(proc);
}

void pane_update_info(Pane *p) {
    if (!p->pid || p->exited) return;
    g_autofree char *cwd_link = g_strdup_printf("/proc/%d/cwd", p->pid);
    char *cwd = read_link(cwd_link);
    /* OSC 7 from the shell (vte.sh) is more precise than /proc when it is set, for example over ssh it isn't. */
    if (cwd) {
        g_free(p->cwd);
        p->cwd = cwd;
    }
    VtePty *pty = vte_terminal_get_pty(p->term);
    int pgrp = pty ? tcgetpgrp(vte_pty_get_fd(pty)) : -1;
    char *job = NULL, *args = NULL;
    if (pgrp > 0 && pgrp != p->pid) {
        job = proc_file(pgrp, "comm", NULL);
        if (job) g_strstrip(job);
        gsize len = 0;
        char *cmdline = proc_file(pgrp, "cmdline", &len);
        if (cmdline && len) {
            for (gsize i = 0; i + 1 < len; i++) if (!cmdline[i]) cmdline[i] = ' ';
            args = g_strstrip(cmdline);
        } else g_free(cmdline);
    }
    gboolean was_busy = p->job != NULL;
    if (g_strcmp0(job, p->job) != 0) {
        gint64 now = g_get_monotonic_time();
        if (was_busy && !job) {
            /* A long command finished while the user looked elsewhere. */
            double seconds = (now - p->job_since) / 1e6;
            GtkWindow *window = GTK_WINDOW(p->tab->win->window);
            gboolean away = !gtk_window_is_active(window) || p->tab->win->current != p->tab;
            if (away && seconds >= 10 && g_settings_get_boolean(term_prefs, "notify-long-commands")) {
                g_autofree char *title = g_strdup_printf("%s finished", p->job);
                g_autofree char *where = pane_short_cwd(pane_cwd(p), 2);
                g_autofree char *body = g_strdup_printf("After %.0f seconds in %s", seconds, where);
                win_notify(p->tab->win, "command", title, body);
                style(p->tab->button, "attention", TRUE);
            }
        }
        p->job_since = now;
        g_free(p->job);
        p->job = job;
    } else g_free(job);
    g_free(p->job_args);
    p->job_args = args;
    /* The git branch, read again when the folder changes and every few seconds. */
    gint64 now = g_get_monotonic_time();
    if (g_strcmp0(p->git_for, p->cwd) != 0 || now - p->git_read > 3 * G_USEC_PER_SEC) {
        g_autofree char *top = NULL;
        g_free(p->git_branch);
        p->git_branch = p->cwd ? git_head(p->cwd, &top) : NULL;
        if (g_strcmp0(p->git_for, p->cwd) != 0) p->git_dirty = FALSE;
        g_free(p->git_for);
        p->git_for = g_strdup(p->cwd);
        p->git_read = now;
        if (p->git_branch && top && p == p->tab->active) git_status(p, top);
    }
}

gboolean pane_busy(Pane *p) {
    return p->job != NULL;
}

char *pane_title(Pane *p) {
    if (p->job) {
        if (g_str_equal(p->job, "ssh") && p->job_args) {
            g_auto(GStrv) words = g_strsplit(p->job_args, " ", -1);
            const char *host = NULL;
            for (guint i = 1; words[i]; i++)
                if (words[i][0] != '-' && (i == 1 || words[i - 1][0] != '-' || strlen(words[i - 1]) > 2)) {
                    host = words[i];
                    break;
                }
            if (host) return g_strdup_printf("ssh %s", host);
        }
        return g_strdup(p->job);
    }
#if VTE_CHECK_VERSION(0, 78, 0)
    const char *title = vte_terminal_get_termprop_string(p->term, VTE_TERMPROP_XTERM_TITLE, NULL);
#else
    const char *title = vte_terminal_get_window_title(p->term);
#endif
    /* Shells often set "user@host:path" or the path itself; the folder name reads better in a tab. */
    if (title && *title && !strchr(title, '@') && !strchr(title, '/') && !g_str_has_prefix(title, "~"))
        return g_strdup(title);
    g_autofree char *cwd = pane_short_cwd(pane_cwd(p), 0);
    if (g_str_equal(cwd, "~") || g_str_equal(cwd, "/")) return g_steal_pointer(&cwd);
    return g_path_get_basename(cwd);
}

/* ---- the terminal widget ---- */

static void apply_font(Pane *p) {
    g_autofree char *name = g_settings_get_string(term_prefs, "font");
    if (!*name && interface_prefs) {
        g_free(name);
        name = g_settings_get_string(interface_prefs, "monospace-font-name");
    }
    PangoFontDescription *font = pango_font_description_from_string(name && *name ? name : "Monospace 11");
    vte_terminal_set_font(p->term, font);
    pango_font_description_free(font);
    vte_terminal_set_font_scale(p->term, term_font_scale);
}

/* The pane's own background is the theme's, so that the terminal's padding and any rows left over at the
 * bottom match the text area. */
static void pane_background(Pane *p, const Theme *th, double opacity) {
    GtkCssProvider *css = g_object_get_data(G_OBJECT(p->frame), "stillo-css");
    if (!css) {
        css = gtk_css_provider_new();
        g_object_set_data_full(G_OBJECT(p->frame), "stillo-css", css, g_object_unref);
        GtkWidget *widgets[] = {p->frame, gtk_widget_get_parent(gtk_widget_get_parent(GTK_WIDGET(p->term))),
                                gtk_widget_get_parent(GTK_WIDGET(p->term)), GTK_WIDGET(p->term)};
        for (guint i = 0; i < G_N_ELEMENTS(widgets); i++)
            if (widgets[i])
                gtk_style_context_add_provider(gtk_widget_get_style_context(widgets[i]), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }
    GdkRGBA bg;
    gdk_rgba_parse(&bg, th->bg);
    /* CSS needs a dot whatever the locale (German writes 0,850). */
    char alpha[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(alpha, sizeof alpha, "%.3f", opacity);
    g_autofree char *text = g_strdup_printf("* { background-color: rgba(%d,%d,%d,%s); background-image: none; }",
                                            (int)(bg.red * 255), (int)(bg.green * 255), (int)(bg.blue * 255), alpha);
    gtk_css_provider_load_from_data(css, text, -1, NULL);
}

void pane_apply_prefs(Pane *p) {
    double opacity = g_settings_get_double(term_prefs, "opacity");
    theme_apply(p->term, theme_current(), opacity);
    pane_background(p, theme_current(), opacity);
    apply_font(p);
    g_autofree char *shape = g_settings_get_string(term_prefs, "cursor-shape");
    vte_terminal_set_cursor_shape(p->term, g_str_equal(shape, "ibeam")       ? VTE_CURSOR_SHAPE_IBEAM
                                           : g_str_equal(shape, "underline") ? VTE_CURSOR_SHAPE_UNDERLINE
                                                                             : VTE_CURSOR_SHAPE_BLOCK);
    vte_terminal_set_cursor_blink_mode(p->term, g_settings_get_boolean(term_prefs, "cursor-blink")
                                                    ? VTE_CURSOR_BLINK_ON : VTE_CURSOR_BLINK_OFF);
    vte_terminal_set_scrollback_lines(p->term, g_settings_get_int(term_prefs, "scrollback"));
    vte_terminal_set_audible_bell(p->term, g_settings_get_boolean(term_prefs, "audible-bell"));
    vte_terminal_set_bold_is_bright(p->term, g_settings_get_boolean(term_prefs, "bold-is-bright"));
}

void pane_copy(Pane *p) {
    if (!vte_terminal_get_has_selection(p->term)) return;
    if (!g_settings_get_boolean(term_prefs, "trim-copy")) {
        vte_terminal_copy_clipboard_format(p->term, VTE_FORMAT_TEXT);
        return;
    }
    /* Copy without the spaces that pad the ends of terminal lines (traa.sh's copy-enhancements). */
    g_autofree char *text = vte_terminal_get_text_selected(p->term, VTE_FORMAT_TEXT);
    if (!text) return;
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    for (guint i = 0; lines[i]; i++) g_strchomp(lines[i]);
    g_autofree char *clean = g_strjoinv("\n", lines);
    gtk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(p->term), GDK_SELECTION_CLIPBOARD), clean, -1);
}

void pane_paste(Pane *p) {
    vte_terminal_paste_clipboard(p->term);
}

static void set_active_classes(Tab *t) {
    gboolean split = g_list_length(t->panes) > 1;
    style(t->page, "split", split);
    for (GList *l = t->panes; l; l = l->next) {
        Pane *q = l->data;
        style(q->frame, "active", q == t->active);
        style(q->frame, "dim", split && q != t->active && g_settings_get_boolean(term_prefs, "dim-inactive-panes"));
    }
}

void pane_focus(Pane *p) {
    Tab *t = p->tab;
    t->active = p;
    set_active_classes(t);
    if (t->win->current == t) gtk_widget_grab_focus(GTK_WIDGET(p->term));
    pane_update_info(p);
    win_refresh(t->win);
}

static gboolean focused(GtkWidget *widget, GdkEventFocus *event, Pane *p) {
    (void)widget; (void)event;
    if (p->tab->active != p) {
        p->tab->active = p;
        set_active_classes(p->tab);
        pane_update_info(p);
        win_refresh(p->tab->win);
    }
    return FALSE;
}

static void bell(VteTerminal *term, Pane *p) {
    (void)term;
    Win *w = p->tab->win;
    gboolean away = !gtk_window_is_active(GTK_WINDOW(w->window)) || w->current != p->tab;
    if (!away) return;
    style(p->tab->button, "attention", TRUE);
    gint64 now = g_get_monotonic_time();
    if (g_settings_get_boolean(term_prefs, "bell-notification") && now - p->last_bell > 15 * G_USEC_PER_SEC) {
        p->last_bell = now;
        g_autofree char *title = pane_title(p);
        g_autofree char *body = g_strdup_printf("Bell in “%s”", title);
        win_notify(w, "bell", "Terminal", body);
    }
}

#if VTE_CHECK_VERSION(0, 78, 0)
static void title_changed(VteTerminal *term, const char *prop, Pane *p) {
    (void)term; (void)prop;
#else
static void title_changed(VteTerminal *term, Pane *p) {
    (void)term;
#endif
    win_refresh(p->tab->win);
}

static void selection_changed(VteTerminal *term, Pane *p) {
    if (g_settings_get_boolean(term_prefs, "copy-on-select") && vte_terminal_get_has_selection(term)) pane_copy(p);
}

/* "120 × 34", shown in the corner for a moment while the pane changes size. */
static gboolean hide_badge(gpointer data) {
    Pane *p = data;
    gtk_widget_hide(p->size_badge);
    p->size_badge_timeout = 0;
    return G_SOURCE_REMOVE;
}

static void resized(GtkWidget *widget, GdkRectangle *alloc, Pane *p) {
    (void)widget; (void)alloc;
    long cols = vte_terminal_get_column_count(p->term), rows = vte_terminal_get_row_count(p->term);
    long last = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(p->frame), "stillo-size"));
    long now = cols * 10000 + rows;
    if (now == last) return;
    g_object_set_data(G_OBJECT(p->frame), "stillo-size", GINT_TO_POINTER((int)now));
    if (!last || !gtk_widget_get_mapped(p->frame)) return;
    g_autofree char *text = g_strdup_printf("%ld × %ld", cols, rows);
    gtk_label_set_text(GTK_LABEL(p->size_badge), text);
    gtk_widget_show(p->size_badge);
    if (p->size_badge_timeout) g_source_remove(p->size_badge_timeout);
    p->size_badge_timeout = g_timeout_add(900, hide_badge, p);
    win_save_session_soon();
}

/* The pane closes from an idle callback, not inside the terminal's own signal. */
static gboolean close_later(gpointer data) {
    Pane *p = g_object_get_data(G_OBJECT(data), "stillo-pane");
    if (p && g_list_find(p->tab->panes, p)) pane_close(p);
    g_object_unref(data);
    return G_SOURCE_REMOVE;
}

static void finished(VteTerminal *term, int status, Pane *p) {
    (void)term;
    if (p->exited) return;
    p->exited = TRUE;
    Win *w = p->tab->win;
    if (w->command_mode && g_list_length(w->tabs) == 1 && g_list_length(p->tab->panes) == 1)
        term_exit_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    g_idle_add(close_later, g_object_ref(p->frame));
}

static void spawned(VteTerminal *terminal, GPid pid, GError *error, gpointer data) {
    GWeakRef *ref = data;
    GtkWidget *frame = g_weak_ref_get(ref);
    g_weak_ref_clear(ref);
    g_free(ref);
    if (!frame) return;
    Pane *p = g_object_get_data(G_OBJECT(frame), "stillo-pane");
    g_object_unref(frame);
    if (!p || !terminal) return;
    if (error) {
        GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(p->tab->win->window), GTK_DIALOG_DESTROY_WITH_PARENT,
                                                   GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "Could not start the command");
        gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", error->message);
        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
        if (p->tab->win->command_mode) term_exit_status = 1;
        p->exited = TRUE;
        pane_close(p);
        return;
    }
    p->pid = pid;
    pane_update_info(p);
    win_refresh(p->tab->win);
}

/* ---- the pane's menu ---- */

static void menu_item(GtkWidget *menu, const char *label, const char *action, Pane *p, gboolean sensitive) {
    GtkWidget *item = gtk_menu_item_new_with_mnemonic(label);
    const Action *a = action ? action_find(action) : NULL;
    g_autofree char *accel = a ? action_accel(a) : NULL;
    if (accel && *accel) {
        guint key = 0;
        GdkModifierType mods = 0;
        gtk_accelerator_parse(accel, &key, &mods);
        GtkWidget *child = gtk_bin_get_child(GTK_BIN(item));
        if (GTK_IS_ACCEL_LABEL(child) && key) gtk_accel_label_set_accel(GTK_ACCEL_LABEL(child), key, mods);
    }
    gtk_widget_set_sensitive(item, sensitive);
    g_object_set_data_full(G_OBJECT(item), "stillo-action", g_strdup(action), g_free);
    g_object_set_data(G_OBJECT(item), "stillo-win", p->tab->win);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), item);
}

static void run_menu_action(GtkMenuItem *item, gpointer unused) {
    (void)unused;
    win_run_action(g_object_get_data(G_OBJECT(item), "stillo-win"), g_object_get_data(G_OBJECT(item), "stillo-action"));
}

static void open_uri(GtkMenuItem *item, Pane *p) {
    const char *uri = g_object_get_data(G_OBJECT(item), "stillo-uri");
    g_autofree char *full = strstr(uri, "://") ? g_strdup(uri) : g_strconcat("https://", uri, NULL);
    gtk_show_uri_on_window(GTK_WINDOW(p->tab->win->window), full, GDK_CURRENT_TIME, NULL);
}

static void copy_uri(GtkMenuItem *item, Pane *p) {
    gtk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(p->term), GDK_SELECTION_CLIPBOARD),
                           g_object_get_data(G_OBJECT(item), "stillo-uri"), -1);
}

static void direct_paste(GtkCheckMenuItem *item, gpointer data) {
    (void)data;
    if (desktop_prefs)
        g_settings_set_boolean(desktop_prefs, "terminal-right-click-paste", gtk_check_menu_item_get_active(item));
}

static char *uri_at(Pane *p, GdkEvent *event) {
    char *uri = vte_terminal_hyperlink_check_event(p->term, event);
    if (uri) return uri;
    int tag = -1;
    return vte_terminal_match_check_event(p->term, event, &tag);
}

static void show_menu(Pane *p, GdkEvent *event) {
    GtkWidget *menu = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "stillo-terminal-menu");
    g_autofree char *uri = event ? uri_at(p, event) : NULL;
    if (uri) {
        GtkWidget *open = gtk_menu_item_new_with_mnemonic("_Open Link");
        GtkWidget *copy = gtk_menu_item_new_with_mnemonic("Copy _Link");
        g_object_set_data_full(G_OBJECT(open), "stillo-uri", g_strdup(uri), g_free);
        g_object_set_data_full(G_OBJECT(copy), "stillo-uri", g_strdup(uri), g_free);
        g_signal_connect(open, "activate", G_CALLBACK(open_uri), p);
        g_signal_connect(copy, "activate", G_CALLBACK(copy_uri), p);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), open);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), copy);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    menu_item(menu, "_Copy", "copy", p, vte_terminal_get_has_selection(p->term));
    menu_item(menu, "_Paste", "paste", p, TRUE);
    g_auto(GStrv) history = desktop_prefs ? fg_history_from_settings(desktop_prefs, NULL) : NULL;
    if (history) menu_item(menu, "Clipboard _History", "clipboard-history", p, TRUE);
    menu_item(menu, "Select _All", "select-all", p, TRUE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_item(menu, "Split _Right", "split-right", p, TRUE);
    menu_item(menu, "Split _Down", "split-down", p, TRUE);
    gboolean split = g_list_length(p->tab->panes) > 1;
    menu_item(menu, p->tab->zoomed ? "Show All _Panes" : "_Zoom Pane", "zoom-pane", p, split);
    menu_item(menu, "Close Pa_ne", "close", p, TRUE);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    menu_item(menu, "_Find…", "find", p, TRUE);
    menu_item(menu, "Clear Scroll_back", "clear", p, TRUE);
    GList *items = gtk_container_get_children(GTK_CONTAINER(menu));
    for (GList *l = items; l; l = l->next)
        if (g_object_get_data(l->data, "stillo-action"))
            g_signal_connect(l->data, "activate", G_CALLBACK(run_menu_action), NULL);
    g_list_free(items);
    if (desktop_prefs) {
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
        GtkWidget *mode = gtk_check_menu_item_new_with_label("Paste on Right-Click");
        gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mode),
                                       g_settings_get_boolean(desktop_prefs, "terminal-right-click-paste"));
        g_signal_connect(mode, "toggled", G_CALLBACK(direct_paste), NULL);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mode);
    }
    gtk_menu_attach_to_widget(GTK_MENU(menu), GTK_WIDGET(p->term), NULL);
    g_signal_connect_swapped(menu, "selection-done", G_CALLBACK(gtk_widget_destroy), menu);
    gtk_widget_show_all(menu);
    if (event) gtk_menu_popup_at_pointer(GTK_MENU(menu), event);
    else gtk_menu_popup_at_widget(GTK_MENU(menu), GTK_WIDGET(p->term), GDK_GRAVITY_CENTER, GDK_GRAVITY_NORTH_WEST, NULL);
}

static gboolean clicked(GtkWidget *widget, GdkEventButton *event, Pane *p) {
    (void)widget;
    if (event->type != GDK_BUTTON_PRESS) return FALSE;
    if (event->button == GDK_BUTTON_PRIMARY && (event->state & GDK_CONTROL_MASK)) {
        g_autofree char *uri = uri_at(p, (GdkEvent *)event);
        if (uri) {
            g_autofree char *full = strstr(uri, "://") ? g_strdup(uri) : g_strconcat("https://", uri, NULL);
            gtk_show_uri_on_window(GTK_WINDOW(p->tab->win->window), full, event->time, NULL);
            return TRUE;
        }
    }
    if (event->button != GDK_BUTTON_SECONDARY) return FALSE;
    gtk_widget_grab_focus(GTK_WIDGET(p->term));
    if (desktop_prefs && g_settings_get_boolean(desktop_prefs, "terminal-right-click-paste") &&
        !(event->state & GDK_SHIFT_MASK))
        pane_paste(p);
    else show_menu(p, (GdkEvent *)event);
    return TRUE;
}

static gboolean menu_key(GtkWidget *widget, Pane *p) {
    (void)widget;
    show_menu(p, NULL);
    return TRUE;
}

static void pane_free(gpointer data) {
    Pane *p = data;
    if (p->size_badge_timeout) g_source_remove(p->size_badge_timeout);
    g_free(p->cwd);
    g_free(p->job);
    g_free(p->job_args);
    g_free(p->git_branch);
    g_free(p->git_for);
    g_free(p);
}

static void spawn(Pane *p) {
    if (g_object_get_data(G_OBJECT(p->frame), "stillo-spawned") || p->exited) return;
    g_object_set_data(G_OBJECT(p->frame), "stillo-spawned", GINT_TO_POINTER(1));
    char **argv = g_object_get_data(G_OBJECT(p->frame), "stillo-argv");
    const char *dir = g_object_get_data(G_OBJECT(p->frame), "stillo-dir");
    g_auto(GStrv) env = g_get_environ();
    env = g_environ_setenv(env, "TERM_PROGRAM", "stillo-terminal", TRUE);
    env = g_environ_setenv(env, "COLORTERM", "truecolor", TRUE);
    GWeakRef *ref = g_new0(GWeakRef, 1);
    g_weak_ref_init(ref, p->frame);
    vte_terminal_spawn_async(p->term, VTE_PTY_DEFAULT, dir, argv, env, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, -1, NULL,
                             spawned, ref);
}

static gboolean spawn_late(gpointer frame);

/* After the first real size, give split panes a moment to settle on their share first. */
static void spawn_when_sized(GtkWidget *widget, GdkRectangle *alloc, Pane *p) {
    (void)widget;
    if (alloc->width <= 40 || alloc->height <= 20 || g_object_get_data(G_OBJECT(p->frame), "stillo-sized")) return;
    g_object_set_data(G_OBJECT(p->frame), "stillo-sized", GINT_TO_POINTER(1));
    g_timeout_add_full(G_PRIORITY_DEFAULT, 60, spawn_late, g_object_ref(p->frame), g_object_unref);
}

static gboolean spawn_late(gpointer frame) {
    Pane *p = g_object_get_data(G_OBJECT(frame), "stillo-pane");
    if (p) spawn(p);
    return G_SOURCE_REMOVE;
}

Pane *pane_new(Tab *t, const char *cwd, char **command) {
    Pane *p = g_new0(Pane, 1);
    p->tab = t;
    p->cwd = g_strdup(cwd);
    p->term = VTE_TERMINAL(vte_terminal_new());
    gtk_widget_set_hexpand(GTK_WIDGET(p->term), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(p->term), TRUE);
    vte_terminal_set_mouse_autohide(p->term, TRUE);
    vte_terminal_set_allow_hyperlink(p->term, TRUE);
    vte_terminal_set_scroll_on_keystroke(p->term, TRUE);
    vte_terminal_set_scroll_on_output(p->term, FALSE);
    vte_terminal_set_enable_fallback_scrolling(p->term, TRUE);
    VteRegex *regex = vte_regex_new_for_match(url_pattern, -1, PCRE2_MULTILINE | PCRE2_CASELESS | PCRE2_UTF, NULL);
    if (regex) {
        int tag = vte_terminal_match_add_regex(p->term, regex, 0);
        vte_terminal_match_set_cursor_name(p->term, tag, "pointer");
        vte_regex_unref(regex);
    }
    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroller), TRUE);
    gtk_container_add(GTK_CONTAINER(scroller), GTK_WIDGET(p->term));
    /* The frame is a box, which draws the active pane's border; the overlay inside holds the size badge. */
    p->frame = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->frame), "stillo-pane");
    GtkWidget *overlay = gtk_overlay_new();
    gtk_box_pack_start(GTK_BOX(p->frame), overlay, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(overlay), scroller);
    p->size_badge = gtk_label_new(NULL);
    gtk_style_context_add_class(gtk_widget_get_style_context(p->size_badge), "stillo-size-badge");
    gtk_widget_set_halign(p->size_badge, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(p->size_badge, GTK_ALIGN_CENTER);
    gtk_widget_set_no_show_all(p->size_badge, TRUE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), p->size_badge);
    gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(overlay), p->size_badge, TRUE);
    g_object_set_data_full(G_OBJECT(p->frame), "stillo-pane", p, pane_free);
    pane_apply_prefs(p);
    g_signal_connect(p->term, "focus-in-event", G_CALLBACK(focused), p);
    g_signal_connect(p->term, "button-press-event", G_CALLBACK(clicked), p);
    g_signal_connect(p->term, "popup-menu", G_CALLBACK(menu_key), p);
    g_signal_connect(p->term, "bell", G_CALLBACK(bell), p);
#if VTE_CHECK_VERSION(0, 78, 0)
    g_signal_connect(p->term, "termprop-changed::" VTE_TERMPROP_XTERM_TITLE, G_CALLBACK(title_changed), p);
#else
    g_signal_connect(p->term, "window-title-changed", G_CALLBACK(title_changed), p);
#endif
    g_signal_connect(p->term, "selection-changed", G_CALLBACK(selection_changed), p);
    g_signal_connect(p->term, "size-allocate", G_CALLBACK(resized), p);
    g_signal_connect(p->term, "child-exited", G_CALLBACK(finished), p);
    t->panes = g_list_append(t->panes, p);
    gtk_widget_show_all(p->frame);

    /* The shell starts once the pane has its real size, so that it does not draw its first prompt at 80 columns
     * and redraw it (zsh leaves a "%" behind when that happens). A pane that is not shown starts a little later. */
    g_autofree char *shell = vte_get_user_shell();
    char *interactive[] = {shell ? shell : "/bin/sh", NULL};
    const char *dir = cwd && g_file_test(cwd, G_FILE_TEST_IS_DIR) ? cwd : g_get_home_dir();
    g_object_set_data_full(G_OBJECT(p->frame), "stillo-argv", g_strdupv(command ? command : interactive),
                           (GDestroyNotify)g_strfreev);
    g_object_set_data_full(G_OBJECT(p->frame), "stillo-dir", g_strdup(dir), g_free);
    g_signal_connect(p->term, "size-allocate", G_CALLBACK(spawn_when_sized), p);
    g_timeout_add_full(G_PRIORITY_DEFAULT, 1500, spawn_late, g_object_ref(p->frame), g_object_unref);
    return p;
}

/* ---- the split tree ---- */

static double ratio_of(GtkPaned *paned) {
    GtkAllocation a;
    gtk_widget_get_allocation(GTK_WIDGET(paned), &a);
    int total = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL ? a.width : a.height;
    return total > 1 ? (double)gtk_paned_get_position(paned) / total : 0.5;
}

static void place_ratio(GtkWidget *widget, GdkRectangle *a, gpointer unused) {
    (void)unused;
    double *ratio = g_object_get_data(G_OBJECT(widget), "stillo-ratio");
    if (!ratio) return;
    int total = gtk_orientable_get_orientation(GTK_ORIENTABLE(widget)) == GTK_ORIENTATION_HORIZONTAL ? a->width : a->height;
    if (total <= 1) return;
    gtk_paned_set_position(GTK_PANED(widget), (int)(*ratio * total + 0.5));
    g_object_set_data(G_OBJECT(widget), "stillo-ratio", NULL);
}

static void paned_moved(GObject *paned, GParamSpec *spec, gpointer unused) {
    (void)paned; (void)spec; (void)unused;
    win_save_session_soon();
}

GtkWidget *pane_paned_new(GtkOrientation orientation, double ratio) {
    GtkWidget *paned = gtk_paned_new(orientation);
    gtk_paned_set_wide_handle(GTK_PANED(paned), FALSE);
    double *r = g_new(double, 1);
    *r = ratio > 0.05 && ratio < 0.95 ? ratio : 0.5;
    g_object_set_data_full(G_OBJECT(paned), "stillo-ratio", r, g_free);
    g_signal_connect(paned, "size-allocate", G_CALLBACK(place_ratio), NULL);
    g_signal_connect(paned, "notify::position", G_CALLBACK(paned_moved), NULL);
    return paned;
}

double pane_paned_ratio(GtkWidget *paned) {
    double *pending = g_object_get_data(G_OBJECT(paned), "stillo-ratio");
    return pending ? *pending : ratio_of(GTK_PANED(paned));
}

/* Puts replacement where old is in the tree (a paned slot or the tab's page). old is removed, not destroyed. */
static void replace_child(GtkWidget *old, GtkWidget *replacement) {
    GtkWidget *parent = gtk_widget_get_parent(old);
    g_object_ref(old);
    if (GTK_IS_PANED(parent)) {
        gboolean first = gtk_paned_get_child1(GTK_PANED(parent)) == old;
        gtk_container_remove(GTK_CONTAINER(parent), old);
        if (first) gtk_paned_pack1(GTK_PANED(parent), replacement, TRUE, FALSE);
        else gtk_paned_pack2(GTK_PANED(parent), replacement, TRUE, FALSE);
    } else {
        gtk_container_remove(GTK_CONTAINER(parent), old);
        gtk_box_pack_start(GTK_BOX(parent), replacement, TRUE, TRUE, 0);
    }
    g_object_unref(old);
}

static void unzoom(Tab *t) {
    if (!t->zoomed) return;
    t->zoomed = NULL;
    GList *hidden = g_object_steal_data(G_OBJECT(t->page), "stillo-zoom-hidden");
    for (GList *l = hidden; l; l = l->next) {
        gtk_widget_show(l->data);
        g_object_unref(l->data);
    }
    g_list_free(hidden);
    gtk_style_context_remove_class(gtk_widget_get_style_context(t->page), "zoomed");
}

void pane_toggle_zoom(Tab *t) {
    if (t->zoomed) {
        unzoom(t);
        pane_focus(t->active);
        return;
    }
    if (!t->active || g_list_length(t->panes) < 2) return;
    GList *hidden = NULL;
    GtkWidget *child = t->active->frame;
    for (GtkWidget *parent = gtk_widget_get_parent(child); GTK_IS_PANED(parent);
         child = parent, parent = gtk_widget_get_parent(parent)) {
        GtkWidget *a = gtk_paned_get_child1(GTK_PANED(parent)), *b = gtk_paned_get_child2(GTK_PANED(parent));
        GtkWidget *other = a == child ? b : a;
        gtk_widget_hide(other);
        hidden = g_list_prepend(hidden, g_object_ref(other));
    }
    g_object_set_data(G_OBJECT(t->page), "stillo-zoom-hidden", hidden);
    t->zoomed = t->active;
    gtk_style_context_add_class(gtk_widget_get_style_context(t->page), "zoomed");
    pane_focus(t->active);
}

void pane_split(Pane *p, GtkOrientation orientation, const char *cwd) {
    Tab *t = p->tab;
    unzoom(t);
    GtkWidget *paned = pane_paned_new(orientation, 0.5);
    Pane *fresh = pane_new(t, cwd ? cwd : pane_cwd(p), NULL);
    g_object_ref(p->frame);
    replace_child(p->frame, paned);
    gtk_paned_pack1(GTK_PANED(paned), p->frame, TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(paned), fresh->frame, TRUE, FALSE);
    g_object_unref(p->frame);
    gtk_widget_show(paned);
    pane_focus(fresh);
    win_save_session_soon();
}

void pane_close(Pane *p) {
    Tab *t = p->tab;
    if (!p->exited && p->pid > 0) kill(p->pid, SIGHUP);
    p->exited = TRUE;
    unzoom(t);
    GList *link = g_list_find(t->panes, p);
    int index = g_list_position(t->panes, link);
    t->panes = g_list_delete_link(t->panes, link);
    GtkWidget *parent = gtk_widget_get_parent(p->frame);
    if (GTK_IS_PANED(parent)) {
        GtkWidget *a = gtk_paned_get_child1(GTK_PANED(parent)), *b = gtk_paned_get_child2(GTK_PANED(parent));
        GtkWidget *sibling = a == p->frame ? b : a;
        g_object_ref(sibling);
        gtk_container_remove(GTK_CONTAINER(parent), sibling);
        replace_child(parent, sibling);
        g_object_unref(sibling);
        gtk_widget_destroy(parent);
    } else if (parent) {
        gtk_widget_destroy(p->frame);
    }
    if (!t->panes) {
        win_tab_emptied(t);
        return;
    }
    if (t->active == p) {
        GList *next = g_list_nth(t->panes, index > 0 ? index - 1 : 0);
        t->active = next ? next->data : t->panes->data;
    }
    pane_focus(t->active);
    win_save_session_soon();
}

static void rect_of(Pane *p, GtkWidget *page, GdkRectangle *r) {
    GtkAllocation a;
    gtk_widget_get_allocation(p->frame, &a);
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(p->frame, page, 0, 0, &x, &y);
    r->x = x;
    r->y = y;
    r->width = a.width;
    r->height = a.height;
}

void pane_focus_direction(Tab *t, GtkDirectionType dir) {
    if (!t->active || t->zoomed) return;
    GdkRectangle cur, r;
    rect_of(t->active, t->page, &cur);
    Pane *best = NULL;
    double best_score = G_MAXDOUBLE;
    for (GList *l = t->panes; l; l = l->next) {
        Pane *q = l->data;
        if (q == t->active || !gtk_widget_get_mapped(q->frame)) continue;
        rect_of(q, t->page, &r);
        double gap, overlap;
        switch (dir) {
        case GTK_DIR_LEFT: gap = cur.x - (r.x + r.width); break;
        case GTK_DIR_RIGHT: gap = r.x - (cur.x + cur.width); break;
        case GTK_DIR_UP: gap = cur.y - (r.y + r.height); break;
        default: gap = r.y - (cur.y + cur.height); break;
        }
        if (gap < -4) continue;
        if (dir == GTK_DIR_LEFT || dir == GTK_DIR_RIGHT)
            overlap = MIN(cur.y + cur.height, r.y + r.height) - MAX(cur.y, r.y);
        else overlap = MIN(cur.x + cur.width, r.x + r.width) - MAX(cur.x, r.x);
        if (overlap <= 0) continue;
        double score = gap * 1000 - overlap;
        if (score < best_score) {
            best_score = score;
            best = q;
        }
    }
    if (best) pane_focus(best);
}

/* Panes in reading order: left to right, then top to bottom, as the tree lays them out. */
static void collect(GtkWidget *w, GList **out) {
    if (GTK_IS_PANED(w)) {
        collect(gtk_paned_get_child1(GTK_PANED(w)), out);
        collect(gtk_paned_get_child2(GTK_PANED(w)), out);
        return;
    }
    Pane *p = g_object_get_data(G_OBJECT(w), "stillo-pane");
    if (p) *out = g_list_append(*out, p);
}

GList *pane_tree_order(Tab *t) {
    GList *out = NULL;
    GtkWidget *root = tab_root_child(t);
    if (root) collect(root, &out);
    return out;
}

void pane_focus_next(Tab *t, int step) {
    GList *order = pane_tree_order(t);
    int n = g_list_length(order);
    if (n < 2) {
        g_list_free(order);
        return;
    }
    if (t->zoomed) unzoom(t);
    int i = g_list_index(order, t->active);
    Pane *next = g_list_nth_data(order, ((i + step) % n + n) % n);
    g_list_free(order);
    pane_focus(next);
}

static void equalize(GtkWidget *w) {
    if (!GTK_IS_PANED(w)) return;
    double *r = g_new(double, 1);
    *r = 0.5;
    g_object_set_data_full(G_OBJECT(w), "stillo-ratio", r, g_free);
    gtk_widget_queue_resize(w);
    equalize(gtk_paned_get_child1(GTK_PANED(w)));
    equalize(gtk_paned_get_child2(GTK_PANED(w)));
}

void pane_equalize(Tab *t) {
    GtkWidget *root = tab_root_child(t);
    if (root) equalize(root);
}
