#ifndef PCSX_VITA_SAVESTATES_H
#define PCSX_VITA_SAVESTATES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VitaSaveStateInfo {
    bool exists;
    bool has_thumbnail;
    uint64_t size_bytes;
    int year;
    int month;
    int day;
    int hour;
    int minute;
    int second;
    char thumb_path[264];
} VitaSaveStateInfo;

void VitaSaveStates_Init(void);
int VitaSaveStates_GetSlot(void);
void VitaSaveStates_SetSlot(int slot);
bool VitaSaveStates_Exists(const char *game_path, int slot);
void VitaSaveStates_GetThumbnailPath(const char *game_path, int slot, char *out, size_t out_size);
void VitaSaveStates_GetInfo(const char *game_path, int slot, VitaSaveStateInfo *out);
int VitaSaveStates_SaveThumbnailRGB(const char *game_path, int slot,
    const uint8_t *rgb, int width, int height);
int VitaSaveStates_Delete(const char *game_path, int slot);
int VitaSaveStates_Save(const char *game_path, int slot);
int VitaSaveStates_Load(const char *game_path, int slot);

#ifdef __cplusplus
}
#endif

#endif
