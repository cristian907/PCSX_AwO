#ifndef PCSX_VITA_CHEATS_H
#define PCSX_VITA_CHEATS_H

#ifdef __cplusplus
extern "C" {
#endif

void VitaCheats_LoadForGame(const char *game_path, const char *disc_serial);
void VitaCheats_Unload(void);
void VitaCheats_ApplyToCore(void);

int VitaCheats_Count(void);
const char *VitaCheats_GetName(int index);
int VitaCheats_IsMasterEnabled(void);
void VitaCheats_SetMasterEnabled(int enabled);
int VitaCheats_IsEnabled(int index);
void VitaCheats_SetEnabled(int index, int enabled);

#ifdef __cplusplus
}
#endif

#endif
