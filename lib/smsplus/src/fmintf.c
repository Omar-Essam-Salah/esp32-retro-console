/*
    fmintf.c --
    Stub. Upstream dispatches here to EMU2413/YM2413 (Mark III/SMS-J's rare
    built-in FM expansion chip), but those cores carry ~500KB+ combined of
    precomputed tables (dphaseTable[512][8][16] alone is 256KB) sized for
    desktop RAM budgets -- more than this board's internal SRAM has to
    spare, and unused here anyway (sms.use_fm is always 0; FM was an
    uncommon add-on, PSG-only covers the vast majority of games). Keeps the
    exact call surface fmintf.h declares so sound.c/state.c still link;
    every call is a safe no-op. FM_Update explicitly zeroes its output so
    it can't inject noise into the PSG mix in sound_mixer_callback().
*/
#include "shared.h"

FM_Context fm_context;

void FM_Init(void) {}
void FM_Shutdown(void) {}
void FM_Reset(void) {}

void FM_Update(int16_t **buffer, int length)
{
    if (buffer[0]) memset(buffer[0], 0, length * sizeof(int16_t));
    if (buffer[1]) memset(buffer[1], 0, length * sizeof(int16_t));
}

void FM_WriteReg(int reg, int data) { (void)reg; (void)data; }
void FM_Write(int offset, int data) { (void)offset; (void)data; }

void FM_GetContext(uint8_t *data) { memcpy(data, &fm_context, sizeof(FM_Context)); }
void FM_SetContext(uint8_t *data) { memcpy(&fm_context, data, sizeof(FM_Context)); }
int FM_GetContextSize(void) { return sizeof(FM_Context); }
uint8_t *FM_GetContextPtr(void) { return (uint8_t *)&fm_context; }
