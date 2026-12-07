// SPDX-License-Identifier: GPL-2.0-or-later
// CPU smoke tests for two genuine CUSA04943 v1.11 executable functions.
#include <errno.h>
#include <stdint.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cpu/guest_cpu.h"
#include "recomp/rc.h"

#define GR2_PROBE_OFFSET 0xcef0u
#define GR2_ENTRY_OFFSET 0xa0u
#define GR2_ENTRY_SIZE 81u
#define GR2_INIT_ENV_SLOT 0x1705e78u

extern const RcFunction *guest_recomp_init(const RcApi *, size_t *);
extern const RcEntry *guest_recomp_find(uint64_t);

/* Keep this adapter local to a build of guest-cpu's recomp.c. A static NRO cannot
 * call libounce's dynamic loader, and this probe links its one image directly. */
void *gr2_static_dlopen(const char *name, int mode) {
    (void)mode;
    return name && strcmp(name, "gr2-probe") == 0 ? (void *)1 : NULL;
}

void *gr2_static_dlsym(void *handle, const char *name) {
    if (handle != (void *)1)
        return NULL;
    if (strcmp(name, GUEST_RECOMP_INIT) == 0)
        return (void *)guest_recomp_init;
    if (strcmp(name, GUEST_RECOMP_FIND) == 0)
        return (void *)guest_recomp_find;
    return NULL;
}

char *gr2_static_dlerror(void) {
    return "AOT probe image is unavailable";
}

/* The probe enters through guest_cpu_call_on_stack with a caller-owned stack. */
void *runtime_low_map(size_t size, int prot) {
    (void)size;
    (void)prot;
    abort();
}

static _Alignas(16) unsigned char image[GR2_INIT_ENV_SLOT + sizeof(uintptr_t)];
static _Alignas(16) unsigned char guest_stack[64 * 1024];

static char guest_argv0[] = "/app0/eboot.bin";
static uint64_t guest_params[4];
static jmp_buf checkpoint;
static int checkpoint_ok;

static void guest_exit(void) {
    longjmp(checkpoint, 1);
}

/* Stop before the real libc begins. The only relocation installed by this
 * diagnostic is the actual executable's libc::_init_env GOT slot. */
static void init_env_checkpoint(const void *params) {
    checkpoint_ok = params == guest_params && guest_params[0] == 1 &&
                    guest_params[1] == (uintptr_t)guest_argv0;
    longjmp(checkpoint, 1);
}

