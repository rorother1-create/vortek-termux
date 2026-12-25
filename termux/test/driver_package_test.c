/* Unit tests for the meta.json reader and the GPU driver package resolver (no driver, no Android needed). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver_package.h"
#include "json_lite.h"

static int failures = 0, checks = 0;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; printf("FAIL (line %d): ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static char root[PATH_MAX];

static void writeFile(const char* dir, const char* name, const char* content, mode_t mode) {
    char path[PATH_MAX + 256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fputs(content, f);
    fclose(f);
    chmod(path, mode);
}

static char* makeDir(const char* name) {   /* returns root/name */
    static char path[8][PATH_MAX + 64]; static int slot = 0;
    char* p = path[slot++ % 8];
    snprintf(p, PATH_MAX + 64, "%s/%s", root, name);
    mkdir(p, 0755);
    chmod(p, 0755);
    return p;
}

/* ---------------------------------------------------------------- JSON */
static void testJson(void) {
    JsonValue v;

    CHECK(JsonLite_get("{\"a\":\"x\",\"b\":28,\"c\":true,\"d\":null}", "a", &v) == JSON_OK && v.kind == JSON_STRING && !strcmp(v.text, "x"), "string");
    CHECK(JsonLite_get("{\"a\":\"x\",\"b\":28,\"c\":true,\"d\":null}", "b", &v) == JSON_OK && v.kind == JSON_NUMBER && JsonLite_toLong(&v, -1) == 28, "number");
    CHECK(JsonLite_get("{\"a\":\"x\",\"b\":28,\"c\":true,\"d\":null}", "c", &v) == JSON_OK && v.kind == JSON_BOOL, "bool");
    CHECK(JsonLite_get("{\"a\":\"x\",\"b\":28,\"c\":true,\"d\":null}", "d", &v) == JSON_OK && v.kind == JSON_NULL, "null");
    CHECK(JsonLite_get("{\"a\":1}", "zzz", &v) == JSON_NOT_FOUND, "missing key");
    CHECK(JsonLite_get("{}", "a", &v) == JSON_NOT_FOUND, "empty object");
    CHECK(JsonLite_get("  \n\t{ \"a\" : \"x\" }  ", "a", &v) == JSON_OK && !strcmp(v.text, "x"), "whitespace everywhere");
    CHECK(JsonLite_get("\xEF\xBB\xBF{\"a\":\"x\"}", "a", &v) == JSON_OK && !strcmp(v.text, "x"), "UTF-8 BOM");

    /* nested values are skipped correctly, including brackets and quotes inside strings */
    CHECK(JsonLite_get("{\"n\":{\"x\":[1,2,{\"y\":\"}]\"}],\"z\":\"\\\"}\"},\"a\":\"found\"}", "a", &v) == JSON_OK && !strcmp(v.text, "found"), "skips nested structures and tricky strings");
    CHECK(JsonLite_get("{\"n\":{\"a\":\"inner\"},\"a\":\"outer\"}", "a", &v) == JSON_OK && !strcmp(v.text, "outer"), "only top-level members count");
    CHECK(JsonLite_get("{\"o\":{\"k\":1}}", "o", &v) == JSON_OK && v.kind == JSON_OTHER, "object value reported as OTHER");
    CHECK(JsonLite_get("{\"a\":\"first\",\"a\":\"second\"}", "a", &v) == JSON_OK && !strcmp(v.text, "first"), "duplicate key: first wins");

    /* escapes */
    CHECK(JsonLite_get("{\"a\":\"l1\\nl2\\t\\\\ \\\" \\/\"}", "a", &v) == JSON_OK && !strcmp(v.text, "l1\nl2\t\\ \" /"), "simple escapes");
    CHECK(JsonLite_get("{\"a\":\"caf\\u00e9\"}", "a", &v) == JSON_OK && !strcmp(v.text, "caf\xC3\xA9"), "\\u00e9 -> UTF-8");
    CHECK(JsonLite_get("{\"a\":\"\\u20ac\"}", "a", &v) == JSON_OK && !strcmp(v.text, "\xE2\x82\xAC"), "\\u20ac (3-byte)");
    CHECK(JsonLite_get("{\"a\":\"\\ud83d\\ude00\"}", "a", &v) == JSON_OK && !strcmp(v.text, "\xF0\x9F\x98\x80"), "surrogate pair -> 4-byte UTF-8");
    CHECK(JsonLite_get("{\"a\":\"\\ud83d\"}", "a", &v) == JSON_ERROR, "lone high surrogate rejected");
    CHECK(JsonLite_get("{\"a\":\"\\ude00\"}", "a", &v) == JSON_ERROR, "lone low surrogate rejected");
    CHECK(JsonLite_get("{\"a\":\"\\u12g4\"}", "a", &v) == JSON_ERROR, "bad hex digit rejected");
    CHECK(JsonLite_get("{\"a\":\"\\q\"}", "a", &v) == JSON_ERROR, "unknown escape rejected");

    /* escaped key */
    CHECK(JsonLite_get("{\"li\\u0062raryName\":\"x.so\"}", "libraryName", &v) == JSON_OK && !strcmp(v.text, "x.so"), "escaped key matches");

    /* long values are truncated and flagged, never overflow */
    char longJson[2048]; strcpy(longJson, "{\"a\":\"");
    for (int i = 0; i < 600; i++) strcat(longJson, "z");
    strcat(longJson, "\"}");
    CHECK(JsonLite_get(longJson, "a", &v) == JSON_OK && v.truncated && strlen(v.text) == sizeof(v.text) - 1, "long string truncated + flagged");

    /* malformed input */
    CHECK(JsonLite_get("", "a", &v) == JSON_ERROR, "empty input");
    CHECK(JsonLite_get("[1,2]", "a", &v) == JSON_ERROR, "array is not an object");
    CHECK(JsonLite_get("\"str\"", "a", &v) == JSON_ERROR, "string is not an object");
    CHECK(JsonLite_get("{\"a\":\"unterminated}", "a", &v) == JSON_ERROR, "unterminated string");
    CHECK(JsonLite_get("{\"a\" \"x\"}", "a", &v) == JSON_ERROR, "missing colon");
    CHECK(JsonLite_get("{\"a\":1", "b", &v) == JSON_ERROR, "missing closing brace while skipping");
    CHECK(JsonLite_get("{\"a\":1 \"b\":2}", "b", &v) == JSON_ERROR, "missing comma");
    CHECK(JsonLite_get("{\"a\":[1,2}", "b", &v) == JSON_ERROR, "mismatched brackets");
    CHECK(JsonLite_get(NULL, "a", &v) == JSON_ERROR && JsonLite_get("{}", NULL, &v) == JSON_ERROR, "NULL arguments");
    {   /* absurd nesting must fail, not crash */
        char deep[4096]; size_t n = 0; deep[n++] = '{'; strcpy(deep + n, "\"a\":"); n += 4;
        for (int i = 0; i < 500; i++) deep[n++] = '[';
        deep[n] = 0;
        CHECK(JsonLite_get(deep, "zz", &v) == JSON_ERROR, "deep nesting rejected");
    }

    JsonValue num; JsonLite_get("{\"n\":\"28\",\"m\":28.5,\"t\":\"abc\",\"b\":true}", "n", &num);
    CHECK(JsonLite_toLong(&num, -1) == 28, "numeric string -> 28");
    JsonLite_get("{\"n\":\"28\",\"m\":28.5,\"t\":\"abc\",\"b\":true}", "m", &num);
    CHECK(JsonLite_toLong(&num, -1) == -1, "28.5 is not an integer -> fallback");
    JsonLite_get("{\"n\":\"28\",\"m\":28.5,\"t\":\"abc\",\"b\":true}", "t", &num);
    CHECK(JsonLite_toLong(&num, -1) == -1, "text -> fallback");
    JsonLite_get("{\"n\":\"28\",\"m\":28.5,\"t\":\"abc\",\"b\":true}", "b", &num);
    CHECK(JsonLite_toLong(&num, -1) == -1, "bool -> fallback");
    CHECK(JsonLite_toLong(NULL, 7) == 7, "NULL -> fallback");
}

