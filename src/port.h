#ifndef MISSION_H2_PORT
#define MISSION_H2_PORT
#include "h2_sdk.h"
#include "h2_string.h"

#ifdef MISSION_H2_DEBUG
#include "app.h"
#define mission_poll_keys h2db_poll_keys
#define mission_poll_pointer h2db_poll_pointer
#else
#define mission_poll_keys h2_poll_keys
#ifdef MISSION_PROFILE_INPUT
int profile_poll_pointer(H2Pointer *pointer);
#define mission_poll_pointer profile_poll_pointer
#else
#define mission_poll_pointer h2_poll_pointer
#endif
#endif

#define MISSION_APPS "B:\\应用"
#define MISSION_DATA_ROOT MISSION_APPS "\\数据"
#define MISSION_DIR MISSION_DATA_ROOT "\\使命"
#define MISSION_DATA MISSION_DIR "\\"
#define MISSION_PACK MISSION_DATA "MISSION.PAK"

typedef uint32_t U;
typedef uint16_t Pixel;
enum { WIDTH=480, HEIGHT=272, PIXELS=WIDTH*HEIGHT, CANVASES=18, RECORDS=15001 };
typedef struct { uint16_t id,kind; U offset,size; } Record;
typedef struct { uint16_t width,height; uint8_t bits,flags; uint16_t count,sw,sh; U offsets[]; } Atlas;
typedef struct { Pixel *p, fg, bg; int font; } Surface;
extern Surface surfaces[CANVASES];
extern int mission_world, mission_plain, dirty;
extern Record directory[RECORDS];
extern U fonts[3];
int pack_open(void);
void pack_close(void);
int read_at(U offset,void *buffer,U size);
const Atlas *atlas(U id);
void map_images_preload(const uint16_t *ids,unsigned count);
void map_images_release(void);
int mission_hit(U handle, U frame, int w,int h,int x,int y);
U mission_api_call(U table,U offset,const U *a);
U graphic_call(U offset,const U *a);
void screen_init(void);
void screen_close(void);
void screen_present(void);
void weather_draw(Pixel *p,U map_id,int camera_x,int camera_y,U ms);
void minimap_select(U map_id);
void minimap_draw(Pixel *p);
int minimap_hit(int x,int y);
void minimap_toggle(void);
int minimap_redraw_pending(void);
void copy_pixels(Pixel *dst, const Pixel *src,int count);
void fill(Pixel *p,int x,int y,int w,int h,Pixel c);
void text(Pixel *p,int x,int y,int height,Pixel fg,int bg,const char *s);
void button(Pixel *p,int x,int y,int w,int h,const char *s,int style,int down);
U event_poll(U *event);
U event_post(U type,U code,U position);
void input_clear(void);
void input_init(void);
extern uint8_t combat_keys;
void combat_keys_load(uint8_t value);
enum { DEFAULT_KEYS=0xa2 };
void dialogue_fonts_load(void);
int mission_keyboard(char *s,int bytes,const char *title);
int prompt(const char *s,const char *title,U kind);
void sound_pump(void);
U sound_api(U offset,const U *args);
void sound_close(void);
void game_time_start(void);
#ifdef MISSION_H2_DEBUG
void mission_debug_idle(void);
#endif
U now_ms(void);
void *game_alloc(U bytes);
void game_free(void *p);
void all_free(void);
static inline int abs(int n) {return n < 0 ? -n : n;}
static inline float sqrtf(float n) {
    union {float f; U u;} x={n};
    x.u=(x.u>>1)+0x1fc00000u;
    for (int i=0;i<4;i++) x.f=(x.f+n/x.f)*0.5f;
    return x.f;
}
static inline int small(int x,int y){return x<y?x:y;}
static inline int large(int x,int y){return x>y?x:y;}
#endif
