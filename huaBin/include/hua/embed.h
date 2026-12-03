#ifndef HUA_EMBED_H
#define HUA_EMBED_H
/* Stable pure-C embedding API for Hua VM (HUA-D014). */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct HuaVm HuaVm;

/* Create and destroy an isolated Hua VM instance. */
HuaVm* hua_vm_create(void);
void   hua_vm_destroy(HuaVm* vm);

/* Configure execution budgets (0 leaves default unchanged). */
void hua_vm_set_budget(HuaVm* vm, uint64_t max_steps, uint32_t max_calls);

/* Load a precompiled .huab archive or .hua source file. Returns 0 on success. */
int hua_vm_load_huab_file(HuaVm* vm, const char* path);
int hua_vm_load_source_file(HuaVm* vm, const char* path);

/* Execute main() of the loaded program, capturing stdout into out_buf (NUL-terminated if out_cap > 0).
 * Returns 0 on success, non-zero on runtime/budget error (see hua_vm_last_error). */
int hua_vm_run_main(HuaVm* vm, char* out_buf, size_t out_cap, size_t* out_len);

/* Inspect last error message (empty string if none) and executed VM steps. */
const char* hua_vm_last_error(const HuaVm* vm);
uint64_t    hua_vm_last_steps(const HuaVm* vm);

#ifdef __cplusplus
}
#endif
#endif /* HUA_EMBED_H */
