/* The library scan: which files count, their order, titles and durations,
   the depth limit, the folders to watch, the library folder found in any
   case, and the signature that tells a copy in progress.

   usage: test_library DATA_DIR */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "check.h"
#include "conf.h"
#include "helpers.h"
#include "library.h"

static const char* g_data;
static char g_root[256];

static void copy(const char* from, const char* to)
{
    char src[512], dst[512];
    snprintf(src, sizeof(src), "%s/%s", g_data, from);
    snprintf(dst, sizeof(dst), "%s/%s", g_root, to);
    copy_file(src, dst);
}

static void dir(const char* sub)
{
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", g_root, sub);
    mkdir(p, 0777);
}

static void test_scan(void)
{
    dir("");
    dir("a");
    dir("b");
    dir("d1");
    dir("d1/d2");
    dir("d1/d2/d3");
    dir("d1/d2/d3/d4");
    copy("cbr44.mp3", "a/x.mp3");
    copy("vbr44.mp3", "b/y.mp3");
    copy("s48.mp3", "Z.MP3");
    copy("mono22.mp3", ".hidden.mp3");
    copy("mono22.mp3", "d1/d2/d3/deep.mp3");
    copy("mono22.mp3", "d1/d2/d3/d4/too_deep.mp3");
    char text[512];
    snprintf(text, sizeof(text), "%s/notes.mp3", g_root);
    FILE* f = fopen(text, "w");
    fputs("not audio\n", f);
    fclose(f);
    /* A FIFO named .mp3 is passed over, without blocking the scan. */
    snprintf(text, sizeof(text), "%s/pipe.mp3", g_root);
    CHECK_EQ_INT(mkfifo(text, 0666), 0);

    struct library lib = {0};
    const char* roots[] = {g_root, "/nonexistent/folder"};
    library_scan(&lib, roots, 2, 1);
    CHECK_EQ_INT(lib.count, 4);
    if(lib.count == 4)
    {
        CHECK(strstr(lib.items[0].path, "/a/x.mp3") != NULL);
        CHECK(strstr(lib.items[1].path, "/b/y.mp3") != NULL);
        CHECK(strstr(lib.items[2].path, "/d1/d2/d3/deep.mp3") != NULL);
        CHECK(strstr(lib.items[3].path, "/Z.MP3") != NULL);
        CHECK(!strcmp(lib.items[0].title, "Tonalit\xc3\xa9 1 kHz"));
        CHECK(!strcmp(lib.items[0].subtitle, "BackSound \xe2\x80\x94 Tests"));
        CHECK(!strcmp(lib.items[1].subtitle, "\xc3\x89t\xc3\xa9"));
        /* No tags: the file name, and the folder below it. */
        CHECK(!strcmp(lib.items[2].title, "deep"));
        CHECK(!strcmp(lib.items[2].subtitle, "d3"));
        for(size_t i = 0; i < lib.count; i++)
        {
            CHECK(lib.items[i].duration_ms > 1900);
            CHECK_EQ_INT(lib.items[i].on_usb, 0);
        }
        CHECK_EQ_INT(library_find(&lib, lib.items[3].path), 3);
    }
    CHECK_EQ_INT(library_find(&lib, "/nope.mp3"), -1);

    /* The folders walked on the disk, the root included: the ones to
       watch. d4 is past the depth limit, and the USB root is left out. */
    CHECK_EQ_INT(lib.nfolders, 6);
    int found_d3 = 0;
    for(size_t i = 0; i < lib.nfolders; i++)
        found_d3 |= strstr(lib.folders[i], "/d1/d2/d3") != NULL && strstr(lib.folders[i], "/d4") == NULL;
    CHECK(found_d3);
    const char* with_usb[] = {g_root, g_root};
    library_scan(&lib, with_usb, 2, 1);
    CHECK_EQ_INT(lib.count, 8);
    CHECK_EQ_INT(lib.nfolders, 6);

    /* A rescan replaces the content (no leak under ASan). */
    library_scan(&lib, roots, 1, 1);
    CHECK_EQ_INT(lib.count, 4);
    library_free(&lib);
    CHECK_EQ_INT(lib.count, 0);
    CHECK_EQ_INT(lib.nfolders, 0);
}

