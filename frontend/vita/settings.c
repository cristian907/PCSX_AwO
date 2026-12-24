#include "settings.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

#ifdef __vita__
#include <psp2/ctrl.h>
#endif

#include "paths.h"

#ifndef GAME_SETTINGS_DIR
#define GAME_SETTINGS_DIR PCSX_AWO_GAME_CONFIGS_DIR
#endif
#ifndef GLOBAL_SETTINGS_PATH
#define GLOBAL_SETTINGS_PATH PCSX_AWO_GLOBAL_CONFIG_PATH
#endif
#ifndef GAME_MEMCARD_DIR
#define GAME_MEMCARD_DIR PCSX_AWO_SAVES_DIR
#endif
#define VALUE_SIZE 32
#define GAME_CONFIG_PATH_SIZE 512
#define PSX_MEMCARD_SIZE (128 * 1024)

typedef struct VitaOptionEntry {
    const char *key;
    const char *default_value;
    char global_value[VALUE_SIZE];
    char value[VALUE_SIZE];
    bool overridden;
} VitaOptionEntry;

static VitaOptionEntry g_options[] = {
    { "vita_memcard1", "game", {0}, {0}, false },
    { "vita_memcard2", "none", {0}, {0}, false },
    { "pcsx_rearmed_bios", "auto", {0}, {0}, false },
    { "pcsx_rearmed_show_bios_bootlogo", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_rgb32_output", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_frameskip_type", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_region", "auto", {0}, {0}, false },
    { "pcsx_rearmed_display_info", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_vibration", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_dithering", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_neon_interlace_enable_v2", "auto", {0}, {0}, false },
    { "pcsx_rearmed_neon_enhancement_enable", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_neon_enhancement_tex_adj_v2", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_scale_hires", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_spu_reverb", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_spu_interpolation", "gaussian", {0}, {0}, false },
    { "pcsx_rearmed_nocdaudio", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_noxadecoding", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_spu_thread", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_cd_turbo", "disabled", {0}, {0}, false },
    { "pcsx_rearmed_cd_readahead", "64", {0}, {0}, false },
    { "pcsx_rearmed_drc", "enabled", {0}, {0}, false },
    { "pcsx_rearmed_psxclock", "auto", {0}, {0}, false },
    { "pcsx_rearmed_fractional_framerate", "auto", {0}, {0}, false },
    { "pcsx_rearmed_alt_flip", "auto", {0}, {0}, false },
    { "pcsx_rearmed_screen_centering", "borderless", {0}, {0}, false },
    { "vita_aspect_ratio", "4:3", {0}, {0}, false },
    { "vita_renderer", "high_octane", {0}, {0}, false },
    { "vita_resolution_scale", "100", {0}, {0}, false },
    { "vita_dynamic_resolution", "disabled", {0}, {0}, false },
    { "vita_msaa", "auto", {0}, {0}, false },
    { "vita_cheats_enabled", "enabled", {0}, {0}, false },
    { "vita_frame_interpolation", "off", {0}, {0}, false },
    { "vita_controller_type", "dualshock", {0}, {0}, false },
    { "vita_controller_p2", "dualshock", {0}, {0}, false },
    { "vita_controller_p3", "dualshock", {0}, {0}, false },
    { "vita_controller_p4", "dualshock", {0}, {0}, false },
    { "vita_touch_l2", "rear_top_left", {0}, {0}, false },
    { "vita_touch_r2", "rear_top_right", {0}, {0}, false },
    { "vita_touch_l3", "front_bottom_left", {0}, {0}, false },
    { "vita_touch_r3", "front_bottom_right", {0}, {0}, false },
    { "pcsx_rearmed_multitap", "disabled", {0}, {0}, false },
    { "vita_swap_cross_circle", "disabled", {0}, {0}, false },
    { "vita_menu_combo", "start_select", {0}, {0}, false },
    { "vita_fast_forward_hotkey", "off", {0}, {0}, false },
    { "vita_quicksave_hotkeys", "disabled", {0}, {0}, false },
    { "vita_postfx", "off", {0}, {0}, false },
    { "vita_fx_protanopia", "2.00", {0}, {0}, false },
    { "vita_fx_deuteranopia", "1.00", {0}, {0}, false },
    { "vita_fx_tritanopia", "1.00", {0}, {0}, false },
    { "vita_fx_gamma", "1.00", {0}, {0}, false },
    { "vita_fx_hue", "1.00", {0}, {0}, false },
    { "vita_fx_saturation", "1.00", {0}, {0}, false },
    { "vita_fx_radius", "1.00", {0}, {0}, false },
    { "vita_fx_softness", "1.00", {0}, {0}, false },
    { "vita_fx_opacity", "1.00", {0}, {0}, false },
};

#define OPTION_COUNT (sizeof(g_options) / sizeof(g_options[0]))

static char g_game_config_path[GAME_CONFIG_PATH_SIZE];
static bool g_game_config_exists;
static bool g_dirty;
static unsigned g_revision = 1;

static VitaOptionEntry *find_option(const char *key)
{
    size_t i;
    if (!key)
        return NULL;
    for (i = 0; i < OPTION_COUNT; ++i)
        if (strcmp(g_options[i].key, key) == 0)
            return &g_options[i];
    return NULL;
}

static void reset_global_defaults(void)
{
    size_t i;
    for (i = 0; i < OPTION_COUNT; ++i) {
        snprintf(g_options[i].global_value, sizeof(g_options[i].global_value), "%s",
            g_options[i].default_value);
    }
}

static void reset_game_to_global(void)
{
    size_t i;
    for (i = 0; i < OPTION_COUNT; ++i) {
        memcpy(g_options[i].value, g_options[i].global_value, sizeof(g_options[i].value));
        g_options[i].overridden = false;
    }
}

static int load_options(const char *path, bool into_global)
{
    FILE *file;
    char line[160];

    file = fopen(path, "rb");
    if (!file)
        return -1;

    while (fgets(line, sizeof(line), file)) {
        char *eq;
        char *end;
        VitaOptionEntry *option;

        eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq++ = '\0';

        end = eq + strlen(eq);
        while (end > eq && (end[-1] == '\r' || end[-1] == '\n' ||
                            end[-1] == ' ' || end[-1] == '\t'))
            *--end = '\0';

        option = find_option(line);
        if (!option || !eq[0])
            continue;
        if (into_global) {
            snprintf(option->global_value, sizeof(option->global_value), "%s", eq);
        } else {
            snprintf(option->value, sizeof(option->value), "%s", eq);
            option->overridden = strcmp(option->value, option->global_value) != 0;
        }
    }

    fclose(file);
    return 0;
}

static void notify_options_changed(void)
{
    g_dirty = true;
    ++g_revision;
    if (g_revision == 0)
        g_revision = 1;
}

int VitaSettings_GameConfigPath(const char *game_path, char *out, size_t out_size)
{
    const char *basename;
    const char *p;
    uint64_t hash = UINT64_C(14695981039346656037);
    char label[49];
    size_t i = 0;
    int written;

    if (!out || out_size == 0)
        return 0;
    out[0] = '\0';
    if (!game_path || !game_path[0])
        return 0;

    basename = game_path;
    for (p = game_path; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == '\\')
            c = '/';
        if (c >= 'A' && c <= 'Z')
            c = (unsigned char)(c + ('a' - 'A'));
        hash ^= c;
        hash *= UINT64_C(1099511628211);
        if (*p == '/' || *p == '\\')
            basename = p + 1;
    }
    if (!basename[0])
        return 0;

    for (p = basename; *p && i < sizeof(label) - 1; ++p) {
        const unsigned char c = (unsigned char)*p;
        if (c >= 'A' && c <= 'Z')
            label[i++] = (char)(c + ('a' - 'A'));
        else if ((c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_')
            label[i++] = (char)c;
        else
            label[i++] = '_';
    }
    label[i] = '\0';
    written = snprintf(out, out_size, GAME_SETTINGS_DIR "/%s_%08x%08x.cfg",
        label, (unsigned)(hash >> 32), (unsigned)hash);
    return written > 0 && (size_t)written < out_size;
}

int VitaSettings_GameMemoryCardPath(const char *game_path, unsigned slot,
    char *out, size_t out_size)
{
    char config_path[GAME_CONFIG_PATH_SIZE];
    const char *name;
    const char *extension;
    int written;

    if (!out || out_size == 0)
        return 0;
    out[0] = '\0';
    if ((slot != 1 && slot != 2) ||
        !VitaSettings_GameConfigPath(game_path, config_path, sizeof(config_path)))
        return 0;

    name = strrchr(config_path, '/');
    name = name ? name + 1 : config_path;
    extension = strrchr(name, '.');
    if (!extension || strcmp(extension, ".cfg") != 0)
        return 0;

    written = snprintf(out, out_size, GAME_MEMCARD_DIR "/%.*s_%u.mcd",
        (int)(extension - name), name, slot);
    return written > 0 && (size_t)written < out_size;
}

int VitaSettings_PrepareGameMemoryCard(const char *game_path, unsigned slot,
    char *out, size_t out_size)
{
    char shared_path[GAME_CONFIG_PATH_SIZE];
    char temp_path[GAME_CONFIG_PATH_SIZE];
    unsigned char buffer[4096];
    FILE *source, *destination;
    long size;
    size_t length;
    int written;
    int success = 1;

    if (!VitaSettings_GameMemoryCardPath(game_path, slot, out, out_size))
        return 0;

    destination = fopen(out, "rb");
    if (destination) {
        fclose(destination);
        return 1;
    }
    if (errno != ENOENT)
        return 0;

    written = snprintf(shared_path, sizeof(shared_path),
        GAME_MEMCARD_DIR "/pcsx-card%u.mcd", slot);
    if (written <= 0 || (size_t)written >= sizeof(shared_path))
        return 0;
    source = fopen(shared_path, "rb");
    if (!source)
        return errno == ENOENT;

    if (fseek(source, 0, SEEK_END) != 0) {
        fclose(source);
        return 0;
    }
    size = ftell(source);
    if (size != PSX_MEMCARD_SIZE && size != PSX_MEMCARD_SIZE + 64 &&
        size != PSX_MEMCARD_SIZE + 3904) {
        fclose(source);
        return 0;
    }
    rewind(source);

    written = snprintf(temp_path, sizeof(temp_path), "%s.tmp", out);
    if (written <= 0 || (size_t)written >= sizeof(temp_path)) {
        fclose(source);
        return 0;
    }
    destination = fopen(temp_path, "wb");
    if (!destination) {
        fclose(source);
        return 0;
    }
    while ((length = fread(buffer, 1, sizeof(buffer), source)) != 0)
        if (fwrite(buffer, 1, length, destination) != length) {
            success = 0;
            break;
        }
    if (ferror(source))
        success = 0;
    if (fclose(destination) != 0)
        success = 0;
    fclose(source);

    if (success && rename(temp_path, out) != 0)
        success = 0;
    if (!success)
        remove(temp_path);
    return success;
}

void VitaSettings_Init(void)
{
    reset_global_defaults();
    load_options(GLOBAL_SETTINGS_PATH, true);
    reset_game_to_global();
    g_game_config_path[0] = '\0';
    g_game_config_exists = false;
    g_dirty = false;
}

int VitaSettings_SelectGame(const char *game_path)
{
    char filename[GAME_CONFIG_PATH_SIZE];
    int error;
    if (!VitaSettings_GameConfigPath(game_path, filename, sizeof(filename)))
        return -1;
    if (strcmp(g_game_config_path, filename) == 0)
        return 0;

    reset_game_to_global();
    snprintf(g_game_config_path, sizeof(g_game_config_path), "%s", filename);
    if (load_options(filename, false) == 0) {
        g_game_config_exists = true;
        notify_options_changed();
        return 0;
    }

    error = errno;
    g_game_config_exists = false;
    notify_options_changed();
    if (error != ENOENT) {
        g_game_config_path[0] = '\0';
        return -1;
    }
    return 0;
}

int VitaSettings_BeginGame(const char *game_path)
{
    /* Load global defaults + any existing per-game overrides without
     * creating an empty per-game .cfg file until the user customizes an option. */
    return VitaSettings_SelectGame(game_path);
}

void VitaSettings_EndGame(void)
{
    if (!g_game_config_path[0])
        return;
    g_game_config_path[0] = '\0';
    g_game_config_exists = false;
    reset_game_to_global();
    notify_options_changed();
}

bool VitaSettings_IsGameActive(void)
{
    return g_game_config_path[0] != '\0';
}

const char *VitaSettings_GetOption(const char *key)
{
    VitaOptionEntry *option = find_option(key);
    return option ? option->value : NULL;
}

bool VitaSettings_IsOptionOverridden(const char *key)
{
    VitaOptionEntry *option = find_option(key);
    return option ? option->overridden : false;
}

int VitaSettings_SetOption(const char *key, const char *value)
{
    VitaOptionEntry *option = find_option(key);
    if (!g_game_config_path[0] || !option || !value || !value[0])
        return 0;
    if (strcmp(option->value, value) == 0)
        return 0;

    snprintf(option->value, sizeof(option->value), "%s", value);
    option->overridden = strcmp(option->value, option->global_value) != 0;
    notify_options_changed();
    return 1;
}

unsigned VitaSettings_GetRevision(void)
{
    return g_revision;
}

int VitaSettings_Save(void)
{
    FILE *file;
    size_t i;
    size_t override_count = 0;

    if (!g_game_config_path[0])
        return -1;

    for (i = 0; i < OPTION_COUNT; ++i)
        if (g_options[i].overridden)
            ++override_count;

    if (override_count == 0) {
        if (g_game_config_exists)
            remove(g_game_config_path);
        g_game_config_exists = false;
        return 0;
    }

    file = fopen(g_game_config_path, "wb");
    if (!file)
        return -1;

    for (i = 0; i < OPTION_COUNT; ++i) {
        if (!g_options[i].overridden)
            continue;
        if (fprintf(file, "%s=%s\n", g_options[i].key, g_options[i].value) < 0) {
            fclose(file);
            return -1;
        }
    }

    if (fclose(file) != 0)
        return -1;
    g_game_config_exists = true;
    return 0;
}

void VitaSettings_ResetCurrentGame(void)
{
    if (!g_game_config_path[0])
        return;
    reset_game_to_global();
    remove(g_game_config_path);
    g_game_config_exists = false;
    notify_options_changed();
}

const char *VitaSettings_GetGlobalOption(const char *key)
{
    VitaOptionEntry *option = find_option(key);
    return option ? option->global_value : NULL;
}

int VitaSettings_SetGlobalOption(const char *key, const char *value)
{
    VitaOptionEntry *option = find_option(key);
    if (!option || !value || !value[0])
        return 0;
    if (strcmp(option->global_value, value) == 0)
        return 0;

    snprintf(option->global_value, sizeof(option->global_value), "%s", value);
    if (!option->overridden) {
        memcpy(option->value, option->global_value, sizeof(option->value));
    } else if (strcmp(option->value, option->global_value) == 0) {
        option->overridden = false;
    }
    notify_options_changed();
    return 1;
}

int VitaSettings_SaveGlobal(void)
{
    FILE *file;
    size_t i;

    file = fopen(GLOBAL_SETTINGS_PATH, "wb");
    if (!file)
        return -1;

    for (i = 0; i < OPTION_COUNT; ++i) {
        if (fprintf(file, "%s=%s\n", g_options[i].key, g_options[i].global_value) < 0) {
            fclose(file);
            return -1;
        }
    }

    if (fclose(file) != 0)
        return -1;
    return 0;
}

void VitaSettings_ResetGlobal(void)
{
    size_t i;
    reset_global_defaults();
    for (i = 0; i < OPTION_COUNT; ++i) {
        if (!g_options[i].overridden) {
            memcpy(g_options[i].value, g_options[i].global_value, sizeof(g_options[i].value));
        } else if (strcmp(g_options[i].value, g_options[i].global_value) == 0) {
            g_options[i].overridden = false;
        }
    }
    remove(GLOBAL_SETTINGS_PATH);
    notify_options_changed();
}

uint32_t VitaSettings_GetMenuComboMask(void)
{
#ifdef __vita__
    const char *v = VitaSettings_GetOption("vita_menu_combo");
    if (!v || strcmp(v, "start_select") == 0)
        return SCE_CTRL_START | SCE_CTRL_SELECT;
    if (strcmp(v, "select_down") == 0)
        return SCE_CTRL_SELECT | SCE_CTRL_DOWN;
    if (strcmp(v, "l_select") == 0)
        return SCE_CTRL_L1 | SCE_CTRL_SELECT;
    if (strcmp(v, "r_select") == 0)
        return SCE_CTRL_R1 | SCE_CTRL_SELECT;
    if (strcmp(v, "lr_start_select") == 0)
        return SCE_CTRL_L1 | SCE_CTRL_R1 | SCE_CTRL_START | SCE_CTRL_SELECT;
    if (strcmp(v, "lr_down") == 0)
        return SCE_CTRL_L1 | SCE_CTRL_R1 | SCE_CTRL_DOWN;
    if (strcmp(v, "touch_top") == 0)
        return 0;
    return SCE_CTRL_START | SCE_CTRL_SELECT;
#else
    return 0;
#endif
}

bool VitaSettings_IsMenuComboTouch(void)
{
    const char *v = VitaSettings_GetOption("vita_menu_combo");
    return v && strcmp(v, "touch_top") == 0;
}

const char *VitaSettings_GetMenuComboLabel(void)
{
    const char *v = VitaSettings_GetOption("vita_menu_combo");
    if (!v || strcmp(v, "start_select") == 0)
        return "Start+Select";
    if (strcmp(v, "select_down") == 0)
        return "Select+Down";
    if (strcmp(v, "l_select") == 0)
        return "L+Select";
    if (strcmp(v, "r_select") == 0)
        return "R+Select";
    if (strcmp(v, "lr_start_select") == 0)
        return "L+R+Start+Select";
    if (strcmp(v, "lr_down") == 0)
        return "L+R+Down";
    if (strcmp(v, "touch_top") == 0)
        return "Top Touch";
    return "Start+Select";
}

bool VitaSettings_ConsumeDirty(void)
{
    const bool dirty = g_dirty;
    g_dirty = false;
    return dirty;
}
