#include "terminal.h"
#include <glib/gstdio.h>
#include <string.h>

/* A tab's split tree as text: "t" is a pane; "r50(A,B)" puts A left of B with A taking 50%; "c30(A,B)" puts A
 * above B. The panes' folders are kept beside it, in reading order. traa.sh's built-in layouts are here with
 * the same shapes. */

static void tree(GtkWidget *w, GString *out, GPtrArray *dirs) {
    if (GTK_IS_PANED(w)) {
        gboolean row = gtk_orientable_get_orientation(GTK_ORIENTABLE(w)) == GTK_ORIENTATION_HORIZONTAL;
        int pct = (int)(pane_paned_ratio(w) * 100 + 0.5);
        g_string_append_printf(out, "%c%d(", row ? 'r' : 'c', CLAMP(pct, 5, 95));
        tree(gtk_paned_get_child1(GTK_PANED(w)), out, dirs);
        g_string_append_c(out, ',');
        tree(gtk_paned_get_child2(GTK_PANED(w)), out, dirs);
        g_string_append_c(out, ')');
        return;
    }
    Pane *p = g_object_get_data(G_OBJECT(w), "stillo-pane");
    g_string_append_c(out, 't');
    if (dirs) g_ptr_array_add(dirs, g_strdup(p ? pane_cwd(p) : g_get_home_dir()));
}

static char *tab_tree(Tab *t, GPtrArray *dirs) {
    GString *out = g_string_new(NULL);
    GtkWidget *root = tab_root_child(t);
    if (root) tree(root, out, dirs);
    else g_string_append_c(out, 't');
    return g_string_free(out, FALSE);
}

typedef struct {
    const char *s;
    char **dirs;
    guint next_dir;
    Tab *tab;
} Parser;

static GtkWidget *parse(Parser *ps) {
    char kind = *ps->s;
    if (kind == 't' || kind == 0) {
        if (kind) ps->s++;
        const char *dir = ps->dirs && ps->dirs[ps->next_dir] ? ps->dirs[ps->next_dir++] : NULL;
        Pane *p = pane_new(ps->tab, dir && *dir ? dir : NULL, NULL);
        if (!ps->tab->active) ps->tab->active = p;
        return p->frame;
    }
    if (kind != 'r' && kind != 'c') {
        ps->s = "";
        return parse(ps);
    }
    ps->s++;
    char *end = NULL;
    long pct = strtol(ps->s, &end, 10);
    ps->s = end;
    if (*ps->s == '(') ps->s++;
    GtkWidget *paned = pane_paned_new(kind == 'r' ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, pct / 100.0);
    GtkWidget *a = parse(ps);
    if (*ps->s == ',') ps->s++;
    GtkWidget *b = parse(ps);
    if (*ps->s == ')') ps->s++;
    gtk_paned_pack1(GTK_PANED(paned), a, TRUE, FALSE);
    gtk_paned_pack2(GTK_PANED(paned), b, TRUE, FALSE);
    gtk_widget_show(paned);
    return paned;
}

void layout_build(Tab *t, const char *spec, char **dirs) {
    Parser ps = {spec && *spec ? spec : "t", dirs, 0, t};
    GtkWidget *root = parse(&ps);
    gtk_box_pack_start(GTK_BOX(t->page), root, TRUE, TRUE, 0);
}

static Tab *empty_tab(Win *w) {
    g_object_set_data(G_OBJECT(w->window), "stillo-empty-tab", GINT_TO_POINTER(1));
    Tab *t = win_add_tab(w, NULL, NULL);
    g_object_set_data(G_OBJECT(w->window), "stillo-empty-tab", NULL);
    return t;
}

static Tab *add_built_tab(Win *w, const char *spec, char **dirs, int active, const char *title) {
    Tab *t = empty_tab(w);
    layout_build(t, spec, dirs);
    if (title && *title) t->custom_title = g_strdup(title);
    Pane *p = g_list_nth_data(t->panes, active > 0 ? active : 0);
    if (p) t->active = p;
    win_show_tab(w, t);
    if (t->active) pane_focus(t->active);
    return t;
}

