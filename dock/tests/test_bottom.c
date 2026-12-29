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

static void test_rect_covers(void) {
    GdkRectangle m = { 0, 0, 1920, 1080 };
    g_assert_true(rect_covers(0, 0, 1920, 1080, &m));
    g_assert_true(rect_covers(-1, -1, 1922, 1082, &m));
    /* decorated maximized window: the client area is smaller */
    g_assert_false(rect_covers(0, 20, 1920, 1060, &m));
    /* full screen window on another monitor */
    g_assert_false(rect_covers(1920, 0, 1920, 1080, &m));

    GdkRectangle m2 = { 100, 40, 1280, 720 };
    g_assert_true(rect_covers(100, 40, 1280, 720, &m2));
    g_assert_false(rect_covers(100, 40, 1279, 720, &m2));
    g_assert_false(rect_covers(0, 0, 1280, 720, &m2));
}

static void test_point_in_rect(void) {
    g_assert_true(point_in_rect(10, 10, 10, 10, 20, 20));
    g_assert_true(point_in_rect(29, 29, 10, 10, 20, 20));
    g_assert_false(point_in_rect(30, 20, 10, 10, 20, 20));
    g_assert_false(point_in_rect(9, 20, 10, 10, 20, 20));
    g_assert_false(point_in_rect(20, 30, 10, 10, 20, 20));
}

static void test_fullscreen_state(void) {
    /* EWMH fullscreen wins, even with a stale MAXIMIZED state */
    g_assert_true(fullscreen_from_state(TRUE, TRUE, TRUE, FALSE));
    /* a borderless window over the monitor is fullscreen */
    g_assert_true(fullscreen_from_state(FALSE, FALSE, FALSE, TRUE));
    /* maximized is never fullscreen, even when the client covers the
     * monitor (undecorated maximize) */
    g_assert_false(fullscreen_from_state(FALSE, TRUE, FALSE, TRUE));
    g_assert_false(fullscreen_from_state(FALSE, FALSE, TRUE, TRUE));
    g_assert_false(fullscreen_from_state(FALSE, FALSE, FALSE, FALSE));
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/dock/panel-bottom-read", test_panel_bottom_read);
    g_test_add_func("/dock/dock-y", test_dock_y);
    g_test_add_func("/dock/zone-top", test_dock_zone_top);
    g_test_add_func("/dock/rect-covers", test_rect_covers);
    g_test_add_func("/dock/point-in-rect", test_point_in_rect);
    g_test_add_func("/dock/fullscreen-state", test_fullscreen_state);
    return g_test_run();
}
