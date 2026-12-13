#include "terminal.h"
#include <string.h>

/* Sheets over the terminal: the command palette, the overview of tabs and panes, the layout picker and the
 * keyboard shortcuts. Each is a rounded card on a dimmed, frosted backdrop; Esc or a click outside closes it. */

static void style(GtkWidget *w, const char *klass) {
    gtk_style_context_add_class(gtk_widget_get_style_context(w), klass);
}

void overlay_close(Win *w) {
    if (!w->popup) return;
    GtkWidget *popup = w->popup;
    w->popup = NULL;
    gtk_widget_destroy(popup);
    Pane *p = win_active_pane(w);
    if (p) gtk_widget_grab_focus(GTK_WIDGET(p->term));
}

static gboolean scrim_pressed(GtkWidget *scrim, GdkEventButton *event, Win *w) {
    GtkWidget *card = g_object_get_data(G_OBJECT(scrim), "stillo-card");
    GtkAllocation a;
    gtk_widget_get_allocation(card, &a);
    int x = 0, y = 0;
    gtk_widget_translate_coordinates(scrim, card, (int)event->x, (int)event->y, &x, &y);
    if (x < 0 || y < 0 || x >= a.width || y >= a.height) {
        overlay_close(w);
        return TRUE;
    }
    return FALSE;
}

gboolean overlay_key(Win *w, GdkEventKey *event) {
    gboolean (*handler)(Win *, GdkEventKey *) = g_object_get_data(G_OBJECT(w->popup), "stillo-keys");
    if (handler && handler(w, event)) return TRUE;
    if (event->keyval == GDK_KEY_Escape) {
        overlay_close(w);
        return TRUE;
    }
    return FALSE;
}

/* A card centred over the tabs. width/height are fractions of the window when below 1, else pixels. */
static GtkWidget *open_card(Win *w, const char *klass, double width, double height, GtkAlign valign) {
    overlay_close(w);
    GtkWidget *scrim = gtk_event_box_new();
    style(scrim, "stillo-scrim");
    gtk_widget_add_events(scrim, GDK_BUTTON_PRESS_MASK | GDK_KEY_PRESS_MASK);
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(card, "stillo-card");
    style(card, klass);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(card, valign);
    if (valign == GTK_ALIGN_START) gtk_widget_set_margin_top(card, 48);
    GtkAllocation a;
    gtk_widget_get_allocation(w->overlay, &a);
    int cw = width <= 1 ? (int)(a.width * width) : (int)MIN(width, a.width - 40);
    int ch = height <= 1 ? (int)(a.height * height) : (int)MIN(height, a.height - 60);
    gtk_widget_set_size_request(card, MAX(cw, 300), MAX(ch, 160));
    gtk_container_add(GTK_CONTAINER(scrim), card);
    g_object_set_data(G_OBJECT(scrim), "stillo-card", card);
    g_signal_connect(scrim, "button-press-event", G_CALLBACK(scrim_pressed), w);
    gtk_overlay_add_overlay(GTK_OVERLAY(w->overlay), scrim);
    w->popup = scrim;
    return card;
}

static void show_card(Win *w) {
    gtk_widget_show_all(w->popup);
}

static GtkWidget *heading(GtkWidget *card, const char *title, const char *hint) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    style(row, "card-heading");
    GtkWidget *t = gtk_label_new(title);
    style(t, "card-title");
    gtk_label_set_xalign(GTK_LABEL(t), 0);
    gtk_box_pack_start(GTK_BOX(row), t, TRUE, TRUE, 0);
    if (hint) {
        GtkWidget *h = gtk_label_new(hint);
        style(h, "card-hint");
        gtk_box_pack_end(GTK_BOX(row), h, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(card), row, FALSE, FALSE, 0);
    return row;
}

static GtkWidget *keycap(const char *text) {
    GtkWidget *l = gtk_label_new(text);
    style(l, "keycap");
    gtk_widget_set_valign(l, GTK_ALIGN_CENTER);
    return l;
}

static char *leader_text(const Action *a) {
    if (!a->leader) return NULL;
    g_autofree char *leader = g_settings_get_string(term_prefs, "leader-key");
    if (!*leader) return NULL;
    g_autofree char *lead = accel_label(leader);
    guint key = gdk_keyval_from_name(a->leader);
    gunichar c = gdk_keyval_to_unicode(key);
    char buf[8] = {0};
    if (c) g_unichar_to_utf8(c, buf);
    return g_strdup_printf("%s %s", lead, c ? buf : a->leader);
}

/* ---- fuzzy matching ---- */

static int fuzzy(const char *query, const char *text) {
    if (!*query) return 1;
    g_autofree char *q = g_utf8_casefold(query, -1), *t = g_utf8_casefold(text, -1);
    if (strstr(t, q)) return 100 - (int)MIN(strstr(t, q) - t, 50);
    /* Every query word must appear somewhere. */
    g_auto(GStrv) words = g_strsplit(q, " ", -1);
    int score = 1;
    for (guint i = 0; words[i]; i++) {
        if (!*words[i]) continue;
        if (!strstr(t, words[i])) {
            /* letters in order, for "spr" → "Split Right" */
            const char *p = t;
            for (const char *c = words[i]; *c; c++) {
                p = strchr(p, *c);
                if (!p) return 0;
                p++;
            }
        } else score += 10;
    }
    return score;
}

/* ---- command palette ---- */

