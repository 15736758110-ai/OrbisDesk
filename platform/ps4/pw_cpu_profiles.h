/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_CPU_PROFILES_H
#define PW_CPU_PROFILES_H

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PW_CPU_PROFILE_FILE "/data/wine-prefix/drive_c/orbis/cpu-profiles.txt"
#define PW_CPU_PROFILE_MAX 7
/* the overlay's settings (native/hw_overlay.c CONFIG_FILE): "cpuid.<exe>=<id>" lines */
#define PW_CPU_PROFILE_CHOICES "/data/wine-prefix/drive_c/orbis/overlay.ini"

struct pw_cpu_profile {
    char id[24];
    char label[25];
    char vendor[13];
    uint32_t signature;
    char brand[49];
};

/* File rows are id|label|vendor|signature|brand. Keep the file deliberately limited to
 * CPU identity: feature bits continue to come from the host and are filtered by the translator. */
static inline int pw_cpu_profile_parse(char *line, struct pw_cpu_profile *profile)
{
    char *field[5], *at=line, *end;
    unsigned long signature;
    size_t n;
    for (int i=0;i<5;i++) {
        field[i]=at;
        if (i<4) {
            at=strchr(at,'|');
            if (!at) return 0;
            *at++=0;
        } else if (strchr(at,'|')) return 0;
    }
    if (!field[0][0] || strlen(field[0])>=sizeof(profile->id) ||
        !field[1][0] || strlen(field[1])>=sizeof(profile->label) ||
        strlen(field[2])!=12 || strlen(field[3])!=8 ||
        !field[4][0] || strlen(field[4])>47) return 0;  /* a real brand always ends in a NUL */
    for (n=0;field[0][n];n++) if (!(isalnum((unsigned char)field[0][n]) || field[0][n]=='_' || field[0][n]=='-')) return 0;
    for (n=0;field[1][n];n++) if (!isprint((unsigned char)field[1][n]) || field[1][n]=='|') return 0;
    for (n=0;field[2][n];n++) if (!isprint((unsigned char)field[2][n]) || field[2][n]=='|') return 0;
    for (n=0;field[4][n];n++) if (!isprint((unsigned char)field[4][n]) || field[4][n]=='|') return 0;
    for (n=0;field[3][n];n++)
        if (!((field[3][n]>='0' && field[3][n]<='9') ||
              (field[3][n]>='a' && field[3][n]<='f') ||
              (field[3][n]>='A' && field[3][n]<='F'))) return 0;
    signature=strtoul(field[3],&end,16);
    if (*end) return 0;
    for (n=0;n<5;n++) if (!field[n][0]) return 0;
    memset(profile,0,sizeof(*profile));
    snprintf(profile->id,sizeof(profile->id),"%s",field[0]);
    snprintf(profile->label,sizeof(profile->label),"%s",field[1]);
    snprintf(profile->vendor,sizeof(profile->vendor),"%s",field[2]);
    profile->signature=(uint32_t)signature;
    snprintf(profile->brand,sizeof(profile->brand),"%s",field[4]);
    return 1;
}

static inline int pw_cpu_profiles_read(struct pw_cpu_profile *profiles, int capacity)
{
    char line[192];
    int count=0;
    FILE *file=fopen(PW_CPU_PROFILE_FILE,"r");
    if (!file) return 0;
    while (count<capacity && fgets(line,sizeof(line),file)) {
        struct pw_cpu_profile profile;
        size_t n=strlen(line);
        if (n && line[n-1]!='\n' && !feof(file)) {
            int c; while ((c=fgetc(file))!='\n' && c!=EOF) {};
            continue;
        }
        line[strcspn(line,"\r\n")]=0;
        if (!line[0] || line[0]=='#' || !pw_cpu_profile_parse(line,&profile)) continue;
        int duplicate=0;
        for (int i=0;i<count;i++) if (!strcmp(profiles[i].id,profile.id)) duplicate=1;
        if (!duplicate) profiles[count++]=profile;
    }
    fclose(file);
    return count;
}

static inline int pw_cpu_profile_find(const char *id, struct pw_cpu_profile *profile)
{
    struct pw_cpu_profile profiles[PW_CPU_PROFILE_MAX];
    int count=pw_cpu_profiles_read(profiles,PW_CPU_PROFILE_MAX);
    for (int i=0;i<count;i++) if (!strcmp(id,profiles[i].id)) {
        if (profile) *profile=profiles[i];
        return 1;
    }
    return 0;
}

/* The profile the overlay saved for exe (a file name, no directory), read from the files themselves so the loader
 * needs no overlay state or lock; the separate Wine child uses it too. The last cpuid.<exe> line wins. */
static inline int pw_cpu_profile_for_exe(const char *exe, struct pw_cpu_profile *out)
{
    char line[192], id[32]={0};
    FILE *file;
    if (!exe || !exe[0] || !out || !(file=fopen(PW_CPU_PROFILE_CHOICES,"r"))) return 0;
    while (fgets(line,sizeof(line),file)) {
        char *eq;
        line[strcspn(line,"\r\n")]=0;
        if (strncmp(line,"cpuid.",6) || !(eq=strrchr(line,'=')) || eq==line+6) continue;
        *eq=0;
        if (!strcasecmp(line+6,exe)) snprintf(id,sizeof(id),"%s",eq+1);
    }
    fclose(file);
    return id[0] && pw_cpu_profile_find(id,out);
}

#endif