static int execute_probe(int argc, char **argv) {
#ifdef __SWITCH__
    (void)argc;
    (void)argv;
    const char *path = "sdmc:/switch/gr2port/app0/eboot.bin.elf";
#else
    const char *path = argc > 1 ? argv[1] : "build/eboot.elf";
#endif
    printf("Reading GR2 ELF %s\n", path);
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        printf("Could not open GR2 ELF: %s (%d)\n", strerror(errno), errno);
        return 1;
    }
    unsigned long offset;
    unsigned long vaddr;
    unsigned char elf[64] = {0};
    unsigned char ph[56];
    if (fread(elf, sizeof(elf), 1, fp) != 1 ||
        memcmp(elf, "\x7f" "ELF\x02\x01\x01", 7) != 0) {
        printf("Expected a local x86-64 ELF image, magic=%02x%02x%02x%02x\n", elf[0], elf[1], elf[2], elf[3]);
        fclose(fp);
        return 1;
    }
    uint64_t phoff;
    uint16_t phnum, phentsize, machine;
    memcpy(&machine, elf + 18, sizeof(machine));
    memcpy(&phoff, elf + 32, sizeof(phoff));
    memcpy(&phentsize, elf + 54, sizeof(phentsize));
    memcpy(&phnum, elf + 56, sizeof(phnum));
    if (machine != 62 || phentsize != sizeof(ph) || phnum == 0 || phnum >= 256 ||
        phoff > 1024 * 1024 || fseek(fp, (long)phoff, SEEK_SET) != 0) {
        printf("Invalid ELF headers: machine=%u, phoff=%llu, phnum=%u, phentsize=%u, errno=%d\n",
               machine, (unsigned long long)phoff, phnum, phentsize, errno);
        fclose(fp);
        return 1;
    }
    int found = 0;
    for (uint16_t i = 0; i < phnum && fread(ph, sizeof(ph), 1, fp) == 1; ++i) {
        uint32_t type, flags;
        uint64_t filesz;
        memcpy(&type, ph, sizeof(type));
        memcpy(&flags, ph + 4, sizeof(flags));
        memcpy(&offset, ph + 8, sizeof(offset));
        memcpy(&vaddr, ph + 16, sizeof(vaddr));
        memcpy(&filesz, ph + 32, sizeof(filesz));
        if (type == 1 && (flags & 1) && vaddr <= GR2_PROBE_OFFSET &&
            vaddr <= GR2_ENTRY_OFFSET && filesz >= GR2_PROBE_OFFSET - vaddr + 6 &&
            offset < 512 * 1024 * 1024) {
            found = fseek(fp, (long)(offset + GR2_PROBE_OFFSET - vaddr), SEEK_SET) == 0 &&
                    fread(image + GR2_PROBE_OFFSET, 6, 1, fp) == 1 &&
                    fseek(fp, (long)(offset + GR2_ENTRY_OFFSET - vaddr), SEEK_SET) == 0 &&
                    fread(image + GR2_ENTRY_OFFSET, GR2_ENTRY_SIZE, 1, fp) == 1;
            break;
        }
    }
    fclose(fp);
    if (!found) {
        printf("Could not load the probe bytes from the executable segment: errno=%d\n", errno);
        return 1;
    }

    setenv("GUEST_CPU", "interp", 1);
    setenv("GUEST_RECOMP_LIB", "gr2-probe", 1);
    setenv("GUEST_JIT", "0", 1);
    uintptr_t base = (uintptr_t)image;
    uintptr_t target = base + GR2_PROBE_OFFSET;
    guest_cpu_add_guest_code(target, 6);
    guest_cpu_add_guest_code(base + GR2_ENTRY_OFFSET, GR2_ENTRY_SIZE);
    guest_cpu_recomp_load(base);
    if (guest_cpu_recomp_functions() != 2) {
        printf("GR2 AOT function count mismatch: got %zu, expected 2\n", guest_cpu_recomp_functions());
        return 1;
    }
    uint64_t result = guest_cpu_call_on_stack(target, 0, NULL, guest_stack, sizeof(guest_stack));
    printf("GR2 CUSA04943 1.11 AOT function %#x returned %llu\n",
           GR2_PROBE_OFFSET, (unsigned long long)result);
    if (result != 64)
        return 1;

    const uintptr_t callback = (uintptr_t)init_env_checkpoint;
    memcpy(image + GR2_INIT_ENV_SLOT, &callback, sizeof(callback));
    guest_params[0] = 1;
    guest_params[1] = (uintptr_t)guest_argv0;
    const uintptr_t rsp = (uintptr_t)(guest_stack + sizeof(guest_stack)) - 24;
    memcpy((void *)rsp, guest_params, 2 * sizeof(guest_params[0]));
    const uint64_t args[] = {(uintptr_t)guest_params, (uintptr_t)guest_exit};
    if (setjmp(checkpoint) == 0)
        guest_cpu_start_on_stack(base + GR2_ENTRY_OFFSET, 2, args, rsp,
                                 guest_stack, sizeof(guest_stack));
    printf("GR2 actual entry %#x dispatched libc::_init_env through GOT %#x; PS4 args %s\n",
           GR2_ENTRY_OFFSET, GR2_INIT_ENV_SLOT, checkpoint_ok ? "matched" : "mismatch");
    return checkpoint_ok ? 0 : 1;
}

#ifdef __SWITCH__
extern int gr2UsbMain(void) __attribute__((weak));
#endif

int main(int argc, char **argv) {
#ifdef __SWITCH__
    FILE *log = freopen("sdmc:/gr2port-switch2-runtime.log", "w", stdout);
    printf("GR2 CPU AOT probe: actual game function 0xcef0 and executable entry 0xa0\n");
    printf("Entry stops at the first import checkpoint; real libc and gameplay are pending.\n");
#endif
    int result = execute_probe(argc, argv);
#ifdef __SWITCH__
    printf("GR2 CPU AOT probe exit=%d\n", result);
    fflush(stdout);
    if (log)
        fclose(log);
    if (gr2UsbMain)
        return gr2UsbMain();
#endif
    return result;
}