typedef struct {
    char *label, *detail, *accel, *search;
    char *action;      /* an action id, or */
    char *theme;       /* a theme id, or */
    char *layout;      /* a layout id, or */
    Tab *tab;          /* a tab to show */
} Entry;

static void entry_free(gpointer data) {
    Entry *e = data;
    g_free(e->label); g_free(e->detail); g_free(e->accel); g_free(e->search);
    g_free(e->action); g_free(e->theme); g_free(e->layout);
    g_free(e);
}

static GtkWidget *palette_row(Entry *e) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    style(box, "palette-row");
    GtkWidget *label = gtk_label_new(e->label);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_box_pack_start(GTK_BOX(box), label, TRUE, TRUE, 0);
    if (e->detail) {
        GtkWidget *d = gtk_label_new(e->detail);
        style(d, "palette-detail");
        gtk_box_pack_start(GTK_BOX(box), d, FALSE, FALSE, 0);
    }
    if (e->accel) gtk_box_pack_end(GTK_BOX(box), keycap(e->accel), FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(row), box);
    g_object_set_data(G_OBJECT(row), "stillo-entry", e);
    atk_object_set_name(gtk_widget_get_accessible(row), e->label);
    return row;
}

static void palette_run(Win *w, Entry *e) {
    char *action = g_strdup(e->action), *theme = g_strdup(e->theme), *layout = g_strdup(e->layout);
    Tab *tab = e->tab;
    overlay_close(w);
    if (action) win_run_action(w, action);
    else if (theme) g_settings_set_string(term_prefs, "theme", theme);
    else if (layout) { if (win_confirm_replace(w)) layout_apply(w, layout); }
    else if (tab && g_list_find(w->tabs, tab)) win_show_tab(w, tab);
    g_free(action); g_free(theme); g_free(layout);
}

static void palette_filter(GtkSearchEntry *entry, GtkListBox *list) {
    const char *query = gtk_entry_get_text(GTK_ENTRY(entry));
    GList *rows = gtk_container_get_children(GTK_CONTAINER(list));
    GtkListBoxRow *first = NULL;
    for (GList *l = rows; l; l = l->next) {
        Entry *e = g_object_get_data(l->data, "stillo-entry");
        int score = fuzzy(query, e->search);
        gtk_widget_set_visible(l->data, score > 0);
        g_object_set_data(l->data, "stillo-score", GINT_TO_POINTER(score));
    }
    gtk_list_box_invalidate_sort(list);
    for (int i = 0;; i++) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(list, i);
        if (!row) break;
        if (gtk_widget_get_visible(GTK_WIDGET(row))) { first = row; break; }
    }
    g_list_free(rows);
    gtk_list_box_select_row(list, first);
}

static int palette_sort(GtkListBoxRow *a, GtkListBoxRow *b, gpointer unused) {
    (void)unused;
    int sa = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "stillo-score"));
    int sb = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "stillo-score"));
    if (sa != sb) return sb - sa;
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(a), "stillo-order")) -
           GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "stillo-order"));
}

static void move_selection(GtkListBox *list, int step) {
    GtkListBoxRow *sel = gtk_list_box_get_selected_row(list);
    int i = sel ? gtk_list_box_row_get_index(sel) : -1;
    for (int j = i + step;; j += step) {
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(list, j);
        if (!row) return;
        if (gtk_widget_get_visible(GTK_WIDGET(row))) {
            gtk_list_box_select_row(list, row);
            GtkAdjustment *adj = gtk_list_box_get_adjustment(list);
            GtkAllocation a;
            gtk_widget_get_allocation(GTK_WIDGET(row), &a);
            if (adj) gtk_adjustment_clamp_page(adj, a.y, a.y + a.height);
            return;
        }
    }
}

static gboolean palette_keys(Win *w, GdkEventKey *event) {
    GtkListBox *list = g_object_get_data(G_OBJECT(w->popup), "stillo-list");
    switch (event->keyval) {
    case GDK_KEY_Down: move_selection(list, 1); return TRUE;
    case GDK_KEY_Up: move_selection(list, -1); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: {
        GtkListBoxRow *row = gtk_list_box_get_selected_row(list);
        if (row) palette_run(w, g_object_get_data(G_OBJECT(row), "stillo-entry"));
        return TRUE;
    }
    default: return FALSE;
    }
}

static void palette_activated(GtkListBox *list, GtkListBoxRow *row, Win *w) {
    (void)list;
    palette_run(w, g_object_get_data(G_OBJECT(row), "stillo-entry"));
}

