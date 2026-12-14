#include "port.h"
#include "compat/data_layout.h"
#include "game/core/lifecycle.h"

extern const uint8_t game_initial_data[];
extern const U game_initial_data_size;
static U random_state;
static H2File *writing;
#define SLOT_TEMPLATE MISSION_DATA "SMH200.SAV"
#define CONFIG_FILE MISSION_DATA "SMH2.CFG"
enum { PATH_INVALID, PATH_CONFIG, PATH_SLOT };
typedef char SlotPath[sizeof(SLOT_TEMPLATE)];
static SlotPath slot_file,slot_next,slot_backup;
static int io_error;
static const H2Files *fs;
typedef struct Block {struct Block *next; U size;} Block;
static Block *blocks;

#ifdef MISSION_H2_DEBUG
static uint8_t debug_scratch[512];
static const H2DebugRegion debug_regions[] = {
    {"scratch", debug_scratch, sizeof(debug_scratch), H2DB_REGION_READ | H2DB_REGION_WRITE},
    {"map", &g_map_resource_id, sizeof(g_map_resource_id), H2DB_REGION_READ},
    {"actor_x", &g_actors_world_x, sizeof(g_actors_world_x), H2DB_REGION_READ},
    {"actor_y", &g_actors_world_y, sizeof(g_actors_world_y), H2DB_REGION_READ},
};
#endif

void *game_alloc(U bytes)
{
    if (!bytes || bytes>0x800000) return NULL;
    Block *b=h2_malloc(sizeof(Block)+bytes);
    if(!b) return NULL;
    b->next=blocks; b->size=bytes; blocks=b;
    return b+1;
}
void game_free(void *p)
{
    if(!p) return;
    for(Block **link=&blocks;*link;link=&(*link)->next) {
        Block *b=*link;
        if((void *)(b+1)==p) {
            *link=b->next;
            h2_free(b);
            return;
        }
    }
}
void all_free(void)
{
    while(blocks) game_free(blocks+1);
}

static void number(char *s,U val,U base)
{
    if(base!=16 && base!=8) base=10;
    if(base==10 && (int)val<0) { *s++='-'; val=0-val; }
    char buf[16]; int n=0;
    do { buf[n++]="0123456789abcdef"[val%base]; val/=base; } while(val);
    while(n) *s++=buf[--n];
    *s=0;
}

/* Even a first launch without the pack leaves a destination for installation. */
static void prepare_data_directory(void)
{
    static const char *const paths[]={MISSION_APPS, MISSION_DATA_ROOT, MISSION_DIR};
    int changed=0;
    for(U i=0;i<sizeof(paths)/sizeof(*paths);i++) {
        H2FileStat info;
        if(!h2_file_stat(paths[i],&info)) {
            if(!info.is_directory) break;
        } else {
            if(fs->make_directory(paths[i])) break;
            changed=1;
        }
    }
    if(changed) fs->sync(H2_DRIVE_B);
}

/* Derive all offsets from the GBK byte lengths, including the trailing slash. */
static int storage_path(SlotPath dst,const char *path)
{
    const uint8_t *p=(const uint8_t *)path,*name=p;
    while(*p) {
        if(*p>=128 && p[1]) {p+=2;continue;}
        if(*p=='\\' || *p=='/') name=p+1;
        p++;
    }
    if(p-name>=10 && !memcmp(name,"LyxzConfig",10)) {
        memcpy(dst,CONFIG_FILE,sizeof(CONFIG_FILE));
        return PATH_CONFIG;
    }
    if(p-name<11 || memcmp(name,"lyxz",4)) return PATH_INVALID;
    int slot=0;
    for(name+=4;*name>='0' && *name<='9';name++) {
        slot=slot*10+*name-'0';
        if(slot>12) return PATH_INVALID;
    }
    if(!slot || p-name!=6 || memcmp(name,".lysav",6)) return PATH_INVALID;
    memcpy(dst,SLOT_TEMPLATE,sizeof(SLOT_TEMPLATE));
    char *digits=dst+sizeof(MISSION_DATA "SMH2")-1;
    digits[0]='0'+slot/10;
    digits[1]='0'+slot%10;
    return PATH_SLOT;
}

static int exists(const char *name)
{
    H2File *f=fs->open(name,"rb");
    if(!f) return 0;
    fs->close(f);
    return 1;
}

static void slot_paths(const char *name)
{
    const U ext=sizeof(SlotPath)-sizeof("SAV");
    memcpy(slot_file,name,sizeof(SlotPath));
    memcpy(slot_next,name,ext); memcpy(slot_next+ext,"NEW",4);
    memcpy(slot_backup,name,ext); memcpy(slot_backup+ext,"BAK",4);
}

/* Flush a complete replacement before moving an existing save. If the
   device stops between the two renames, open the backup on the next run. */
static int publish_slot(void)
{
    int old=exists(slot_file);
    if(old) {
        if(exists(slot_backup) && fs->remove(slot_backup)) return 0;
        if(fs->rename(slot_file,slot_backup)) return 0;
    }
    if(fs->rename(slot_next,slot_file)) {
        if(old) fs->rename(slot_backup,slot_file);
        fs->sync(H2_DRIVE_B);
        return 0;
    }
    if(fs->sync(H2_DRIVE_B)) return 0;
    if(exists(slot_backup)) {
        fs->remove(slot_backup);
        fs->sync(H2_DRIVE_B);
    }
    return 1;
}