/* ---------------------------------------------------------------- driver packages */
static void testPackages(void) {
    DriverPackage p;

    /* the example from the libadrenotools package spec */
    char* d = makeDir("adpkg");
    writeFile(d, "meta.json", "{\n \"schemaVersion\": 1,\n \"name\": \"Turnip Mesa 24.1\",\n \"description\": \"x\",\n \"author\": \"Someone\",\n"
                              " \"packageVersion\": \"3\",\n \"vendor\": \"Mesa\",\n \"driverVersion\": \"Vulkan 1.3.274\",\n \"minApi\": 28,\n"
                              " \"libraryName\": \"vulkan.ad07XX.so\"\n}\n", 0644);
    writeFile(d, "vulkan.ad07XX.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 33, &p) == DRIVER_PACKAGE_OK, "ADPKG example loads");
    CHECK(!strcmp(p.libraryName, "vulkan.ad07XX.so") && !strcmp(p.name, "Turnip Mesa 24.1") && !strcmp(p.vendor, "Mesa") &&
          !strcmp(p.driverVersion, "Vulkan 1.3.274") && !strcmp(p.author, "Someone") && !strcmp(p.packageVersion, "3") &&
          p.schemaVersion == 1 && p.minApi == 28, "all meta.json fields read");
    CHECK(p.directory[strlen(p.directory) - 1] == '/' && p.directory[0] == '/', "directory is absolute with a trailing slash: %s", p.directory);

    /* libvulkan_*.so naming, library found through meta.json */
    d = makeDir("mesa");
    writeFile(d, "meta.json", "{\"name\":\"freedreno\",\"libraryName\":\"libvulkan_freedreno.so\"}", 0644);
    writeFile(d, "libvulkan_freedreno.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "libvulkan_freedreno.so"), "libvulkan_*.so via libraryName");

    /* no libraryName: discover libvulkan_*.so, deterministic (sorted) when several exist */
    d = makeDir("discover");
    writeFile(d, "meta.json", "{\"name\":\"d\"}", 0644);
    writeFile(d, "libvulkan_b.so", "ELF", 0755);
    writeFile(d, "libvulkan_a.so", "ELF", 0755);
    writeFile(d, "libhook.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "libvulkan_a.so"), "discovers libvulkan_*.so, sorted: got %s", p.libraryName);

    d = makeDir("discover2");
    writeFile(d, "meta.json", "{}", 0644);
    writeFile(d, "vulkan.ad0615.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "vulkan.ad0615.so"), "falls back to vulkan*.so");

    d = makeDir("empty");
    writeFile(d, "meta.json", "{\"name\":\"e\"}", 0644);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_NO_LIBRARY, "no library at all");

    d = makeDir("missinglib");
    writeFile(d, "meta.json", "{\"libraryName\":\"gone.so\"}", 0644);
    writeFile(d, "libvulkan_other.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_NO_LIBRARY, "libraryName that does not exist is an error (no silent other pick)");

    /* libraryName must not escape the package directory */
    const char* evil[] = {"../evil.so", "sub/evil.so", "/etc/evil.so", "..", ".", "a\\\\b.so", ""};
    for (size_t i = 0; i < sizeof(evil) / sizeof(evil[0]); i++) {
        d = makeDir("evil");
        char meta[256]; snprintf(meta, sizeof(meta), "{\"libraryName\":\"%s\"}", evil[i]);
        writeFile(d, "meta.json", meta, 0644);
        writeFile(d, "libvulkan_x.so", "ELF", 0755);
        DriverPackageStatus s = DriverPackage_load(d, NULL, 0, &p);
        CHECK(s == DRIVER_PACKAGE_UNSAFE_LIBRARY_NAME, "libraryName '%s' must be rejected (got %d)", evil[i], s);
    }

    /* bad / missing meta.json */
    d = makeDir("badjson");
    writeFile(d, "meta.json", "{\"name\": oops", 0644);
    writeFile(d, "libvulkan_x.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_BAD_META_JSON, "malformed meta.json");
    d = makeDir("arrayjson");
    writeFile(d, "meta.json", "[1,2,3]", 0644);
    writeFile(d, "libvulkan_x.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_BAD_META_JSON, "meta.json that is not an object");
    d = makeDir("nometa");
    writeFile(d, "libvulkan_x.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_NO_META_JSON, "directory without meta.json");

    /* ways to name a package */
    char search[PATH_MAX * 2 + 8];
    snprintf(search, sizeof(search), "%s/nowhere:%s", root, root);
    CHECK(DriverPackage_load("mesa", search, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "libvulkan_freedreno.so"), "bare name found in the 2nd search directory");
    CHECK(DriverPackage_load("mesa", NULL, 0, &p) == DRIVER_PACKAGE_NOT_FOUND, "bare name without a search path");
    CHECK(DriverPackage_load("unknown-driver", search, 0, &p) == DRIVER_PACKAGE_NOT_FOUND, "unknown name");
    char path[PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/mesa/", root);
    CHECK(DriverPackage_load(path, NULL, 0, &p) == DRIVER_PACKAGE_OK, "directory path with a trailing slash");
    snprintf(path, sizeof(path), "%s/mesa/meta.json", root);
    CHECK(DriverPackage_load(path, NULL, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "libvulkan_freedreno.so"), "path of meta.json");
    d = makeDir("justso");
    writeFile(d, "libvulkan_solo.so", "ELF", 0755);
    snprintf(path, sizeof(path), "%s/libvulkan_solo.so", d);
    CHECK(DriverPackage_load(path, NULL, 0, &p) == DRIVER_PACKAGE_OK && !strcmp(p.libraryName, "libvulkan_solo.so"), "path of the .so itself (meta.json optional)");
    snprintf(path, sizeof(path), "%s/does-not-exist", root);
    CHECK(DriverPackage_load(path, NULL, 0, &p) == DRIVER_PACKAGE_NOT_FOUND, "path that does not exist");
    CHECK(DriverPackage_load("", NULL, 0, &p) == DRIVER_PACKAGE_NOT_FOUND && DriverPackage_load(NULL, NULL, 0, &p) == DRIVER_PACKAGE_NOT_FOUND, "empty / NULL name");
    char link[PATH_MAX + 64], target[PATH_MAX + 64];
    snprintf(link, sizeof(link), "%s/mesa-link", root); snprintf(target, sizeof(target), "%s/mesa", root);
    CHECK(symlink(target, link) == 0, "test setup: symlink");
    CHECK(DriverPackage_load(link, NULL, 0, &p) == DRIVER_PACKAGE_OK && strstr(p.directory, "mesa-link") == NULL, "symlinked directory resolves to the real path");

    /* minApi */
    d = makeDir("new");
    writeFile(d, "meta.json", "{\"minApi\":33,\"libraryName\":\"libvulkan_n.so\"}", 0644);
    writeFile(d, "libvulkan_n.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 28, &p) == DRIVER_PACKAGE_API_TOO_OLD, "minApi 33 on API 28");
    CHECK(DriverPackage_load(d, NULL, 33, &p) == DRIVER_PACKAGE_OK, "minApi 33 on API 33");
    CHECK(DriverPackage_load(d, NULL, 34, &p) == DRIVER_PACKAGE_OK, "minApi 33 on API 34");
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_OK, "unknown device API: check skipped");
    d = makeDir("strapi");
    writeFile(d, "meta.json", "{\"minApi\":\"30\",\"libraryName\":\"libvulkan_n.so\"}", 0644);
    writeFile(d, "libvulkan_n.so", "ELF", 0755);
    CHECK(DriverPackage_load(d, NULL, 28, &p) == DRIVER_PACKAGE_API_TOO_OLD, "minApi given as a string is honoured");

    /* permissions: something loaded into the process must not be writable by everyone */
    d = makeDir("wwlib");
    writeFile(d, "meta.json", "{\"libraryName\":\"libvulkan_w.so\"}", 0644);
    writeFile(d, "libvulkan_w.so", "ELF", 0666);
    { char lib[PATH_MAX + 64]; snprintf(lib, sizeof(lib), "%s/libvulkan_w.so", d); chmod(lib, 0777); }
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_UNSAFE_PERMISSIONS, "world-writable library rejected");
    d = makeDir("wwdir");
    writeFile(d, "meta.json", "{\"libraryName\":\"libvulkan_w.so\"}", 0644);
    writeFile(d, "libvulkan_w.so", "ELF", 0755);
    chmod(d, 0777);
    CHECK(DriverPackage_load(d, NULL, 0, &p) == DRIVER_PACKAGE_UNSAFE_PERMISSIONS, "world-writable directory rejected");
    chmod(d, 0755);

    for (int s = 0; s <= DRIVER_PACKAGE_API_TOO_OLD; s++) CHECK(DriverPackage_statusText((DriverPackageStatus)s)[0] != '\0', "status text %d", s);
}

int main(void) {
    snprintf(root, sizeof(root), "%s/vortek-pkgtest-XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(root)) { perror("mkdtemp"); return 2; }
    chmod(root, 0755);

    testJson();
    testPackages();

    char cmd[PATH_MAX + 32]; snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root); if (system(cmd)) {}
    printf("%s: %d checks, %d failure(s)\n", failures ? "FAIL" : "PASS", checks, failures);
    return failures ? 1 : 0;
}