void overlay_palette(Win *w) {
    GtkWidget *card = open_card(w, "palette", 600, 420, GTK_ALIGN_START);
    GtkWidget *entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Type a command, theme, layout or tab");
    atk_object_set_name(gtk_widget_get_accessible(entry), "Command");
    style(entry, "palette-entry");
    gtk_box_pack_start(GTK_BOX(card), entry, FALSE, FALSE, 0);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *list = gtk_list_box_new();
    style(list, "palette-list");
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), TRUE);
    gtk_list_box_set_sort_func(GTK_LIST_BOX(list), palette_sort, NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
    GPtrArray *entries = g_ptr_array_new_with_free_func(entry_free);
    guint count = 0;
    const Action *actions = action_list(&count);
    for (guint i = 0; i < count; i++) {
        if (g_str_equal(actions[i].id, "command-palette")) continue;
        if (g_str_has_prefix(actions[i].id, "tab-")) continue;
        Entry *e = g_new0(Entry, 1);
        e->label = g_strdup(actions[i].label);
        e->detail = g_strdup(actions[i].group);
        g_autofree char *accel = action_accel(&actions[i]);
        e->accel = accel_label(accel);
        if (!e->accel) e->accel = leader_text(&actions[i]);
        e->search = g_strdup_printf("%s %s %s", actions[i].label, actions[i].group, actions[i].keywords ? actions[i].keywords : "");
        e->action = g_strdup(actions[i].id);
        g_ptr_array_add(entries, e);
    }
    int index = 1;
    for (GList *l = w->tabs; l; l = l->next, index++) {
        Tab *t = l->data;
        Entry *e = g_new0(Entry, 1);
        e->label = g_strdup_printf("Go to Tab %d — %s", index, t->shown_title ? t->shown_title : "Terminal");
        e->detail = g_strdup("Tab");
        e->search = g_strdup_printf("%s tab switch", e->label);
        e->tab = t;
        g_ptr_array_add(entries, e);
    }
    g_autofree char *current = g_settings_get_string(term_prefs, "theme");
    for (guint i = 0; i < theme_count(); i++) {
        const Theme *th = theme_at(i);
        Entry *e = g_new0(Entry, 1);
        e->label = g_strdup_printf("Theme: %s%s", th->name, g_str_equal(th->id, current) ? "  ✓" : "");
        e->detail = g_strdup(i == 0 ? "Follows Light or Dark" : "Theme");
        e->search = g_strdup_printf("theme colors %s", th->name);
        e->theme = g_strdup(th->id);
        g_ptr_array_add(entries, e);
    }
    g_autoptr(GPtrArray) layouts = layout_list();
    for (guint i = 0; i < layouts->len; i++) {
        Layout *lay = layouts->pdata[i];
        Entry *e = g_new0(Entry, 1);
        e->label = g_strdup_printf("Layout: %s", lay->name);
        e->detail = g_strdup(lay->user ? "Saved layout" : "Layout");
        e->search = g_strdup_printf("layout %s %s", lay->name, lay->description ? lay->description : "");
        e->layout = g_strdup(lay->id);
        g_ptr_array_add(entries, e);
    }
    for (guint i = 0; i < entries->len; i++) {
        GtkWidget *row = palette_row(entries->pdata[i]);
        g_object_set_data(G_OBJECT(row), "stillo-order", GINT_TO_POINTER((int)i));
        g_object_set_data(G_OBJECT(row), "stillo-score", GINT_TO_POINTER(1));
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    g_object_set_data_full(G_OBJECT(w->popup), "stillo-entries", entries, (GDestroyNotify)g_ptr_array_unref);
    g_object_set_data(G_OBJECT(w->popup), "stillo-list", list);
    g_object_set_data(G_OBJECT(w->popup), "stillo-keys", palette_keys);
    g_signal_connect(entry, "search-changed", G_CALLBACK(palette_filter), list);
    g_signal_connect(list, "row-activated", G_CALLBACK(palette_activated), w);
    show_card(w);
    gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    gtk_widget_grab_focus(entry);
}

/* ---- overview ---- */

/* A picture of a widget as it is drawn now, scaled to fit width × height. */
static GtkWidget *snapshot(GtkWidget *widget, int width, int height) {
    GtkAllocation a;
    gtk_widget_get_allocation(widget, &a);
    cairo_surface_t *thumb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cr = cairo_create(thumb);
    if (a.width > 1 && a.height > 1 && gtk_widget_is_drawable(widget)) {
        double scale = MIN((double)width / a.width, (double)height / a.height);
        cairo_translate(cr, (width - a.width * scale) / 2, (height - a.height * scale) / 2);
        cairo_scale(cr, scale, scale);
        gtk_widget_draw(widget, cr);
    }
    cairo_destroy(cr);
    GtkWidget *image = gtk_image_new_from_surface(thumb);
    cairo_surface_destroy(thumb);
    return image;
}

/* A cached picture (see win_show_tab) scaled for a card. */
static GtkWidget *scaled(cairo_surface_t *source, int width, int height) {
    cairo_surface_t *thumb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    cairo_t *cr = cairo_create(thumb);
    int sw = cairo_image_surface_get_width(source), sh = cairo_image_surface_get_height(source);
    double scale = MIN((double)width / sw, (double)height / sh);
    cairo_translate(cr, (width - sw * scale) / 2, (height - sh * scale) / 2);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, source, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint(cr);
    cairo_destroy(cr);
    GtkWidget *image = gtk_image_new_from_surface(thumb);
    cairo_surface_destroy(thumb);
    return image;
}

typedef struct {
    Win *win;
    Tab *tab;   /* level 2: the tab whose panes are shown; NULL at level 1 */
    Tab *return_to;
} Overview;

static void overview_build(Win *w, Overview *ov);

static void overview_pick(Win *w, GtkWidget *child) {
    Overview *ov = g_object_get_data(G_OBJECT(w->popup), "stillo-overview");
    Tab *tab = g_object_get_data(G_OBJECT(child), "stillo-tab");
    Pane *pane = g_object_get_data(G_OBJECT(child), "stillo-pane-item");
    if (pane) {
        Tab *t = ov->tab;
        overlay_close(w);
        win_show_tab(w, t);
        pane_focus(pane);
        return;
    }
    if (!tab) return;
    if (g_list_length(tab->panes) > 1) {
        /* Drill into the tab's panes: show it underneath first, so its panes are laid out and drawn. */
        win_show_tab(w, tab);
        ov->tab = tab;
        overview_build(w, ov);
        return;
    }
    overlay_close(w);
    win_show_tab(w, tab);
}

static void overview_activated(GtkFlowBox *box, GtkFlowBoxChild *child, Win *w) {
    (void)box;
    overview_pick(w, GTK_WIDGET(child));
}

static void overview_close_item(Win *w, GtkWidget *child) {
    Overview *ov = g_object_get_data(G_OBJECT(w->popup), "stillo-overview");
    Tab *tab = g_object_get_data(G_OBJECT(child), "stillo-tab");
    Pane *pane = g_object_get_data(G_OBJECT(child), "stillo-pane-item");
    if (tab && g_list_length(w->tabs) > 1) {
        if (ov->return_to == tab) ov->return_to = NULL;
        win_close_tab(w, tab, TRUE);
    } else if (pane && ov->tab) {
        Tab *t = ov->tab;
        gboolean last = g_list_length(t->panes) == 1;
        if (last && g_list_length(w->tabs) == 1) return; /* keep at least one */
        pane_close(pane);
        if (!g_list_find(w->tabs, t)) ov->tab = NULL;
    } else return;
    if (w->popup) overview_build(w, ov);
}

static void close_button_clicked(GtkButton *b, Win *w) {
    overview_close_item(w, g_object_get_data(G_OBJECT(b), "stillo-child"));
}

static gboolean overview_keys(Win *w, GdkEventKey *event) {
    Overview *ov = g_object_get_data(G_OBJECT(w->popup), "stillo-overview");
    GtkFlowBox *box = g_object_get_data(G_OBJECT(w->popup), "stillo-flow");
    GList *sel = gtk_flow_box_get_selected_children(box);
    GtkWidget *child = sel ? sel->data : NULL;
    g_list_free(sel);
    switch (event->keyval) {
    case GDK_KEY_Escape:
        if (ov->tab) {
            /* Back to the tabs, and to the tab that was shown before. */
            ov->tab = NULL;
            if (ov->return_to && g_list_find(w->tabs, ov->return_to)) win_show_tab(w, ov->return_to);
            overview_build(w, ov);
            return TRUE;
        }
        return FALSE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_space:
        if (child) overview_pick(w, child);
        return TRUE;
    case GDK_KEY_Delete: case GDK_KEY_x:
        if (child) overview_close_item(w, child);
        return TRUE;
    case GDK_KEY_h: case GDK_KEY_j: case GDK_KEY_k: case GDK_KEY_l: {
        GtkMovementStep step = GTK_MOVEMENT_VISUAL_POSITIONS;
        int count = event->keyval == GDK_KEY_h ? -1 : event->keyval == GDK_KEY_l ? 1 : 0;
        if (!count) { step = GTK_MOVEMENT_DISPLAY_LINES; count = event->keyval == GDK_KEY_k ? -1 : 1; }
        gboolean handled;
        g_signal_emit_by_name(box, "move-cursor", step, count, &handled);
        return TRUE;
    }
    default: return FALSE;
    }
}

static GtkWidget *overview_item(Win *w, GtkWidget *picture, const char *title, const char *detail, gboolean current,
                                gboolean closable) {
    GtkWidget *child = gtk_flow_box_child_new();
    style(child, "overview-item");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *frame = gtk_overlay_new();
    GtkWidget *thumb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    style(thumb, "overview-thumb");
    if (current) style(thumb, "current");
    gtk_box_pack_start(GTK_BOX(thumb), picture, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(frame), thumb);
    if (closable) {
        GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic", GTK_ICON_SIZE_MENU);
        style(close, "overview-close");
        gtk_widget_set_halign(close, GTK_ALIGN_START);
        gtk_widget_set_valign(close, GTK_ALIGN_START);
        gtk_widget_set_tooltip_text(close, "Close");
        atk_object_set_name(gtk_widget_get_accessible(close), "Close");
        g_object_set_data(G_OBJECT(close), "stillo-child", child);
        g_signal_connect(close, "clicked", G_CALLBACK(close_button_clicked), w);
        gtk_overlay_add_overlay(GTK_OVERLAY(frame), close);
    }
    gtk_box_pack_start(GTK_BOX(box), frame, FALSE, FALSE, 0);
    GtkWidget *t = gtk_label_new(title);
    style(t, "overview-title");
    gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(t), 24);
    gtk_box_pack_start(GTK_BOX(box), t, FALSE, FALSE, 0);
    if (detail) {
        GtkWidget *d = gtk_label_new(detail);
        style(d, "overview-detail");
        gtk_box_pack_start(GTK_BOX(box), d, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(child), box);
    g_autofree char *name = g_strdup_printf("%s%s%s", title, detail ? ", " : "", detail ? detail : "");
    atk_object_set_name(gtk_widget_get_accessible(child), name);
    return child;
}

static gboolean overview_fill(gpointer data) {
    Win *w = data;
    if (!w->popup) return G_SOURCE_REMOVE;
    Overview *ov = g_object_get_data(G_OBJECT(w->popup), "stillo-overview");
    GtkFlowBox *box = g_object_get_data(G_OBJECT(w->popup), "stillo-flow");
    if (!ov || !box) return G_SOURCE_REMOVE;
    int tw = 260, th = 160;
    GtkFlowBoxChild *select = NULL;
    if (!ov->tab) {
        int i = 1;
        for (GList *l = w->tabs; l; l = l->next, i++) {
            Tab *t = l->data;
            cairo_surface_t *cached = g_object_get_data(G_OBJECT(t->page), "stillo-thumb");
            GtkWidget *picture = t == w->current || !cached ? snapshot(t->page, tw, th) : scaled(cached, tw, th);
            g_autofree char *title = g_strdup_printf("%d  %s", i, t->shown_title ? t->shown_title : "Terminal");
            guint n = g_list_length(t->panes);
            g_autofree char *detail = n > 1 ? g_strdup_printf("%u panes — Enter shows them", n) : NULL;
            GtkWidget *child = overview_item(w, picture, title, detail, t == w->current, g_list_length(w->tabs) > 1);
            g_object_set_data(G_OBJECT(child), "stillo-tab", t);
            gtk_container_add(GTK_CONTAINER(box), child);
            if (t == (ov->return_to ? ov->return_to : w->current)) select = GTK_FLOW_BOX_CHILD(child);
        }
    } else {
        GList *order = pane_tree_order(ov->tab);
        int i = 1;
        for (GList *l = order; l; l = l->next, i++) {
            Pane *p = l->data;
            GtkWidget *picture = snapshot(p->frame, tw, th);
            g_autofree char *title = pane_title(p);
            g_autofree char *full = g_strdup_printf("%d  %s", i, title);
            g_autofree char *where = pane_short_cwd(pane_cwd(p), 2);
            GtkWidget *child = overview_item(w, picture, full, where, p == ov->tab->active, TRUE);
            g_object_set_data(G_OBJECT(child), "stillo-pane-item", p);
            gtk_container_add(GTK_CONTAINER(box), child);
            if (p == ov->tab->active) select = GTK_FLOW_BOX_CHILD(child);
        }
        g_list_free(order);
    }
    gtk_widget_show_all(GTK_WIDGET(box));
    if (select) {
        gtk_flow_box_select_child(box, select);
        gtk_widget_grab_focus(GTK_WIDGET(select));
    }
    return G_SOURCE_REMOVE;
}

static void overview_build(Win *w, Overview *ov) {
    GtkFlowBox *box = g_object_get_data(G_OBJECT(w->popup), "stillo-flow");
    GtkWidget *title = g_object_get_data(G_OBJECT(w->popup), "stillo-title");
    GtkWidget *hint = g_object_get_data(G_OBJECT(w->popup), "stillo-hint");
    GList *kids = gtk_container_get_children(GTK_CONTAINER(box));
    for (GList *l = kids; l; l = l->next) gtk_widget_destroy(l->data);
    g_list_free(kids);
    if (ov->tab) {
        g_autofree char *text = g_strdup_printf("Panes of “%s”", ov->tab->shown_title ? ov->tab->shown_title : "Tab");
        gtk_label_set_text(GTK_LABEL(title), text);
        gtk_label_set_text(GTK_LABEL(hint), "Enter focuses · Delete closes · Esc back to tabs");
    } else {
        gtk_label_set_text(GTK_LABEL(title), "Tabs");
        gtk_label_set_text(GTK_LABEL(hint), "Enter opens · Delete closes · Esc closes the overview");
    }
    /* Panes are drawn after the tab underneath has been laid out. */
    g_timeout_add(ov->tab ? 60 : 0, overview_fill, w);
}

void overlay_overview(Win *w) {
    /* As tall as its rows of cards need, up to most of the window. */
    GtkAllocation a;
    gtk_widget_get_allocation(w->overlay, &a);
    int width = (int)(a.width * 0.9), per_line = MAX(1, (width - 40) / 300), most = 0;
    for (GList *l = w->tabs; l; l = l->next) most = MAX(most, (int)g_list_length(((Tab *)l->data)->panes));
    int items = MAX((int)g_list_length(w->tabs), most);
    int rows = (items + per_line - 1) / per_line;
    double height = MIN(80 + rows * 236, a.height * 0.86);
    GtkWidget *card = open_card(w, "overview", 0.9, height, GTK_ALIGN_CENTER);
    GtkWidget *row = heading(card, "Tabs", "");
    GList *kids = gtk_container_get_children(GTK_CONTAINER(row));
    GtkWidget *title = kids->data, *hint = kids->next->data;
    g_list_free(kids);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *flow = gtk_flow_box_new();
    style(flow, "overview-grid");
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_SINGLE);
    gtk_flow_box_set_activate_on_single_click(GTK_FLOW_BOX(flow), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 6);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 18);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 18);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_widget_set_valign(flow, GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(scroll), flow);
    gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
    Overview *ov = g_new0(Overview, 1);
    ov->win = w;
    ov->return_to = w->current;
    g_object_set_data_full(G_OBJECT(w->popup), "stillo-overview", ov, g_free);
    g_object_set_data(G_OBJECT(w->popup), "stillo-flow", flow);
    g_object_set_data(G_OBJECT(w->popup), "stillo-title", title);
    g_object_set_data(G_OBJECT(w->popup), "stillo-hint", hint);
    g_object_set_data(G_OBJECT(w->popup), "stillo-keys", overview_keys);
    g_signal_connect(flow, "child-activated", G_CALLBACK(overview_activated), w);
    show_card(w);
    overview_build(w, ov);
}