static U file_service(U op,const U *a)
{
    SlotPath name;
    int kind;
    H2File *f=(H2File *)a[0];
    switch(op) {
    case 0x91c:
        kind=storage_path(name,(char *)a[0]);
        if(kind==PATH_INVALID || writing) return UINT32_MAX;
        if(kind==PATH_SLOT) {
            slot_paths(name);
            if(exists(slot_backup) && fs->remove(slot_backup)) return UINT32_MAX;
        }
        if(fs->remove(name)) return UINT32_MAX;
        return fs->sync(H2_DRIVE_B);
    case 0x934:
        kind=storage_path(name,(char *)a[0]);
        if(kind==PATH_INVALID) return 0;
        if(*(char *)a[1]=='w') {
            if(writing) return 0;
            io_error=0;
            slot_file[0]=0;
            if(kind==PATH_SLOT) slot_paths(name);
            writing=fs->open(slot_file[0]?slot_next:name,"wb");
            return (U)writing;
        }
        f=fs->open(name,"rb");
        if(!f && kind==PATH_SLOT && !writing) {
            slot_paths(name);
            if(exists(slot_backup)) {
                if(fs->rename(slot_backup,name)) return (U)fs->open(slot_backup,"rb");
                fs->sync(H2_DRIVE_B);
                f=fs->open(name,"rb");
            }
        }
        return (U)f;
    case 0x924:
        if(!f) return UINT32_MAX;
        if(f==writing) {
            writing=NULL;
            if(fs->close(f)<0 || fs->sync(H2_DRIVE_B)) io_error=1;
            if(slot_file[0] && !io_error && !publish_slot()) io_error=1;
            return io_error?UINT32_MAX:0;
        }
        return fs->close(f);
    case 0x940: case 0x94c: {
        if(!a[3] || !a[1] || !a[2]) return 0;
        U n=op==0x940 ? fs->read((void *)a[0],a[1],a[2],(H2File *)a[3]):
                         fs->write((void *)a[0],a[1],a[2],(H2File *)a[3]);
        if(op==0x94c && n!=a[2]) io_error=1;
        return n;
    }
    case 0x944: return f?(U)fs->seek(f,(int)a[1],a[2]):UINT32_MAX;
    case 0x948: return f?(U)fs->tell(f):UINT32_MAX;
    }
    return 0;
}

U mission_api_call(U table,U op,const U *a)
{
    if(table==2) return sound_api(op,a);
    if(table==4) return 0;
    if(table==1) {
        H2DiskSpace space;
        if (fs->get_disk_space(H2_DRIVE_B,&space)) return UINT32_MAX;
        memcpy((void *)a[1],&space,sizeof(space));
        return 0;
    }
    if(op>=0x898 && op<=0x914) return graphic_call(op,a);
    if(op>=0x91c && op<=0x94c) return file_service(op,a);
    switch(op) {
    case 0x2b8:return prompt((char *)a[1],(char *)a[2],a[3]&15);
    case 0x854:return event_poll((U *)a[0]);
    case 0x858:return event_post(a[0],a[1],a[2]);
    case 0x85c:input_clear();return 1;
    case 0x860:return (U)game_alloc(a[0]);
    case 0x864:game_free((void *)a[0]);return 1;
    case 0x880:number((char *)a[1],a[0],a[2]);return a[1];
    case 0x884: {
        const uint16_t bounds[8]={WIDTH,HEIGHT,0,0,WIDTH,HEIGHT,0,0};
        memcpy((void *)a[0],bounds,sizeof(bounds)); return 1;
    }
    case 0x888:random_state=a[0]^now_ms();return 0;
    case 0x88c:random_state=random_state*0x41c64e6du+0x3039u;return random_state/0xffffu & 0x7fff;
    case 0x990: *(U *)a[0]=0; return 1;
    case 0x9bc:case 0x9d8:case 0xadc: return 0;
    case 0x9c0:return UINT32_MAX;
    case 0x9dc:return prompt((char *)a[0],(char *)a[1],a[2]&15);
    case 0x9e8:return mission_keyboard((char *)a[1],a[2],(char *)a[0]);
    default:return 1;
    }
}

void native_trap(unsigned code)
{
    (void)code;
    g_script_error=1;
}

int mission_main(void)
{
    fs=h2_files();
#ifdef MISSION_H2_DEBUG
    if(h2db_service_init(debug_regions,sizeof(debug_regions)/sizeof(*debug_regions))) return -1;
    h2db_app_start();
#endif
    screen_init();
    game_time_start();
    input_init();
    if(!pack_open()) {
        prepare_data_directory();
        fill(h2_framebuffer(),0,0,WIDTH,HEIGHT,0x0842);
        h2_text_draw(48,95,0xffff,0x0842,"无法读取游戏资源，请检查文件");
        h2_text_draw(48,125,0xffff,0x0842,MISSION_PACK);
        h2_text_draw(48,173,0xff80,0x0842,"轻触屏幕退出");
        h2_present_full();
        H2Pointer pt;
        H2Keys keys;
        int ready=0;
        while(1) {
#ifdef MISSION_H2_DEBUG
            h2db_app_poll(now_ms());
            mission_debug_idle();
#endif
            if(!mission_poll_pointer(&pt)) {
                if(!(pt.buttons&H2_POINTER_PRESSED)) ready=1;
                else if(ready) break;
            }
            if(!mission_poll_keys(&keys) && keys.down[H2_KEY_ESCAPE]) break;
        }
    } else {
        memcpy((void *)0x81d6a2d0,game_initial_data,game_initial_data_size);
        *(U *)0x81d79074=0x81d79390;
        loader_gui_api=&native_gui;
        loader_file_api=&native_files;
        loader_system_api=&native_sys;
        loader_resource_api=&native_resources;
        dialogue_fonts_load();
        game_entry();
    }
#ifdef MISSION_H2_DEBUG
    h2db_app_stop();
#endif
    sound_close();
    screen_close();
    all_free();
    pack_close();
    h2_frame_clock_stop();
    h2_finish_polling();
    return 0;
}
