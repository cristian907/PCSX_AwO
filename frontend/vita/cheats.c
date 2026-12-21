#include "cheats.h"
#include "paths.h"
#include "settings.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef __vita__
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#endif

extern void retro_cheat_reset(void);
extern void retro_cheat_set(unsigned index, bool enabled, const char *code);

#define VITA_MAX_CHEATS 64
#define VITA_CHEAT_NAME_MAX 96
#define VITA_CHEAT_CODE_MAX 4096

typedef struct VitaCheatEntry {
    char name[VITA_CHEAT_NAME_MAX];
    char code[VITA_CHEAT_CODE_MAX];
    int enabled;
} VitaCheatEntry;

static VitaCheatEntry s_cheats[VITA_MAX_CHEATS];
static int s_cheat_count = 0;
static char s_active_cht_path[512] = "";

static int is_supported_opcode(uint32_t addr, uint32_t val)
{
    if (addr == 0 && val == 0xFFFFu)
        return 1;
    uint8_t type = (uint8_t)(addr >> 24);
    uint32_t mem = addr & 0x00FFFFFFu;
    /* 8MB devkit RAM checks (e.g. D121F88A) are not supported on 2MB PS1 RAM. */
    if (type != 0x1F && type != 0x50 && type != 0x51 && type != 0x52 &&
        type != 0xC2 && type != 0xD4 && type != 0xD7 && mem >= 0x00200000u)
        return 0;

    switch (type) {
    case 0x30: case 0x80: case 0x1F:
    case 0x10: case 0x11: case 0x20: case 0x21:
    case 0x50: case 0x51: case 0x52: case 0xC2:
    case 0xD0: case 0xD1: case 0xD2: case 0xD3: case 0xD4: case 0xD7:
    case 0xE0: case 0xE1: case 0xE2: case 0xE3:
    case 0x90: case 0xA0: case 0xA4: case 0xA6: case 0xA7: case 0xC4: case 0xF5:
        return 1;
    default:
        return 0;
    }
}

static void trim_whitespace(char *s)
{
    char *start = s;
    while (*start && isspace((unsigned char)*start))
        start++;
    if (start != s)
        memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
}

static int file_exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

static void format_dashed_serial(const char *serial, char *out, size_t out_size)
{
    out[0] = '\0';
    if (!serial || !serial[0])
        return;
    /* Convert e.g. "SCUS94488" -> "SCUS-94488", or preserve "SCUS-94488". */
    if (strchr(serial, '-') != NULL) {
        snprintf(out, out_size, "%s", serial);
        return;
    }
    size_t len = strlen(serial);
    if (len == 9 && isalpha((unsigned char)serial[0]) && isalpha((unsigned char)serial[3]) &&
        isdigit((unsigned char)serial[4])) {
        snprintf(out, out_size, "%.4s-%s", serial, serial + 4);
    } else {
        snprintf(out, out_size, "%s", serial);
    }
}

static int find_cht_file(const char *game_path, const char *disc_serial, char *out_path, size_t out_size)
{
    out_path[0] = '\0';

    /* 1. Exact ROM stem match: ux0:data/pcsx-awo/cheats/<rom_stem>.cht */
    if (game_path && game_path[0]) {
        const char *slash = strrchr(game_path, '/');
        const char *base = slash ? slash + 1 : game_path;
        char stem[256];
        snprintf(stem, sizeof(stem), "%s", base);
        char *dot = strrchr(stem, '.');
        if (dot)
            *dot = '\0';
        snprintf(out_path, out_size, "%s/%s.cht", PCSX_AWO_CHEATS_DIR, stem);
        if (file_exists(out_path))
            return 1;
    }

    if (!disc_serial || !disc_serial[0])
        return 0;

    char dashed[32];
    format_dashed_serial(disc_serial, dashed, sizeof(dashed));

    /* 2. Exact serial match: SCUS-94488.cht or SCUS94488.cht */
    snprintf(out_path, out_size, "%s/%s.cht", PCSX_AWO_CHEATS_DIR, dashed);
    if (file_exists(out_path))
        return 1;
    snprintf(out_path, out_size, "%s/%s.cht", PCSX_AWO_CHEATS_DIR, disc_serial);
    if (file_exists(out_path))
        return 1;

    /* 3. Prefix match in cheats dir: SCUS-94488_*.cht or SCUS94488_*.cht */
#ifdef __vita__
    SceUID dir = sceIoDopen(PCSX_AWO_CHEATS_DIR);
    if (dir >= 0) {
        SceIoDirent entry;
        char prefix1[40], prefix2[40];
        snprintf(prefix1, sizeof(prefix1), "%s_", dashed);
        snprintf(prefix2, sizeof(prefix2), "%s_", disc_serial);
        size_t len1 = strlen(prefix1);
        size_t len2 = strlen(prefix2);
        int found = 0;
        while (sceIoDread(dir, &entry) > 0) {
            const char *name = entry.d_name;
            size_t nlen = strlen(name);
            if (nlen < 5 || strcasecmp(name + nlen - 4, ".cht") != 0)
                continue;
            if (strncasecmp(name, prefix1, len1) == 0 ||
                strncasecmp(name, prefix2, len2) == 0) {
                snprintf(out_path, out_size, "%s/%s", PCSX_AWO_CHEATS_DIR, name);
                found = 1;
                break;
            }
        }
        sceIoDclose(dir);
        if (found)
            return 1;
    }
#endif

    out_path[0] = '\0';
    return 0;
}