/* ---- layouts ---- */

static void draw_spec(cairo_t *cr, const char **spec, double x, double y, double w, double h, const GdkRGBA *fg) {
    char kind = **spec;
    if (kind == 'r' || kind == 'c') {
        (*spec)++;
        char *end = NULL;
        double pct = strtol(*spec, &end, 10) / 100.0;
        *spec = end;
        if (**spec == '(') (*spec)++;
        if (kind == 'r') {
            draw_spec(cr, spec, x, y, w * pct, h, fg);
            if (**spec == ',') (*spec)++;
            draw_spec(cr, spec, x + w * pct, y, w * (1 - pct), h, fg);
        } else {
            draw_spec(cr, spec, x, y, w, h * pct, fg);
            if (**spec == ',') (*spec)++;
            draw_spec(cr, spec, x, y + h * pct, w, h * (1 - pct), fg);
        }
        if (**spec == ')') (*spec)++;
        return;
    }
    if (kind == 't') (*spec)++;
    double r = 2.5, m = 1.5;
    x += m; y += m; w -= 2 * m; h -= 2 * m;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, 0.14);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, 0.5);
    cairo_stroke(cr);
}

static gboolean draw_layout(GtkWidget *area, cairo_t *cr, gpointer data) {
    char **tabs = data;
    GtkStyleContext *ctx = gtk_widget_get_style_context(area);
    GdkRGBA fg;
    gtk_style_context_get_color(ctx, gtk_style_context_get_state(ctx), &fg);
    int n = g_strv_length(tabs);
    double width = gtk_widget_get_allocated_width(area), height = gtk_widget_get_allocated_height(area);
    double each = (width - (n - 1) * 6) / MAX(n, 1);
    cairo_set_line_width(cr, 1);
    for (int i = 0; i < n; i++) {
        const char *spec = tabs[i];
        draw_spec(cr, &spec, i * (each + 6), 0.5, each, height - 1, &fg);
    }
    return FALSE;
}

