#include "port.h"
#include "compat/data_layout.h"
#include "profile.h"

#ifdef MISSION_H2_PROFILE
typedef struct {
    U frames, slow_frames, max_ticks, phase[PHASES];
    U reads, bytes, storage_ticks, storage_max;
} Totals;

/* Read via resident H2 Debug. Odd sequence means a record is being
   published. The host can read all counters in a single USB response. */
volatile struct {
    U magic, sequence, map, camera_x, camera_y;
    Totals stationary, moving;
} mission_profile = {.magic = 0x3150464d};

static U started, mark, phase_ticks[PHASES];
static U reads, bytes, storage_ticks, storage_max;
static int measuring;

#ifdef MISSION_PROFILE_INPUT
/* Opt-in test input from the resident debugger's registered scratch region.
   Real pen input still works. Every synthetic press releases on its own. */
int profile_poll_pointer(H2Pointer *pointer)
{
    static U last_sequence, started_at, duration, position;
    static int release_needed;
    volatile const U *mailbox=(volatile const U *)MISSION_PROFILE_INPUT;
    U sequence=mailbox[0];
    U now=now_ms();
    if(sequence && !(sequence&1) && sequence!=last_sequence) {
        U point=mailbox[1],lease=mailbox[2],magic=mailbox[3];
        if(sequence==mailbox[0] && magic==0x31544e50 &&
           (point&0xffff)<WIDTH && (point>>16)<HEIGHT && lease<=5000) {
            last_sequence=sequence;
            position=point;
            duration=lease;
            started_at=now;
        }
    }
    if(now-started_at<duration) {
        *pointer=(H2Pointer){.x=position&0xffff,.y=position>>16,.buttons=H2_POINTER_PRESSED};
        release_needed=1;
        return 0;
    }
    if(release_needed) {
        *pointer=(H2Pointer){0};
        release_needed=0;
        return 0;
    }
    return h2_poll_pointer(pointer);
}
#endif

U profile_clock(void)
{
    uint64_t ticks;
    return h2_frame_clock_read(&ticks)==0?(U)ticks:UINT32_MAX;
}

void profile_begin(void)
{
    mark=started=profile_clock();
    measuring=started!=UINT32_MAX;
    memset(phase_ticks,0,sizeof phase_ticks);
    reads=bytes=storage_ticks=storage_max=0;
}

void profile_mark(enum MissionPhase phase)
{
    if(!measuring) return;
    U end=profile_clock();
    if(end==UINT32_MAX) {measuring=0;return;}
    phase_ticks[phase]=end-mark;
    mark=end;
}

void profile_read(U start,U size)
{
    if(!measuring || start==UINT32_MAX) return;
    U end=profile_clock();
    if(end==UINT32_MAX) return;
    U ticks=end-start;
    reads++;
    bytes+=size;
    storage_ticks+=ticks;
    if(ticks>storage_max) storage_max=ticks;
}

void profile_finish(void)
{
    if(!measuring) return;
    measuring=0;
    U scene=g_map_resource_id,x=g_camera_x,y=g_camera_y;
    mission_profile.sequence++;
    if(scene!=mission_profile.map) {
        mission_profile.stationary=(Totals){0};
        mission_profile.moving=(Totals){0};
        mission_profile.map=scene;
        mission_profile.camera_x=x;
        mission_profile.camera_y=y;
    }
    volatile Totals *out=x==mission_profile.camera_x && y==mission_profile.camera_y
                        ? &mission_profile.stationary : &mission_profile.moving;
    mission_profile.camera_x=x;
    mission_profile.camera_y=y;
    out->frames++;
    U ticks=mark-started;
    if(ticks*1000>30*H2_FRAME_CLOCK_HZ) out->slow_frames++;
    if(ticks>out->max_ticks) out->max_ticks=ticks;
    for(int i=0;i<PHASES;i++) out->phase[i]+=phase_ticks[i];
    out->reads+=reads;
    out->bytes+=bytes;
    out->storage_ticks+=storage_ticks;
    if(storage_max>out->storage_max) out->storage_max=storage_max;
    mission_profile.sequence++;
}
#endif