/* ---- layouts ---- */

static const struct {
    const char *id, *name, *description, *tabs[3];
} builtin[] = {
    {"single", "Single", "One tab with one pane", {"t", NULL}},
    {"h-split", "Top and Bottom", "One tab split in two, one above the other", {"c50(t,t)", NULL}},
    {"v-split", "Side by Side", "One tab split in two, left and right", {"r50(t,t)", NULL}},
    {"dev", "Development", "Tab 1 top and bottom; tab 2 two panes on the left, a tall one on the right",
     {"c50(t,t)", "r50(c50(t,t),t)", NULL}},
    {"quad", "Four Panes", "One tab in a two-by-two grid", {"r50(c50(t,t),c50(t,t))", NULL}},
};

void layout_free(gpointer data) {
    Layout *l = data;
    g_free(l->id);
    g_free(l->name);
    g_free(l->description);
    g_strfreev(l->tabs);
    g_free(l);
}

static char *layouts_dir(void) {
    return g_build_filename(g_get_user_config_dir(), "stillo", "terminal", "layouts", NULL);
}

static Layout *read_layout(const char *path, const char *id) {
    g_autoptr(GKeyFile) kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) return NULL;
    int n = g_key_file_get_integer(kf, "Layout", "Tabs", NULL);
    if (n <= 0 || n > 64) return NULL;
    Layout *l = g_new0(Layout, 1);
    l->id = g_strdup(id);
    l->name = g_key_file_get_string(kf, "Layout", "Name", NULL);
    if (!l->name) l->name = g_strdup(id);
    l->description = g_key_file_get_string(kf, "Layout", "Description", NULL);
    l->tabs = g_new0(char *, n + 1);
    for (int i = 0; i < n; i++) {
        g_autofree char *key = g_strdup_printf("Tab%d", i);
        l->tabs[i] = g_key_file_get_string(kf, "Layout", key, NULL);
        if (!l->tabs[i]) l->tabs[i] = g_strdup("t");
    }
    l->user = TRUE;
    return l;
}

GPtrArray *layout_list(void) {
    GPtrArray *out = g_ptr_array_new_with_free_func(layout_free);
    for (guint i = 0; i < G_N_ELEMENTS(builtin); i++) {
        Layout *l = g_new0(Layout, 1);
        l->id = g_strdup(builtin[i].id);
        l->name = g_strdup(builtin[i].name);
        l->description = g_strdup(builtin[i].description);
        l->tabs = g_strdupv((char **)builtin[i].tabs);
        g_ptr_array_add(out, l);
    }
    g_autofree char *dir = layouts_dir();
    g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
    const char *name;
    GPtrArray *user = g_ptr_array_new();
    while (d && (name = g_dir_read_name(d))) {
        if (!g_str_has_suffix(name, ".layout")) continue;
        g_autofree char *path = g_build_filename(dir, name, NULL);
        g_autofree char *id = g_strndup(name, strlen(name) - 7);
        Layout *l = read_layout(path, id);
        if (l) g_ptr_array_add(user, l);
    }
    for (guint i = 0; i < user->len; i++) g_ptr_array_add(out, user->pdata[i]);
    g_ptr_array_free(user, TRUE);
    return out;
}

static char **dirs_for(GKeyFile *kf, const char *group, int tab) {
    g_autofree char *key = g_strdup_printf("Tab%dDirs", tab);
    return g_key_file_get_string_list(kf, group, key, NULL, NULL);
}