static void layout_activated(GtkListBox *list, GtkListBoxRow *row, Win *w) {
    (void)list;
    const char *id = g_object_get_data(G_OBJECT(row), "stillo-layout");
    if (!id) return;
    g_autofree char *copy = g_strdup(id);
    overlay_close(w);
    if (win_confirm_replace(w)) layout_apply(w, copy);
}

static void layout_delete(GtkButton *b, Win *w) {
    layout_remove(g_object_get_data(G_OBJECT(b), "stillo-layout"));
    overlay_layouts(w, FALSE);
}

static void layout_save_clicked(GtkWidget *widget, Win *w) {
    GtkEntry *entry = g_object_get_data(G_OBJECT(w->popup), "stillo-name");
    const char *name = gtk_entry_get_text(entry);
    (void)widget;
    if (!*g_strstrip(g_strdup(name))) {
        gtk_widget_grab_focus(GTK_WIDGET(entry));
        return;
    }
    g_autoptr(GError) error = NULL;
    if (!layout_save(w, name, &error)) {
        gtk_entry_set_text(entry, error->message);
        return;
    }
    overlay_layouts(w, FALSE);
}

static gboolean layout_keys(Win *w, GdkEventKey *event) {
    GtkListBox *list = g_object_get_data(G_OBJECT(w->popup), "stillo-list");
    GtkWidget *entry = g_object_get_data(G_OBJECT(w->popup), "stillo-name");
    if (gtk_widget_has_focus(entry)) return FALSE;
    GtkListBoxRow *row = gtk_list_box_get_selected_row(list);
    switch (event->keyval) {
    case GDK_KEY_Down: case GDK_KEY_j: move_selection(list, 1); return TRUE;
    case GDK_KEY_Up: case GDK_KEY_k: move_selection(list, -1); return TRUE;
    case GDK_KEY_s: gtk_widget_grab_focus(entry); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter:
        if (row) layout_activated(list, row, w);
        return TRUE;
    case GDK_KEY_Delete: {
        const char *id = row ? g_object_get_data(G_OBJECT(row), "stillo-layout") : NULL;
        if (id && g_object_get_data(G_OBJECT(row), "stillo-user")) {
            layout_remove(id);
            overlay_layouts(w, FALSE);
        }
        return TRUE;
    }
    default: return FALSE;
    }
}

