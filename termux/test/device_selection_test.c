/* Unit tests for the device ranking policy (no Vulkan driver needed). */
#include <stdio.h>
#include <string.h>
#include "device_selection.h"

#define GPU VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
#define DGPU VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU
#define CPU VK_PHYSICAL_DEVICE_TYPE_CPU
#define OTHER VK_PHYSICAL_DEVICE_TYPE_OTHER

static int failures = 0;

static void check(const char* label, const DeviceCandidate* c, uint32_t n, DeviceSelectionOptions opt,
                  const uint32_t* expected, uint32_t expectedCount, DeviceSelectionStatus expectedStatus) {
    uint32_t order[16] = {0};
    DeviceSelectionStatus status;
    uint32_t got = DeviceSelection_rank(c, n, &opt, order, &status);
    bool ok = got == expectedCount && status == expectedStatus;
    for (uint32_t i = 0; ok && i < got; i++) ok = order[i] == expected[i];
    printf("%s %s\n", ok ? "PASS:" : "FAIL:", label);
    if (!ok) {
        failures++;
        printf("      got %u devices status=%d:", got, status);
        for (uint32_t i = 0; i < got; i++) printf(" %u", order[i]);
        printf("   expected %u status=%d\n", expectedCount, expectedStatus);
    }
}

int main(void) {
    DeviceSelectionOptions autoSel = {0};
    DeviceSelectionOptions withSoftware = {.allowSoftware = true};

    /* the reported problem: a software renderer must not win over the system GPU */
    { DeviceCandidate c[] = {{CPU, "llvmpipe (LLVM 15.0.7, 256 bits)"}, {GPU, "Adreno (TM) 740"}};
      check("llvmpipe listed first: only the GPU is shown", c, 2, autoSel, (uint32_t[]){1}, 1, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{GPU, "Adreno (TM) 740"}, {CPU, "llvmpipe (LLVM 15.0.7, 256 bits)"}};
      check("llvmpipe listed last: only the GPU is shown", c, 2, autoSel, (uint32_t[]){0}, 1, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{CPU, "lavapipe"}, {GPU, "Mali-G710"}, {CPU, "SwiftShader Device (Subzero)"}};
      check("lavapipe + SwiftShader hidden around a GPU", c, 3, autoSel, (uint32_t[]){1}, 1, DEVICE_SELECTION_OK); }
    /* a software driver that lies about its type */
    { DeviceCandidate c[] = {{GPU, "llvmpipe (LLVM 17.0.6, 128 bits)"}, {GPU, "Turnip Adreno (TM) 650"}};
      check("software renderer reporting INTEGRATED_GPU is caught by name", c, 2, autoSel, (uint32_t[]){1}, 1, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{OTHER, "Mesa software rasterizer"}, {GPU, "Adreno (TM) 740"}};
      check("software renderer reporting OTHER is caught by name", c, 2, autoSel, (uint32_t[]){1}, 1, DEVICE_SELECTION_OK); }

    /* no real GPU at all: keep the software ones so the app still has a device */
    { DeviceCandidate c[] = {{CPU, "llvmpipe"}};
      check("only software: kept, flagged", c, 1, autoSel, (uint32_t[]){0}, 1, DEVICE_SELECTION_ONLY_SOFTWARE); }
    { DeviceCandidate c[] = {{CPU, "lavapipe"}, {CPU, "llvmpipe"}};
      check("only software (two): all kept in driver order", c, 2, autoSel, (uint32_t[]){0, 1}, 2, DEVICE_SELECTION_ONLY_SOFTWARE); }

    /* explicitly allowing software keeps it, but last */
    { DeviceCandidate c[] = {{CPU, "llvmpipe"}, {GPU, "Adreno (TM) 740"}};
      check("allow-software: GPU first, llvmpipe last", c, 2, withSoftware, (uint32_t[]){1, 0}, 2, DEVICE_SELECTION_OK); }

    /* ordering among real devices */
    { DeviceCandidate c[] = {{GPU, "Intel UHD"}, {DGPU, "NVIDIA RTX"}};
      check("discrete before integrated", c, 2, autoSel, (uint32_t[]){1, 0}, 2, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{GPU, "GPU A"}, {GPU, "GPU B"}, {GPU, "GPU C"}};
      check("equal rank keeps the driver's order (stable)", c, 3, autoSel, (uint32_t[]){0, 1, 2}, 3, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{OTHER, "Strange accelerator"}, {VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU, "Virtio GPU"}, {GPU, "Adreno"}};
      check("integrated < virtual < other", c, 3, autoSel, (uint32_t[]){2, 1, 0}, 3, DEVICE_SELECTION_OK); }

    /* explicit selection */
    { DeviceCandidate c[] = {{CPU, "llvmpipe"}, {GPU, "Adreno (TM) 740"}, {GPU, "Mali-G78"}};
      check("selector by index", c, 3, (DeviceSelectionOptions){.selector = "2"}, (uint32_t[]){2}, 1, DEVICE_SELECTION_OK);
      check("selector by name, case-insensitive", c, 3, (DeviceSelectionOptions){.selector = "ADRENO"}, (uint32_t[]){1}, 1, DEVICE_SELECTION_OK);
      check("selector may choose a software renderer on purpose", c, 3, (DeviceSelectionOptions){.selector = "llvm"}, (uint32_t[]){0}, 1, DEVICE_SELECTION_OK);
      check("selector index out of range: automatic + status", c, 3, (DeviceSelectionOptions){.selector = "9"}, (uint32_t[]){1, 2}, 2, DEVICE_SELECTION_SELECTOR_NOT_FOUND);
      check("selector name not found: automatic + status", c, 3, (DeviceSelectionOptions){.selector = "nvidia"}, (uint32_t[]){1, 2}, 2, DEVICE_SELECTION_SELECTOR_NOT_FOUND);
      check("selector with a huge number does not overflow", c, 3, (DeviceSelectionOptions){.selector = "99999999999999999999999"}, (uint32_t[]){1, 2}, 2, DEVICE_SELECTION_SELECTOR_NOT_FOUND);
      check("empty selector = automatic", c, 3, (DeviceSelectionOptions){.selector = ""}, (uint32_t[]){1, 2}, 2, DEVICE_SELECTION_OK); }

    /* robustness */
    { check("no devices", NULL, 0, autoSel, NULL, 0, DEVICE_SELECTION_OK); }
    { DeviceCandidate c[] = {{GPU, NULL}, {CPU, NULL}};
      check("devices without a name are handled", c, 2, autoSel, (uint32_t[]){0}, 1, DEVICE_SELECTION_OK); }

    /* the name list */
    struct { VkPhysicalDeviceType t; const char* n; } names[] = {
        {GPU, "Adreno (TM) 740"}, {GPU, "Turnip Adreno (TM) 740"}, {GPU, "Mali-G710 MC10"}, {GPU, "Qualcomm Adreno 8 Elite"},
        {CPU, "anything"}, {OTHER, "llvmpipe"}, {GPU, "LLVMPIPE"}, {GPU, "SwiftShader Device"}, {OTHER, "softpipe"},
    };
    bool expected[] = {false, false, false, false, true, true, true, true, true};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        bool got = DeviceSelection_isSoftware(names[i].t, names[i].n);
        if (got != expected[i]) { failures++; printf("FAIL: isSoftware(%s) = %d\n", names[i].n, got); }
    }
    printf("%s isSoftware name table\n", failures == 0 ? "PASS:" : "(see above)");

    if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
    printf("device_selection: all passed\n");
    return 0;
}
