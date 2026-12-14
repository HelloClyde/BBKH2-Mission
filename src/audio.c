#include "port.h"

/* PCM is 11025 Hz, mono, signed little endian. Holding offsets instead of
   copying whole songs also makes releasing a scene safe during playback. */
enum { CHUNK=1024, SAMPLES=4096 };
typedef struct {
    U descriptor, offset, length, cursor, loops, first, past;
    int16_t samples[SAMPLES];
} Voice;
static Voice voices[8] __attribute__((section(".directory")));
static H2Pcm *stream;
static int volume=70,running;
static U checked_at, retry_at;
static unsigned idle_polls;
static int16_t mix[CHUNK];
static int ready;

void sound_close(void)
{
    running=ready=idle_polls=0;
    if(stream) h2_pcm_close(stream);
    stream=NULL;
    memset(voices,0,sizeof(voices));
}
U sound_api(U op,const U *a)
{
    switch(op) {
    case 0x40:volume=small(a[0]&255,100);break;
    case 0x44:return volume;
    case 0x50:case 0x54:
        for(int i=0;i<8;i++) if(voices[i].descriptor==a[0]) voices[i].length=0;
        break;
    case 0x58:
        if(!stream) stream=h2_pcm_open(11025,1);
        if(!stream) retry_at=now_ms()+500;
        return stream!=NULL;
    case 0x60:running=1;idle_polls=0;break;
    case 0x64:running=ready=0;if(stream) h2_pcm_discard(stream);break;
    case 0x68:sound_close();break;
    case 0x5c: {
        if(a[0]>=8) return 0;
        Voice *v=&voices[a[0]];
        v->length=0;
        if(a[1]) {
            const Record *r=*(const Record **)a[1];
            if((U)r<(U)directory || (U)r>=(U)(directory+RECORDS) ||
               ((U)r-(U)directory)%sizeof(Record) || r->kind!=9) return 0;
            v->descriptor=a[1]; v->offset=r->offset; v->length=r->size/2;
            v->cursor=v->first=v->past=0; v->loops=a[2];
            idle_polls=0;
            /* Prime looping music before the title/map starts drawing. */
            if(!v->loops) sound_pump();
        }
        break;
    }
    }
    return 1;
}

void sound_pump(void)
{
    if(!running || !volume) return;
    if(!ready) {
        unsigned i=0;
        while(i<8 && !voices[i].length) i++;
        if(i==8) return;
    }
    U now=now_ms();
    if(!stream) {
        /* Another player may still be closing when the game starts. */
        if((int)(now-retry_at)<0) return;
        stream=h2_pcm_open(11025,1);
        if(!stream) {retry_at=now+500;return;}
    }
    /* V3.20 can leave the GUI tick unchanged while the pen is idle.
       Rate-limit repeated probes, but always recheck the DMA queue even
       if the clock is stationary. Keep at most two chunks in flight. */
    if(idle_polls && now-checked_at<8 && --idle_polls) return;
    checked_at=now;
    H2PcmStatus status;
    if(h2_pcm_get_status(stream,&status) || !status.writable || status.queued_frames>CHUNK) {
        idle_polls=8;
        return;
    }
    idle_polls=0;
    if(!ready) {
        int accum[CHUNK]={0},active=0;
        for(int i=0;i<8;i++) {
            Voice *v=voices+i;
            if(!v->length) continue;
            active++;
            for(int j=0;j<CHUNK;j++) {
                if(v->cursor==v->length) {
                    if(v->loops && !--v->loops) {v->length=0;break;}
                    v->cursor=0;
                }
                if(v->cursor<v->first || v->cursor>=v->past) {
                    v->first=v->cursor;
                    v->past=v->cursor+small(SAMPLES,v->length-v->cursor);
                    if(!read_at(v->offset+2*v->cursor,v->samples,(v->past-v->cursor)*2)) {
                        v->length=0;break;
                    }
                }
                accum[j]+=v->samples[v->cursor++ - v->first];
            }
        }
        if(!active) return;
        for(int j=0;j<CHUNK;j++) mix[j]=small(32767,large(-32768,accum[j]*volume/100));
        ready=CHUNK;
    }
    U written=h2_pcm_write(stream,mix+CHUNK-ready,ready);
    ready-=written;
    if(!written) idle_polls=8;
}