void overlay_layouts(Win *w, gboolean save) {
    GtkWidget *card = open_card(w, "layouts", 560, 460, GTK_ALIGN_START);
    heading(card, "Layouts", "Enter applies · s saves · Delete removes");
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *list = gtk_list_box_new();
    style(list, "palette-list");
    gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(list), FALSE);
    gtk_container_add(GTK_CONTAINER(scroll), list);
    gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
    GPtrArray *layouts = layout_list();
    g_autofree char *preferred = g_settings_get_string(term_prefs, "default-layout");
    for (guint i = 0; i < layouts->len; i++) {
        Layout *l = layouts->pdata[i];
        GtkWidget *row = gtk_list_box_row_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
        style(box, "layout-row");
        GtkWidget *area = gtk_drawing_area_new();
        guint n = g_strv_length(l->tabs);
        gtk_widget_set_size_request(area, 38 * n + 6 * (n - 1), 26);
        gtk_widget_set_valign(area, GTK_ALIGN_CENTER);
        style(area, "layout-diagram");
        g_signal_connect(area, "draw", G_CALLBACK(draw_layout), l->tabs);
        gtk_box_pack_start(GTK_BOX(box), area, FALSE, FALSE, 0);
        GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        GtkWidget *name = gtk_label_new(l->name);
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        style(name, "layout-name");
        g_autofree char *desc_text = g_strdup_printf("%s%s", l->description ? l->description : "",
                                                     g_str_equal(l->id, preferred) ? " · opens at start" : "");
        GtkWidget *desc = gtk_label_new(desc_text);
        gtk_label_set_xalign(GTK_LABEL(desc), 0);
        gtk_label_set_ellipsize(GTK_LABEL(desc), PANGO_ELLIPSIZE_END);
        style(desc, "palette-detail");
        gtk_box_pack_start(GTK_BOX(texts), name, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(texts), desc, FALSE, FALSE, 0);
        gtk_box_pack_start(GTK_BOX(box), texts, TRUE, TRUE, 0);
        if (l->user) {
            GtkWidget *del = gtk_button_new_from_icon_name("user-trash-symbolic", GTK_ICON_SIZE_MENU);
            gtk_button_set_relief(GTK_BUTTON(del), GTK_RELIEF_NONE);
            gtk_widget_set_tooltip_text(del, "Remove this layout");
            g_autofree char *aname = g_strdup_printf("Remove layout %s", l->name);
            atk_object_set_name(gtk_widget_get_accessible(del), aname);
            gtk_widget_set_valign(del, GTK_ALIGN_CENTER);
            g_object_set_data_full(G_OBJECT(del), "stillo-layout", g_strdup(l->id), g_free);
            g_signal_connect(del, "clicked", G_CALLBACK(layout_delete), w);
            gtk_box_pack_end(GTK_BOX(box), del, FALSE, FALSE, 0);
            g_object_set_data(G_OBJECT(row), "stillo-user", GINT_TO_POINTER(1));
        }
        gtk_container_add(GTK_CONTAINER(row), box);
        g_object_set_data_full(G_OBJECT(row), "stillo-layout", g_strdup(l->id), g_free);
        atk_object_set_name(gtk_widget_get_accessible(row), l->name);
        gtk_container_add(GTK_CONTAINER(list), row);
    }
    g_object_set_data_full(G_OBJECT(w->popup), "stillo-layouts", layouts, (GDestroyNotify)g_ptr_array_unref);
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    style(footer, "card-footer");
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Name for the current tabs and panes");
    atk_object_set_name(gtk_widget_get_accessible(entry), "Layout name");
    GtkWidget *button = gtk_button_new_with_label("Save Layout");
    style(button, "suggested-action");
    gtk_box_pack_start(GTK_BOX(footer), entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(footer), button, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(card), footer, FALSE, FALSE, 0);
    g_signal_connect(button, "clicked", G_CALLBACK(layout_save_clicked), w);
    g_signal_connect(entry, "activate", G_CALLBACK(layout_save_clicked), w);
    g_signal_connect(list, "row-activated", G_CALLBACK(layout_activated), w);
    g_object_set_data(G_OBJECT(w->popup), "stillo-list", list);
    g_object_set_data(G_OBJECT(w->popup), "stillo-name", entry);
    g_object_set_data(G_OBJECT(w->popup), "stillo-keys", layout_keys);
    show_card(w);
    gtk_list_box_select_row(GTK_LIST_BOX(list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0));
    if (save) gtk_widget_grab_focus(entry);
    else gtk_widget_grab_focus(GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), 0)));
}