gboolean layout_apply(Win *w, const char *id) {
    g_autoptr(GPtrArray) all = layout_list();
    Layout *found = NULL;
    for (guint i = 0; i < all->len; i++)
        if (g_str_equal(((Layout *)all->pdata[i])->id, id)) found = all->pdata[i];
    if (!found) return FALSE;
    g_autoptr(GKeyFile) kf = NULL;
    if (found->user) {
        g_autofree char *dir = layouts_dir();
        g_autofree char *file = g_strconcat(id, ".layout", NULL);
        g_autofree char *path = g_build_filename(dir, file, NULL);
        kf = g_key_file_new();
        g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL);
    }
    /* Fresh shells in the layout, starting where the active pane is now (or in the saved folders). */
    Pane *active = win_active_pane(w);
    g_autofree char *cwd = g_strdup(active ? pane_cwd(active) : NULL);
    GList *old = g_list_copy(w->tabs);
    Tab *first = NULL;
    for (int i = 0; found->tabs[i]; i++) {
        g_auto(GStrv) dirs = kf ? dirs_for(kf, "Layout", i) : NULL;
        if (!dirs && cwd) {
            int leaves = 0;
            for (const char *c = found->tabs[i]; *c; c++) if (*c == 't') leaves++;
            dirs = g_new0(char *, leaves + 1);
            for (int j = 0; j < leaves; j++) dirs[j] = g_strdup(cwd);
        }
        g_autofree char *titlekey = g_strdup_printf("Tab%dTitle", i);
        g_autofree char *title = kf ? g_key_file_get_string(kf, "Layout", titlekey, NULL) : NULL;
        Tab *t = add_built_tab(w, found->tabs[i], dirs, 0, title);
        if (!first) first = t;
    }
    for (GList *l = old; l; l = l->next) win_close_tab(w, l->data, FALSE);
    g_list_free(old);
    if (first) win_show_tab(w, first);
    return TRUE;
}

static char *slug(const char *name) {
    GString *s = g_string_new(NULL);
    for (const char *c = name; *c; c++) {
        if (g_ascii_isalnum(*c)) g_string_append_c(s, g_ascii_tolower(*c));
        else if (s->len && s->str[s->len - 1] != '-') g_string_append_c(s, '-');
    }
    while (s->len && s->str[s->len - 1] == '-') g_string_truncate(s, s->len - 1);
    if (!s->len) g_string_append(s, "layout");
    return g_string_free(s, FALSE);
}

static void write_tabs(GKeyFile *kf, const char *group, Win *w) {
    int i = 0;
    for (GList *l = w->tabs; l; l = l->next, i++) {
        Tab *t = l->data;
        g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func(g_free);
        g_autofree char *spec = tab_tree(t, dirs);
        g_autofree char *key = g_strdup_printf("Tab%d", i);
        g_key_file_set_string(kf, group, key, spec);
        g_autofree char *dkey = g_strdup_printf("Tab%dDirs", i);
        g_key_file_set_string_list(kf, group, dkey, (const char *const *)dirs->pdata, dirs->len);
        GList *order = pane_tree_order(t);
        g_autofree char *akey = g_strdup_printf("Tab%dActive", i);
        g_key_file_set_integer(kf, group, akey, MAX(0, g_list_index(order, t->active)));
        g_list_free(order);
        if (t->custom_title) {
            g_autofree char *tkey = g_strdup_printf("Tab%dTitle", i);
            g_key_file_set_string(kf, group, tkey, t->custom_title);
        }
    }
    g_key_file_set_integer(kf, group, "Tabs", i);
    g_key_file_set_integer(kf, group, "Current", MAX(0, g_list_index(w->tabs, w->current)));
}

gboolean layout_save(Win *w, const char *name, GError **error) {
    g_autofree char *dir = layouts_dir();
    if (g_mkdir_with_parents(dir, 0700) != 0) {
        g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Could not create %s", dir);
        return FALSE;
    }
    g_autoptr(GKeyFile) kf = g_key_file_new();
    g_key_file_set_string(kf, "Layout", "Name", name);
    g_autofree char *desc = g_strdup_printf("%u tab%s, saved from this terminal", g_list_length(w->tabs),
                                            g_list_length(w->tabs) == 1 ? "" : "s");
    g_key_file_set_string(kf, "Layout", "Description", desc);
    write_tabs(kf, "Layout", w);
    g_autofree char *id = slug(name);
    g_autofree char *file = g_strconcat(id, ".layout", NULL);
    g_autofree char *path = g_build_filename(dir, file, NULL);
    return g_key_file_save_to_file(kf, path, error);
}

