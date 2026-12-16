/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_CPU_PROFILE_RUNTIME_H
#define PW_CPU_PROFILE_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include "pw_cpu_profiles.h"

void pw_cpu_profile_set_backend(int native_wow64);
void pw_cpu_profile_set_active(const struct pw_cpu_profile *profile);
int pw_cpu_profile_active(void);
int pw_cpu_profile_native_intercept(void);
void pw_cpu_profile_apply_cpuid(uint32_t leaf,uint32_t subleaf,uint32_t regs[4]);
int pw_cpu_profile_patch_text(void *base,size_t size);
void pw_cpu_profile_unmap(void *base,size_t size);
int pw_cpu_profile_handle_trap(int signal,void *context);

#endif