/* ---- keyboard shortcuts ---- */

static void shortcuts_filter(GtkSearchEntry *entry, GtkWidget *columns) {
    const char *query = gtk_entry_get_text(GTK_ENTRY(entry));
    GList *groups = gtk_container_get_children(GTK_CONTAINER(columns));
    for (GList *g = groups; g; g = g->next) {
        GList *rows = gtk_container_get_children(GTK_CONTAINER(g->data));
        int visible = 0;
        for (GList *r = rows->next; r; r = r->next) {
            const char *text = g_object_get_data(r->data, "stillo-search");
            gboolean on = fuzzy(query, text) > 0;
            gtk_widget_set_visible(r->data, on);
            visible += on;
        }
        gtk_widget_set_visible(g->data, visible > 0);
        g_list_free(rows);
    }
    g_list_free(groups);
}

void overlay_shortcuts(Win *w) {
    GtkWidget *card = open_card(w, "shortcuts", 0.88, 0.84, GTK_ALIGN_CENTER);
    g_autofree char *leader = g_settings_get_string(term_prefs, "leader-key");
    g_autofree char *lead = accel_label(leader);
    g_autofree char *hint = lead ? g_strdup_printf("Leader: %s, then the key shown", lead) : g_strdup("Leader key is off");
    heading(card, "Keyboard Shortcuts", hint);
    GtkWidget *entry = gtk_search_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Search shortcuts");
    atk_object_set_name(gtk_widget_get_accessible(entry), "Search shortcuts");
    style(entry, "palette-entry");
    gtk_box_pack_start(GTK_BOX(card), entry, FALSE, FALSE, 0);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_vexpand(scroll, TRUE);
    GtkWidget *columns = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(columns), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(columns), 3);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(columns), 1);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(columns), 28);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(columns), 16);
    gtk_widget_set_valign(columns, GTK_ALIGN_START);
    style(columns, "shortcut-columns");
    gtk_container_add(GTK_CONTAINER(scroll), columns);
    gtk_box_pack_start(GTK_BOX(card), scroll, TRUE, TRUE, 0);
    guint count = 0;
    const Action *actions = action_list(&count);
    const char *groups[] = {"Tabs", "Panes", "Edit", "View", "Windows"};
    GtkWidget *group_boxes = columns;
    for (guint g = 0; g < G_N_ELEMENTS(groups); g++) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        style(box, "shortcut-group");
        GtkWidget *title = gtk_label_new(groups[g]);
        gtk_label_set_xalign(GTK_LABEL(title), 0);
        style(title, "shortcut-group-title");
        gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
        for (guint i = 0; i < count; i++) {
            const Action *a = &actions[i];
            if (!g_str_equal(a->group, groups[g])) continue;
            if (g_str_has_prefix(a->id, "tab-") && !g_str_equal(a->id, "tab-1") && !g_str_equal(a->id, "tab-9"))
                continue;
            g_autofree char *accel = action_accel(a);
            g_autofree char *label = accel_label(accel);
            g_autofree char *chord = leader_text(a);
            if (!label && !chord) continue;
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
            style(row, "shortcut-row");
            const char *text = g_str_equal(a->id, "tab-1") ? "Go to Tab 1–8" : a->label;
            if (g_str_equal(a->id, "tab-1") && label) {
                g_free(label);
                label = g_strdup("Alt+1…8");
                g_free(chord);
                chord = lead ? g_strdup_printf("%s 1…8", lead) : NULL;
            }
            GtkWidget *name = gtk_label_new(text);
            gtk_label_set_xalign(GTK_LABEL(name), 0);
            gtk_box_pack_start(GTK_BOX(row), name, TRUE, TRUE, 0);
            if (chord) gtk_box_pack_end(GTK_BOX(row), keycap(chord), FALSE, FALSE, 0);
            if (label) gtk_box_pack_end(GTK_BOX(row), keycap(label), FALSE, FALSE, 0);
            g_object_set_data_full(G_OBJECT(row), "stillo-search",
                                   g_strdup_printf("%s %s %s %s", text, a->keywords ? a->keywords : "",
                                                   label ? label : "", groups[g]), g_free);
            gtk_widget_set_size_request(row, 320, -1);
            gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
        }
        gtk_container_add(GTK_CONTAINER(group_boxes), box);
    }
    /* Mouse and other gestures that have no command. */
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    style(box, "shortcut-group");
    GtkWidget *title = gtk_label_new("Mouse");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    style(title, "shortcut-group-title");
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
    const char *mouse[][2] = {{"Open a link", "Ctrl+Click"}, {"Close a tab", "Middle-click"},
                              {"Rename a tab", "Double-click"}, {"Switch tabs", "Scroll on tabs"},
                              {"Terminal menu", "Right-click"}, {"Reorder tabs", "Drag a tab"}};
    for (guint i = 0; i < G_N_ELEMENTS(mouse); i++) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        style(row, "shortcut-row");
        GtkWidget *name = gtk_label_new(mouse[i][0]);
        gtk_label_set_xalign(GTK_LABEL(name), 0);
        gtk_box_pack_start(GTK_BOX(row), name, TRUE, TRUE, 0);
        gtk_box_pack_end(GTK_BOX(row), keycap(mouse[i][1]), FALSE, FALSE, 0);
        g_object_set_data_full(G_OBJECT(row), "stillo-search", g_strdup_printf("%s %s mouse", mouse[i][0], mouse[i][1]), g_free);
        gtk_widget_set_size_request(row, 320, -1);
        gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(columns), box);
    /* The flow box wraps each group in a child; filter those. */
    g_signal_connect(entry, "search-changed", G_CALLBACK(shortcuts_filter), columns);
    show_card(w);
    gtk_widget_grab_focus(entry);
}

