#include "hua/embed.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: embed_c_tests <ok.huab> <spin.hua>\n");
        return 2;
    }
    HuaVm* vm = hua_vm_create();
    if (!vm) { fprintf(stderr, "hua_vm_create failed\n"); return 1; }

    /* 1. Run precompiled .huab and verify captured stdout + step count */
    if (hua_vm_load_huab_file(vm, argv[1]) != 0) {
        fprintf(stderr, "load huab failed: %s\n", hua_vm_last_error(vm));
        hua_vm_destroy(vm);
        return 1;
    }
    char buf[256];
    size_t len = 0;
    if (hua_vm_run_main(vm, buf, sizeof(buf), &len) != 0) {
        fprintf(stderr, "run huab failed: %s\n", hua_vm_last_error(vm));
        hua_vm_destroy(vm);
        return 1;
    }
    if (strcmp(buf, "42\n") != 0 || len != 3 || hua_vm_last_steps(vm) == 0) {
        fprintf(stderr, "unexpected output='%s' len=%zu steps=%llu\n",
                buf, len, (unsigned long long)hua_vm_last_steps(vm));
        hua_vm_destroy(vm);
        return 1;
    }

    /* 2. Enforce tight step budget on infinite/long loop -> E4099 without crashing */
    hua_vm_set_budget(vm, 500, 64);
    if (hua_vm_load_source_file(vm, argv[2]) != 0) {
        fprintf(stderr, "load source failed: %s\n", hua_vm_last_error(vm));
        hua_vm_destroy(vm);
        return 1;
    }
    int rc = hua_vm_run_main(vm, buf, sizeof(buf), &len);
    if (rc == 0 || strstr(hua_vm_last_error(vm), "E4099") == NULL) {
        fprintf(stderr, "expected E4099 budget trap, got rc=%d err='%s'\n", rc, hua_vm_last_error(vm));
        hua_vm_destroy(vm);
        return 1;
    }

    hua_vm_destroy(vm);
    printf("embed C API tests OK\n");
    return 0;
}