static void load_enabled_state(void)
{
    if (!s_active_cht_path[0])
        return;
    char state_path[544];
    snprintf(state_path, sizeof(state_path), "%s.enabled", s_active_cht_path);
    FILE *f = fopen(state_path, "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        trim_whitespace(line);
        if (!line[0])
            continue;
        for (int i = 0; i < s_cheat_count; ++i) {
            if (strcmp(s_cheats[i].name, line) == 0) {
                s_cheats[i].enabled = 1;
                break;
            }
        }
    }
    fclose(f);
}

static void save_enabled_state(void)
{
    if (!s_active_cht_path[0])
        return;
    char state_path[544];
    snprintf(state_path, sizeof(state_path), "%s.enabled", s_active_cht_path);
    FILE *f = fopen(state_path, "w");
    if (!f)
        return;
    for (int i = 0; i < s_cheat_count; ++i) {
        if (s_cheats[i].enabled)
            fprintf(f, "%s\n", s_cheats[i].name);
    }
    fclose(f);
}

static void flush_current_cheat(char *cur_name, char *cur_code, int cur_valid, int cur_lines)
{
    if (!cur_name[0] || !cur_valid || cur_lines <= 0 || s_cheat_count >= VITA_MAX_CHEATS)
        return;
    /* Skip cheats explicitly requiring 8MB devkit RAM. */
    if (strstr(cur_name, "8MB RAM") != NULL)
        return;
    VitaCheatEntry *e = &s_cheats[s_cheat_count++];
    snprintf(e->name, sizeof(e->name), "%s", cur_name);
    snprintf(e->code, sizeof(e->code), "%s", cur_code);
    e->enabled = 0;
}

void VitaCheats_Unload(void)
{
    s_cheat_count = 0;
    s_active_cht_path[0] = '\0';
    retro_cheat_reset();
}

void VitaCheats_LoadForGame(const char *game_path, const char *disc_serial)
{
    VitaCheats_Unload();
#ifdef __vita__
    sceIoMkdir(PCSX_AWO_APP_ROOT, 0777);
    sceIoMkdir(PCSX_AWO_CHEATS_DIR, 0777);
#endif

    if (!find_cht_file(game_path, disc_serial, s_active_cht_path, sizeof(s_active_cht_path)))
        return;

    FILE *f = fopen(s_active_cht_path, "r");
    if (!f) {
        s_active_cht_path[0] = '\0';
        return;
    }

    char cur_name[VITA_CHEAT_NAME_MAX] = "";
    char cur_code[VITA_CHEAT_CODE_MAX] = "";
    size_t cur_code_len = 0;
    int cur_valid = 1;
    int cur_lines = 0;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *comment = strchr(line, '#');
        if (comment)
            *comment = '\0';
        trim_whitespace(line);
        if (!line[0])
            continue;

        if (line[0] == '[') {
            flush_current_cheat(cur_name, cur_code, cur_valid, cur_lines);
            cur_name[0] = '\0';
            cur_code[0] = '\0';
            cur_code_len = 0;
            cur_valid = 1;
            cur_lines = 0;

            char *close = strchr(line, ']');
            if (close)
                *close = '\0';
            snprintf(cur_name, sizeof(cur_name), "%s", line + 1);
            trim_whitespace(cur_name);
            continue;
        }

        if (!cur_name[0])
            continue;

        /* Skip DuckStation metadata lines like "Type = Gameshark" or "Activation = EndFrame". */
        if (strchr(line, '=') != NULL)
            continue;

        unsigned int a = 0, v = 0;
        if (sscanf(line, "%x %x", &a, &v) == 2) {
            if (!is_supported_opcode((uint32_t)a, (uint32_t)v)) {
                cur_valid = 0;
                continue;
            }
            char pair[32];
            int n = snprintf(pair, sizeof(pair), "%s%08X %08X",
                             cur_code_len > 0 ? "+" : "", a, v);
            if (n > 0 && cur_code_len + (size_t)n + 1 < sizeof(cur_code)) {
                memcpy(cur_code + cur_code_len, pair, (size_t)n + 1);
                cur_code_len += (size_t)n;
                cur_lines++;
            } else {
                cur_valid = 0;
            }
        }
    }
    flush_current_cheat(cur_name, cur_code, cur_valid, cur_lines);
    fclose(f);

    load_enabled_state();
#ifdef __vita__
    sceClibPrintf("PCSX AwO: loaded %d compatible cheats from %s\n", s_cheat_count, s_active_cht_path);
#endif
}

int VitaCheats_IsMasterEnabled(void)
{
    const char *v = VitaSettings_GetOption("vita_cheats_enabled");
    return !v || strcmp(v, "disabled") != 0;
}

void VitaCheats_SetMasterEnabled(int enabled)
{
    if (VitaSettings_SetOption("vita_cheats_enabled", enabled ? "enabled" : "disabled"))
        VitaSettings_Save();
    VitaCheats_ApplyToCore();
}

void VitaCheats_ApplyToCore(void)
{
    retro_cheat_reset();
    if (!VitaCheats_IsMasterEnabled())
        return;
    for (int i = 0; i < s_cheat_count; ++i) {
        retro_cheat_set((unsigned)i, s_cheats[i].enabled != 0, s_cheats[i].code);
    }
}

int VitaCheats_Count(void)
{
    return s_cheat_count;
}

const char *VitaCheats_GetName(int index)
{
    if (index < 0 || index >= s_cheat_count)
        return "";
    return s_cheats[index].name;
}

int VitaCheats_IsEnabled(int index)
{
    if (index < 0 || index >= s_cheat_count)
        return 0;
    return s_cheats[index].enabled;
}

void VitaCheats_SetEnabled(int index, int enabled)
{
    if (index < 0 || index >= s_cheat_count)
        return;
    s_cheats[index].enabled = enabled ? 1 : 0;
    save_enabled_state();
    VitaCheats_ApplyToCore();
}