/* ---- rename a tab ---- */

static void rename_done(GtkEntry *entry, Tab *t) {
    const char *text = gtk_entry_get_text(entry);
    g_free(t->custom_title);
    t->custom_title = *text ? g_strdup(text) : NULL;
    win_refresh(t->win);
    win_save_session_soon();
    /* Last: without animations popdown emits "closed" at once, and that frees the popover. */
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(entry), GTK_TYPE_POPOVER);
    if (popover) gtk_popover_popdown(GTK_POPOVER(popover));
}

static gboolean destroy_later(gpointer widget) {
    gtk_widget_destroy(widget);
    g_object_unref(widget);
    return G_SOURCE_REMOVE;
}

static void rename_closed(GtkPopover *popover, Tab *t) {
    /* "closed" can come from inside gtk_popover_popdown(), which still uses the popover after. */
    g_signal_handlers_disconnect_by_data(popover, t);
    g_idle_add(destroy_later, g_object_ref(popover));
    if (t->win->current && t->win->current->active) gtk_widget_grab_focus(GTK_WIDGET(t->win->current->active->term));
}

void overlay_rename_tab(Win *w, Tab *t) {
    (void)w;
    GtkWidget *popover = gtk_popover_new(t->button);
    style(popover, "rename-popover");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(box), 10);
    GtkWidget *title = gtk_label_new("Tab Title");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    style(title, "card-title");
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), t->custom_title ? t->custom_title : "");
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), t->shown_title ? t->shown_title : "Automatic");
    gtk_entry_set_width_chars(GTK_ENTRY(entry), 26);
    atk_object_set_name(gtk_widget_get_accessible(entry), "Tab title");
    GtkWidget *hint = gtk_label_new("Leave empty to follow the folder or program.");
    style(hint, "dim-label");
    gtk_label_set_xalign(GTK_LABEL(hint), 0);
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), hint, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(popover), box);
    g_signal_connect(entry, "activate", G_CALLBACK(rename_done), t);
    g_signal_connect(popover, "closed", G_CALLBACK(rename_closed), t);
    gtk_widget_show_all(popover);
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_widget_grab_focus(entry);
}
