#include <glib.h>
#include <glib/gstdio.h>
#include <string.h>

#define main panel_main
#include "../src/cocon-panel.c"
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

static void test_config_position(void) {
    char tmpl[] = "/tmp/cocon-panel-test-XXXXXX";
    char *dir = g_mkdtemp(tmpl);
    g_assert_nonnull(dir);
    g_setenv("XDG_CONFIG_HOME", dir, TRUE);

    write_conf(dir, "[panel]\n");
    config_load();
    g_assert_false(g_cfg.bottom);
    g_assert_cmpint(g_cfg.height, ==, HEIGHT_DEFAULT);
    g_assert_cmpint(g_cfg.opacity, ==, 100);

    write_conf(dir, "[panel]\nheight=36\nbottom=true\nopacity=60\n");
    config_load();
    g_assert_true(g_cfg.bottom);
    g_assert_cmpint(g_cfg.height, ==, 36);
    g_assert_cmpint(g_cfg.opacity, ==, 60);

    write_conf(dir, "[panel]\nopacity=150\n");
    config_load();
    g_assert_cmpint(g_cfg.opacity, ==, 100);

    write_conf(dir, "[panel]\nopacity=-5\n");
    config_load();
    g_assert_cmpint(g_cfg.opacity, ==, 0);

    write_conf(dir, "[panel]\nheight=48\n[tray]\nicon-size=32px\n");
    config_load();
    g_assert_cmpint(g_cfg.tray_icon_px, ==, 32);

    write_conf(dir, "[panel]\nheight=30\n[tray]\nicon-size=80%\n");
    config_load();
    g_assert_cmpint(g_cfg.tray_icon_px, ==, 24);

    write_conf(dir, "[panel]\nheight=30\n[tray]\nicon-size=bogus\n");
    config_load();
    g_assert_cmpint(g_cfg.tray_icon_px, ==, 18);
    remove_conf(dir);
}

static void test_tray_icon_parse(void) {
    g_assert_cmpint(tray_icon_parse(NULL, 30), ==, 18);
    g_assert_cmpint(tray_icon_parse("24px", 30), ==, 24);
    g_assert_cmpint(tray_icon_parse("32px", 30), ==, 24);
    g_assert_cmpint(tray_icon_parse("80%", 48), ==, 38);
    g_assert_cmpint(tray_icon_parse("16px", 24), ==, 16);
    g_assert_cmpint(tray_icon_parse("", 30), ==, 18);
    g_assert_cmpint(tray_icon_parse("bogus", 30), ==, 18);
}

static void test_opacity_alpha(void) {
    g_assert_cmpint((int)(panel_opacity_alpha(100) * 100 + 0.5), ==, 100);
    g_assert_cmpint((int)(panel_opacity_alpha(40) * 100 + 0.5), ==, 40);
    g_assert_cmpint((int)(panel_opacity_alpha(0) * 100 + 0.5), ==, 0);
    g_assert_cmpint((int)(panel_opacity_alpha(150) * 100 + 0.5), ==, 100);
    g_assert_cmpint((int)(panel_opacity_alpha(-5) * 100 + 0.5), ==, 0);
}

static void test_panel_y(void) {
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    g_assert_cmpint(panel_y(&geo, 30, FALSE), ==, 0);
    g_assert_cmpint(panel_y(&geo, 30, TRUE), ==, 1050);

    GdkRectangle geo2 = { 1920, 100, 1280, 720 };
    g_assert_cmpint(panel_y(&geo2, 36, FALSE), ==, 100);
    g_assert_cmpint(panel_y(&geo2, 36, TRUE), ==, 784);
}

static void test_panel_strut_fill(void) {
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    long s[12];

    memset(s, 0x7f, sizeof s);
    panel_strut_fill(s, &geo, 30, FALSE, 1080);
    g_assert_cmpint(s[2], ==, 30);
    g_assert_cmpint(s[3], ==, 0);
    g_assert_cmpint(s[8], ==, 0);
    g_assert_cmpint(s[9], ==, 1919);

    memset(s, 0x7f, sizeof s);
    panel_strut_fill(s, &geo, 30, TRUE, 1080);
    g_assert_cmpint(s[2], ==, 0);
    g_assert_cmpint(s[3], ==, 30);
    g_assert_cmpint(s[8], ==, 0);
    g_assert_cmpint(s[9], ==, 0);
    g_assert_cmpint(s[10], ==, 0);
    g_assert_cmpint(s[11], ==, 1919);

    GdkRectangle geo2 = { 100, 50, 800, 600 };
    panel_strut_fill(s, &geo2, 36, TRUE, 700);
    g_assert_cmpint(s[3], ==, 36 + (700 - 650));
    g_assert_cmpint(s[10], ==, 100);
    g_assert_cmpint(s[11], ==, 899);
}

static void test_popup_y(void) {
    GdkRectangle geo = { 0, 0, 1920, 1080 };
    g_assert_cmpint(popup_y(&geo, 30, 200, 4, FALSE), ==, 34);
    g_assert_cmpint(popup_y(&geo, 30, 200, 4, TRUE), ==, 846);
    g_assert_cmpint(popup_y(&geo, 30, 200, 8, FALSE), ==, 38);
    g_assert_cmpint(popup_y(&geo, 30, 200, 8, TRUE), ==, 842);
}

static void test_panel_uses_alpha(void) {
    gboolean old_comp = g_composited;
    int old_op = g_cfg.opacity;
    g_composited = FALSE;
    g_cfg.opacity = 30;
    g_assert_false(panel_uses_alpha());
    g_composited = TRUE;
    g_cfg.opacity = 100;
    g_assert_false(panel_uses_alpha());
    g_composited = TRUE;
    g_cfg.opacity = 99;
    g_assert_true(panel_uses_alpha());
    g_composited = TRUE;
    g_cfg.opacity = 0;
    g_assert_true(panel_uses_alpha());
    g_composited = old_comp;
    g_cfg.opacity = old_op;
}

static void test_updates_count(void) {
    char tmpl[] = "/tmp/cocon-panel-test-XXXXXX";
    char *dir = g_mkdtemp(tmpl);
    g_assert_nonnull(dir);
    char *f = g_build_filename(dir, "packages.up", NULL);

    g_assert_cmpint(updates_count(NULL), ==, 0);
    g_assert_cmpint(updates_count(f), ==, 0);

    g_assert_true(g_file_set_contents(f, "", -1, NULL));
    g_assert_cmpint(updates_count(f), ==, 0);

    g_assert_true(g_file_set_contents(f, "\n  \n\t\n", -1, NULL));
    g_assert_cmpint(updates_count(f), ==, 0);

    g_assert_true(g_file_set_contents(f, "foo\n\nbar\n baz \n", -1, NULL));
    g_assert_cmpint(updates_count(f), ==, 3);

    g_remove(f);
    g_rmdir(dir);
    g_free(f);
}

int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/panel/config-position", test_config_position);
    g_test_add_func("/panel/tray-icon-parse", test_tray_icon_parse);
    g_test_add_func("/panel/opacity-alpha", test_opacity_alpha);
    g_test_add_func("/panel/uses-alpha", test_panel_uses_alpha);
    g_test_add_func("/panel/updates-count", test_updates_count);
    g_test_add_func("/panel/panel-y", test_panel_y);
    g_test_add_func("/panel/strut-fill", test_panel_strut_fill);
    g_test_add_func("/panel/popup-y", test_popup_y);
    return g_test_run();
}