/* The library folder is found whatever its case; a file of that name does
   not count. */
static void test_folder(void)
{
    dir("p1");
    dir("p1/BACKSOUND");
    dir("p2");
    char file[512];
    snprintf(file, sizeof(file), "%s/p2/backsound", g_root);
    FILE* f = fopen(file, "w");
    fclose(f);
    char parent[512], out[512];
    snprintf(parent, sizeof(parent), "%s/p1", g_root);
    CHECK_EQ_INT(library_folder(parent, "BackSound", out, sizeof(out)), 0);
    CHECK(strstr(out, "/p1/BACKSOUND") != NULL);
    snprintf(parent, sizeof(parent), "%s/p2", g_root);
    CHECK_EQ_INT(library_folder(parent, "BackSound", out, sizeof(out)), -1);
    CHECK_EQ_INT(library_folder("/nonexistent", "BackSound", out, sizeof(out)), -1);
    /* A path that does not fit is not given. */
    snprintf(parent, sizeof(parent), "%s/p1", g_root);
    CHECK_EQ_INT(library_folder(parent, "BackSound", out, 8), -1);
}

/* The signature changes when a file grows (a copy in progress) or appears,
   not for files the library ignores. */
static void test_signature(void)
{
    dir("sig");
    dir("sig/sub");
    char root[512];
    snprintf(root, sizeof(root), "%s/sig", g_root);
    const char* roots[] = {root};
    copy("cbr44.mp3", "sig/one.mp3");
    uint64_t a = library_signature(roots, 1);
    CHECK(a == library_signature(roots, 1));
    char path[512];
    snprintf(path, sizeof(path), "%s/sig/one.mp3", g_root);
    FILE* f = fopen(path, "ab");
    fputc(0, f);
    fclose(f);
    uint64_t b = library_signature(roots, 1);
    CHECK(b != a);
    snprintf(path, sizeof(path), "%s/sig/notes.txt", g_root);
    f = fopen(path, "w");
    fputs("ignored", f);
    fclose(f);
    CHECK(library_signature(roots, 1) == b);
    copy("s48.mp3", "sig/sub/two.mp3");
    CHECK(library_signature(roots, 1) != b);
}

static void test_conf(void)
{
    char path[300];
    snprintf(path, sizeof(path), "%s/test.conf", g_root);
    const char* keys[] = {"volume", "repeat"};
    int values[] = {55, 1};
    CHECK_EQ_INT(conf_write_ints(path, keys, values, 2), 0);
    CHECK_EQ_INT(conf_get_int(path, "volume", 70, 0, 100), 55);
    CHECK_EQ_INT(conf_get_int(path, "repeat", 0, 0, 1), 1);
    CHECK_EQ_INT(conf_get_int(path, "missing", 2, 0, 2), 2);
    CHECK_EQ_INT(conf_get_int(path, "volume", 70, 0, 50), 70); /* out of range */
    CHECK_EQ_INT(conf_get_int("/nonexistent/x.conf", "volume", 70, 0, 100), 70);
    FILE* f = fopen(path, "w");
    fputs("volumex=3\nvolume=12abc\n", f);
    fclose(f);
    CHECK_EQ_INT(conf_get_int(path, "volume", 70, 0, 100), 70);
}

int main(int argc, char** argv)
{
    g_data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_root, sizeof(g_root), "/tmp/bs_library_%d", (int)getpid());
    test_scan();
    test_folder();
    test_signature();
    test_conf();
    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_root);
    CHECK(system(cmd) == 0);
    return check_report("test_library");
}
