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
/* executable section of a PE32 image, as RVAs */
struct pw_code_range {uint32_t start,end;};
/* the CPUID instructions reached from seeds (RVAs of certain code) and weak_seeds (maybe code) become UD2 traps */
int pw_cpu_profile_patch_image(void *image,size_t size,const struct pw_code_range *ranges,int range_count,
                               const uint32_t *seeds,size_t seed_count,const uint32_t *weak_seeds,size_t weak_count);
void pw_cpu_profile_unmap(void *base,size_t size);
int pw_cpu_profile_handle_trap(int signal,void *context);

#endif