gboolean layout_remove(const char *id) {
    g_autofree char *dir = layouts_dir();
    g_autofree char *file = g_strconcat(id, ".layout", NULL);
    g_autofree char *path = g_build_filename(dir, file, NULL);
    return g_remove(path) == 0;
}

/* ---- the last session ---- */

static char *session_path(void) {
    return g_build_filename(g_get_user_state_dir(), "stillo", "terminal-session.ini", NULL);
}

void session_save(void) {
    if (!g_settings_get_boolean(term_prefs, "restore-session")) return;
    g_autoptr(GKeyFile) kf = g_key_file_new();
    int n = 0;
    for (GList *l = win_all(); l; l = l->next) {
        Win *w = l->data;
        if (!w->saves_session || w->closing || !w->tabs) continue;
        g_autofree char *group = g_strdup_printf("Window%d", n++);
        write_tabs(kf, group, w);
        int width = 0, height = 0;
        gtk_window_get_size(GTK_WINDOW(w->window), &width, &height);
        g_key_file_set_integer(kf, group, "Width", width);
        g_key_file_set_integer(kf, group, "Height", height);
        g_key_file_set_boolean(kf, group, "Maximized", gtk_window_is_maximized(GTK_WINDOW(w->window)));
    }
    g_key_file_set_integer(kf, "Session", "Windows", n);
    g_autofree char *path = session_path();
    g_autofree char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    g_key_file_save_to_file(kf, path, NULL);
}

gboolean session_restore(void) {
    if (!g_settings_get_boolean(term_prefs, "restore-session")) return FALSE;
    g_autofree char *path = session_path();
    g_autoptr(GKeyFile) kf = g_key_file_new();
    if (!g_key_file_load_from_file(kf, path, G_KEY_FILE_NONE, NULL)) return FALSE;
    int windows = g_key_file_get_integer(kf, "Session", "Windows", NULL);
    gboolean any = FALSE;
    for (int i = 0; i < windows && i < 16; i++) {
        g_autofree char *group = g_strdup_printf("Window%d", i);
        int tabs = g_key_file_get_integer(kf, group, "Tabs", NULL);
        if (tabs <= 0) continue;
        Win *w = win_new(TRUE);
        int width = g_key_file_get_integer(kf, group, "Width", NULL);
        int height = g_key_file_get_integer(kf, group, "Height", NULL);
        if (width > 200 && height > 120) gtk_window_set_default_size(GTK_WINDOW(w->window), width, height);
        if (g_key_file_get_boolean(kf, group, "Maximized", NULL)) gtk_window_maximize(GTK_WINDOW(w->window));
        for (int t = 0; t < tabs && t < 64; t++) {
            g_autofree char *key = g_strdup_printf("Tab%d", t);
            g_autofree char *spec = g_key_file_get_string(kf, group, key, NULL);
            g_auto(GStrv) dirs = dirs_for(kf, group, t);
            g_autofree char *akey = g_strdup_printf("Tab%dActive", t);
            g_autofree char *tkey = g_strdup_printf("Tab%dTitle", t);
            g_autofree char *title = g_key_file_get_string(kf, group, tkey, NULL);
            Tab *tab = add_built_tab(w, spec, dirs, 0, title);
            int active = g_key_file_get_integer(kf, group, akey, NULL);
            GList *order = pane_tree_order(tab);
            Pane *p = g_list_nth_data(order, active);
            g_list_free(order);
            if (p) tab->active = p;
        }
        Tab *current = g_list_nth_data(w->tabs, g_key_file_get_integer(kf, group, "Current", NULL));
        win_show_tab(w, current ? current : w->tabs->data);
        if (w->current && w->current->active) pane_focus(w->current->active);
        win_present(w);
        any = TRUE;
    }
    return any;
}
