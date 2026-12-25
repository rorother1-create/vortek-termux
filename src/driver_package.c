#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "driver_package.h"
#include "json_lite.h"

#define MAX_META_JSON_SIZE (64 * 1024)

const char* DriverPackage_statusText(DriverPackageStatus status) {
    switch (status) {
        case DRIVER_PACKAGE_OK: return "ok";
        case DRIVER_PACKAGE_NOT_FOUND: return "driver not found";
        case DRIVER_PACKAGE_NO_META_JSON: return "no meta.json in the driver directory";
        case DRIVER_PACKAGE_BAD_META_JSON: return "meta.json is not valid JSON";
        case DRIVER_PACKAGE_NO_LIBRARY: return "the driver library named by meta.json (or any libvulkan_*.so) was not found";
        case DRIVER_PACKAGE_UNSAFE_LIBRARY_NAME: return "libraryName in meta.json must be a plain file name";
        case DRIVER_PACKAGE_UNSAFE_PERMISSIONS: return "the driver directory or library is writable by everyone";
        case DRIVER_PACKAGE_API_TOO_OLD: return "the driver needs a newer Android version (minApi in meta.json)";
    }
    return "unknown error";
}

static bool isDirectory(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool isRegularFile(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool isWorldWritable(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & S_IWOTH);
}

static bool hasSuffix(const char* text, const char* suffix) {
    size_t n = strlen(text), m = strlen(suffix);
    return n >= m && strcmp(text + n - m, suffix) == 0;
}

/* A library name from meta.json ends up in dlopen(): it must stay inside the package directory. */
static bool isPlainFileName(const char* name) {
    size_t length = strlen(name);
    if (length == 0 || length >= 255) return false;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return false;
    for (const char* p = name; *p; p++) {
        if (*p == '/' || *p == '\\' || (unsigned char)*p < 0x20) return false;
    }
    return true;
}

static int compareNames(const void* a, const void* b) {
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/* First name (sorted, for a stable choice) in `directory` that starts with `prefix` and ends with ".so". */
static bool findLibraryByPattern(const char* directory, const char* prefix, char* out, size_t outSize) {
    DIR* dir = opendir(directory);
    if (!dir) return false;

    char* names[512];
    int count = 0;
    for (struct dirent* entry; (entry = readdir(dir)) && count < 512; ) {
        if (strncmp(entry->d_name, prefix, strlen(prefix)) == 0 && hasSuffix(entry->d_name, ".so") && isPlainFileName(entry->d_name)) {
            names[count++] = strdup(entry->d_name);
        }
    }
    closedir(dir);

    bool found = false;
    if (count > 0) {
        qsort(names, (size_t)count, sizeof(char*), compareNames);
        snprintf(out, outSize, "%s", names[0]);
        found = true;
    }
    for (int i = 0; i < count; i++) free(names[i]);
    return found;
}

static char* readSmallFile(const char* path) {
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    char* buffer = malloc(MAX_META_JSON_SIZE + 1);
    size_t length = buffer ? fread(buffer, 1, MAX_META_JSON_SIZE + 1, file) : 0;
    fclose(file);
    if (!buffer || length > MAX_META_JSON_SIZE) { free(buffer); return NULL; }
    buffer[length] = '\0';
    return buffer;
}

static void copyString(const char* json, const char* key, char* out, size_t outSize) {
    JsonValue value;
    if (JsonLite_get(json, key, &value) == JSON_OK && value.kind == JSON_STRING) snprintf(out, outSize, "%.*s", (int)outSize - 1, value.text);   /* display fields: cut if too long */
}

DriverPackageStatus DriverPackage_load(const char* nameOrPath, const char* searchPath, int deviceApiLevel, DriverPackage* out) {
    memset(out, 0, sizeof(*out));
    if (!nameOrPath || !*nameOrPath) return DRIVER_PACKAGE_NOT_FOUND;

    char directory[PATH_MAX] = {0};
    char explicitLibrary[256] = {0};

    if (strchr(nameOrPath, '/')) {
        if (isDirectory(nameOrPath)) snprintf(directory, sizeof(directory), "%s", nameOrPath);
        else if (isRegularFile(nameOrPath)) {
            char copy[PATH_MAX];
            snprintf(copy, sizeof(copy), "%s", nameOrPath);
            char* slash = strrchr(copy, '/');
            const char* file = slash + 1;
            if (slash == copy) snprintf(directory, sizeof(directory), "/");
            else { *slash = '\0'; snprintf(directory, sizeof(directory), "%s", copy); }

            if (hasSuffix(file, ".so")) snprintf(explicitLibrary, sizeof(explicitLibrary), "%s", file);
            else if (strcmp(file, "meta.json") != 0) return DRIVER_PACKAGE_NOT_FOUND;
        }
        else return DRIVER_PACKAGE_NOT_FOUND;
    }
    else {
        if (!searchPath) return DRIVER_PACKAGE_NOT_FOUND;
        char* paths = strdup(searchPath);
        char* save = NULL;
        bool found = false;
        for (char* dir = strtok_r(paths, ":", &save); dir && !found; dir = strtok_r(NULL, ":", &save)) {
            char candidate[PATH_MAX];
            if (snprintf(candidate, sizeof(candidate), "%s/%s", dir, nameOrPath) < (int)sizeof(candidate) && isDirectory(candidate)) {
                snprintf(directory, sizeof(directory), "%s", candidate);
                found = true;
            }
        }
        free(paths);
        if (!found) return DRIVER_PACKAGE_NOT_FOUND;
    }

    char resolved[PATH_MAX];
    if (!realpath(directory, resolved)) return DRIVER_PACKAGE_NOT_FOUND;
    if (isWorldWritable(resolved)) return DRIVER_PACKAGE_UNSAFE_PERMISSIONS;
    size_t length = strlen(resolved);
    if (length + 2 > sizeof(out->directory)) return DRIVER_PACKAGE_NOT_FOUND;
    memcpy(out->directory, resolved, length);
    if (length == 0 || out->directory[length - 1] != '/') out->directory[length++] = '/';
    out->directory[length] = '\0';

    // meta.json
    char metaPath[PATH_MAX + 16];
    snprintf(metaPath, sizeof(metaPath), "%smeta.json", out->directory);
    char* json = readSmallFile(metaPath);
    if (!json && !explicitLibrary[0]) return isRegularFile(metaPath) ? DRIVER_PACKAGE_BAD_META_JSON : DRIVER_PACKAGE_NO_META_JSON;

    char metaLibrary[256] = {0};
    if (json) {
        JsonValue probe;
        if (JsonLite_get(json, "", &probe) == JSON_ERROR) { free(json); return DRIVER_PACKAGE_BAD_META_JSON; }   /* not an object / malformed */

        copyString(json, "name", out->name, sizeof(out->name));
        copyString(json, "vendor", out->vendor, sizeof(out->vendor));
        copyString(json, "driverVersion", out->driverVersion, sizeof(out->driverVersion));
        copyString(json, "author", out->author, sizeof(out->author));
        copyString(json, "packageVersion", out->packageVersion, sizeof(out->packageVersion));

        JsonValue value;
        if (JsonLite_get(json, "schemaVersion", &value) == JSON_OK) out->schemaVersion = JsonLite_toLong(&value, 0);
        if (JsonLite_get(json, "minApi", &value) == JSON_OK) out->minApi = JsonLite_toLong(&value, 0);
        if (JsonLite_get(json, "libraryName", &value) == JSON_OK && value.kind == JSON_STRING) {
            if (value.truncated || !isPlainFileName(value.text)) { free(json); return DRIVER_PACKAGE_UNSAFE_LIBRARY_NAME; }
            snprintf(metaLibrary, sizeof(metaLibrary), "%s", value.text);
        }
        free(json);
    }

    // which library: given directly > libraryName from meta.json > discovery
    if (explicitLibrary[0]) snprintf(out->libraryName, sizeof(out->libraryName), "%s", explicitLibrary);
    else if (metaLibrary[0]) snprintf(out->libraryName, sizeof(out->libraryName), "%s", metaLibrary);
    else if (!findLibraryByPattern(out->directory, "libvulkan_", out->libraryName, sizeof(out->libraryName)) &&
             !findLibraryByPattern(out->directory, "vulkan", out->libraryName, sizeof(out->libraryName))) return DRIVER_PACKAGE_NO_LIBRARY;

    char libraryPath[PATH_MAX + 256];
    snprintf(libraryPath, sizeof(libraryPath), "%s%s", out->directory, out->libraryName);
    if (!isRegularFile(libraryPath)) return DRIVER_PACKAGE_NO_LIBRARY;
    if (isWorldWritable(libraryPath)) return DRIVER_PACKAGE_UNSAFE_PERMISSIONS;

    if (deviceApiLevel > 0 && out->minApi > deviceApiLevel) return DRIVER_PACKAGE_API_TOO_OLD;
    return DRIVER_PACKAGE_OK;
}
