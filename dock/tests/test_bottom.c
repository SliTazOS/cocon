#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#define main dock_main
#include "../src/cocon-dock.c"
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
    char tmpl[] = "/tmp/cocon-dock-test-XXXXXX";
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

static void test_dock_y(void) {
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    g_assert_cmpint(dock_y(&geo, 70, 30, FALSE), ==, 1000);
    g_assert_cmpint(dock_y(&geo, 70, 24, TRUE), ==, 976);
    g_assert_cmpint(dock_y(&geo, 70, 48, TRUE), ==, 952);

    GdkRectangle geo2 = { 100, 40, 1280, 720 };
    g_assert_cmpint(dock_y(&geo2, 70, 36, FALSE), ==, 680);
    g_assert_cmpint(dock_y(&geo2, 70, 36, TRUE), ==, 644);
}

static void test_dock_zone_top(void) {
    g_assert_cmpint(dock_zone_top(1080, 30, FALSE), ==, 940);
    g_assert_cmpint(dock_zone_top(1080, 24, TRUE), ==, 916);
    g_assert_cmpint(dock_zone_top(1080, 48, TRUE), ==, 892);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dock/panel-bottom-read", test_panel_bottom_read);
    g_test_add_func("/dock/dock-y", test_dock_y);
    g_test_add_func("/dock/zone-top", test_dock_zone_top);
    return g_test_run();
}
