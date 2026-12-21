#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#define main ctrl_main
#include "../src/cocon-ctrl.c"
#undef main

static void write_conf(const char *dir, const char *content) {
    char *cocon = g_build_filename(dir, "cocon", NULL);
    char *conf = g_build_filename(cocon, "panel.conf", NULL);
    g_mkdir_with_parents(cocon, 0755);
    g_assert_true(g_file_set_contents(conf, content, -1, NULL));
    g_free(conf);
    g_free(cocon);
}

static void remove_conf(const char *dir) {
    char *cocon = g_build_filename(dir, "cocon", NULL);
    char *conf = g_build_filename(cocon, "panel.conf", NULL);
    g_remove(conf);
    g_rmdir(cocon);
    g_rmdir(dir);
    g_free(conf);
    g_free(cocon);
}

static void test_panel_bottom_read(void) {
    char tmpl[] = "/tmp/cocon-ctrl-test-XXXXXX";
    char *dir = g_mkdtemp(tmpl);
    g_assert_nonnull(dir);
    g_setenv("XDG_CONFIG_HOME", dir, TRUE);

    gboolean bottom = TRUE;
    int height = 0;
    write_conf(dir, "[panel]\n");
    panel_bottom_read(&bottom, &height);
    g_assert_false(bottom);
    g_assert_cmpint(height, ==, 30);

    write_conf(dir, "[panel]\nheight=36\nbottom=true\n");
    panel_bottom_read(&bottom, &height);
    g_assert_true(bottom);
    g_assert_cmpint(height, ==, 36);

    write_conf(dir, "[panel]\nheight=99\n");
    panel_bottom_read(&bottom, &height);
    g_assert_false(bottom);
    g_assert_cmpint(height, ==, 48);
    remove_conf(dir);
}

static void test_ctrl_y(void) {
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    g_assert_cmpint(ctrl_y(&geo, 30, 100, FALSE), ==, 34);
    g_assert_cmpint(ctrl_y(&geo, 36, 100, FALSE), ==, 40);
    g_assert_cmpint(ctrl_y(&geo, 30, 100, TRUE), ==, 946);
    g_assert_cmpint(ctrl_y(&geo, 36, 100, TRUE), ==, 940);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ctrl/panel-bottom-read", test_panel_bottom_read);
    g_test_add_func("/ctrl/ctrl-y", test_ctrl_y);
    return g_test_run();
}
