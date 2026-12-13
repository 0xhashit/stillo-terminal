#include "clipboard-provider.h"
#include <glib/gstdio.h>

static void make_executable(const char *path) {
    g_assert_true(g_file_set_contents(path, "#!/bin/sh\nexit 0\n", -1, NULL));
    g_assert_cmpint(g_chmod(path, 0700), ==, 0);
}

static void providers(void) {
    g_autofree char *dir = g_dir_make_tmp("stillo-clipboard-test-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("PATH", dir, TRUE);
    g_setenv("XDG_DATA_HOME", dir, TRUE);
    g_setenv("XDG_DATA_DIRS", dir, TRUE);
    g_autofree char *copyq = g_build_filename(dir, "copyq", NULL);
    g_autofree char *client = g_build_filename(dir, "gpaste-client", NULL);
    g_autofree char *ui = g_build_filename(dir, "gpaste-ui", NULL);
    g_autofree char *custom = g_build_filename(dir, "custom program", NULL);
    const char *name = NULL;
    g_assert_null(fg_history_resolve("auto", NULL, &name));
    make_executable(client);
    g_assert_null(fg_history_resolve("gpaste", NULL, &name));
    make_executable(copyq);
    g_auto(GStrv) fallback = fg_history_resolve("auto", NULL, &name);
    g_assert_cmpstr(name, ==, "CopyQ");
    g_assert_cmpstr(fallback[0], ==, copyq);
    g_assert_cmpstr(fallback[1], ==, "show");
    g_assert_null(fallback[2]);
    make_executable(ui);
    g_auto(GStrv) gpaste = fg_history_resolve("auto", NULL, &name);
    g_assert_cmpstr(name, ==, "GPaste");
    g_assert_cmpstr(gpaste[0], ==, client);
    g_assert_cmpstr(gpaste[1], ==, "ui");
    g_assert_null(gpaste[2]);
    g_assert_null(fg_history_resolve("disabled", NULL, &name));
    g_assert_null(name);

    make_executable(custom);
    const char *arguments[] = {custom, "one argument with spaces", "$(unused); | >", NULL};
    g_auto(GStrv) command = fg_history_resolve("custom", arguments, &name);
    g_assert_cmpstr(name, ==, "Custom command");
    for (guint i = 0; arguments[i]; ++i) g_assert_cmpstr(command[i], ==, arguments[i]);
    g_assert_null(command[3]);
    const char *missing[] = {"./local/manager", NULL};
    g_assert_null(fg_history_resolve("custom", missing, &name));
    g_assert_null(fg_history_resolve("custom", NULL, &name));
    g_assert_cmpint(g_remove(client), ==, 0);
    g_assert_cmpint(g_remove(ui), ==, 0);
    g_assert_cmpint(g_remove(copyq), ==, 0);
    g_assert_cmpint(g_remove(custom), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/clipboard/provider-resolution", providers);
    return g_test_run();
}
