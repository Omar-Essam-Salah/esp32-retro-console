
#ifndef _RENDER_H_
#define _RENDER_H_

/* Pack 8-bit r/g/b (as produced by *_cram_expand_table[]) into a 16-bit
   RGB565 pixel -- retargeted from the upstream 32-bit RGB888 format to
   match this project's display pipeline directly (no separate downsample
   pass needed). Upstream's own ChangeLog names this + pixel[]'s element
   type as exactly what a new platform should adapt. */
#define MAKE_PIXEL(r,g,b)   ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

/* Used for blanking a line in whole or in part */
#define BACKDROP_COLOR      (0x10 | (vdp.reg[7] & 0x0F))

extern uint8_t sms_cram_expand_table[4];
extern uint8_t gg_cram_expand_table[16];
extern void (*render_bg)(int line);
extern void (*render_obj)(int line);
extern uint8_t *linebuf;
extern uint8_t internal_buffer[0x100];
extern uint16_t pixel[];
extern uint8_t bg_name_dirty[0x200];     
extern uint16_t bg_name_list[0x200];     
extern uint16_t bg_list_index;           
// tms_lookup/mc_lookup/txt_lookup/bp_expand (tms.c) and lut/bp_lut below
// used to be plain static arrays (~618KB combined) -- this vendored core's
// MAME-derived lineage sized them for desktop RAM budgets, nowhere close to
// fitting this board's internal SRAM. All PSRAM-allocated once instead (see
// make_tms_tables()/render_init() and loadrom.c's cart.rom for the same
// reasoning); every access site indexes them exactly the same either way.
extern uint8_t (*tms_lookup)[256][2];
extern uint8_t (*mc_lookup)[256][8];
extern uint8_t (*txt_lookup)[2];
extern uint8_t (*bp_expand)[8];
extern uint8_t *lut;
extern uint32_t *bp_lut;

void render_shutdown(void);
void render_init(void);
void render_reset(void);
void render_line(int line);
void render_bg_sms(int line);
void render_obj_sms(int line);
void palette_sync(int index, int force);
void remap_internal_to_host(int line);

#endif /* _RENDER_H_ */
